#include "Overlook.h"      // required first: establishes Upp namespaces BEFORE
                           // CodecSPI.h/Common.h pull Draw/iml_header.h (same
                           // convention as CodecSPI.cpp / VenueRegistry.cpp)
#include "L1WindowCache.h"

namespace Overlook {

// L1 converted-window cache (storage-v2 P4). Design contract documented at the
// top of L1WindowCache.h; this file is deliberately dependency-light: no
// System, no Buffer, no file IO -- only the codec SPI + registry. That keeps
// the headless bench (-l1bench) runnable before ANY reader-side storage work
// exists, which is the whole point of shipping the tier policy now.

// Element-wise row copy: Vector copy-assign is deleted in this fork, so every
// payload movement goes through SetCount + explicit loop (proven idiom, see
// CacheBudget.cpp PromoteBufferLocked stash handling).
static void CopyRows(Vector<int64>& dst, const Vector<int64>& src) {
	int n = src.GetCount();
	dst.SetCount(n);
	for (int i = 0; i < n; i++)
		dst[i] = src[i];
}

L1WindowCache& L1WindowCache::Get() {
	static L1WindowCache instance;
	return instance;
}

// Lock-held linear scan. Registry holds chart-scale counts (hundreds of
// windows), so a walk beats any hash machinery this fork might lack.
int L1WindowCache::FindIndexLocked(const L1Key& key) const {
	for (int i = 0; i < entries.GetCount(); i++)
		if (entries[i].key == key)
			return i;
	return -1;
}

bool L1WindowCache::Acquire(const L1Key& key, Vector<int64>& out_rows) {
	lock.Enter();
	int idx = FindIndexLocked(key);
	if (idx >= 0) {
		// HIT: refresh LRU stamp and copy out. Pinned entries keep their own
		// stamps (they are never candidates anyway).
		hits++;
		if (entries[idx].refs == 0)
			entries[idx].last_seq = ++seq;
		CopyRows(out_rows, entries[idx].rows);
		lock.Leave();
		return true;
	}
	// MISS: run the fetch seam + registry decode UNDER the lock (v1 simplicity
	// -- cold misses are rare events and holding here keeps accounting atomic;
	// a future async variant slots behind this same seam).
	misses++;
	if (!fetcher) {
		lock.Leave();
		return false;
	}
	CodecBlob blob;
	if (!fetcher->Fetch(key, blob)) {
		lock.Leave();
		return false;                       // unfetchable: named failure, no guess-fill
	}
	unsigned tag = 0;
	int count = 0;
	if (!ColumnCodec::InspectHeader(blob, tag, count) || count <= 0) {
		lock.Leave();
		return false;                       // corrupt/framing failure surfaces loudly
	}
	// Registry bootstrap before lookup -- same discipline as CacheV2's
	// DecodeBlobAt: a reader-only process reaches Acquire without ever having
	// instantiated a writer-side factory, so the built-in schemes must be
	// registered here or every fetched blob is refused as "not compiled in".
	EnsureBuiltinCodecRegistrations();
	ColumnCodec* codec = CodecRegistry::ByTag(tag);
	if (!codec) {
		lock.Leave();
		return false;                       // scheme not compiled in -- refuse by name
	}
	Vector<int64> decoded;
	decoded.SetCount(count);
	if (!codec->DecodeBlock(blob, decoded.Begin())) {
		lock.Leave();
		return false;
	}
	// Store the decoded window and hand the caller an identical copy.
	fetches++;
	Entry e;
	e.key = key;
	CopyRows(e.rows, decoded);
	e.refs = 0;
	e.last_seq = ++seq;                      // freshly stored => most-recent stamp
	resident_bytes += e.Bytes();
	entries.Add(e);
	CopyRows(out_rows, decoded);
	lock.Leave();
	return true;
}

bool L1WindowCache::Find(const L1Key& key) {
	lock.Enter();
	int idx = FindIndexLocked(key);
	lock.Leave();
	return idx >= 0;
}

void L1WindowCache::Pin(const L1Key& key) {
	lock.Enter();
	int idx = FindIndexLocked(key);
	if (idx >= 0)
		entries[idx].refs++;
	lock.Leave();
}

void L1WindowCache::Unpin(const L1Key& key) {
	lock.Enter();
	int idx = FindIndexLocked(key);
	if (idx >= 0) {
		if (entries[idx].refs > 0)
			entries[idx].refs--;
		if (entries[idx].refs == 0)
			entries[idx].last_seq = ++seq;   // candidate stamp: mirrors CacheBudget::Release
	}
	lock.Leave();
}

// Budget sweep. Victim selection walks for the unpinned entry with the oldest
// release stamp each round (selection-style; chart-scale registries only).
// Removal compacts by rebuilding the registry vector -- Vector erase/remove
// spellings are unreliable across forks, Swap-displacement is the proven path
// (CacheBudget uses the same Swap(idiomatic displacement) trick for buffers).
// Pinned entries are NEVER dropped: when everything left is pinned the sweep
// stops and leaves the over-budget state visible instead of violating the pin
// contract (live-EA last-N residency must survive arbitrary sweeps).
void L1WindowCache::Enforce(int64 budget_bytes) {
	lock.Enter();
	bool did = false;
	while (resident_bytes > budget_bytes) {
		int vic = -1;
		for (int i = 0; i < entries.GetCount(); i++) {
			if (entries[i].refs != 0)
				continue;                    // pinned: untouchable by construction
			if (vic < 0 || entries[i].last_seq < entries[vic].last_seq)
				vic = i;
		}
		if (vic < 0)
			break;                          // all remaining are pinned -- stop, stay honest
		resident_bytes -= entries[vic].Bytes();
		evictions++;
		Vector<Entry> kept;
		kept.Reserve(entries.GetCount() - 1);
		for (int i = 0; i < entries.GetCount(); i++) {
			if (i == vic)
				continue;
			kept.Add(entries[i]);           // Moveable<> element relocation tag required
		}
		Swap(entries, kept);                // freed displaced storage with the old vector
		did = true;
	}
	lock.Leave();
	if (did)
		ReleaseLog("L1DBG enforce evicted resident=" + IntStr64(resident_bytes) +
		           " budget=" + IntStr64(budget_bytes) +
		           " entries=" + IntStr(entries.GetCount()));
}

void L1WindowCache::Clear() {
	lock.Enter();
	entries.Clear();
	resident_bytes = 0;
	lock.Leave();
}

int64 L1WindowCache::ResidentBytes() {
	lock.Enter();
	int64 v = resident_bytes;
	lock.Leave();
	return v;
}

int L1WindowCache::EntryCount() {
	lock.Enter();
	int v = entries.GetCount();
	lock.Leave();
	return v;
}

int64 L1WindowCache::Hits()     { lock.Enter(); int64 v = hits;      lock.Leave(); return v; }
int64 L1WindowCache::Misses()   { lock.Enter(); int64 v = misses;    lock.Leave(); return v; }
int64 L1WindowCache::Fetches()  { lock.Enter(); int64 v = fetches;   lock.Leave(); return v; }
int64 L1WindowCache::Evictions(){ lock.Enter(); int64 v = evictions; lock.Leave(); return v; }

String L1WindowCache::DescribeStats() {
	lock.Enter();
	String s = "resident_bytes=" + IntStr64(resident_bytes) +
	           " entries=" + IntStr(entries.GetCount()) +
	           " hits=" + IntStr64(hits) +
	           " misses=" + IntStr64(misses) +
	           " fetches=" + IntStr64(fetches) +
	           " evictions=" + IntStr64(evictions);
	lock.Leave();
	return s;
}

} // namespace Overlook