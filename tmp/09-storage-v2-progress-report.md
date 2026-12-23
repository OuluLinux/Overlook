# Storage v2 implementation progress report

Master tracking file for the nine-phase storage-v2 execution (doc: `tmp/08-storage-architecture.md`,
mgr phases 7–15 / tasks 17–34 of OuluLinux/Overlook). Per-phase detail lives in numbered worklog
files beside this one; summaries are merged back here as phases complete.

Execution model (Seppo directive 2026-12-22): orchestrator launches generalist/sub-agents,
preferably few simultaneously. Always release-build for verification; commit after every task.

| Phase | Mgr | Tasks | Status |
|-------|-----|-------|--------|
| P1 Venue detection & registry | 7 | 17, 18 | **DONE** (2026-12-22) — commits cc4b8c4, 782209a |
| P2 Codec SPI + encoders + A/B | 8 | 19, 20, 21 | **DONE** (2026-12-22) — commits 624ce56 (task 19), bc33bb2 (task 20), d29a779 (task 21), 222e081 (decode fixes); **18/18 round-trips OK verified** after fixing two framing bugs (header cursor misalignment + interleaved-vs-blocked bitmap layout); default = bitmapvarint per measured ratios 0.128–0.161 |
| P3 Class-A v2 format + migration | 9 | 22, 23, 24 | **Tasks #22+#23 DONE** (#22: 33bf4d2 write path + 222e081 gate; #23: CacheV2 sidecar index + windowed/whole-file readers in CacheBudget + writer gate/multi-chunk/rounding fixes + CoreIO named-refusal + `-v2rt` harness 6/6 corpora PASS incl. 200k multi-blob); task #24 PROTECTIVE HALVES DONE 2026-12-22 — merge guards (MergePatch/RewriteWriter named refusal vs sidecar'd targets, D12) + `-v2audit` census probe (baseline run CLEAN: 1065 dirs, 1063 legacy, align/prov zero anomalies); destructive half BLOCKED on Seppo's sequencing decision (options A/B/C in worklog — bin\data\ holds only 21 symbols vs ~118 cached, literal purge lossy-in-practice) — compress_v2 stays OFF; full record in tmp/12-p3-worklog.md. **Add-on task #24 (lab A6 structured merge receipts) DONE 2026-12-23** — MergeReceipt.{h,cpp} builder/renderer wired into MergeServerHistory (~20 additive hooks): per-symbol×TF rows_in/out, pre-sort ordering_violations/duplicate_stamps, landed-stream gap census + epoch span, prov reload outcomes, named SKIP reasons WITH counts inline + globally tallied; UNCONDITIONAL emission tmp\merge-receipt.txt beside merge-report.txt (abort/exception paths included); `-mergereceipt` 19/19 PASS + live abort-mode emission proof with zero cache touches; full record in tmp/20-merge-receipts-worklog.md |
| P4 Tiering L1 cache | 10 | 25, 26 | **Tasks #25+#26 DONE** (2026-12-22) — #25: L1WindowCache module + l1_cache_mb budget knob + `-l1bench` (20/36 checks PASS). #26: real-consumer wiring — L1Key gained file_path identity (D-P4-6), ZocodBlockFetcher installed lazily, ReadRowsLocked v2 branch serves cold page-ins through L1 with named-refusal fallback to direct decode; ALL consumer shapes ride the same Buffer funnel (zero consumer code changes); `-l1wire` harness 37/37 PASS (cold straddle/warm pure-hit/pinning under hostile sweeps/legacy guard); -l1bench & -v2rt regression-clean; full record in tmp/14-p4-worklog.md |
| P5 Sub-M1 store + S1 recorder | 11 | 27, 28, 29 | **Task #27 DONE** (2026-12-22) — SubM1Store module: CacheRowWriter relocated as shared writer (D-P5-27-1), class-B column-role contract (spread col + tick_count col + per-venue dirs), SERVER-day-boundary 'SDAY' stamps, ProvCodes 7/8 PROV_S1_REAL_TICK/S1_SIMULATED with census bounds lifted to kProvCodeBuckets=12, sim-cap retention constants; `-subm1bench` 32/32 PASS, v2rt/l1wire regression-clean. **Task #28 headless CORE DONE** (2026-12-23) — SubM1Rec module: pure gap-free fold (thin seconds PROV_EMPTY-marked never interpolated), deterministic synth tape, venue-offset day-crossing stamps, `-s1rec synth|replay`; REAL AUDUSD askbid replay 10/10 PASS (9283 quotes → 55k-second store). Remaining #28 increment: the always-on daemon loop (port+100 tail + cursor + venue offset + multi-symbol). **Task #29 headless CORE DONE** (2026-12-23) — FoldS1Columns pure fold (epoch-divisible buckets, D-P5-29-2 any-sim⇒sim provenance rule, D-P5-29-3 field rules, gap-free span) + `-s1derive` harness: golden fixtures + 90k-second mixed real/sim/thin corpus through the REAL writer/reader/prov stack, S5/S15/S30 derived into sibling dirs, verified by independent push-pass rescan + persisted read-back + prov census + daystamp passthrough; **59/59 PASS**. Root-caused en route: `CodecRegistry::Register` threw on duplicate registration while the `Create*Codec` factories re-register their permanent static instance on EVERY call — the second factory call in any process was fatal (would have hit the #28 daemon immediately); Register is now idempotent for same-instance re-registration (genuine conflicts still refuse). Regressions green: subm1bench 32/32, s1rec synth 16/16, l1wire 37/37, v2rt 38/38. Remaining #29 increment: GUI timeframe wiring (period-unit semantics decision + six GetMinutePeriod indicator guards + cache_dir redirect seam) awaiting Seppo. Full records in tmp/15-p5-worklog.md |
| P6 Windowing modes + scratch | 12 | 30, 31 | **Tasks #30+#31 DONE** (2026-12-23) — #30: Job declaration surface (window_mode enum parallel/sequential/semi + raw task_priority, Temp-section only → old core.bin layouts stay loadable) + CacheBudget priority bands (chart band 100 reserved BY CONSTRUCTION via ClampTaskPriority [0..99], upgrade-only max at two-arg Acquire) + PURE policy `RankEvictOrder` consumed by BOTH Enforce and the harness; guards still filter before ranking (priority never rescues busy/dirty cores). `-winpolicy` 29/29 PASS. #31: ScratchStore facility — chunk-aligned 'SF64' segments under tmp\scratch\<validated-key>\, bit-exact f64 dumps, all-or-nothing named-refusal loads, in-process LRU stamps (restart leftovers age out first), byte-capped Sweep hooked at Enforce tail + `scratch_mb` ini knob (default 512); three permanence rails: location-bounded keys / capped sweep / no promotion API. `-scratchbench` 82/82 PASS incl. exact freed==bytes(A) eviction proof + corrupt-magic refusal/restore + storm cap bound. Regressions green: subm1bench 32/32, s1derive 59/59, v2rt 40/40, l1wire 37/37. Boundary honesty: no scientific consumer declares modes yet (first declarer = future science runner); facility not auto-wired into page-in (consumer-driven per spec "MAY"). Full record in tmp/16-p6-worklog.md |
| P7 Indicator-value cache | 13 | 32 | **Task #32 DONE** (2026-12-23) — exploration established the VALUE-persistence half already exists (CoreIO raw-f64 sidecars under corecache\, keyed factory-sym-tf-hash-arghash, lazy page-in) and today's load is UNGATED (CreateCore LoadCache funnel has no watermark/restamp/demander check). Shipped the missing §8/D11 semantics layer as new IndCache module: 'IDM1' manifest sidecars under tmp\indcache\<key>\ (watermark + restamp token + demander class), pure Classify verdict machine {FULL/PREFIX_EXTEND/RECOMPUTE} with named reasons on every branch (restamp kills whole entry; row regression refuses prefix per hole-free discipline), fail-closed corrupt/absent handling, IDC_AUTOMATED/IDC_HUMAN classes with RankIndEvictOrder where CLASS DOMINATES AGE (anti-starvation rail from §8), cap sweep indcache_mb hooked at Enforce tail beside scratch/L1. `-indcache` harness 81/81 PASS incl exact 28B freed proofs + live starvation-rail proof + corruption refusals; regressions green winpolicy 29/29, scratchbench 82/82, subm1bench 32/32, s1derive 59/59, v2rt 40/40, l1wire 37/37. Boundary honesty: no production consumer yet (wiring seams recorded: CreateCore SystemQueue.cpp:383-384 / StoreCache sites / ScriptCore automation queue as IDC_AUTOMATED stamper); value-tier capping + restamp-token source deferred to wiring increment with live verification; today's cache does NOT skip recomputation (Process always Refreshes) so MT4-parity fast-restart materializes only with wiring. Full record in tmp/17-p7-worklog.md |
| P8 Multi-broker routing | 14 | 33 | **Task #33 DONE** (2026-12-23) — OrderRouter.{h,cpp} pure policy module: two-tier intents (kSuggestion/kAcceptable greenfield contract types), CostEnvelope eligibility with InstrumentSpec venue-local unit conversion (never raw cross-venue comparison, A1), inclusive epsilon comparisons (kRouteEps=1e-9 float-noise absorber only). NO-FALLBACK IS STRUCTURAL: requested-venue path consults ONLY that entry (eligible alternatives never looked at; refusal names requested venue + unmet bound); envelope-scoped selection deterministic min(expected_cost, venue_hash lexicographic) among ELIGIBLE venues; advice never upgrades — suggestion+execution refused BY NAME at both Route and EvaluateVenue layers; baskets = per-leg linear loop with first-bad-leg WHOLE-basket decision-time refusal. Registry half already shipped in P1 (#17/#18); scan-time rank metrics deliberately NOT consumed (offers are caller-supplied). `-orderroute` harness 27/27 PASS incl. requested-venue isolation proof and InstrumentSpec opposite-verdicts conversion proof; regressions green winpolicy 29/29, scratchbench 82/82, indcache 81/81, subm1bench 32/32, s1derive 59/59, v2rt 40/40, l1wire 37/37. Boundary honesty: no live execution wiring (ActiveSession.cpp:463 Brokerage ternary untouched; offer assembly + staleness sources recorded as consumer-side increments). Full record in tmp/18-p8-worklog.md |
| P9 Rendering boundary | 15 | 34 | **Task #34 DONE** (2026-12-23) — ViewBoundary.{h,cpp} pure contract module fixing §9's standing contract structurally: numeric cores stay quantized (round-half-away quantize = CacheRowWriter formula verbatim; dequantize q/sidecar-scale authoritative per D-P3-23-2), graphical layers request TYPED VIEWS (VT_DOUBLE/VT_FLOAT) through a single named-refusal AcquireView gate (identity/time-column/span-ceiling 65536=A4 one-working-window/scale>0 — refusal not passthrough for display math), float narrowing ONLY at the boundary for VT_FLOAT and never back into numeric-core comparisons; time column refused "metadata, never payload"; multiplier-vs-OrderRouter-point-size reciprocal convention documented. Exploration confirmed zero double→float narrowing exists in today's paint path (all-double element-wise GetBufferValue) and viewport windowed residency already lives below the graph layer — contract ships WITHOUT consumer wiring per §9 (graph overhaul designs its own API against it). `-viewbound` harness 29/29 PASS incl. truncation-loss regression golden, sweep order-preservation, cross-store raw-comparison trap proof; regressions green orderroute 27/27, winpolicy 29/29, scratchbench 82/82, indcache 81/81, subm1bench 32/32, s1derive 59/59, v2rt 40/40, l1wire 37/37. Full record in tmp/19-p9-worklog.md. **Storage-v2 headless scope P1-P9 now COMPLETE** — remaining: #28 daemon tail (live bridge), #29 GUI increment + P3 destructive half (Seppo decisions), #25/#32 production wirings (seams recorded) |

