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

## Task #26 — real-consumer wiring THROUGH L1 (2026-12-22 night)

### Kickoff exploration (Explore agent report, all facts file:line-verified)

- **One naming scheme everywhere**: dirs `<factory>-<sym_id>-<tf_id>-<hash>-<arghash>`
  (CoreIO::GetCacheDirectory, CoreIO.cpp:145); hash/arghash may be NEGATIVE integers whose
  '-' chars poison tokenizing past position 2 by design (HistoricalData.cpp:2199 comment).
  Files inside: `%d-%d-%d.bin` = (buffer_i, col_j, subcore). No name→dir registry exists
  beyond FindCacheDir(croot, sym_id, tfi) (HistoricalData.cpp:1337).
- **EVERY historical read funnels through Buffer::EnsureRange → CacheBudget →
  ReadRowsLocked** (charts: GraphCtrl GetBufferValue/Paint; batch: Advisors DumpTest /
  Indicators extremum march via buf.Get(i); EA-shape trailing windows: EventAutomation
  GetTestResult). NO consumer opens corecache files directly — one funnel, one wiring point.
- **Block granularity**: writer CH=65536 fixed + partial tail blob; V2IdxEntry.rows == rows
  inside that blob; entry index IS the natural block identity.

### Design decision D-P4-6: file-path-bearing keys, funnel-level wiring

`L1Key` extended with `file_path` (empty ⇒ pre-#26 bench semantics unchanged; equality now
includes it). Production window identity = (value-file path, sidecar ENTRY index) — the file
name already encodes i/j/subcore so no identity re-derivation; two dirs with equal
(sym,tf,col,block) can never collide. Audit sugar (sym/tf/col parsed from dir/file tokens,
best-effort, parse failure leaves -1 — identity never depends on it).

Wiring point chosen: **ReadRowsLocked v2 branch** (`V2ReadRowsThroughL1` first, named-refusal
fallback to direct `ReadV2Range` — degraded to pre-#26 behavior, NEVER wrong data). All three
consumer shapes ride the same funnel. **Deliberate exclusion**: whole-file promotion
(ReloadBufferLocked→ReadV2All) bypasses L1 — full materialization lands in L2 f64 residency
already; caching every block in L1 too would double-reside the same history (documented in
CacheV2.h at the declaration).

### Implementation record

- `L1WindowCache.h`: L1Key + file_path field (+5-arg ctor, equality, Describe); new
  `HasFetcher()` installer guard (first-wins — the lazy ZOCOD installer never clobbers a
  fetcher another component owns, e.g. the bench's in-memory corpus).
- `CacheV2.{h,cpp}`: `ZocodBlockFetcher : L1BlockFetcher` (key{file,entry} → raw blob bytes
  via FileIn seek+Get, byte-width discipline Vector<unsigned char>; decode stays inside
  Acquire's registry seam), lazy idempotent `V2InstallZocodFetcher()`, and
  `V2ReadRowsThroughL1(file, lo, hi, out)` — per-intersecting-entry Acquire + blob-relative
  fill + sidecar-scale division (FillDequantized discipline incl. the cursor-seeding prefix
  sum). Every refusal names itself in release.log (L1WIRE tag) and returns false.
- `CacheBudget.cpp`: ReadRowsLocked v2 branch routes through the wired reader with fallback.
- `-l1wire` harness (`V2WireRun`, HistoricalData.cpp beside the other runners): production-
  NAMED corpus dir (negative arghash on purpose: `--987654321`) written by the REAL
  CacheRowWriter; phases W/P/L/G. Audit bin\tmp\l1-wire.txt.

**Harness bug found by its own checks (first run 36 checks / 2 fails):** phase-L setup span
started exactly at tail_lo — entirely INSIDE the tail blob — so there was no unpinned victim
and no refetch partner; the "expect 1 hit + 1 refetch" pattern check caught it instantly.
Fix: straddle two blobs (tail_lo−1000). Second run: **checks=37 fails=0 PASS**
(counters fully accounted: misses=13=2+1+1+4+2+1+2, hits=3=2 warm+1 post-sweep,
evictions=3=1+2+0-all-pinned-stop).

**Verification matrix (release build, run from bin\):**
| harness | result | note |
|---|---|---|
| -l1wire 37 checks | PASS | cold straddle exact / warm pure-hit / partial tail / single-row deep-blob / cross-col×4 / pin survival under Enforce(0) / unpin reclaim / all-pinned sweep stops honest / legacy named refusal + fixture untouched |
| -l1bench 20 checks | PASS | unchanged — L1Key extension is backward-compatible |
| -v2rt 5k rows 38 checks | PASS | no regression from CacheV2/CacheBudget edits |

**Boundary honesty:** the harness drives the same primitives the production funnel calls
(V2ReadRowsThroughL1 + fallback composition == what ReadRowsLocked now executes), on real
files in production-named dirs. Since every cache dir is still LEGACY (compress_v2=false),
production today takes the legacy path; the wired path activates automatically per-file when
a sidecar appears post-migration. GUI/batch/live-EA code required ZERO changes — that is the
whole point of the funnel finding.