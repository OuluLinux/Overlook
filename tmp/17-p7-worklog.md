# Storage-v2 P7 worklog — task #32 Indicator-value cache + validity semantics

Phase 13 / mgr task 32 (link-next-task 33 = P8 multi-broker routing).
Spec: tmp/08-storage-architecture.md §8 + decision D11. Started 2026-12-23.

## Spec (§8) verbatim core

- Indicators are Core subclasses built lazily via System::Process→CreateCore
  (Indicators.h chain classes), recomputed on demand today.
- Proposal: persist indicator output buffers keyed by
  (chain-signature hash of core chain + parameters, input watermark row/time).
  MT4-parity semantics per Seppo: first start computes from beginning (slow),
  later starts hit cache (fast). Invalidation on restamp events and
  live-tail growth past the cached watermark.
- **D11 validity**: old price data never changes → with identical parameters a
  cached series is VALID UNTIL THE LAST PROCESSED TIME POINT — the input
  watermark alone governs validity; no TTL baseline needed.
- **D11 demander classes**: every entry records WHO demanded it — human GUI ops
  (demand rare, higher persistence probability) vs automated parameter-search
  ops (low cross-task persistence priority, but genuinely needed within the
  current optimization task); "and so on" classes as they emerge.
  Persistent-cache usage CAPPED overall.
- **Eviction interplay**: during parameter optimization an automated task may
  evict some human-op entries under its own budget (declared priorities §7);
  caps bind the persistent layer so automation cannot starve interactive work
  indefinitely.

## Inherited constraints (standing)

- Fork discipline: no Map<>, no lambdas, Put/Get move BYTES, sized Vector ctor
  never initializes, Array<> (not Vector) for non-trivially-relocatable element
  types (P6 lesson), IntStr64 for 64-bit formatting, manual swaps, no Time::Now().
- Headless-first: facility + `-indcache`-style verification harness before any
  GUI wiring; CLI modes disable CacheBudget manager → harness drives policy
  directly where relevant.
- Release builds only for verification; commit after task; audit trails to files.
- f64 RAM windows only; persistence compressed variable-length (CacheV2 codecs).
- P6 facilities available: priority bands on Acquire (charts top band reserved),
  ScratchStore (ephemeral f64 dump), scratch_mb cap.

## Exploration findings (Explore agent, 2026-12-23; load-bearing cites re-verified by hand)

- **Value persistence ALREADY EXISTS**: `CoreIO::Put/Get` (CoreIO.cpp:187-355) persists
  every output buffer as raw fixed-width f64 sidecars `%d-%d-%d.bin` (dirty extents via
  Seek; v2-compressed targets refused by name, CoreIO.cpp:213-220), loads metadata-only
  with lazy paging (`cache_file/cached_rows/mode=ModeEvicted` attach, CoreIO.cpp:333-348).
  Directory key = `Format("%d-%d-%d-%d-", factory, sym, tf, hash) + IntStr64(arghash)`
  under `corecache\` (CoreIO.cpp:119-141); arghash recomputed from CURRENT int args each
  call → parameter changes reroute persistence (established pattern).
- **Creation funnel has NO validity gate**: `System::CreateCore` ends with unconditional
  `InitAll(); LoadCache();` (SystemQueue.cpp:383-384); `CoreIO::Get` validates shapes only
  (output/persistent/job counts, phase/type/visible — CoreIO.cpp:291-355). No watermark,
  no restamp awareness, no demander notion anywhere (grep: no `watermark` symbol exists).
- **Watermark primitives exist but unused for caching**: `counted/bars/next_count` +
  `SetBarAccounting` (Core.h:335); DataBridge time column (buffer 4, epoch f64) `Top()`.
  Natural watermark = producing core's input row count at store time (monotone: old price
  data never changes per D11).
- **Demander-class seams**: no provenance stamping today. Existing human/automation
  splits: GUI-vs-batch CLI split (main.cpp), `#ifdef flagGUITASK` scheduling, ScriptCore
  automation queue (Scripts.cpp:643-683 — parameter-search-style throwaway cores keyed by
  arg_hash, SystemQueue.cpp:811-848) = the natural IDC_AUTOMATED demander; Optimizer.h is
  dead code (#if 0'd EventAutomation consumer). P6 priority-band contract (chart band
  unreachable from task declarations) is the idiomatic ancestor for a class flag.
