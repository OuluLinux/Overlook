#include "Overlook.h"
#include <time.h>

// Wall-clock seconds for eviction cooldown stamps. This U++ fork has no
// Time::Now(); plain C time() is portable and resolution-insensitive here
// (the only consumer compares against a 60-second window).
static int WallClockSecs() {
	return (int)::time(NULL);
}

// Runtime memory streaming (2026-12-21).
//
// Two halves live here:
//  1. Buffer::EnsureLoaded / Buffer::ReleaseForEviction -- the lazy-residency
//     mechanics every buffer value accessor routes through.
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

// Residency transitions are serialized through one process-wide spinlock.
// Without it, two chart-refresh threads materializing (or growing) a SHARED
// buffer race inside Vector: SetCount reallocs while another thread iterates
// a raw Begin() pointer -> dangling -> access violation. Seen live 2026-12-21
// (exit 0xC0000005 minutes into a multi-chart GUI session). Cold loads are
// rare events, so a global lock costs nothing on the hot path: the unlocked
// `loaded` fast check short-circuits every warm access.
static Upp::SpinLock& GetResidencyLock() {
	static Upp::SpinLock lock;
	return lock;
}

// Full materialization body; caller holds the residency lock. `loaded = true`
// is the LAST write so other threads never observe a half-filled Vector.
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
		// from; mark loaded so hot paths don't re-enter this branch forever.
		buf.loaded = true;
		buf.cached_rows = (int)buf.value.GetCount();
		return 0;
	}

	FileIn in(buf.cache_file);
	if (!in.IsOpen()) {
		// The file vanished between eviction and access. Treat as empty --
		// identical to pre-streaming behavior for missing .bin files -- and
		// log the anomaly once (Seppo audit style) rather than retry-storming.
		miss = true;
		ReleaseLog(Format("MEMDBG load-miss file=%s expected_rows=%d -> treating as empty", buf.cache_file, buf.cached_rows));
		buf.loaded = true;
		buf.cached_rows = (int)buf.value.GetCount();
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
	buf.loaded = true; // published last -- see note above
	ReleaseLog(Format("MEMDBG reload file=%s rows=%d", buf.cache_file, count));
	return (int64)count * sizeof(double);
}

void Buffer::EnsureLoaded() const {
	if (loaded)
		return; // warm fast path: lock-free

	Upp::SpinLock& lock = GetResidencyLock();
	lock.Enter();
	bool miss = false;
	int64 bytes = 0;
	try {
		if (!loaded)
			bytes = ReloadBufferLocked(*this, miss);
	}
	catch (...) {
		lock.Leave();
		throw;
	}
	lock.Leave();
	if (miss)
		CacheBudget::Get().NoteMiss();
	else if (bytes > 0)
		CacheBudget::Get().NoteReload(bytes);
}

void Buffer::ReleaseForEviction() {
	if (!loaded || cache_file.IsEmpty())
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
		loaded = false;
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
		entries.Add(e);
	}
	int n = entries.GetCount();
	lock.Leave();
	// Audit by core identity rather than raw address (stable across runs):
	ReleaseLog("MEMDBG acquire sym=" + IntStr(core->GetSymbol()) + " tf=" + IntStr(core->GetTf()) + " factory=" + IntStr(core->GetFactory()) + " entries=" + IntStr(n));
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
	// TEMP(stream-debug): heartbeat proving the enforcement tick is alive and
	// exposing the gate values -- remove once the GUI eviction test concludes.
	static int dbg_calls = 0;
	if (++dbg_calls <= 3 || dbg_calls % 50 == 0)
		ReleaseLog("MEMDBG TICK calls=" + IntStr(dbg_calls) + " enabled=" + IntStr(enabled ? 1 : 0) + " mb=" + IntStr(Config::mem_budget_mb) + " resident=" + IntStr64(resident_bytes) + " entries=" + IntStr(entries.GetCount()));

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
		// Candidate list: tracked cores with zero acquiring refs, ordered by the
		// monotonic stamp recorded when they became idle (LRU). Selection sort is
		// fine -- the registry holds chart-scale counts, not thousands.
		Array<int> victims;
		for(int i = 0; i < entries.GetCount(); i++)
			if (entries[i].refs == 0)
				victims.Add(i);
		for(int a = 0; a < victims.GetCount(); a++)
			for(int b = a + 1; b < victims.GetCount(); b++)
				if (entries[victims[b]].last_seq < entries[victims[a]].last_seq)
					Swap(victims[a], victims[b]);

		// Over-cap but zero released-idle candidates: every tracked core is
		// actively held (refs > 0), so the whitelist design forbids reclaiming
		// anything. Make that state explicit instead of silent (TEMP debug).
		if (victims.IsEmpty() && sweeps % 50 == 0)
			ReleaseLog("MEMDBG overcap-no-candidate resident=" + IntStr64(resident_bytes) + " budget_mb=" + IntStr(mb) + " entries=" + IntStr(entries.GetCount()));

		for(int k = 0; k < victims.GetCount() && resident_bytes > budget; k++) {
			Core& core = *entries[victims[k]].core;
			// Guards at decision time: job pass in flight -> defer (the pass will
			// ensure-load whatever it touches anyway); dirty/unreloadable buffers
			// -> defer so unsaved data can never be dropped by a sweep.
			if (core.IsBusy() || !CoreEvictable(core))
				continue;
			int64 freed = CoreResidentBytes(core);
			if (freed <= 0)
				continue;
			Vector<Buffer*> bufs;
			CollectBuffers(core, bufs);
			for(int i = 0; i < bufs.GetCount(); i++)
				bufs[i]->ReleaseForEviction();
			NoteEvicted(freed);
			did_evict = true;
			ReleaseLog("MEMDBG evict sym=" + IntStr(core.GetSymbol()) + " tf=" + IntStr(core.GetTf()) + " factory=" + IntStr(core.GetFactory()) + " freed_bytes=" + IntStr64(freed) + " resident_now=" + IntStr64(resident_bytes) + " budget_mb=" + IntStr(mb));
		}
	}

	// Periodic summary (~every 150 sweeps at the 200ms GUI tick ~= 30s) plus an
	// immediate line whenever something was actually released, so an over-cap
	// episode is always visible in release.log.
	if (did_evict || sweeps % 150 == 0) {
		ReleaseLog("MEMDBG summary resident=" + IntStr64(resident_bytes) + " budget_mb=" + IntStr(mb) + " evictions=" + IntStr64(evictions) + " freed=" + IntStr64(freed_bytes) + " reloads=" + IntStr64(reloads) + " misses=" + IntStr64(misses) + " entries=" + IntStr(entries.GetCount()) + " enabled=" + IntStr(enabled ? 1 : 0));
	}

	lock.Leave();
}

}