# P4 Worklog — Tiering L1 cache (storage-v2 Phase 4, mgr tasks 25–26)

Spec source: tmp/08-storage-architecture.md §6 (hierarchical tiers) + §7 (task-declared
windowing modes). Kickoff 2026-12-22 night after P3 task #22 + codec fixes landed (222e081,
0dbbe24 pushed).

## Spec recap (load-bearing quotes)

- L0 (disk): compressed class-A/B blocks. Long-term memory. — writer side shipped (gated).
- L1 (converted-window cache): decoded working windows keyed `(sym, tf/granularity,
  buf-or-column, block)`, own budget and policy hooked into CacheBudget::Enforce. Shared by
  GUI charts AND batch/task consumers — one tiering brain, no parallel paths.
- L2 (resident f64 windows): exactly today's Buffer FULL/WINDOW residency (ModeFull/
  ModeWindow/ModeEvicted). f64 exists HERE and only here.
- Consumer access shapes (merged_ea A2/A4):
  - Replay/analytics: monotonic forward marches + bounded trailing re-read (≤ ~1200 bars);
    WIDE PREFETCH for streaming readers.
  - Live EA: recency-biased backward-pointing queries per tick (aggressor lookback default
    20 bars); LAST-N CHUNKS PINNED resident.
  - LRU keyed by (symbol, aligned time-chunk). HARD REQUIREMENT: chunked/iterator decode
    API so consumers never materialize more than one working window.
- §7: ongoing tasks declare mode ∈ {parallel, sequential, semi-both} + priority number riding
  the SystemQueue job descriptor; CacheBudget honors priority on victim selection (visible
  charts top priority). Disk-backed scratch under tmp\ for global-f64 replans, LRU-evicted,
  NEVER permanent residence.

## Existing anchors verified this session

- CacheBudget.cpp: whitelist registry (Acquire/Release refs, LRU by last_seq), Enforce()
  sweep with cooldown firewall (60s), MEMDBG audit lines to release.log, residency lock
  discipline (lock-order note: budget->residency vs residency->budget inversion hazard).
- Buffer::EnsureRange/ComputeWindowSpan: CHUNK_ROWS=8192, MAX_SPAN_ROWS=65536 viewport
  windowing — this is the L2 page-in path TODAY reading raw f64 files directly.
- Codec SPI: EncodeBlock/DecodeBlock/DecodeWindow(block, from, n, out) — DecodeWindow IS the
  chunked-decode seam per-block; multi-block FILE iteration belongs to P3 #23/#24 reader side.

## Design decisions for P4 (this increment)

1. **D-P4-1: L1WindowCache as its own singleton module** (src/Overlook/L1WindowCache.{h,cpp}),
   NOT folded into CacheBudget.cpp — one tiering brain means one policy interface, but the
   existing CacheBudget owns core-chain L2 residency; L1 owns decoded WINDOW entries keyed
   (sym, tf, col, block). Enforce() hook: CacheBudget::Enforce gains one call forwarding to
   L1WindowCache::Get().Enforce() with its own budget knob (Config::l1_cache_mb, default 256 MB,
   <=0 disables L1 enforcement only). Both audited via MEMDBG-style lines (separate tag
   L1DBG) so release.log stays parseable per subsystem.
