# P6 Worklog — windowing modes/priorities + disk-backed scratch (storage-v2 Phase 6, mgr tasks 30–31)

Spec source: tmp/08-storage-architecture.md §7 (+ §5 tiers context, D11 indicator-eviction interplay noted for later #32).
Kickoff 2026-12-23 after P5 #29 headless core landed (0765d75).

## Spec (§7, verbatim scope)

- Ongoing tasks (future scientific tests) declare: mode ∈ {parallel, sequential,
  semi-parallel+semi-sequential} + priority number. Declaration rides the SystemQueue
  job descriptor; CacheBudget policy honors declared priority when choosing eviction
  victims (visible charts keep top priority).
- Repeated full-timeline replans/replays that need f64 globally may allocate a
  **disk-backed scratch** under `tmp\` (f64 dump of decoded windows, LRU-evicted).
  Explicit rule: such scratch NEVER becomes permanent disk residence — science runs
  occasionally; disk real estate is not theirs to hold forever.

## Standing constraints inherited

- Seppo correction 2026-12-21 (graph-viewport-windowed-residency): charts load only
  viewport-needed data; whole-buffer residency rejected. New work builds ON the shipped
  Buffer FULL/WINDOW/EVICTED layer (280eff9, CHUNK_ROWS=8192) — never regresses it.
- Runtime memory streaming standing rule (5c08daa/e0e519a): extend CacheBudget seams
  (batch-scope Acquire/Release, MarkUsed hooks) rather than inventing new residency
  schemes; ALL value access stays routed through Buffer methods.
- Known observation carried forward: non-GUI ProcessJobs scheduler exits when its job
  queue drains → budget sweeps only run while jobs flow; idle over-budget states do not
  self-trim. P6 must decide whether priority-weighted eviction changes this cadence.
- Hole-free synced-timeline invariant; commit after every task; evidence into worklogs;
  headless-first verification harnesses with flushed audit trails (house style since P2).

## Kickoff exploration (Explore agent, file:line-verified)

**A. Job plumbing:** single real type `struct Job` System.h:88 (Core.h:141 `friend
class Job` keyword mismatch = MSVC C4099 warning source only). Fields: state machine
{INIT,RUNNING,STOPPING,INSPECTING,STOPPED}, Gate0 callbacks, Ptr<Core>, One<JobCtrl>,
TimeStop, allow_processing + SERIALIZED Persistent fields (title/actual/total/state,
Serialize System.h:105). Declared by cores inside Init() via SetJobCount/SetJob chain
(Indicators.cpp:7630, Advisors.cpp:17); registration lazy in Core::InitAll pushing into
per-(sym,tf) JobThread queues (Core.cpp:125-137, HashSymTf=sym*1000+tf). Dispatch:
round-robin System::ProcessJobs (SystemQueue.cpp:488-536) → JobThread::ProcessJob with
EnterJob/LeaveJob bracket (555/557) → Job::Process (603-628, periodic StoreCache 5min).
Existing priority-ish machinery = CoreItem.priority for CREATION ordering only
(SystemQueue.cpp:78-90/197-201); nothing reaches Job or eviction. NO priority/mode field
on Job/JobThread anywhere. Completion: StopJobs→StoreJobCores flush (579-600),
RefreshJobs GUI progress (Overlook.cpp:874-928), IsJobsFinished gating.

**B. Eviction:** CacheBudget::Entry={Core*, refs, last_seq} flat Vector, monotonic seq
(Common.h:767-786). Enforce (CacheBudget.cpp:589-654): candidates refs==0 (605-608) →
ascending last_seq O(n²) select-sort (610-612) → evict until ≤ budget. Guards per
candidate at decision time: IsBusy/!CoreEvictable skip (617-619); CoreEvictable (567-586)
= 60s cooldown + dirty HasUnsavedWrites + uncache-backed-loaded. Trigger: Enforce from
ProcessJobs GUI tick (SystemQueue.cpp:469) AND live non-GUI loop (519). CacheBudget knows
ZERO about Jobs; current_job back-pointer transient (null between passes, Core.h:153).
Whitelist: ONLY Chart::RefreshCore acquires/releases (Chart.cpp:72-86); batch Acquire API
exists unused (Common.h:754-766 comment "later"). No priority param in any signature.

**C. Window path:** ResidencyMode{Evicted,Full,Window} Common.h:597; mode chosen ONLY
inside CacheBudget (EnsureLoaded→FULL 252-287; EnsureRange→WINDOW chunk-aligned span
+2-chunk prefetch capped MAX_SPAN_ROWS=65536, 60-62/172-211/289-380; dirty-extent
escalation 344-352). Initial ModeEvicted CoreIO.cpp:348 with f64-width row probe
(CoreIO.cpp:345-347 — wrong for v2 sidecars, warned CacheBudget.cpp:84-86). Reads:
ReadRowsLocked (213-250) v2 branch → V2ReadRowsThroughL1 (~224) → ReadV2Range fallback
→ legacy raw. Element reads → EnsureRange(i,i); bulk (Begin/End/Serialize...) → FULL
promotion. NO public caller-settable mode API; no spill in read path; no .value bypasses
in production (debug Safety helpers compiled out).

**D. Scratch precedent:** GetOverlookFile=<cwd>\tmp\<name> auto-realized (Common.h:71-75);
audit trails release.log/import-report.txt/codec-ab.txt/l1-bench.txt/subm1-bench.txt.
Startup purge precedent = import deletes *.m1t/*.times leftovers (HistoricalData.cpp:100-
107). Dir-naming model SubM1DirOf+RealizeDirectory (SubM1Store.cpp:15-20). f64 chunk
writer model CacheRowWriter CH=65536 (%d-%d-%d.bin). NO LRU temp manager exists; NO
scratch subdir; NOTHING dumps decoded f64 windows anywhere today.

**E. L1 boundary:** L1WindowCache = RAM tier, DECODED QUANTIZED INT64 only, never f64
(L1WindowCache.h:9-27); key L1Key{sym,tf,col,block,file_path}; copy-out Acquire, Pin/
Unpin recency, own budget Config::l1_cache_mb (default 256MB, main.cpp:33), swept from
CacheBudget::Enforce tail (653-654). Production install lazy first-wins ZocodBlockFetcher
(CacheV2.cpp:385-392); serving only via ReadRowsLocked cold page-ins; ReadV2All bypasses
L1 by design. NO production Pin callers (bench only) → plausibly the #25 residual. #31
collision-free iff scratch stays OUT of L1 (different domain: disk f64 vs RAM int64).

**F. Harness pattern:** static flag+token collection pre-GUI (main.cpp:899-960), dispatch
head-right-away before bootstrap (1013-1016 etc.), zero System/MetaTrader deps, FileOut
audit tmp\<name>.txt with # headers + fails counter + verdict line. NOTE: all CLI modes
get CacheBudget SetEnabled(false) (main.cpp:1078-1081) → budget harnesses must re-enable
or assert against the policy scalars directly; -diag runs POST-bootstrap needing System
(1141-1147).

## Design decisions

- **D-P6-30-1: declaration surface on `struct Job`** — two Temp-section fields
  (`window_mode` enum {WM_PARALLEL, WM_SEQUENTIAL, WM_SEMI_PARALLEL} default
  WM_PARALLEL=least-surprise status quo, `task_priority` int default 0) + chainable
  setters mirroring SetBegin/SetIterator style. NOT added to Serialize (System.h:105) →
  old core.bin layouts stay loadable BY CONSTRUCTION; harness proves serialization-
  neutrality by string-comparing Serialize output before/after setters fire. Writes at
  declaration time only (Job objects are cross-thread-read during ProcessJob — integration
  risk #1: no late mutation API exposed).
- **D-P6-30-2: priority bands with reserved chart top** — `kEvictPriorityChart = 100`
  reserved constant (visible-chart whitelist acquires stamp it; Chart call site UNCHANGED
  because Acquire defaults to the chart band), task-declared priorities CLAMPED to
  [0..99] (out-of-range refuses by clamp-with-log, never by throw). Higher number =
  harder to evict. Rationale: today's behaviour = pure LRU over refs==0; after P6 the
  ORDER among candidates changes but the GUARD SET (refs==0, !IsBusy, CoreEvictable
  cooldown/dirty/uncache-backed) still filters first — priority never rescues a dirty or
  busy core (risk #4 honored).
- **D-P6-30-3: identity link = stamp at Acquire** — `CacheBudget::Acquire(Core*, int
  priority)` overload; Entry grows `priority` (default chart band via existing single-arg
  overload delegating). current_job is null between passes (risk #2) so no lazy lookup at
  sweep time; whoever loads a chain FOR A TASK passes the task's declared priority then.
  Batch-scope workers (future science runner) wire this; today only Chart acquires, so
  production behaviour is bit-identical except tie-break stability.
- **D-P6-30-4: testable policy core** — victim ranking extracted to pure static helpers
  taking plain {priority,last_seq,bytes} views (public, no Core dereference); Enforce()
  consumes THE SAME function (no test-only logic). Harness golden-orders synthetic
  scenario sets: chart-vs-science, equal-priority LRU fallback, byte-budget cutoff, guard
  pre-filter semantics (guards expressed as candidate-list filtering by the caller).
- **D-P6-30-5: headless harness `-jobpolicy`** — (a) pure-policy goldens; (b) wiring
  proof: standalone Job objects take the setter chain, fields verified, Serialize string
  unchanged (neutrality); (c) MEMDBG-style audit lines carry priority on acquire/evict so
  live GUI verification later is traceable. Real-GUI eviction-order verification deferred
  to a live session (recorded, not claimed).

- **D-P6-31-1: ScratchStore module (new Overlook/ScratchStore.{h,cpp})** — disk-backed
  f64 segment store under `GetOverlookFile("scratch")\<safe-key>\`; segment = chunk-aligned
  f64 dump named `<firstChunk>-<lastChunk>.seg` (CHUNK addressing like CacheRowWriter but
  RAW f64 payload, no codec/sidecar — scratch is ephemeral, compression would defeat its
  purpose and cost decode CPU on replans). Header per segment: magic 'SF64' + version u32
  + i64 lo + u64 count, then count×f64 LE. Byte-exact round-trip or miss-by-name.
- **D-P6-31-2: consumer-driven, never automatic** — §7 says replans "MAY allocate"
  scratch; no auto page-in interception (that would entangle L0→L2 accounting: risk #7
  double-residency + NoteReload counts). Future science runners call Dump/Load explicitly.
  Recorded as boundary honesty, not deferred silently.
- **D-P6-31-3: LRU with byte cap + Enforce-tail sweep** — global cap `Config::scratch_mb`
  (ini, default 512, <=0 = disabled/unlimited following mem_budget_mb convention);
  per-segment last-use seq stamps; `SweepScratch()` evicts oldest-last-used segments past
  cap; hooked beside the existing L1 forward at CacheBudget::Enforce tail (653-654
  neighborhood) + callable manually (CLI modes disable the manager — risk #8/#9: harness
  drives sweeps explicitly). NOT delete-all-at-startup (LRU ages crash-leftovers out;
  stronger than the import-purge precedent and matches spec wording).
- **D-P6-31-4: permanence refusal rails** — keys validated against `[A-Za-z0-9._-]`,
  ≤48 chars, never "."/".."; illegal input refused BY NAME (final implementation choice:
  silent sanitize-to-'_' could collide two keys onto one directory — refusal is the
  collision-proof rail); ALL writes rooted under the scratch dir by construction
  (SubM1DirOf-pattern RealizeDirectory); no promotion API exists (facility exposes
  Dump/Load/Sweep/Stats/Drop only) → "never permanent residence" holds structurally, plus
  hard cap bounds worst-case footprint.
- **D-P6-31-5: harness `-scratchbench`** — deterministic LCG f64 corpora; multi-segment
  range reads crossing segment boundaries; byte-exact reload after process-visible reopen;
  forced-small-cap eviction order (oldest last-used first) + post-eviction MISS proving
  removal; cap-bounded write storm; named refusals (escape/illegal/empty/oversized);
  sweep idempotence; audit tmp\scratch.txt.

## Boundary honesty (pre-registered)

- #30 ships the DECLARATION SURFACE + POLICY + PROOF-HARNESS. No scientific-task consumer
  exists yet to declare modes ("future scientific tests" per §7) — the first real
  declarer lands with the sim-ladder/science-runner increment; charts keep default chart
  band via unchanged call site. Live-GUI ordered-eviction verification deferred to a live
  session (MEMDBG priority lines make it auditable then).
- #31 ships the FACILITY + HARNESS. Not wired into any automatic page-in path (D-P6-31-2).
- Remaining #25 residual noted for later: production Pin/Unpin wiring + hit-rate policy
  measurement (exploration E).

## Implementation records

### #30 windowing modes + priorities (2026-12-23)

- **System.h**: `Job` gained Temp-section `enum WindowMode {WM_PARALLEL, WM_SEQUENTIAL,
  WM_SEMI_PARALLEL}`, field `window_mode = WM_PARALLEL` (status-quo default) and raw
  `int task_priority = 0`, plus chain setters `SetWindowMode` / `SetTaskPriority`.
  Deliberately NOT in `Serialize()` (Persistent quadruple only → old core.bin layouts
  stay loadable; G6 asserts the quadruple is untouched by declarations).
- **Core.h**: `friend class Job;` → `friend struct Job;` (matches declaration site,
  silences C4099).
- **Common.h**: CacheBudget eviction bands `kEvictChartPriority=100` (reserved),
  task band clamped [0..99] via inline `ClampTaskPriority`; `Entry::priority` defaults
  to the chart band; pure policy surface `struct EvictOrderView {priority; last_seq;}`
  + `static void RankEvictOrder(views, out_order)` (no Core dereference); two-arg
  `Acquire(Core*, int priority)` overload; `extern IniInt scratch_mb`.
- **CacheBudget.cpp**: single-arg Acquire keeps chart band (unchanged call sites);
  two-arg Acquire clamps + stamps at acquire time (current_job is null between passes —
  priority must ride the job descriptor INTO Acquire), upgrade-only max-wins on existing
  entries, fresh entries take the declared priority. `RankEvictOrder` implemented as
  selection sort: lower priority evicts first; equal priority falls back to older idle
  stamp. Enforce's victim block rebuilt to rank through THE SAME function the harness
  exercises (guard set refs/busy/dirty/cooldown still filters BEFORE ranking — priority
  orders victims only, never rescues a busy core); evict log line gained `prio=`.
  Enforce tail forwards `ScratchStore::Sweep` when `Config::scratch_mb > 0` (one tiering
  brain).
- **main.cpp**: `INI_INT(scratch_mb, 512, ...)` beside l1_cache_mb; `-winpolicy`
  flag/token/dispatch head-right-away after -s1derive.

### #31 disk-backed f64 scratch (2026-12-23)

- **ScratchStore.h/.cpp** (new, registered in Overlook.upp): facility per D-P6-31-1..5.
  Segments `tmp\scratch\<key>\<chunk>.seg`, chunk = abs row / 8192 (mirrors Buffer
  CHUNK_ROWS, local constant no coupling); header 'SF64' + v1 + i64 lo_row + i64 count
  + count×f64 LE bits verbatim (Put/Get BYTE discipline, no codec/sidecar on purpose —
  decode CPU on replan hot paths is what the dump avoids). Dump starts must be
  chunk-aligned (named refusal otherwise — silent re-alignment would invent rows, D5);
  short final chunks legal only when the request ends inside them, else named hole/gap;
  loads all-or-nothing with cleared output. Recency = in-process seq stamps held in an
  Array (NOT Vector: fork Vector demands trivially-relocatable elements — build error
  hit and fixed); restart-discovered segments carry stamp 0 and age out FIRST (crash
  leftovers decay strictly faster than live data). `Sweep(max_bytes)` LRU-drains to cap;
  `TotalBytes` scan-honest after crashes; `Describe` audit snapshot. Harnesses
  `-winpolicy` (G1–G6) / `-scratchbench` (P0–P10) live in the same TU.
- **Build/harness iterations** (all recorded honestly): three compile rounds — (1)
  unqualified `RootDir()` in free helpers; (2) Vector<SegTouch> static-assert (fork
  trap above); (3) clean. Two harness-expression bugs found by the harnesses themselves:
  CorpusExact inverted span-count formula, and P6's corrupt-file handle left open
  blocking the restore re-dump. Zero facility defects surfaced by the final run.

## Verification matrix

| Harness | Result | Notes |
|---|---|---|
| `-winpolicy` (#30) | **29/29 PASS** | G1 mixed-band order {d,b,c,a}; G2 pure-LRU degeneration; G3 empty/single; G4 clamp proofs incl. chart-band unreachability over 9 samples; G5 budget-cutoff victims {b,d,a} spent==60 via production RankEvictOrder; G6 Job defaults/setters-chain/persistence integrity |
| `-scratchbench` (#31) | **82/82 PASS** | P0 full drain baseline; P1 key refusals named; P2 range refusals write nothing; P3 bit-exact + exact footprint 3×24+n×8 + boundary/tail spans; P3b non-zero aligned-lo source-offset path; P4 idempotent re-dump; P5 cross-key isolation + named gap; P6 corrupt-magic refusal + bit-exact restore; P7 EXACT freed==bytes(A) LRU proof on drained tree, survivors bit-exact; P8 sweep idempotence; P9 storm bounded by forced 1MB cap; P10 DropKey removal + describe snapshot |
| `-subm1bench` (regression) | 32/32 PASS | Enforce/Acquire changes behavior-neutral for existing paths |
| `-s1derive` (regression) | 59/59 PASS | |
| `-v2rt` (regression) | 40/40 PASS | (audit wording "checks=40 fails=0") |
| `-l1wire` (regression) | 37/37 PASS | real-consumer path unchanged |

Audits: bin\tmp\{winpolicy,scratch,subm1-bench,s1derive,v2rt,l1-wire}.txt (2026-12-23).
Build: release MSVS26x64 via uppbuilder from Overlook\ root; clean, warnings pre-existing only.