#ifndef _Overlook_L1WindowCache_h_
#define _Overlook_L1WindowCache_h_

#include "CodecSPI.h"

namespace Overlook {

// ============================================================================
// Storage-v2 P4: L1 converted-window cache (doc tmp/08-storage-architecture.md
// §6 hierarchical tiers). Tier layout:
//   L0 = compressed class-A/B blobs on disk      (writer side shipped, gated)
//   L1 = THIS module -- decoded working windows  (quantized int64 domain)
//   L2 = resident f64 buffer values              (Buffer ModeFull/ModeWindow)
// f64 exists in RAM only at L2 and above; L1 stores the codec's native
// quantized-int domain because that is exactly what decode produces -- any
// consumer wanting doubles scales by its own point factor at read time (D3).
//
// One tiering brain: a single process-wide instance holds every decoded
// window, keyed (sym, tf/granularity, buf-or-column, block). GUI charts AND
// batch/task consumers share it; there are deliberately no parallel per-
// consumer caches. Policy hooks into CacheBudget::Enforce() with its OWN
// budget knob (Config::l1_cache_mb) so the core-chain L2 ceiling and the L1
// window ceiling stay independently tunable while sweeping from one place.
//
// Access shapes served (§6 merged_ea A2/A4):
//   - Replay/analytics forward marches + bounded trailing re-reads: plain LRU
//     traffic through Acquire(); sequential block walks hit whatever the walk
//     left resident (wide-prefetch shape comes free from the walk itself).
//   - Live EA recency-biased queries: Pin()/Unpin() refcounts keep the last-N
//     chunks resident no matter what the sweep does (pinned entries are NEVER
//     eviction candidates).
//
// Concurrency contract (v1, deliberate): every public method serializes on
// one Mutex and Acquire() COPIES the window out to caller storage. No raw
// pointers into entry storage ever escape, so an concurrent Enforce() sweep
// can compact/remove entries underneath another thread without dangling. The
// copy costs one memcpy of a small window -- fine until profiling says
// otherwise (pointer+pin variant belongs behind this same seam later).
//
// Disk-backed fetching is NOT wired here yet: the real L0 fetcher reads ZOCOD
// blobs off disk and needs the block-boundary index from P3 tasks #23/#24.
// Until then the fetch seam is the L1BlockFetcher interface -- the headless
// bench (-l1bench) serves an in-memory corpus through it, proving store/
// policy/LRU/pin behavior end-to-end independent of the reader-side work.
//
// Fork constraints honored (see tmp/14-p4-worklog.md): Moveable<> tags on all
// Vector element structs, no Map<>, no lambdas, IntStr for numerics, Vector
// Swap for displacement (copy-assign deleted in this fork).
// ============================================================================

// Window identity: symbol id x timeframe/granularity x column x block index,
// PLUS the concrete cache-file path for production keys (D-P4-6, task #26):
//   - bench/synthetic corpora key on (sym, tf, col, block) with an EMPTY
//     file_path -- equality then reduces to exactly the pre-#26 semantics;
//   - real consumers key on the actual value file + blob-entry index, which
//     is the honest window identity: the file name already encodes core
//     buffer i, column j and subcore id (%d-%d-%d.bin inside the
//     factory-sym-tf-hash-arghash dir), so no identity re-derivation is
//     needed and two files with equal (sym,tf,col,block) can NOT collide.
// Value-equality only -- ordering never matters (LRU uses the seq stamps).
struct L1Key : Moveable<L1Key> {
	int sym, tf, col, block;
	String file_path;        // empty => synthetic-corpora key (bench path)

	L1Key() : sym(-1), tf(0), col(0), block(0) {}
	L1Key(int s, int t, int c, int b) : sym(s), tf(t), col(c), block(b) {}
	L1Key(int s, int t, int c, int b, const String& fp)
		: sym(s), tf(t), col(c), block(b), file_path(fp) {}

	bool operator==(const L1Key& o) const {
		return sym == o.sym && tf == o.tf && col == o.col && block == o.block &&
		       file_path == o.file_path;
	}
	bool operator!=(const L1Key& o) const { return !(*this == o); }