## Standing constraints carried into every phase

- Headless-first (§13): core logic ships headless (CLI/headless verification path) before any GUI work.
- Compressed variable-length persistence ONLY; chunked/iterator decode API mandatory (lab A2/A4).
- No cross-broker fallback routing anywhere — named-reason refusal only (D12, confirmed).
- f64 only in RAM working windows; conversion happens at tier/consumer boundaries, never in storage.
- Verification evidence goes into worklog/report files (import-report-style audit streams), never chat-only claims.
- Commit after every completed task (repo: Overlook, branch main).

---

## P1 — Venue detection & registry (tasks 17, 18) — IN PROGRESS

Started 2026-12-22. Orchestrated via background fork ("p1"); live worklog: `tmp/10-p1-worklog.md`.

Scope recap (doc §2 D7 + §10 detection half):

- Task 17: scan `%APPDATA%\MetaQuotes\Terminal\<id>` data roots; rank venues by data
  freshness/completeness (HstFile-based inventory; completeness = symbol coverage × depth);
  probe live script ports (RPC :42000 family, file-server = RPC+100 per
  DataBridgeCommon.cpp:218); emit ranked table + audit report file.
- Task 18: confirm-once venue registry persisted in config (`overlook.ini`, reusing the
  `ResolveHstDir` ini precedent); default-broker picked explicitly from the account-list
  right-click menu (D12) — headless CLI equivalent first if GUI surface is not yet identified.

