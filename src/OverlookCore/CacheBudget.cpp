#include "Overlook.h"
#include "Core.h"
#include "System.h"
#include <time.h>
#include "L1WindowCache.h"   // storage-v2 P4: Enforce() forwards the L1 tier sweep
#include "CacheV2.h"         // storage-v2 P3 #23: compressed-store sidecar index + decode
#include "ScratchStore.h"    // storage-v2 P6 #31: Enforce() tail forwards the scratch sweep
#include "IndCache.h"        // storage-v2 P7 #32: Enforce() tail forwards the indcache sweep

// Wall-clock seconds for eviction cooldown stamps. This U++ fork has no
// Time::Now(); plain C time() is portable and resolution-insensitive here
// (the only consumer compares against a 60-second window).
static int WallClockSecs() {
	return (int)::time(NULL);
}

// Runtime memory streaming (2026-12-21).
//
// Two halves live here:
//  1. Buffer residency mechanics -- whole-buffer lazy reload (EnsureLoaded /
//     PromoteBufferLocked) AND viewport windowing (EnsureRange pages chunk-
//     aligned spans around whatever indices readers touch; Seppo directive:
//     graphs need only the data they show). Both serialize through one
//     process-wide spinlock with deferred accounting.
//  2. CacheBudget -- the whitelist registry + LRU enforcement that decides
//     which idle, explicitly-released cores may give up their materialized
//     values while the process keeps a hard cap on resident cache bytes.
//
// Design contract (approved plan, Seppo 2026-12-21):
//  - One mechanism for GUI interactive sessions AND batch/full-catalog work;
//    CLI modes disable the manager entirely so batch behavior stays as today.
//  - Evict idle data, reload on demand (milliseconds-to-seconds cold access
//    accepted); hard ceiling via Config::mem_budget_mb (<= 0 = unlimited).
//  - Whitelist-safe: only Acquire-d cores are ever candidates. Parallel batch
//    workers release symbols as they finish (sequential self-eviction);
//    parallel charts share the budget under LRU pressure. Both by construction.
//  - Audit style: every evict/reload/miss emits a MEMDBG line to release.log.