- **Reusable facilities**: CacheV2 reader trio + CodecSPI registry (idempotent Register
  since #29 fix); L1WindowCache quantized-int64 windows; Buffer residency API
  (EnsureLoaded/EnsureRange/DataAt/cache_file attach); ScriptCore Store/Load precedent =
  persist-keyed-by-factory+params, one instance per parameter vector (Core.cpp:493-511).
- **Substitution point for future wiring**: landing f64 values + setting counted/bars
  before first Refresh makes GraphCtrl/Paint consume transparently (GraphCtrl never
  distinguishes computed-vs-cached); `store_cache_if_init` skips storing when buffer 0
  non-empty (SystemQueue.cpp:435-444) — cache-restored cores won't be re-stored blindly.

## Design decisions

- **D-P7-32-1: semantics layer, not a new storage format.** §8's "persist indicator
  output buffers" is ~80% already implemented by corecache sidecars. This task ships the
  MISSING half per D11: validity gating (input-watermark + restamp), demander-class
  recording, and cap/eviction interplay — as a manifest sidecar (`indmeta.bin`, one per
  core identity) beside a mirrored key-tree `tmp\indcache\<key>\`. No f64 payload moves
  through the new module (values stay in the existing store) → no codec/scale questions,
  no constraint friction. Manifest carries: stored watermark (i64 rows), restamp token
  (i64), demander class (i32), LE-encoded, magic 'IDM1' + version 1.
- **D-P7-32-2: pure validity policy, testable without IO.** `IndCache::Classify(meta,
  current_rows, current_restamp, why)` → verdict ∈ {FULL, PREFIX_EXTEND(valid_rows),
  RECOMPUTE}, named reasons: restamp token mismatch (invalidates ENTIRELY regardless of
  rows — D11 invalidation-on-restamp), row regression below watermark (hole-free-invariant
  violation → distrust prefix, named refusal per house D5 discipline), equal → FULL,
  growth → PREFIX_EXTEND(watermark) = "valid until the last processed time point, extend
  the live tail".
- **D-P7-32-3: demander-class eviction ordering with a starvation rail.** Enum
  `{IDC_AUTOMATED=0, IDC_HUMAN=1}` (future classes slot in; documented). Pure
  `RankIndEvictOrder`: LOWER class evicts FIRST regardless of age (automated dies before
  human even when the human entry is OLDER — that dominance is precisely §8's
  "automation cannot starve interactive work"); equal class → older stamp first; unknown
  in-process stamp (restart-discovered) ages out first. Mirrors RankEvictOrder discipline:
  pure view structs, Enforce-consumable later, harness exercises THE SAME function.
- **D-P7-32-4: capped manifest tree + Enforce-tail sweep.** `Config::indcache_mb`
  (default 64 — manifests are tiny; the knob bounds the metadata layer now, value-tier
  capping is recorded as a wiring-increment decision), `Sweep(max_bytes)` LRU-drains like
  ScratchStore, hooked at CacheBudget::Enforce tail beside scratch/L1 forwards (one
  tiering brain); CLI harnesses call Sweep directly (batch modes disable the manager).
- **D-P7-32-5: key discipline.** Key = the corecache directory NAME string (digits/'-'
  alphabet by construction); validated with the ScratchStore alphabet rules extended to
  ≤96 chars (arghash components can lengthen identity strings); refusals BY NAME, never
  sanitized (collision-proof). All writes rooted under the indcache tree; no promotion
  path into corecache exists.
- **D-P7-32-6: harness `-indcache`.** Golden policy scenarios (classification matrix,
  rank-order/starvation proofs) + manifest round-trip/corruption refusals + exact-bytes
  sweep proof on a drained baseline (scratchbench P7 discipline) + cap-bound storm +
  DropKey cleanup. Audit tmp\indcache.txt.

## Boundary honesty (pre-registered)

- **No production consumer this increment**: nothing stamps or consults manifests in
  CreateCore/Process yet. The wiring seams are identified and recorded (CreateCore
  LoadCache funnel SystemQueue.cpp:383-384; StoreCache sites SystemQueue.cpp:435-458 +
  616-624; ScriptCore automation queue as the IDC_AUTOMATED stamper). Wiring lands with
  live-session verification, same posture as #28 daemon tail / #29 GUI residual.
- **Value-tier capping deferred**: corecache value files remain uncapped by this task;
  the new cap binds the metadata layer only. Whether indicator values need their own LRU
  tier decision belongs to the wiring increment (candidates: reuse CacheBudget bands /
  ScratchStore-style eviction on corecache dirs). Recorded, not silently skipped.
- **Restamp token source undefined until wiring**: no restamp-counter object exists
  today (exploration grep). The policy accepts any int64 token; candidate sources =
  provenance restamp events (P2) / merge-report stamps — decision deferred honestly.
- **Fast-restart claim measured**: today's cache does NOT skip recomputation — Process
  always Refreshes after load (SystemQueue.cpp:449); the MT4-parity "later starts hit
  cache (fast)" benefit materializes only with the wiring increment. Stated plainly so
  the report doesn't overclaim.

## Implementation records

### #32 indicator-value cache validity semantics (2026-12-23)

- **IndCache.h/.cpp** (new, registered in Overlook.upp): manifest sidecar
  `tmp\indcache\<key>\indmeta.bin` ('IDM1' magic + v1 + i64 watermark + i64 restamp
  token + i32 demander class, 28 bytes LE via byte-Put discipline). Pure
  `Classify(meta, cur_rows, cur_restamp)` verdict machine {FULL / PREFIX_EXTEND(valid=W)
  / RECOMPUTE} with named reasons on every branch (restamp mismatch kills the whole
  entry; row regression refuses the prefix per hole-free/D5 discipline; unset watermark
  recomputes). `CheckManifest` is fail-closed: missing/corrupt/short/version-bad manifests
  classify as IU_RECOMPUTE with a named why and never resurrect stale values silently.
- **Demander classes**: `IDC_AUTOMATED=0` / `IDC_HUMAN=1`, ordered so LOWER class evicts
  FIRST regardless of age — pure `RankIndEvictOrder` (selection sort, same discipline as
  P6 RankEvictOrder: view structs, no dereferences, harness exercises THE SAME function
  the sweeper consumes). The class-dominance-over-age rule IS §8's anti-starvation rail.
- **Sweep(max_bytes)**: class-dominant LRU drain (unparseable manifests rank first to
  die — garbage never hides behind recency); recency = in-process stamps in an Array
  (P6 Vector-relocatable trap applied preemptively); restart-discovered manifests carry
  stamp 0 and age out first within class. `Config::indcache_mb` ini knob (default 64 —
  metadata layer only, see boundary honesty), forwarded from CacheBudget::Enforce tail
  beside scratch/L1 (one tiering brain); CLI harness drives Sweep directly.
- **main.cpp**: INI_INT(indcache_mb) + `-indcache` flag/token/dispatch head-right-away
  after -scratchbench.
- **Build iterations**: one compile round (unqualified IDC_* enum names inside the free
  ParseManifest helper → qualified as IndCache::IDC_*). Zero logic defects; harness
  green first run. Two self-caught draft hazards fixed pre-build: sized-Vector fill
  replaced with explicit init loop (fork trap), FileOut reopen chains replaced with
  scoped writers (P6 open-handle lesson).

## Verification matrix

| Harness | Result | Notes |
|---|---|---|
| `-indcache` (#32) | **81/81 PASS** | V1 classification matrix (extend/equal/regress/restamp/unset/negative); E1 class-dominance golden {a_old,a_new,h_old,h_new} proving OLD human survives NEWER automated; E2 restart-stamp-first + tie stability + cross-class zero-stamp + degenerate inputs; F1 manifest round-trip through REAL disk IO + magic/version/truncation/absent named refusals (fail-closed) + negative-watermark stamp refusal; F2 EXACT freed==28B proofs (same-class LRU on drained baseline; starvation rail live: young automated dies while OLD human survives) + sweep idempotence; F3 40-round mixed-class storm bounded by forced 1KB cap + full cleanup + describe snapshot |
| `-winpolicy` (regression) | 29/29 PASS | Enforce-tail addition behavior-neutral |
| `-scratchbench` (regression) | 82/82 PASS | |
| `-subm1bench` (regression) | 32/32 PASS | |
| `-s1derive` (regression) | 59/59 PASS | |
| `-v2rt` (regression) | 40/40 PASS | |
| `-l1wire` (regression) | 37/37 PASS | |

Audits: bin\tmp\{indcache,winpolicy,scratch,subm1-bench,s1derive,v2rt,l1-wire}.txt
(2026-12-23). Build: release MSVS26x64 via uppbuilder; clean, warnings pre-existing only.