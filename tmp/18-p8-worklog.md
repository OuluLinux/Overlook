# Storage-v2 P8 worklog — task #33 Multi-broker registry + order routing (no fallback)

Phase 14 / mgr task 33 (link-next-task 34 = P9 rendering boundary). Started 2026-12-23.

## Spec (§10) verbatim core

- **Registry**: scan `%APPDATA%\MetaQuotes\Terminal\<id>` (provider freshness via
  existing HstFile::ReadHeader; completeness = symbol coverage × depth), probe live
  script ports (RPC :42000, file server port+100 per DataBridgeCommon.cpp:218), present
  discovered venues once for confirm/naming; config stores the confirmed set.
  (D7, auto-detect+confirm.) — SHIPPED in P1 (#17 cc4b8c4 scan, #18 782209a
  confirm-once + explicit default broker with named refusal).
- Port scheme scales to multiple scripts per terminal / multiple terminals = multiple
  sessions = multiple venues.
- Order path adopts the EA brief's two-tier split: kSuggestion intents feed
  analysis/UI/logging only; kAcceptable carry CostEnvelopes. Router executes on any
  ELIGIBLE venue within envelope; the globally-best venue is irrelevant if ineligible.
  Default broker picked explicitly from the account-list right-click menu (D12); spread
  restrictions still apply at eligibility. **Cross-broker fallback routing REMOVED from
  scope (Seppo confirmed 2026-12-22)**: ineligibility/unavailability is a named-reason
  refusal — never silently reroute an order to another broker than requested. A1's
  contract simplifies: eligibility math has exactly one venue-selection consumer, no
  default-preference tiebreaks.
