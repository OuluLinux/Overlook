# Storage-v2 P9 worklog — task #34 Point-quantized rendering boundary (contract now)

Phase 15 / mgr task 34 (link-next-task 35; roadmap item 9 "Rendering-boundary
work with the graph overhaul (§9, lab-owned timing)"). Started 2026-12-23.

## Spec (§9) verbatim

- Standing contract: numeric cores stay quantized/compressed; graphical layers
  request typed views on demand (float/double as the paint path needs);
  conversion happens at the boundary, never inside storage.
- The imminent graph overhaul (themes, MT4-like functions — Seppo: "we WILL
  improve graph functionality A LOT soon") designs its own API against this
  boundary; this doc fixes only the boundary, not the paint internals.

Roadmap §14 item 9: "Rendering-boundary work with the graph overhaul (§9,
lab-owned timing)." — i.e. THIS phase fixes the CONTRACT only; paint internals
belong to the future graph overhaul.

Related settled constraints feeding the contract:

- §6 tiers: L2 = resident f64 windows "and f64 exists HERE and only here";
  graphs/EAs read TYPED VIEWS of L2 windows; nobody reads f64 off disk.
- §6/A4: chunked/iterator decode API mandatory — consumers never materialize
  more than one working window.
- Memory (viewport-driven residency): graphs must use viewport-driven windowed
  residency, not whole-buffer loading.
- Precedent conventions to REUSE not reinvent: CacheRowWriter point_scale/
  digits quantization (SubM1Store.h), OrderRouter InstrumentSpec::ToPips
  (pip = point_scale * 10), CodecSPI value encoding.

## Inherited constraints (standing)

- Fork discipline: no Map<>, no lambdas, byte-Put/Get for disk images, Array<>
  for non-trivial elements (Topt.h(227) static_assert — Vector demands
  trivially-relocatable), manual swaps, IntStr64, no Time::Now().
- Headless-first (§13): pure contract module + CLI harness before any GUI wiring.
- Named refusals everywhere (String& why out-params + ReleaseLog lines).
- Release builds; commit after task; audits to files; mgr sync.

## Exploration findings (Explore agent, 2026-12-23)

- **Graph data path today**: `Chart` → `DataBridge` → CoreIO buffers → `Buffer::value`
  (`Vector<double>`). Paint is element-wise DOUBLE throughout — candlesticks read
  `values.GetBufferValue(0,pos)` etc. (GraphCtrl.cpp:427-433), range scans via
  GetDataRange (GraphCtrl.cpp:84). **Zero double→float narrowing exists anywhere in
  the paint path** (grep float in GraphCtrl/Chart/ChartManager = 0 hits); the only
  precision drop is double→int at screen-coordinate stage (GraphCtrl.cpp:438-452).
- **Viewport-driven windowed residency already exists BELOW the graph layer**:
  ResidencyMode {ModeEvicted, ModeFull, ModeWindow} + EnsureRange paging in
  Common.h:610-638; CacheBudget CHUNK_ROWS=8192 / MAX_SPAN_ROWS=65536 span math
  (CacheBudget.cpp:62-63, :171-210, swap-in :348-360); L1 Pin/Unpin refcounts
  (L1WindowCache.h:163-170). A typed-view contract sits exactly where
  GetBufferValue sits today.
- **Quantization conventions to REUSE**: CacheRowWriter quantize = round-half-AWAY-
  FROM-zero `(s>=0 ? s+0.5 : s-0.5)` cast after `price * point_scale MULTIPLIER`
  (default x100000, SubM1Store.h:90/:177-181 — comment records the truncation bug
  that motivated half-away); dequantize = q/scale with sidecar-recorded scale
  authoritative, "never re-derived" D-P3-23-2 (CacheV2.h:61-66); CodecSPI operates
  purely on int64 quanta (CodecSPI.h:131-137); lazy window decode seam exists
  (`DecodeWindow`, CodecSPI.h:143-152); time column never quantized (kTimeBuf=4,
  "time is metadata, never payload", SubM1Store.h:100).
  **Convention clash flagged**: OrderRouter InstrumentSpec.point_scale is the
  RECIPROCAL (point SIZE, e.g. 0.00001) vs CacheRowWriter's multiplier (x100000).
  The boundary module must name/pick deliberately — picks the STORAGE convention
  (multiplier) and documents the reciprocal mapping.
- **Typed-view substrate seams**: owned-copy readers ReadRowsLocked/V2ReadRows-
  ThroughL1/ReadV2Range (Vector<double> fills); L1WindowCache::Acquire returns
  QUANTIZED int64 rows as owned copy ("pointer+pin variant belongs behind this
  same seam later", L1WindowCache.h:34-38); live-pointer surface = Buffer::
  DataAt(abs) valid only after covering EnsureRange (Common.h:637-638). NO existing
  typed ranged lazily-decoding view object — the contract defines the missing shape.
- **Greenfield CONFIRMED ZERO**: TypedView|ViewRequest|RenderBoundary|ViewSpec|
  PaintPath|ViewBoundary|kVT_ — no matches repo-wide.
- **Harness slot**: three-part pattern in main.cpp — declarations (:877-901, newest
  "-orderroute" :900-901), lone-flag recognizer + greedy token collector (:910-997),
  head-right-away dispatch blocks before System init (:1046-1132, latest = #33 block
  :1127-1132 followed by CacheBudget gate + LoaderWindow). `-viewbound` slot identical.
- **Fork traps**: Topt.h static_asserts at :183/:194/:214/:227 demand trivially-
  relocatable Vector elements — String-bearing request/view structs ride Array<> or
  plain locals; standing rule: do NOT add Moveable<>, prefer Array<>. SetCount
  shrinks-only; Put/Get move BYTES; no Time::Now(); manual abs logic (no fabs).

## Design decisions

- **D-P9-34-1: ViewBoundary.{h,cpp} — pure contract module, greenfield types.**
  `enum ViewType {VT_DOUBLE, VT_FLOAT}` (typed views on demand per §9);
  `struct TypedViewRequest {String store_key; int64 lo, hi; ViewType vtype;
  double scale; bool time_column;}`; `struct TypedView` record carrying the granted
  descriptor + `String why` populated on EVERY branch incl. success (IndCache
  convention). Statics: `AcquireView` (the gate), `Quantize`, `Dequantize`,
  `ToPaintFloat`, `DescribePolicy`. Harness decl `ViewBoundRun`; audit
  tmp\viewbound.txt. Doc banner encodes §9 doctrine structurally: numeric cores stay
  quantized; conversion happens AT the boundary; paint internals belong to the graph
  overhaul (§9 explicitly defers them — this task fixes ONLY the contract).
- **D-P9-34-2: reuse the established quantization math verbatim, invent nothing.**
  Quantize(v, scale) = round-half-away-from-zero(v * scale) → int64 — EXACTLY
  CacheRowWriter's formula (SubM1Store.h:177-181), scale = the storage-sidecar
  MULTIPLIER convention (x100000 default); Dequantize(q, scale) = q / scale with
  the caller-supplied sidecar scale authoritative, never re-derived (D-P3-23-2).
  Header documents the reciprocal relationship to OrderRouter's point-SIZE
  convention explicitly (name-collision guard: multiplier here = 1/point_size
  there). kMaxSpanRows = 65536 cites CacheBudget's constant rather than redefining
  a policy.
- **D-P9-34-3: AcquireView is the single named-refusal gate; helpers are pure math
  with documented preconditions.** Refusals by name (actual-vs-limit quoting):
  empty store_key; `time_column=true` refused as "time is metadata, never payload"
  (structural enforcement of the kTimeBuf exemption — a typed PRICE view can never
  be requested for the time column); lo<0 / hi<lo; count > kMaxSpanRows (A4 hard
  requirement: consumers never materialize more than one working window);
  scale <= 0 refused BY NAME — unlike OrderRouter::ToPips' raw-passthrough, display
  math has NO meaningful raw fallback (a bogus scale silently misprices every pixel
  bound), so the gate refuses instead of guessing. ReleaseLog mirrors each refusal
  ("viewbound acquire REFUSE <bound>: ...").
- **D-P9-34-4: float narrowing exists ONLY at the boundary, for VT_FLOAT views.**
  `ToPaintFloat(double)` is the sanctioned double→float step; VT_DOUBLE keeps f64
  exactness untouched. Doctrine recorded: narrowed floats serve paint/coordinate
  math only and NEVER flow back into numeric-core comparisons (the M25-style trap
  in paint clothing). No GraphCtrl wiring this increment — the imminent graph
  overhaul designs its own API against this boundary (§9); the contract is what
  ships now.

## Boundary honesty (pre-registered)

- **No consumer wiring**: GraphCtrl still paints doubles element-wise through
  GetBufferValue exactly as today; nothing in the paint path changes behavior. The
  contract module compiles standalone and is proven headless; first real consumer =
  the graph overhaul (§9 lab-owned timing). This mirrors the machinery-without-a-
  measurement discipline: the contract exists because the DOC mandates it ("contract
  now, detail deferred"), not because a consumer is blocked today.
- **Scale source unwired**: requests carry a caller-supplied scale mirroring the
  sidecar-authoritative rule; reading the actual sidecar value into a request is
  the consumer's job (V2ReadRowsThroughL1 already dequantizes with it internally —
  a view consumer would pair AcquireView with that pipeline when it lands).
- **Live-pointer/pin views deliberately absent**: the pointer+pin variant is noted
  in L1WindowCache.h as belonging "behind this same seam later"; defining one now
  would freeze an API the overhaul hasn't designed. The contract fixes TYPE and
  CONVERSION semantics only.
- **Float error bounds are measured, not asserted**: harness quantifies representable
  error + monotonicity on realistic FX scales rather than claiming perfection;
  extreme-scale collisions (where float mantissa cannot separate adjacent quanta)
  are documented as a known limitation with the crossing point derived, not hidden.

## Implementation records

### #34 rendering-boundary contract (2026-12-23)

- **ViewBoundary.h/.cpp** (new, registered in Overlook.upp after OrderRouter): pure
  contract module per D-P9-34-1..4. `enum ViewType {VT_DOUBLE, VT_FLOAT}`; typed-view
  request record (store_key, absolute lo/hi range, scale multiplier, time_column
  flag); granted-descriptor record with `why` populated on EVERY branch incl.
  success (`Granted()` = why starts "OK"). Statics: `AcquireView` gate,
  `Quantize` (CacheRowWriter's round-half-away formula verbatim), `Dequantize`
  (q / sidecar scale, D-P3-23-2 authoritative), `ToPaintFloat` (the sanctioned
  narrowing step, VT_FLOAT only), `DescribePolicy`. kMaxSpanRows=65536 cites
  CacheBudget's constant rather than redefining policy.
- **Gate order** (each refusal names actual-vs-limit values, ReleaseLog-mirrored
  "viewbound acquire REFUSE ..."): identity → time-column ("time is metadata, never
  payload") → range sanity (quotes lo/hi) → span ceiling (A4 one-working-window
  rule) → scale > 0 (refusal instead of ToPips-style passthrough: display math has
  no meaningful raw fallback — a bogus scale silently misprices every pixel bound).
- **Harness `-viewbound`** 29 goldens V1-V8: quantize math incl. the recorded
  truncation-loss regression case (hair-below-integer product rounds UP), exact-half
  away-from-zero symmetry both signs, binary-exact grid values at fx5/jpy3 scales;
  dequantize exactness + non-power-of-two division band; 1000-point ascending sweep
  proving half-quantum round-trip bound AND zero reordering; all five gate refusals
  by name + ceiling-boundary grant (65536 grants, 65537 refuses); grant echo +
  why-on-every-branch; float boundary proofs (strict monotonicity across 10001
  adjacent quanta at BOTH fx5 and jpy3 scales, mantissa error band <=1e-6 relative,
  cross-store trap: same price 1.0 at two multipliers gives raw quanta 100000 vs
  1000 -- DIFFERENT -- while dequantized prices are EQUAL, proving comparison must
  follow conversion); VT_DOUBLE bit-exactness; policy snapshot self-description.
- **Build iterations**: ONE iteration clean except two self-caught draft issues
  before first compile (nested function definition inside ViewBoundRun -> moved to
  file-scope static helper MkViewReq; one V4 check expression had sloppy &&/||
  precedence -> simplified to the "lo=-1" clause). First compiled run: 29/29 PASS,
  zero harness-side failures, zero POLICY defects found. PowerShell rename pass on
  the cpp verified intact afterwards.

## Verification matrix

| Harness | Result | Notes |
|---|---|---|
| `-viewbound` (#34) | **29/29 PASS** | V1 quantize math (truncation-loss regression golden); V2 dequantize exactness; V3 sweep half-quantum bound + order preservation; V4 five named gate refusals + ceiling-boundary grant; V5 grant echo + why-always-populated; V6 float-boundary monotonicity/error-band/cross-store raw-comparison trap proof; V7 double bit-exactness + NaN-free narrowing; V8 policy snapshot self-describes constants/conventions |
| Regressions (8) | ALL GREEN | orderroute 27/27, winpolicy 29/29, scratchbench 82/82, indcache 81/81, subm1bench 32/32, s1derive 59/59, v2rt 40/40, l1wire 37/37 |

Audits: bin\tmp\viewbound.txt (2026-12-23) + the eight regression audits refreshed
same day. Build: release MSVS26x64 via tmp/build-rel.bat (uppbuilder); clean,
warnings pre-existing only.

## Phase status

Task #34 DONE 2026-12-23. Storage-v2 phases P1-P9 headless scope COMPLETE;
remaining queue: #28 daemon-loop tail (needs live bridge), #29 GUI timeframe
increment + P3 destructive half (awaiting Seppo decisions), #25 residual
production-Pin wiring, #32 production wiring into CreateCore (seams recorded).
The graph overhaul (§9 lab-owned timing) is the first real consumer of this
contract when it lands.