namespace Overlook {

// ---------------------------------------------------------------------------
// Buffer lazy residency
// ---------------------------------------------------------------------------
// Buffer lazy residency (whole-buffer streaming + viewport windowing)
// ---------------------------------------------------------------------------

// Residency transitions are serialized through one process-wide spinlock.
// Without it, two chart-refresh threads materializing (or growing) a SHARED
// buffer race inside Vector: SetCount reallocs while another thread iterates
// a raw Begin() pointer -> dangling -> access violation. Seen live 2026-12-21
// (exit 0xC0000005 minutes into a multi-chart GUI session). Cold loads are
// rare events, so a global lock costs nothing on the hot path: the unlocked
// mode fast checks short-circuit every warm access.
static Upp::SpinLock& GetResidencyLock() {
	static Upp::SpinLock lock;
	return lock;
}

// Viewport-windowing geometry (Seppo directive 2026-12-21: graphs need only
// the data they show). A windowed buffer pages in CHUNK_ROWS-aligned spans
// around whatever indices readers touch, capped at MAX_SPAN_ROWS per buffer
// (~512 KB) so even a heavily scrolled chain stays budget-friendly; one
// M1 OHLCV chain then costs single-digit MB instead of ~300 MB.
static const int CHUNK_ROWS    = 8192;   // 64 KB page-in quantum
static const int MAX_SPAN_ROWS = 65536;  // resident span ceiling per buffer

// Whole-file materialization body; caller holds the residency lock. mode/
// win_base publication order matters: value is filled FIRST, then metadata,
// then mode last, so no other thread ever observes a half-filled Vector.
// Returns the newly materialized byte count (0 for non-cache-backed/empty);
// sets `miss` when the backing file vanished. CacheBudget accounting is done
// by the CALLER AFTER releasing the residency lock -- taking the budget mutex
// here while Enforce holds it across ReleaseForEviction would invert the lock
// order and deadlock (budget->residency vs residency->budget).
static int64 ReloadBufferLocked(const Buffer& buf, bool& miss) {
	miss = false;
	if (buf.cache_file.IsEmpty()) {
		// Not cache-backed (runtime-computed output that never reached a
		// StoreCache, or geometry-sized scratch storage). Nothing to reload
		// from; mark full so hot paths don't re-enter this branch forever.
		buf.cached_rows = (int)buf.value.GetCount();
		buf.win_base = 0;
		buf.mode = Buffer::ModeFull;
		return 0;
	}

	// Storage-v2 task #23: compressed whole-file materialization. Row count
	// comes from the sidecar index totals -- NEVER from file size / 8 (that
	// derivation is legacy fixed-width only). Publication order identical to
	// the legacy path below: values first, metadata second, mode last.
	if (HasV2Index(buf.cache_file)) {
		Vector<double> vals;
		if (!ReadV2All(buf.cache_file, vals)) {
			miss = true;
			ReleaseLog(Format("MEMDBG load-miss file=%s expected_rows=%d -> v2 decode failed, treating as empty", buf.cache_file, buf.cached_rows));
			buf.value.Clear();
			buf.cached_rows = 0;
			buf.win_base = 0;
			buf.mode = Buffer::ModeFull;
			return 0;
		}
		int count = (int)vals.GetCount();
		if (count != buf.cached_rows)
			ReleaseLog(Format("MEMDBG reload-resync file=%s stored_rows=%d actual_rows=%d", buf.cache_file, buf.cached_rows, count));
		Swap(buf.value, vals);
		buf.cached_rows = count;
		buf.win_base = 0;
		buf.mode = Buffer::ModeFull; // published last -- see note above
		ReleaseLog(Format("MEMDBG reload file=%s rows=%d format=v2", buf.cache_file, count));
		return (int64)count * sizeof(double);
	}

	FileIn in(buf.cache_file);
	if (!in.IsOpen()) {
		// The file vanished between eviction and access. Treat as empty --
		// identical to pre-streaming behavior for missing .bin files -- and
		// log the anomaly once (Seppo audit style) rather than retry-storming.
		miss = true;
		ReleaseLog(Format("MEMDBG load-miss file=%s expected_rows=%d -> treating as empty", buf.cache_file, buf.cached_rows));
		buf.value.Clear();
		buf.cached_rows = 0;
		buf.win_base = 0;
		buf.mode = Buffer::ModeFull;
		return 0;
	}

	int count = (int)(in.GetSize() / sizeof(double));
	buf.value.SetCount(count);
	if (count > 0)
		in.Get(buf.value.Begin(), (int)((int64)count * sizeof(double)));

	// Append-only growth case: the file outgrew the metadata stamped at eviction
	// (rows added after the last sweep). Resync and log the drift; shrinkage or
	// replacement is an anomaly worth an explicit line too.
	if (count != buf.cached_rows)
		ReleaseLog(Format("MEMDBG reload-resync file=%s stored_rows=%d actual_rows=%d", buf.cache_file, buf.cached_rows, count));

	buf.cached_rows = count;
	buf.win_base = 0;
	buf.mode = Buffer::ModeFull; // published last -- see note above
	ReleaseLog(Format("MEMDBG reload file=%s rows=%d", buf.cache_file, count));
	return (int64)count * sizeof(double);
}

// Promotion to FULL with dirty-span preservation; caller holds the lock.
// A windowed buffer can carry unsaved rows (live writes not yet Persisted
// by Put). Wholesale replacement by the file content would drop them, so
// the current span is stashed, the file loaded, and the stash overlaid on
// top afterwards (window rows ARE the file truth except for dirty ones).
static int64 PromoteBufferLocked(const Buffer& buf, bool& miss) {
	Vector<double> stash;
	int stash_base = 0;
	bool have_stash = buf.mode == Buffer::ModeWindow && buf.HasUnsavedWrites() && !buf.value.IsEmpty();
	if (have_stash) {
		// Vector copy-assign is deleted in this fork -- size + element copy.
		stash.SetCount((int)buf.value.GetCount());
		for(int j = 0; j < (int)buf.value.GetCount(); j++)
			stash[j] = buf.value[j];
		stash_base = buf.win_base;
	}
	int64 bytes = ReloadBufferLocked(buf, miss);
	if (have_stash) {
		for(int j = 0; j < (int)stash.GetCount(); j++) {
			int idx = stash_base + j;
			if (idx >= 0 && idx < (int)buf.value.GetCount())
				buf.value[idx] = stash[j];
		}
	}
	return bytes;
}

// Choose the resident span [s_lo..s_hi] (absolute, inclusive) serving request
// [lo..hi]: chunk-aligned anchor plus one chunk of prefetch margin on each
// side, capped at MAX_SPAN_ROWS. Requests at least as wide as the cap load
// exactly what was asked (unavoidable -- persistence of a huge dirty extent).
static void ComputeWindowSpan(const Buffer& buf, int lo, int hi, int& s_lo, int& s_hi) {
	int total = buf.cached_rows > 0 ? buf.cached_rows : 0;
	if (total <= 0) {
		s_lo = s_hi = -1;
		return;
	}
	if (lo < 0)
		lo = 0;
	if (hi > total - 1)
		hi = total - 1;
	if (hi < lo)
		Swap(lo, hi);
	if (hi - lo + 1 >= MAX_SPAN_ROWS) {
		s_lo = lo;
		s_hi = hi;
		return;
	}
	int want = hi - lo + 1 + 2 * CHUNK_ROWS;
	if (want > MAX_SPAN_ROWS)
		want = MAX_SPAN_ROWS;
	int base = (lo / CHUNK_ROWS) * CHUNK_ROWS;
	if (base + want > total) {
		base = total - want;
		if (base < 0)
			base = 0;
	}
	s_lo = base;
	s_hi = base + want - 1;
	if (s_hi > total - 1)
		s_hi = total - 1;
	if (s_hi < hi) {
		// Right-edge clamp shaved the request tail: re-anchor right, dropping
		// left margin only (still within cap).
		s_hi = hi;
		if (s_hi - s_lo + 1 > MAX_SPAN_ROWS)
			s_lo = s_hi - MAX_SPAN_ROWS + 1;
	}
}

// Page in absolute rows [lo..hi] inclusive from the backing file. Caller
// holds the residency lock. Empty result + miss set when unreadable/short.
static Vector<double> ReadRowsLocked(const Buffer& buf, int lo, int hi, bool& miss) {
	miss = false;
	// Storage-v2 task #23: sidecar presence selects the compressed layout.
	// ReadV2Range touches only the blobs spanning [lo..hi] and dequantizes by
	// the scale recorded IN the sidecar (never re-derived -- D-P3-23-2).
	if (HasV2Index(buf.cache_file)) {
		// P4 task #26: serve cold page-ins THROUGH L1 (one tiering brain shared
		// by charts/batch/live-EA shapes). Any refusal falls back to the direct
		// decode -- degraded to pre-#26 behavior, never to wrong data.
		Vector<double> out;
		if (V2ReadRowsThroughL1(buf.cache_file, lo, hi, out))
			return out;
		if (!ReadV2Range(buf.cache_file, lo, hi, out)) {
			miss = true;
			return Vector<double>();
		}
		return out;
	}
	FileIn in(buf.cache_file);
	if (!in.IsOpen()) {
		miss = true;
		return Vector<double>();
	}
	int64 nbytes = ((int64)(hi - lo) + 1) * (int64)sizeof(double);
	in.Seek((int64)lo * (int64)sizeof(double));
	Vector<double> out;
	out.SetCount((int)(hi - lo + 1));
	if (!out.IsEmpty()) {
		int got = in.Get(out.Begin(), (int)nbytes);
		if (got != (int)nbytes) {
			// Short read: torn/partial file -- surface as a miss rather than
			// publishing zeros where real history belongs.
			miss = true;
			return Vector<double>();
		}
	}
	return out;
}

void Buffer::EnsureLoaded() const {
	if (mode == ModeFull)
		return; // warm fast path: lock-free

	// Accounting baseline: cache-backed buffers only (non-cache runtime storage
	// never entered the resident total -- matches pre-windowing behavior where
	// ReloadBufferLocked returned 0 bytes for them).
	bool counted = !cache_file.IsEmpty();
	int64 prior = (counted && mode != ModeEvicted) ? (int64)value.GetCount() * sizeof(double) : 0;

	Upp::SpinLock& lock = GetResidencyLock();
	lock.Enter();
	bool miss = false;
	try {
		if (mode != ModeFull)
			PromoteBufferLocked(*this, miss);
	}
	catch (...) {
		lock.Leave();
		throw;
	}
	lock.Leave();
	if (counted) {
		int64 now = (mode == ModeEvicted) ? 0 : (int64)value.GetCount() * sizeof(double);
		int64 delta = now - prior;
		if (delta > 0)
			CacheBudget::Get().NoteReload(delta);   // page-in event + sum
		else if (delta < 0)
			CacheBudget::Get().NoteResident(delta); // vanished-file reset: sum-only fix
	}
	if (miss)
		CacheBudget::Get().NoteMiss();
}

// Make absolute rows [lo..hi] resident. Element-wise consumers (paints,
// tooltips, auto-scale, indicator sweeps) route here; the FULL mode fast
// path is lock-free, so warm windows cost nothing beyond a compare.
void Buffer::EnsureRange(int lo, int hi) const {
	int total = cached_rows > 0 ? cached_rows : 0;
	if (mode == ModeFull)
		return; // everything resident, win_base == 0
	if (total <= 0) {
		// No known rows: nothing to page in. A non-cache-backed buffer adopts
		// empty-full semantics (parity with legacy empty vectors); a cache-
		// backed one keeps waiting for metadata that never comes.
		if (cache_file.IsEmpty()) {
			value.Clear();
			cached_rows = 0;
			win_base = 0;
			mode = ModeFull;
		}
		return;
	}
	if (lo < 0)
		lo = 0;
	if (hi > total - 1)
		hi = total - 1;
	if (lo > hi)
		Swap(lo, hi);

	// Accounting baseline mirrors EnsureLoaded: signed deltas keep the resident
	// total truthful across page-ins (+), promotions (+ whole - displaced span)
	// and vanished-file resets (-).
	bool counted = !cache_file.IsEmpty();
	int64 prior = (counted && mode != ModeEvicted) ? (int64)value.GetCount() * sizeof(double) : 0;

	Upp::SpinLock& lock = GetResidencyLock();
	lock.Enter();
	bool miss = false;
	try {
		if (mode == ModeFull || (mode == ModeWindow && lo >= win_base && hi < win_base + (int)value.GetCount())) {
			// Warm: concurrent promotion or the span already covers the request.
		}
		else {
			int s_lo, s_hi;
			ComputeWindowSpan(*this, lo, hi, s_lo, s_hi);
			if (cache_file.IsEmpty()) {
				// Not cache-backed and somehow not FULL: adopt current storage
				// as full-resident (runtime buffers never window).
				cached_rows = (int)value.GetCount();
				win_base = 0;
				mode = ModeFull;
			}
			else if (HasUnsavedWrites() && !(earliest_write <= s_lo && s_hi >= total - 1)) {
				// Dirty-span safety, decided against the COMPUTED span: dropping
				// a window loses rows that match neither the new span nor the
				// file. Unsaved rows live somewhere in [earliest_write, total-1];
				// unless the span covers that whole extent, promote to FULL
				// instead (stash-overlay merge preserves them).
				PromoteBufferLocked(*this, miss);
			}
			else {
				// Clean, or dirty with the span covering the whole dirty extent:
				// page the computed span; Swap frees the displaced storage.
				Vector<double> chunk = ReadRowsLocked(*this, s_lo, s_hi, miss);
				if (miss) {
					// File vanished mid-session: treat as empty-full (legacy
					// parity) and log once rather than retry-storming.
					ReleaseLog(Format("MEMDBG load-miss file=%s expected_rows=%d -> treating as empty", cache_file, cached_rows));
					value.Clear();
					cached_rows = 0;
					win_base = 0;
					mode = ModeFull;
				}
				else {
					Swap(value, chunk); // value := paged span; chunk := displaced old (freed)
					win_base = s_lo;
					mode = ModeWindow;
				}
			}
		}
	}
	catch (...) {
		lock.Leave();
		throw;
	}
	lock.Leave();
	if (counted) {
		int64 now = (mode == ModeEvicted) ? 0 : (int64)value.GetCount() * sizeof(double);
		int64 delta = now - prior;
		if (delta > 0)
			CacheBudget::Get().NoteReload(delta);   // page-in event + sum
		else if (delta < 0)
			CacheBudget::Get().NoteResident(delta); // reset/discard: sum-only fix
	}
	if (miss)
		CacheBudget::Get().NoteMiss();
}

void Buffer::SetCount(int n) {
	if (mode == ModeWindow && !cache_file.IsEmpty()) {
		int cur = cached_rows;
		if (n > cur && win_base + (int)value.GetCount() == cur) {
			// Span sits at the logical tail: extend densely with zeros --
			// mirrors legacy Vector::SetCount zero-fill without any file I/O.
			value.SetCount((int)value.GetCount() + (n - cur), 0.0);
			cached_rows = n;
			return;
		}
		if (n <= cur && n >= win_base && n - win_base <= (int)value.GetCount()) {
			// Truncation inside the resident span.
			value.SetCount(n - win_base);
			cached_rows = n;
			return;
		}
	}
	EnsureLoaded(); // any other shape: full materialization, legacy semantics below
	value.SetCount(n, 0.0);
	cached_rows = (int)value.GetCount();
}

void Buffer::Add(double d) {
	int n = GetCount();
	if (mode == ModeWindow && !cache_file.IsEmpty() && n > 0) {
		EnsureRange(n - 1, n - 1); // tail coverage (dirty-guard may promote inside)
		if (mode == ModeWindow && win_base + (int)value.GetCount() == n) {
			value.Add(d);
			cached_rows = n + 1;
			if (n < earliest_write) earliest_write = n;
			return;
		}
	}
	if (mode != ModeFull)
		EnsureLoaded();
	value.Add(d);
	if (mode == ModeFull)
		cached_rows = (int)value.GetCount();
	else
		cached_rows = n + 1;
	if (n < earliest_write) earliest_write = n;
}

void Buffer::ResizeGeometry(int reserve, int count) {
	// Core::Refresh output-sizing pass. Legacy trio was EnsureLoaded +
	// value.Reserve + value.SetCount(count, 0): extends with zeros while
	// PRESERVING prefix history. Tail-at-span windows extend identically
	// in RAM; anything else promotes first (history must survive re-size).
	if (mode == ModeWindow && !cache_file.IsEmpty()) {
		int cur = cached_rows;
		if (count > cur && win_base + (int)value.GetCount() == cur) {
			value.SetCount((int)value.GetCount() + (count - cur), 0.0);
			cached_rows = count;
			return;
		}
		if (count <= cur && count >= win_base && count - win_base <= (int)value.GetCount()) {
			value.SetCount(count - win_base);
			cached_rows = count;
			return;
		}
	}
	EnsureLoaded();
	value.Reserve(reserve);
	value.SetCount(count, 0);
	cached_rows = (int)value.GetCount();
}

void Buffer::ClearRuntime() {
	value.Clear();
	cached_rows = 0;
	win_base = 0;
	// Deliberately ModeFull, NOT ModeEvicted: wiped content must never
	// resurrect from a stale .bin on the next access.
	mode = ModeFull;
}

void Buffer::ReleaseForEviction() {
	if (mode == ModeEvicted || cache_file.IsEmpty())
		return;
	Upp::SpinLock& lock = GetResidencyLock();
	lock.Enter();
	try {
		// Anti-thrash stamp: CoreEvictable refuses cores touched by an eviction
		// within the cooldown window, so a released-but-still-read chain degrades
		// to ~one evict/reload cycle per minute instead of one per sweep second
		// (observed live 2026-12-21 while an acquisition coverage gap was open).
		evicted_at = WallClockSecs();
		// Vcont Clear frees the storage block (not just logical truncation), so
		// this genuinely returns RAM to the OS. Metadata (cached_rows/cache_file)
		// stays behind so GetCount() keeps reporting truth without materializing.
		value.Clear();
		mode = ModeEvicted;
	}
	catch (...) {
		lock.Leave();
		throw;
	}
	lock.Leave();
}

// ---------------------------------------------------------------------------
// CacheBudget manager
// ---------------------------------------------------------------------------

CacheBudget& CacheBudget::Get() {
	static CacheBudget instance;
	return instance;
}

void CacheBudget::Acquire(Core* core) {
	if (!core)
		return;
	lock.Enter();
	bool fresh = true;
	for(int i = 0; i < entries.GetCount(); i++) {
		if (entries[i].core == core) {
			entries[i].refs++;
			fresh = false;
			break;
		}
	}
	if (fresh) {
		Entry e;
		e.core = core;
		e.refs = 1;
		e.last_seq = ++seq;
		entries.Add(e);   // priority defaults to the reserved chart band
	}
	int n = entries.GetCount();
	int prio = kEvictChartPriority;
	for(int i = 0; i < entries.GetCount(); i++)
		if (entries[i].core == core) { prio = entries[i].priority; break; }
	lock.Leave();
	// Audit by core identity rather than raw address (stable across runs):
	ReleaseLog("MEMDBG acquire sym=" + IntStr(core->GetSymbol()) + " tf=" + IntStr(core->GetTf()) + " factory=" + IntStr(core->GetFactory()) + " prio=" + IntStr(prio) + " entries=" + IntStr(n));
}

// Storage-v2 P6 (#30, §7): task-scoped loads stamp their DECLARED priority so
// eviction victims are chosen by band first, LRU second. The incoming value is
// clamped into the task band -- automation can never reach the reserved chart
// band through this overload. Re-acquiring an already-tracked core NEVER
// downgrades its band (max wins): a chart holding a core keeps top priority
// even if a science task also touches it.
void CacheBudget::Acquire(Core* core, int priority) {
	if (!core)
		return;
	priority = ClampTaskPriority(priority);
	lock.Enter();
	bool fresh = true;
	for(int i = 0; i < entries.GetCount(); i++) {
		if (entries[i].core == core) {
			entries[i].refs++;
			if (priority > entries[i].priority)
				entries[i].priority = priority;   // upgrade-only; downgrade refused
			fresh = false;
			break;
		}
	}
	if (fresh) {
		Entry e;
		e.core = core;
		e.refs = 1;
		e.last_seq = ++seq;
		e.priority = priority;
		entries.Add(e);
	}
	int n = entries.GetCount();
	int prio = priority;
	for(int i = 0; i < entries.GetCount(); i++)
		if (entries[i].core == core) { prio = entries[i].priority; break; }
	lock.Leave();
	ReleaseLog("MEMDBG acquire-task sym=" + IntStr(core->GetSymbol()) + " tf=" + IntStr(core->GetTf()) + " factory=" + IntStr(core->GetFactory()) + " prio=" + IntStr(prio) + " entries=" + IntStr(n));
}

// Pure victim-ordering policy (P6 #30): evict-first order -- lowest priority
// first, equal priorities oldest idle-stamp first. Selection sort on purpose:
// the registry holds chart-scale counts, not thousands (same rationale as the
// pre-P6 inline sort this replaced). NO Core dereference here -- guards live
// in Enforce's decision loop, so tests exercise the exact production ordering.
void CacheBudget::RankEvictOrder(const Vector<EvictOrderView>& views, Array<int>& out_order) {
	out_order.Clear();
	for (int i = 0; i < views.GetCount(); i++)
		out_order.Add(i);
	for (int a = 0; a < out_order.GetCount(); a++)
		for (int b = a + 1; b < out_order.GetCount(); b++) {
			const EvictOrderView& x = views[out_order[a]];
			const EvictOrderView& y = views[out_order[b]];
			if (y.priority < x.priority ||
				(y.priority == x.priority && y.last_seq < x.last_seq))
				Swap(out_order[a], out_order[b]);
		}
}

void CacheBudget::Release(Core* core) {
	if (!core)
		return;
	lock.Enter();
	for(int i = 0; i < entries.GetCount(); i++) {
		if (entries[i].core == core) {
			if (entries[i].refs > 0)
				entries[i].refs--;
			if (entries[i].refs == 0)
				entries[i].last_seq = ++seq; // candidate stamp: oldest released = first to evict
			break;
		}
	}
	lock.Leave();
	ReleaseLog("MEMDBG release sym=" + IntStr(core->GetSymbol()) + " tf=" + IntStr(core->GetTf()) + " factory=" + IntStr(core->GetFactory()));
}

// Recursively collect every Buffer of a core chain (outputs + subcores).
// Friendship (CoreIO/Core friend CacheBudget) grants the protected-member walk.
void CacheBudget::CollectBuffers(CoreIO& io, Vector<Buffer*>& out) {
	Vector<Output>& outputs = io.outputs;
	for(int i = 0; i < outputs.GetCount(); i++) {
		Vector<Buffer>& bufs = outputs[i].buffers;
		for(int j = 0; j < bufs.GetCount(); j++)
			out.Add(&bufs[j]);
	}
	Core* c = dynamic_cast<Core*>(&io);
	if (c) {
		Array<Core>& subcores = c->subcores;
		for(int k = 0; k < subcores.GetCount(); k++)
			CollectBuffers(subcores[k], out);
	}
}

// Materialized bytes currently held by a core chain. Only loaded buffers count;
// evicted ones contribute zero (that is the whole point of the mechanism).
int64 CacheBudget::CoreResidentBytes(Core& core) {
	Vector<Buffer*> bufs;
	CollectBuffers(core, bufs);
	int64 bytes = 0;
	for(int i = 0; i < bufs.GetCount(); i++)
		if (bufs[i]->IsLoaded())
			bytes += (int64)bufs[i]->value.GetCount() * sizeof(double);
	return bytes;
}

// A core may only be swept when EVERY loaded buffer is either cache-backed or
// trivially empty, and none carries unsaved writes. The dirty guard is the
// critical one: earliest_write != INT_MAX means rows accumulated in RAM since
// the last Put/StoreCache (e.g. live askbid ticks) -- evicting those would
// silently drop unpersisted data. Loaded-but-not-cache-backed buffers follow
// the same rule: releasing them has no reload path, so treat as untouchable.
bool CacheBudget::CoreEvictable(Core& core) {
	const int COOLDOWN_SECS = 60;
	int now = WallClockSecs();
	Vector<Buffer*> bufs;
	CollectBuffers(core, bufs);
	for(int i = 0; i < bufs.GetCount(); i++) {
		Buffer& b = *bufs[i];
		// Cooldown gate FIRST, regardless of residency state: a buffer evicted
		// moments ago whose consumer immediately reloads must not be re-evicted
		// on the next sweep (thrash firewall -- see ReleaseForEviction stamp).
		if (b.evicted_at != 0 && now - b.evicted_at < COOLDOWN_SECS)
			return false;
		if (!b.IsLoaded())
			continue;
		if (b.HasUnsavedWrites())
			return false;
		if (b.cache_file.IsEmpty() && !b.value.IsEmpty())
			return false;
	}
	return true;
}

void CacheBudget::Enforce() {
	if (!enabled)
		return;
	int mb = Config::mem_budget_mb;
	if (mb <= 0)
		return; // escape hatch: unlimited residency

	lock.Enter();
	++sweeps;
	int64 budget = (int64)mb * 1024 * 1024;
	bool did_evict = false;

	if (resident_bytes > budget) {
		// Candidate list: tracked cores with zero acquiring refs. Ordering (P6
		// #30): declared-priority band FIRST (lowest priority evicted first),
		// ties fall back to the monotonic idle stamp (LRU) -- both keys handed
		// to the pure RankEvictOrder policy, which tests exercise directly.
		// The guard set below still filters at DECISION time: priority never
		// rescues a busy/dirty/cooled-down core.
		Array<int> view_entry;                 // view position -> entry index
		Vector<EvictOrderView> views;          // parallel ordering keys
		for(int i = 0; i < entries.GetCount(); i++)
			if (entries[i].refs == 0) {
				EvictOrderView v;
				v.priority = entries[i].priority;
				v.last_seq = entries[i].last_seq;
				views.Add(v);
				view_entry.Add(i);
			}
		Array<int> ranked;                     // view indices, evict-first order
		RankEvictOrder(views, ranked);

		// Over-cap but zero released-idle candidates: every tracked core is
		// actively held (refs > 0), so the whitelist design forbids reclaiming
		// anything. Make that state explicit instead of silent (TEMP debug).
		if (views.IsEmpty() && sweeps % 50 == 0)
			ReleaseLog("MEMDBG overcap-no-candidate resident=" + IntStr64(resident_bytes) + " budget_mb=" + IntStr(mb) + " entries=" + IntStr(entries.GetCount()));

		for(int k = 0; k < ranked.GetCount() && resident_bytes > budget; k++) {
			Core& core = *entries[view_entry[ranked[k]]].core;
			// Guards at decision time: job pass in flight -> defer (the pass will
			// ensure-load whatever it touches anyway); dirty/unreloadable buffers
			// -> defer so unsaved data can never be dropped by a sweep.
			if (core.IsBusy() || !CoreEvictable(core))
				continue;
			int64 freed = CoreResidentBytes(core);
			if (freed <= 0)
				continue;
			int prio = entries[view_entry[ranked[k]]].priority;
			Vector<Buffer*> bufs;
			CollectBuffers(core, bufs);
			for(int i = 0; i < bufs.GetCount(); i++)
				bufs[i]->ReleaseForEviction();
			NoteEvicted(freed);
			did_evict = true;
			ReleaseLog("MEMDBG evict sym=" + IntStr(core.GetSymbol()) + " tf=" + IntStr(core.GetTf()) + " factory=" + IntStr(core.GetFactory()) + " prio=" + IntStr(prio) + " freed_bytes=" + IntStr64(freed) + " resident_now=" + IntStr64(resident_bytes) + " budget_mb=" + IntStr(mb));
		}
	}

	// Periodic summary (~every 150 sweeps at the 200ms GUI tick ~= 30s) plus an
	// immediate line whenever something was actually released, so an over-cap
	// episode is always visible in release.log.
	if (did_evict || sweeps % 150 == 0) {
		ReleaseLog("MEMDBG summary resident=" + IntStr64(resident_bytes) + " budget_mb=" + IntStr(mb) + " evictions=" + IntStr64(evictions) + " freed=" + IntStr64(freed_bytes) + " reloads=" + IntStr64(reloads) + " misses=" + IntStr64(misses) + " entries=" + IntStr(entries.GetCount()) + " enabled=" + IntStr(enabled ? 1 : 0));
	}

	lock.Leave();

	// Storage-v2 P4 (§6): the L1 converted-window tier has its OWN budget knob
	// and its own sweep, but rides this same enforcement point -- one tiering
	// brain, no parallel policy paths. Runs AFTER the core-chain lock is released:
	// the two tiers share no objects, so nesting would only risk lock inversions.
	if (Config::l1_cache_mb > 0)
		L1WindowCache::Get().Enforce((int64)Config::l1_cache_mb * 1024 * 1024);

	// Storage-v2 P6 (#31, §7): the disk-backed f64 scratch tier rides this same
	// enforcement point (one tiering brain). CLI modes disable the manager above
	// -- their harnesses drive ScratchStore::Sweep explicitly instead.
	if (Config::scratch_mb > 0)
		ScratchStore::Sweep((int64)Config::scratch_mb * 1024 * 1024);

	// Storage-v2 P7 (#32, §8/D11): the indicator-validity manifest tree rides
	// the same point; class-dominant sweep (automated yields to human first).
	if (Config::indcache_mb > 0)
		IndCache::Sweep((int64)Config::indcache_mb * 1024 * 1024);
}

}