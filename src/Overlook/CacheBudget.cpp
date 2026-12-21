#include "Overlook.h"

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

void Buffer::EnsureLoaded() const {
	if (loaded)
		return;

	if (cache_file.IsEmpty()) {
		// Not cache-backed (runtime-computed output that never reached a
		// StoreCache, or geometry-sized scratch storage). Nothing to reload
		// from; mark loaded so hot paths don't re-enter this branch forever.
		loaded = true;
		cached_rows = (int)value.GetCount();
		return;
	}

	FileIn in(cache_file);
	if (!in.IsOpen()) {
		// The file vanished between eviction and access. Treat as empty --
		// identical to pre-streaming behavior for missing .bin files -- and
		// log the anomaly once (Seppo audit style) rather than retry-storming.
		CacheBudget::Get().NoteMiss();
		ReleaseLog(Format("MEMDBG load-miss file=%s expected_rows=%d -> treating as empty", cache_file, cached_rows));
		loaded = true;
		cached_rows = (int)value.GetCount();
		return;
	}

	int count = (int)(in.GetSize() / sizeof(double));
	value.SetCount(count);
	if (count > 0)
		in.Get(value.Begin(), (int)((int64)count * sizeof(double)));

	// Append-only growth case: the file outgrew the metadata stamped at eviction
	// (rows added after the last sweep). Resync and log the drift; shrinkage or
	// replacement is an anomaly worth an explicit line too.
	if (count != cached_rows)
		ReleaseLog(Format("MEMDBG reload-resync file=%s stored_rows=%d actual_rows=%d", cache_file, cached_rows, count));

	cached_rows = count;
	loaded = true;
	CacheBudget::Get().NoteReload((int64)count * sizeof(double));
	ReleaseLog(Format("MEMDBG reload file=%s rows=%d", cache_file, count));
}

void Buffer::ReleaseForEviction() {
	if (!loaded || cache_file.IsEmpty())
		return;
	// Vcont Clear frees the storage block (not just logical truncation), so this
	// genuinely returns RAM to the OS. Metadata (cached_rows/cache_file) stays
	// behind so GetCount() keeps reporting truth without materializing.
	value.Clear();
	loaded = false;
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
	Vector<Buffer*> bufs;
	CollectBuffers(core, bufs);
	for(int i = 0; i < bufs.GetCount(); i++) {
		Buffer& b = *bufs[i];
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