Verified code anchors as of kickoff:

- `src/Overlook/main.cpp` — CLI flag parsing area; `ResolveHstDir()` (~line 245) shows the
  ini read/write precedent via `GetOverlookFile("overlook.ini")`; one hardcoded terminal
  history dir (`...\Terminal\92DAB93DBAC329BD7B85E6ED8915F64F\history\Weltrade-Demo`).
- `src/Overlook/HistoricalData.h:108` — `HstFile::ReadHeader(path, sym, tf_min)`;
  `HstFile::Inventory(dir, outfile)` used by existing `-hstinfo`.
- `src/Overlook/DataBridgeCommon.cpp:218` — `sock.Connect(mt.GetAddr(), mt.GetPort() + 100)`.
- Release build recipe: `tmp/build-rel.bat` (add `--release src\Overlook`).

_(results to be appended on completion)_

Baseline probes recorded by orchestrator 2026-12-22 (pre-fork):

- Repo HEAD at kickoff: `fa9e4a6` (P3 seeding commit) on main; no dirty tracked files.
- `%APPDATA%\MetaQuotes\Terminal\` contains TWO candidate roots plus shared dirs:
  - `92DAB93DBAC329BD7B85E6ED8915F64F` — MT4 layout (config/history/logs/MQL4/profiles/
    templates/tester + origin.txt); provider folder `history\Weltrade-Demo` present →
    this is the scan's must-hit venue.
  - `982ADF22C7D4C6550E6794872457D9FE` — **MT5 layout** (MQL5/bases/Tester/llm-agent,
    NO root-level history\) — scanner must detect and classify it rather than assume
    MT4 structure; expected outcome is likely "recognized venue, MT5 history location
    unresolved for P1 ranking" unless trivially derivable from `bases\`.
  - Shared non-terminal dirs also present (`Common`, `Community`, `Help`) — must be
    skipped without error.
- Both MT roots carry an `origin.txt` worth reading during implementation (install provenance).

### P1 results — verified by orchestrator 2026-12-22

Commits on Overlook main: **cc4b8c4** (task 17 scan+ranking), **782209a** (task 18 registry+default).
New module `src/Overlook/VenueRegistry.{h,cpp}` + main.cpp wiring; build script kept at tmp/build-p1-rel.bat;
full audit trail in `tmp/10-p1-worklog.md`.

Independent re-verification from `bin\`: `-venues list` renders ranked table exactly as claimed —
rank1 `92DAB…` Weltrade-Demo MT4 (119 M1 syms, 6,458,101 est bars, newestBar 2026-12-21T17:44Z,
rpc/fs LIVE/LIVE), rank2 `982ADF…` Afterprime MT5 depth-0 classified-not-assumed; shared dirs filtered;
registry footer shows 2 confirmed venues with **Weltrade Demo [DEFAULT]** persisted across processes
(proven via separate shell launches); unrelated ini keys intact. Est-bar geometry was cross-validated
exact against `-hstinfo` parsed counts (EURUSD1.hst: 94,836 == 94,836) inside the fork's runs.

CLI surface shipped (headless-first): `-venues [<op>]` with ops
list / confirm / unconfirm / setdefault / unsetdefault, each mutation audited to `bin\tmp\venue-ops.txt`;
named-refusal gate per D12 enforced everywhere (unknown/unconfirmed venue refused BY NAME;
dangling default resolves to none; no fallback semantics anywhere in code path).

Leftovers logged for follow-up phases (not blockers):
1. **D12 GUI seam MISSING**: no account/broker-list widget exists in the app today — the
   right-click "set default" belongs to a future venue-manager UX (natural home: phase-8 routing
   task #33); CLI equivalents cover headless meanwhile. Fork recorded recommended wiring in worklog.
2. Provider field stays empty when confirming purely via CLI (no scan coupling yet) — optional
   enrichment later (`confirm --rescan`).
3. Whole-ini rewrite is non-atomic (this U++ fork has no rename primitive) — accepted v1 risk, documented.

Side-discovery while wrapping up (now part of standing toolkit, memory saved): remote Linux box
`macmini-gentoo` @ 192.168.1.57 reachable passwordless; hosts the **winconn** agent session usable as
cross-machine executor (protocol proven with a ping job round-trip 2026-12-22). Has full Aria checkout —
this is the intended home of the D13 broker-spread scraper server when that task lands. See USER memory
reference/linux-remote-winconn-agent.md.