- Virtual instruments resolve through legs with per-leg tradability + envelope checks;
  leg-risk semantics follow IBBasketCoordinator doctrine (flat-failed retry /
  hold-and-monitor / orphan guard). Baskets ≤3 legs today, ceiling ≤6 → per-leg cost
  estimates linear-in-small-N, no cleverness. No windowed-cache entry for virtual
  pricing yet (no consumer queries a virtual's own series).
- Broker-spread scraping (D13): remote scraper SERVER feeding eligibility defaults +
  lowest-spread selection (ForexFactory targets) — separate concern, not this task's
  routing core.

## Binding contract inputs (EA brief answers, 2026-12-22)

- A1: doubles at the interface boundary OK; convert through venue-local InstrumentSpec
  (never compare raw points across venues — digit counts/contract variants differ).
  Eligibility = `expected_cost <= envelope` INCLUSIVE with a documented epsilon.
- IntentClass kSuggestion/kAcceptable split is load-bearing: advice never silently
  upgrades to obligation.
- IOrderRouter must be deterministic; audit stream = existing named-reason report lines.

## Inherited constraints (standing)

- Fork discipline: no Map<>, no lambdas, byte-Put/Get for disk images, Array<> for
  non-trivial elements, IntStr64, manual swaps, no Time::Now().
- Headless-first: pure policy + `-routebench`-style harness before live wiring.
- Named refusals everywhere (house pattern: ReleaseLog "refuse ..." + String& why).
- Release builds; commit after task; audits to files; mgr sync.

## Exploration findings (Explore agent, 2026-12-23)

- **Registry half shipped (P1)**: `VenueRegistry::Entry` persists tiny `{hash, provider,
  name}` triples in tmp\overlook.ini (`venue.<i>.*` keys, VenueRegistry.cpp:439+);
  `ScanAndReport` ranks terminals (freshness/completeness + rpc_live/fs_live probes at
  42000/42100, VenueRegistry.h:23-43); `SetDefault` requires confirmed entry with named
  refusal (VenueRegistry.cpp:754-758). Scan-time rank metrics are NOT persisted —
  eligibility must therefore consume CALLER-SUPPLIED venue offers, not registry rows.
- **Intent classes are greenfield**: grep across all .h/.cpp — zero matches for
  kSuggestion/kAcceptable/CostEnvelope/InstrumentSpec. Today everything downstream of
  analysis speaks `LabelSignal` booleans (Common.h:747-752); advisors write labels only
  (DqnAdvisor commented out; ExampleAdvisor is a training skeleton); Speculation's
  actionable surface is label reads (Speculation.h:129-130); no legs/baskets/order
  objects exist. Nothing to migrate — clean slate for the EA-brief contract.
- **Anti-pattern to replace, cited not reused**: Arbitrage computes synthetic variants
  within ONE terminal and does pip math on a single shared `Symbol::point`
  (Arbitrage.cpp:267/:461-463) — exactly the raw-cross-comparison the InstrumentSpec
  rule forbids; its `VariantPair::xtrade` intent flag was hard-wired true and never
  wired (Arbitrage.cpp:458) — dead precedent for intent-flagging.
- **Spread inputs**: (a) weekday×hour spreadcache.bin (DataBridgeCommon.cpp:379-487) is
  GLOBAL/single-terminal, keyed by symbol NAME — usable only as the DEFAULT venue's
  curve estimate; (b) sub-M1 class-B buf 3 = per-VENUE spread column (SubM1Store.h:25-28,
  `<venue>-<sym>-S<n>` dirs, day-boundary stamps) — the structural per-venue seed, read
  through V2ReadRowsThroughL1. point_scale quantization precedent: CacheRowWriter
  (SubM1Store.h:88/96).
- **Execution seam (untouched this task)**: ActiveSession.cpp:463 ternary
  `Brokerage& b = IsNull(server->shift) ? GetMetaTrader() : server->sb` is where a
  routing decision eventually slots; SimBroker is a full account sim (OrderSend/Close/
  Modify stubs, SimBroker.cpp:238-488) owned per-Server (Server.h:148). MetaTrader
  connection itself remains a singleton — multi-terminal concurrency does not exist yet.
- **Named-refusal channels twice-precedented**: `String& why` out-params printed by CLI
  (VenueRegistry.cpp:732-766, main.cpp:348-354) AND ReleaseLog "TAG refuse: reason"
  lines (CoreIO.cpp:224, CacheV2.cpp:348-444, HistoricalData.cpp:1089/1139). IndCache.h:86
  establishes the "why always populated either way" struct-field convention to mirror.
- **Port scheme confirmed**: DataBridgeCommon.cpp:218 `mt.GetPort()+100`; VenueRegistry
  mirrors (kRpcProbePort=42000, VenueRegistry.cpp:30-35). Multi-session exists at Server
  level (server_max_sessions=100, per-Server SimBroker) but not at terminal level.
- **Harness slot free**: -winpolicy shape is the template (audit file, checks/fails
  verdict, early return before System init); `-orderroute` unused.

## Design decisions

- **D-P8-33-1: OrderRouter.{h,cpp} — pure policy module, greenfield contract types.**
  `enum IntentClass {IK_SUGGESTION, IK_ACCEPTABLE}`; `CostEnvelope {double spread_pips_max,
  budget_total, staleness_ms_max}`; `InstrumentSpec {int digits, double point_scale}` with
  `ToPips(raw_delta, spec)` (A1: doubles at the boundary OK, conversions ONLY through
  venue-local spec — never raw points across venues). All decision records carry
  `String why` populated on EVERY branch (IndCache convention).
- **D-P8-33-2: eligibility = inclusive `expected_cost <= envelope + kRouteEps`.**
  kRouteEps = 1e-9 documented as absorbing float-representation noise from unit
  conversion ONLY — never economically meaningful (A1 answer). Every unmet bound is a
  named refusal quoting actual vs limit values. Unavailability (`available=false`) and
  stale quotes (`staleness_ms > staleness_ms_max`) refuse by name BEFORE cost math —
  bounded-failure doctrine: the best venue is irrelevant if ineligible.
- **D-P8-33-3: no-fallback is STRUCTURAL, not advisory.** Two decision shapes:
  (a) requested-venue orders (explicit user choice incl. the D12 right-click default)
  check THAT venue only — an ineligible requested venue yields a named-refusal record
  even when other eligible venues sit in the offer list (the offers vector may contain
  them; the code path never consults them — proven by harness assertions); (b)
  envelope-scoped orders (no specific venue requested) select among ELIGIBLE venues
  only, deterministically: min (expected_cost, venue_hash) lexicographic — the globally
  best venue is skipped if ineligible, ties break by hash for determinism, NO
  default-preference tiebreak (A1's single-consumer simplification).
- **D-P8-33-4: suggestions never execute — type-level.** IK_SUGGESTION routed through
  the same eligibility math (its verdict feeds analysis/UI/logging with costs attached)
  but the decision record can never carry execution authority; an attempted-execution
  call on a suggestion is refused BY NAME (advice never silently upgrades to obligation,
  enforced structurally rather than by convention).
- **D-P8-33-5: baskets = per-leg linear loop, all-or-nothing at DECISION time.** Legs
  ≤3 today/≤6 ceiling (§10/A6): iterate legs through the same per-leg eligibility;
  first ineligible leg refuses the WHOLE basket naming that leg (no partial-fill
  decisions). Execution-phase leg-risk semantics (IBBasketCoordinator flat-failed retry
  / hold-and-monitor / orphan guard) are recorded as live-wiring increments, not
  simulated here. Virtual-instrument pricing cache deliberately ABSENT (spec: no
  consumer queries a virtual's own series — machinery-without-measurement discipline).
- **D-P8-33-6: harness `-orderroute`** (~25-35 goldens): suggestion-never-executes +
  attempted-upgrade refusal; requested-venue isolation proof (eligible alternative
  present but unreferenced); envelope-scoped deterministic selection incl. globally-best-
  ineligible skip and hash tiebreak; inclusive-equality pass + epsilon-band behavior;
  spread/staleness/unavailability named refusals; InstrumentSpec pip conversion proving
  raw cross-venue comparison would err (same raw spread, different digits → different
  pips verdicts); basket first-bad-leg refusal. Audit tmp\orderroute.txt.

## Boundary honesty (pre-registered)

- **No live execution wiring**: the ActiveSession Brokerage ternary (ActiveSession.cpp:463)
  stays untouched; SimBroker/MT execution stubs are not invoked. The router consumes
  caller-supplied offers and returns decision records — provable entirely headless, same
  posture as #30/#32 consumer deferrals. First real consumer = future trade-execution
  increment with a live session.
- **Offer inputs unwired**: per-venue spread columns (sub-M1 buf 3 via V2ReadRowsThroughL1)
  and the weekday×hour default-venue curve (DataBridgeCommon GetSpreadAverage) are NOT
  read by this module yet — offer assembly is the consumer's job. Recorded as the first
  wiring step, with the caveat that the global curve belongs to the DEFAULT venue only.
- **Staleness source deferred**: staleness_ms rides ITickSource (§11) per-row/second audit
  fields; until live tails exist, callers pass measured or synthetic values.
- **Basket execution-phase semantics** (flat-failed retry / hold-and-monitor / orphan
  guard) belong to the live-wiring increment; decision-time all-or-nothing is what ships.
- **Registry rows carry no ports/ranks** (P1 design): eligibility cannot depend on scan-
  time metrics without an ini-schema extension; deliberately not extended here — offer
  struct covers it when a consumer exists.
- **Multi-terminal concurrency does not exist** (MetaTrader singleton); the port scheme
  scales per §10 but live multi-session probing is outside this task.

## Implementation records

### #33 order-routing policy (2026-12-23)

- **OrderRouter.h/.cpp** (new, registered in Overlook.upp): pure policy module per
  D-P8-33-1..6. Contract types greenfield (kSuggestion/kAcceptable, CostEnvelope,
  InstrumentSpec — confirmed absent repo-wide before designing). `ToPips` documents the
  universal FX convention pip = 10 points; degenerate specs return raw delta unchanged
  (no hidden corrections). `EvaluateVenue` checks identity → availability → staleness →
  spread restriction → budget total, each refusal naming actual-vs-limit values and
  mirrored to ReleaseLog ("route evaluate <venue> REFUSE <bound>: ..."). Envelope-scoped
  `Route` selects deterministically min (expected_cost, venue_hash lexicographic);
  requested-venue path consults ONLY that entry (missing → names the no-fallback
  doctrine); suggestion+execution attempts refuse BY NAME at both layers.
  `RouteBasket`: first-bad-leg whole-basket decision-time refusal (failed_leg index +
  leg symbol named); basket-wide authority requires EVERY leg executable.
- **Unit contract documented loudly**: budget_total/commission share the envelope's
  pip-equivalent unit; callers convert via venue-local knowledge BEFORE assembling
  offers — the router never invents account-currency math.
- **Build iterations** (all recorded): (1) `using namespace OrderRouter` — class, not
  namespace → typedef/const aliases; (2) MSVC C2885 rejects using-declarations of class
  statics at non-class scope → thin file-scope wrapper functions; (3) THE P6 FORK TRAP
  AGAIN — `Vector<VenueOffer>`/`Vector<Decision>`/`Vector<LegIntent>` hit Topt.h(227)
  static_assert (String-bearing elements aren't trivially relocatable) → all offer/leg/
  decision collections are `Array<>`; a blanket replace_all also caught the harness
  signature (`OrderRouteRun(Vector<String>)` stayed Vector — LNK2019 caught it, restored);
  (4) R7 goldens failed on MY draft bugs (array-copy-before-mutation; advice leg left
  wants_execution=true so it correctly hit the upgrade guard) — fixed with fresh arrays
  per scenario; zero POLICY defects found by the final run.
- **Notable**: VenueRegistry::Entry reportedly rides `Vector<Entry>` with String members
  per exploration — contradicts the trap unless Entry derives Moveable or uses Array;
  not investigated further (nothing in #33 depends on it). Flagged for whoever wires
  registry rows into offers.

## Verification matrix

| Harness | Result | Notes |
|---|---|---|
| `-orderroute` (#33) | **27/27 PASS** | R1 advice-never-upgrades (structural refusal even with perfect offer; evaluation-only still yields costs LOG_ONLY); R2 requested-venue isolation (ineligible request refuses naming venue+bound while an eligible alternative sits unconsulted and unnamed; missing venue names the doctrine); R3 deterministic selection (cheapest-INELIGIBLE skipped, hash tiebreak scan-order-independent, zero-eligible aggregates every named refusal); R4 inclusive equality passes + eps-band noise absorbed + genuinely-over refuses; R5 staleness/unavailability fire BEFORE cost math (unavailability message proven free of spread/budget mentions), boundary ==cap passes, identity-less offer refuses; R6 InstrumentSpec conversion proof (same raw spread → opposite verdicts under fx5 vs jpy3; degenerate spec passthrough); R7 baskets (first-bad-leg whole refusal naming leg symbol, all-execute authority, mixed demotion, empty refusal); R8 empty-offer refusal + policy snapshot self-describes epsilon |
| Regressions (7) | ALL GREEN | winpolicy 29/29, scratchbench 82/82, indcache 81/81, subm1bench 32/32, s1derive 59/59, v2rt 40/40, l1wire 37/37 |

Audits: bin\tmp\{orderroute,winpolicy,scratch,indcache,subm1-bench,s1derive,v2rt,l1-wire}.txt
(2026-12-23). Build: release MSVS26x64 via uppbuilder; clean, warnings pre-existing only.