2. **D-P4-2: entry payload = decoded int64 window** (quantized domain, matches codec output —
   f64 conversion happens at the L2/consumer boundary per D3 "f64 only in RAM working
   windows; conversion at boundaries"). Consumers asking for f64 scale by their own point
   factor at read time.
3. **D-P4-3: pinning for live queriers** — Pin(key)/Unpin(key) refcount like CacheBudget
   whitelist; pinned entries are NEVER eviction candidates (last-N-chunks residency for
   aggressor lookbacks). Streaming readers use plain LRU + PrefetchHint(block_range) which
   just pre-populates adjacent windows on access (wide-prefetch shape).
4. **D-P4-4: headless-first verification** — `-l1bench [nblocks]` CLI mode: synthesize N
   quantized price blocks (LCG, same generator family as -codecbench), encode via
   bitmapvarint, decode INTO L1 windows through the cache (hit/miss accounting), exercise
   LRU eviction under a forced-small budget, pin/unpin semantics, iterator-shape walk
   (BlockCursor over consecutive windows without materializing >1). Audit to
   bin\tmp\l1-bench.txt. No System/MetaTrader dependency; runs head-right-away.
5. **D-P4-5: honest seam for file-backed iteration** — the real L0→L1 page-in (reading ZOCOD
   blobs off disk, block index for row i → blob offset) CANNOT be wired until P3 tasks
   #23/#24 land the reader side. This increment ships the L1 STORE + POLICY + ITERATOR
   SHAPE with an injected decode callback (std-function-free: abstract Fetcher interface,
   functor implementations only per fork constraints), verified end-to-end against the
   in-memory encoder. Wiring the disk fetcher is a follow-up inside #23/#24 scope.

## Fork constraints carried (from P1/P2 lessons)

- #include "Overlook.h" FIRST in every .cpp.
- Moveable<> tags on ALL Vector<T>/entry structs.
- No lambdas in Sort comparators — explicit functor structs.
- No Map<>, no Format("%u"), no String::C_str(); IntStr + concatenation for numerics.
- Case conversion via ToUpper(s.ToWString()).ToString().
- Small increments + intermediate builds (generation-instability discipline from P2).

### Implementation record (2026-12-22 night)

**Shipped:**
- `CodecSPI.h/.cpp`: public `ColumnCodec::InspectHeader(blob, out_tag, out_count)` --
  codec-agnostic header parse enabling registry-driven decode FROM self-describing blobs
  (§5 mixed-store readability); L1 discovers the scheme from the blob tag byte.
- `L1WindowCache.h/.cpp` (new module, registered in Overlook.upp): keyed window store
  (sym/tf/col/block -> decoded int64 rows), one Mutex, copy-out Acquire contract (no raw
  pointers escape; concurrent sweeps can't dangle), Pin/Unpin refcounts (pinned entries
  NEVER eviction candidates), LRU Enforce(budget) with compaction-based removal, named
  refusal for unknown keys / unfetchable blobs / uncompiled-in schemes, L1DBG audit lines
  via ReleaseLog on eviction sweeps. Single global fetcher seam (`L1BlockFetcher`) =
  "one tiering brain"; disk-backed ZOCOD fetcher deferred to P3 #23/#24 by design.
- Config knob: `l1_cache_mb` (INI_INT, default 256 MB, <=0 disables L1 enforcement only;
  independent of mem_budget_mb L2 ceiling). Hooked inside `CacheBudget::Enforce()` AFTER
  the core-chain lock release (no nested locks between tiers -- they share no objects).
- Headless verification `-l1bench [nblocks]` in main.cpp: synthetic quantized corpus ->
  bitmapvarint encode -> in-memory L0 stand-in through the fetcher seam -> phases
  A (iterator-shape forward walk, ground-truth exact), A2 (trailing re-read, zero refetch),
  named-refusal check, B (last-N pinning under forced half-budget sweep), C (unpin +
  final ceiling). Audit to bin\tmp\l1-bench.txt.

**Build obstacle found & fixed (fork fact worth memory):** this U++ fork's `Vector` has a
USER-DEFINED MOVE CONSTRUCTOR which IMPLICITLY DELETES its copy ctor/operator= (compiler
note: Vcont.h(298)). Any struct carrying a Vector member loses implicit copy ops ->
C2280 the moment `Vector<T>::Add(const T&)` instantiates. Fixed with hand-rolled
element-wise copy semantics on `CodecBlob` (CopyFrom) and `L1WindowCache::Entry`
(SetCount + loop, the proven CacheBudget stash idiom). First build failed exactly here
(p4-build-1.log); second build BUILD_EXIT=0 (p4-build-2.log).

**Verification evidence (release build, run from bin\):**
- `-l1bench` (default 8x1024 blocks): checks=20 fails=0. Audit: raw_int64_bytes=65536,
  encoded_bytes=8509 (ratio ~0.13, matches P2 A/B range 0.128-0.161), resident=32768
  (exactly half budget), entries=4, hits=9 misses=9 fetches=8 evictions=4 -- every counter
  accounted for (8 misses + 1 bogus-key refusal; 8 re-read hits + 1 pinned hit; 4 unpinned
  victims reclaimed while 2 pinned survived).
- `-l1bench 16`: checks=36 fails=0, same invariant pattern (evictions=8 -> resident exactly
  budget; ratio 16958/131072 ~0.13).
- Note: first interactive run's stdout wasn't captured by the shell wrapper; audit file +
  exit code 0 proved execution, second run captured console output normally.

**Task boundary honesty:** this completes the L1 STORE + POLICY + ITERATOR-SHAPE machinery
(mgr task #25 scope as scoped in this worklog). Wiring REAL consumers through L1 (task #26:
GUI charts / batch jobs / live-EA last-N against actual cache files) requires the disk-backed
fetcher + block-boundary index from P3 tasks #23/#24 -- deliberately NOT faked here. The
-l1bench corpus proves policy behavior end-to-end through the exact seam that fetcher will
plug into.