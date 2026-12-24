#ifndef _Overlook_ScratchStore_h_
#define _Overlook_ScratchStore_h_

#include "Common.h"

namespace Overlook {

// ============================================================================
// Storage-v2 P6 tasks #30/#31 (§7): disk-backed f64 SCRATCH store + this
// phase's headless verification harnesses (-winpolicy / -scratchbench).
// Doc: tmp/08-storage-architecture.md §7; decisions D-P6-30-1..5 /
// D-P6-31-1..5 in tmp/16-p6-worklog.md.
//
// Scratch contract (spec rule): repeated full-timeline replans/replays that
// need f64 globally MAY allocate disk-backed scratch under tmp\ -- decoded
// windows dumped as RAW f64, LRU-evicted under a byte cap (Config::
// scratch_mb), and such scratch NEVER becomes permanent disk residence.
// Three structural guarantees back that rule:
//   1. location -- every write lands under GetOverlookFile("scratch")\<key>\;
//      validated keys cannot escape the root (no separators in the alphabet);
//   2. bounded   -- Sweep() removes oldest-last-used segments until the tree
//      fits the cap (hooked into CacheBudget::Enforce's tail beside the L1
//      forward; CLI-mode harnesses call it directly because batch modes
//      disable the manager);
//   3. no promo  -- the facility exposes Dump/Load/Sweep/Stats/Drop only; no
//      code path promotes a segment into corecache/subm1/L1 residency.
// Recency stamps are in-process sequence numbers; segments discovered after a
// restart carry stamp 0 and therefore age out FIRST -- crash leftovers decay
// strictly faster than live data (stronger than the import *.m1t delete-all
// precedent; no startup purge needed).
//
// Segment format -- chunk-aligned addressing mirroring Buffer CHUNK_ROWS=8192
// so dumps align 1:1 with page-in windows (local constant; no coupling):
//   <root>\<safe-key>\<chunk>.seg   where chunk = absolute start row / kChunkRows
//   u32 magic 'SF64' | u32 version=1 | i64 lo_row | i64 count_rows | count*f64 LE
// Dump ranges MUST start chunk-aligned (named refusal otherwise -- silently
// re-aligning would invent rows, and D5 forbids invented data); the final
// chunk may be short (tape ends mid-chunk are normal). Same-range re-dumps
// overwrite in place (idempotent refresh + recency bump). Load is all-or-
// nothing: any gap/corruption fails the whole request with a named why and an
// empty output vector -- callers fall back to the source store and re-dump,
// never partially-consumed windows.
//
// Byte discipline: payloads move via Put(void*,len)/Get(void*,len) BYTE counts
// (documented fork trap); round-trips are bit-exact or miss-by-name. No
// codec/sidecar machinery here on purpose: scratch is ephemeral and decode CPU
// on replan hot paths is exactly what the dump exists to avoid.
// ============================================================================

class ScratchStore {
public:
	static const int kChunkRows = 8192;    // mirrors Buffer window granularity

	static String RootDir();               // realized <cwd>\tmp\scratch

	// Named-refusal validation: non-empty, <= 48 chars, alphabet [A-Za-z0-9._-]
	// only, never "." / "..". Invalid keys refuse BY NAME -- silent sanitization
	// could collide two keys onto one directory.
	static bool ValidateKey(const String& key, String& why);

	// Write absolute row range [lo,hi) (lo chunk-aligned) from rows[0..hi-lo).
	// One segment per touched chunk; short final chunk allowed. False + named
	// why on refusal/IO failure; recency touched per written segment.
	static bool DumpRange(const String& key, long long lo, long long hi,
	                      const double* rows, String& why);

	// Load absolute row range [lo,hi) into out (assigned exact length hi-lo).
	// ANY missing/corrupt/gap segment fails the whole load: out stays cleared
	// and why names the gap. Recency touched on success.
	static bool LoadRange(const String& key, long long lo, long long hi,
	                      Vector<double>& out, String& why);

	// Delete every segment under a key (replan resets). Empty dirs may remain
	// (harmless; the sweeper ignores them).
	static bool DropKey(const String& key, String& why);

	// LRU sweep: remove oldest-last-used segments (restart-discovered first)
	// until total footprint <= max_bytes. Returns bytes freed; max_bytes <= 0
	// disables sweeping. Thread-safe (internal lock).
	static int64 Sweep(int64 max_bytes);

	// Current on-disk footprint (scan-honest after crashes) + audit summary.
	static int64 TotalBytes();
	static String Describe();
};

// ---------------------------------------------------------------------------
// P6 headless verification harnesses (main.cpp dispatch; head-right-away slots;
// zero System/MetaTrader dependency; flushed audit trails house style).
//
// -winpolicy (#30): golden scenarios for the PURE eviction-ordering policy
//   CacheBudget::RankEvictOrder -- the very function Enforce consumes, so the
//   tests exercise production ordering, not a mirror -- plus band-clamp proofs
//   for ClampTaskPriority, budget-cutoff arithmetic, and the Job declaration-
//   surface wiring proof (defaults / setters / persistence-field integrity).
//   Audit tmp\winpolicy.txt under the launch cwd. Optional tokens accepted, currently unused.
//
// -scratchbench (#31): dump/load bit-exactness incl. short final chunks and
//   boundary-crossing spans, idempotent re-dump, cross-key isolation, named
//   gaps, corrupt-magic refusal, LRU eviction order under forced caps, sweep
//   idempotence, cap-bounded write storm, DropKey removal. Bench keys are
//   dropped at exit leaving tmp clean. Audit tmp\scratch.txt under the
//   launch cwd.
// ---------------------------------------------------------------------------

void WinPolicyRun(const Vector<String>& tokens);
void ScratchBenchRun(const Vector<String>& tokens);

} // namespace Overlook

#endif // _Overlook_ScratchStore_h_