	String Describe() const {
		return "sym=" + IntStr(sym) + " tf=" + IntStr(tf) +
		       " col=" + IntStr(col) + " blk=" + IntStr(block) +
		       (file_path.IsEmpty() ? "" : " file=" + file_path);
	}
};

// Fetch seam: produce the COMPRESSED blob for one key. One global installer
// (SetFetcher) keeps the "one tiering brain" promise -- no per-consumer
// fetch paths. v1 implementations: in-memory corpus (bench), file-backed
// ZOCOD reader (lands with P3 tasks #23/#24).
class L1BlockFetcher {
public:
	virtual ~L1BlockFetcher() {}
	virtual bool Fetch(const L1Key& key, CodecBlob& out_blob) = 0;
};

class L1WindowCache {
public:
	struct Entry : Moveable<Entry> {
		L1Key key;
		Vector<int64> rows;      // decoded quantized window (the L1 payload)
		int refs = 0;            // consumer pins; > 0 => never evicted
		int64 last_seq = 0;      // monotonic stamp recorded when refs hit 0

		// Hand-rolled copy semantics: Vector here has a user-defined move ctor
		// that implicitly deletes copy ops, so the implicit Entry copy would be
		// deleted too (C2280 via Vector<Entry>::Add(const T&)). Element-wise
		// row copy is the proven fork idiom (CacheBudget.cpp stash handling).
		Entry() {}
		Entry(const Entry& o) : key(o.key), refs(o.refs), last_seq(o.last_seq) {
			int n = o.rows.GetCount();
			rows.SetCount(n);
			for (int i = 0; i < n; i++)
				rows[i] = o.rows[i];
		}
		Entry& operator=(const Entry& o) {
			if (this != &o) {
				key = o.key;
				refs = o.refs;
				last_seq = o.last_seq;
				int n = o.rows.GetCount();
				rows.SetCount(n);
				for (int i = 0; i < n; i++)
					rows[i] = o.rows[i];
			}
			return *this;
		}

		int64 Bytes() const { return (int64)rows.GetCount() * sizeof(int64); }
	};

private:
	Mutex lock;
	Vector<Entry> entries;
	int64 seq = 0;               // monotonic event counter (no wall-clock dep)
	int64 resident_bytes = 0;    // event-maintained sum of stored window bytes
	int64 hits = 0, misses = 0, fetches = 0, evictions = 0;
	L1BlockFetcher* fetcher = NULL;   // BORROWED pointer; owned by installer

	// Lock-held helpers.
	int FindIndexLocked(const L1Key& key) const;
	void StoreLocked(const L1Key& key, Vector<int64>& rows, bool& into_caller);

public:
	static L1WindowCache& Get();

	void SetFetcher(L1BlockFetcher* f) { fetcher = f; }

	// Installer guard (task #26): lets the lazy ZOCOD installer stay
	// first-wins instead of clobbering a fetcher another component owns.
	bool HasFetcher() {
		lock.Enter();
		bool v = fetcher != NULL;
		lock.Leave();
		return v;
	}

	// Hit-or-fetch: returns true with `out_rows` filled on success. A miss
	// runs the registered fetcher + registry decode under the lock (v1
	// simplicity; fetches are rare cold events). False => nothing stored,
	// nothing returned.
	bool Acquire(const L1Key& key, Vector<int64>& out_rows);

	// Existence probe WITHOUT touching LRU stamps (policy checks/bench asserts).
	bool Find(const L1Key& key);

	// Pin/unpin refcounts (live-EA last-N-chunks residency). Unpin restamps
	// the entry as an LRU candidate, mirroring CacheBudget::Release.
	void Pin(const L1Key& key);
	void Unpin(const L1Key& key);

	// Budget sweep: evict unpinned entries, oldest-candidate-first, until the
	// resident total is <= budget_bytes. If everything left is pinned the
	// sweep STOPS (pinned data is never dropped) and leaves the over-budget
	// state visible via ResidentBytes(). Called from CacheBudget::Enforce().
	void Enforce(int64 budget_bytes);

	// Wipe all entries + byte accounting (counters kept -- bench measures
	// deltas between phases).
	void Clear();

	// Audit surface (all locked, cheap scalars).
	int64 ResidentBytes();
	int EntryCount();
	int64 Hits();
	int64 Misses();
	int64 Fetches();
	int64 Evictions();
	String DescribeStats();
};

} // namespace Overlook

#endif // _Overlook_L1WindowCache_h_