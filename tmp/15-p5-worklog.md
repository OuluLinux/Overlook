# P5 Worklog — Sub-M1 store + S1 recorder (storage-v2 Phase 5, mgr tasks 27–29)

Spec source: tmp/08-storage-architecture.md §4 (class B) + D5/D6/D14/D15 + §12 ladder.
Kickoff 2026-12-22 night after P4 #26 landed (93f147b).

## Task inventory (mgr print task, phase 11)

- **#27 Class-B sub-M1 store format** — position-linked parallel vectors sharing one
  row-index timeline: O/L/H triplets (+ next-open-close derivation), per-broker spread
  vectors keyed by venue, per-venue SERVER-day-boundary stamps for swap posting (lab A3 —
  UTC grid day wrong). Real vs simulated rows STRUCTURALLY separated via ProvCode-class
  markers; real kept lossless forever, simulated capped/regenerable.
- **#28 S1 recorder daemon (highest leverage)** — headless CLI process polls MT4 tick
  stream via RPC bridge into 1-second buckets; runs alongside GUI development; flags thin
  hours (NEVER silently interpolates). ZERO real S1 exists today — prerequisite for the
  whole D15 simulation ladder.
- **#29 Derive S5/S15/S30 from recorded S1** — one recording path only (D14); code-dedup
  rule: derived granularities exposed through the SAME paths/access APIs as M1/M5 so users
  select S1 exactly like M1 and run indicators on it unchanged.

Standing constraints inherited: headless-first verification, commit after every task,
compressed variable-length persistence only, chunked/iterator decode mandatory, evidence
into worklog files, no silent interpolation anywhere in the storage path.

## Kickoff exploration findings (Explore agent, file:line-verified)

**Tick/quote plumbing (feeds #28):**
- RPC protocol: MTPacket fresh blocking TCP conn per call, u32-LE length + comma-ASCII
  values, function codes MTFUNC0..5 table (MetaTrader.cpp:305-466); quote pull = func 61
  `_GetAskBidRaw` -> "sym,ask,bid,vol;" rows. Default port 42000; file server port+100
  (DataBridgeCommon.cpp:218) serves askbid.bin (i32 epoch secs | char[6] sym | f64 ask |
  f64 bid -- DataBridgeCommon.cpp:296). NO push channel, everything poll/pull.
- Finest existing feed granularity: **1 SECOND** (MQL4 writes TimeCurrent() integer secs,
  changed-quotes-only, MT4Connection.mq4:176-202). An S1 recorder rides this pipe without
  touching MQL4 but cannot beat 1 Hz resolution.
- GUI cadence anchors: 1 s RefreshData timer (Overlook.cpp:546), 500 ms throttle constant
  (DataBridgeCommon.cpp:282), order-dialog 500 ms timer. Live tick->bar aggregation
  (DataBridge::SyncData/RefreshFromAskBid) is DELIBERATELY STUBBED EMPTY (DataBridge.cpp:18-36)
  -- the daemon re-implements, not resurrects.
- Spread precedent (issue #2): askbid replay folds sprd=ask-bid into weekday x hour cells
  with byte-offset idempotency guard + throttled persist (DataBridgeCommon.cpp:334-372,
  381-463). Venue identity NOT attached (implicit in live terminal) -- per-venue vectors need
  the association added (class-B layout carries it by directory).
- Dormant scaffolding: `flagSECONDS` compile-flag path adds "S1"/"S15" periods
  (System.cpp:287) + seconds-mode SyncData seams -- legacy half-migrated vocabulary, OFF in
  all configs; unused SpreadTick DTO (libmt Common.h:163). No other S1/sub-M1 scaffolding.

**Provenance:** codes dense 0..6, u8 RLE, prov.bin = PROV|v1|rows|runs|(u32,byte)...
(Provenance.cpp:48-64). Census + Load hard-code `< 8` bucket bounds (three sites) -- extending
past 6 requires bumping those. Writer::Add production call sites all in HistoricalData.cpp
(import export :1936/:2129, seeding :2549/:2625, merge :2995/:3176, CloseBarApply :1785).

**Time helpers:** TimeFromTimestamp(int64) exists (Common.h:1021); current-seconds idiom =
WallClockSecs()/::time(NULL); GetUtcTime() fork global used everywhere; release.log lines are
time-free unless callers embed times (HstFmtT ISO formatter precedent HistoricalData.cpp:3603).

## Design decisions

- **D-P5-27-1: class-B physical layer REUSES the class-A v2 machinery wholesale** (CacheRowWriter
  + ZOIDX sidecars + registry decode + CacheBudget/L1 wiring + audit/merge guards). Doc §4's
  "designed independently" governs TIMELINE conventions (no global-timeline consolidation at
  S1 density), not a second byte format. Reuse means S1 stores get L1 page-in caching,
  named-refusal merge guards and -v2audit classification for free, with zero new IO code.
  CacheRowWriter therefore MOVES from HistoricalData.cpp's anonymous namespace into the new
  shared module SubM1Store.{h,cpp} (mechanical relocation; call sites unchanged -- the #28
  daemon and any future consumer link the same writer).
- **D-P5-27-2: column-role contract for class-B dirs** (documented in SubM1Store.h, enforced
  by convention + harness): 0=open, 1=low, 2=high, 3=spread (primary venue ask-bid, lives
  OUTSIDE price vectors per §4), 4=time (epoch SECONDS, raw f64 forever -- §3 metadata-not-
  payload rule carries over verbatim), 5=tick_count (ticks folded into the second; the thin-
  hour detector's input). Close derives as next-row-open exactly like class A. Per-VENUE
  spread series = one store dir per venue (identity is structural, fixing the issue-#2
  cache's missing venue key); derived granularities (#29) get their own dirs S5/S15/S30.
- **D-P5-27-3: real-vs-sim separation is PROVENANCE-level**: new stable codes appended
  (never reordered): 7 PROV_S1_REAL_TICK (tick-derived real recording), 8 PROV_S1_SIMULATED
  (backfilled/simulated). Prov::Census/Load bucket bound bumped 8 -> 12 (slack preserved).
  Real stores never carry sim rows by construction (separate dirs); sim caps live as policy
  constants in SubM1Store.h, enforcement belongs to the #28/#29 write paths.
- **D-P5-27-4: SERVER-day-boundary stamps** ship as a tiny sidecar ("daystamp.bin", magic
  'SDAY'): append-int64 list of venue-local midnight epoch transitions the recorder observes.
  Format + writer/reader land in #27; the daemon (#28) feeds them; swap-posting consumers
  (later phase) read them. UTC grid day is explicitly NOT the reference (lab A3).

## Implementation records

### Task #27 — Class-B sub-M1 store format (2026-12-22 night) — DONE

**Shipped:**
- **SubM1Store.{h,cpp}** (new module, Overlook.upp registered):
  - `CacheRowWriter` relocated HERE from HistoricalData.cpp's anonymous namespace
    (D-P5-27-1 shared-writer move; body byte-identical except comment trims; all call
    sites — import pipeline, merge passes, -v2rt, -l1wire — compile unchanged through the
    top-of-file include). Surgical anchor-based python excision kept in tmp/
    cut-cache-row-writer.py as the audit trail of the move.
  - Class-B column-role contract documented in the header banner (0=open 1=low 2=high
    3=spread 4=time epoch-secs raw-f64-forever 5=tick_count; one dir PER VENUE; close
    derives as next-row-open).
  - `SubM1DirOf(root, venue, sym, gran_seconds)` -> `<root|tmp\subm1>\<venue>-<sym>-S<n>\`
    (RealizeDirectory).
  - SERVER-day-boundary stamps (D-P5-27-4): `WriteDayStamps`/`LoadDayStamps`, sidecar
    "daystamp.bin", magic 'SDAY' v1, u32 count + i64 LE epochs, whole-rewrite, exact-length
    validation. Venue-local midnight reference per lab A3 (UTC grid day explicitly wrong).
  - Retention policy constants (D-P5-27-3): REAL = lossless forever (no cap); simulated
    capped (`kSimS1MaxRowsPerStore` = 50M seconds ≈ 578 days) + regenerable; enforcement
    belongs to #28/#29 write paths.
- **Provenance extension**: ProvCode 7 `PROV_S1_REAL_TICK`, 8 `PROV_S1_SIMULATED` appended
  (stable-append rule honored); names in ProvCodeName; census/Load bucket bounds lifted
  8 -> `kProvCodeBuckets`=12 (single named constant in Provenance.h; three hard-coded
  sites converted). Existing stores untouched — codes are additive.
- **-subm1bench harness** (`SubM1BenchRun`, main.cpp dispatch beside -l1wire): synthetic
  per-second corpus (tick-grid exact domain) -> compressed class-B dir via SubM1DirOf +
  REAL writer; ReadV2All + CH-straddling ReadV2Range exactness on all five compressed
  cols; time col stays raw fixed-width WITHOUT sidecar; legacy-mode sibling store proves
  the nullptr-codec gate (no sidecar grows, raw values exact); mixed real/sim provenance
  census round-trip; day-stamp round-trip incl. negative test; sim-cap sanity.

**Build/harness trail (2 failures, both fixed):**
1. Cut-marker text left an uncommented "#include handled…" line -> C2006 preprocessor
   error (marker wording fixed).
2. Harness W2 block omitted the explicit `w.Flush()` — the destructor deliberately does
   NOT flush (sidecars-only), so the legacy fixture was zero-width. Checks 20/21 caught
   it instantly; flush added. NOTE for #28 daemon: **Flush() must be called explicitly
   before any scope exit or final partial chunk is lost.**

**Verification matrix (release build, bin\):**
| harness | result |
|---|---|
| -subm1bench 32 checks | PASS (census line: EMPTY=7 S1_REAL_TICK=100 S1_SIMULATED=50) |
| -v2rt 5k rows | 38/38 PASS — relocation regression-clean |
| -l1wire | 37/37 PASS — wiring unaffected by the move |

**Boundary honesty:** #27 ships FORMAT + CONTRACT + PROVENANCE + STAMPS only. No tick
folding, no daemon, no derived granularities yet (#28/#29). The store is exercised
through the same writer/readers production uses, so #28 can start feeding it immediately.

### Task #28 — S1 recorder fold/persist (2026-12-23) — DONE (headless core; live-daemon tail = follow-up)

**Shipped: SubM1Rec.{h,cpp}** (upp-registered; -s1rec CLI mode):
- **Pure fold layer** `FoldTickSourceFeed(quotes -> second-aligned S1BucketRow[])` — zero
  IO; gap-free by construction (interior quiet seconds emit has_data=false rows marked
  PROV_EMPTY, payload zeroed, tick_count 0 — NEVER interpolated, D5); ordering asserted;
  non-positive spreads held out per issue-#2 bad-tick rule; open=first ask, l/h=min/max of
  asks, sprd=last positive spread in the second.
- **SynthQuoteGen**: deterministic LCG tape (fixed seed ⇒ forever comparable), exercises
  thin hours + multi-tick folds at integer-tick/1e5 precision.
- **S1DayCrossings(prev, cur, offset_hours)**: venue-local midnight scan on the grid
  (t+off)%86400==0, INCLUSIVE at prev_epoch (resume landing exactly on a boundary still
  stamps — duplicated stamp cheaper than missed rollover). Stamps append into daystamp.bin
  across restarts.
- **-s1rec synth [secs]**: generate → fold → persist through the REAL class-B stack
  (SubM1DirOf + CacheRowWriter compressed + Prov::Writer mixed census + ReadV2All read-back
  exactness). **`-s1rec replay <askbid.bin>`**: parses REAL feed records (i32 epoch |
  char[6] sym | f64 ask | f64 bid — DataBridgeCommon layout), first-symbol scope documented,
  **batches** quotes into ≤1h windows and accumulates to one persist (writer truncates per
  Open, so batches cannot persist separately), 30-day ceiling named refusal.
- Cursor/idempotence design note recorded in header: CacheRowWriter TRUNCATES on Open ⇒
  resume re-folds whole-file; cursor gates NEW-record accounting, not the write span.

**Build/harness trail (4 failures, all fixed):**
1. S1_CHECK macro scoped inside S1PersistStore but used by caller → lifted to file scope.
2. Day-crossing FAILURES were FIXTURE bugs, not code: anchor 1735718400 assumed midnight,
   actually 08:00Z (1735689600 == 20089*86400 verified). Rewrote checks on verified grid
   math + added boundary-inclusive regression checks. Two-way-verification rule honored:
   reverse-derived the grid before touching the function.
3. First real replay run correctly REFUSED (>1h guard) — replaced refusal with batching
   after the multi-day stress run proved accumulation was the right shape.
4. Vector::Mid does NOT exist in this fork (new API gotcha — build error C2039); batch
   slices built element-wise. (Also cleaned two lines I slopped into one edit.)

**Verification matrix (release build, bin\):**
| run | result |
|---|---|
| -s1rec synth 8640 | 16/16 PASS (rows=8640 thin=1568; prov EMPTY=1568 S1_REAL_TICK=7072) |
| -s1rec synth 300000 | 17/17 PASS (days+=4 crossing stamps; ~3.5 days span) |
| -s1rec replay tmp\askbid.bin | **10/10 PASS on the REAL AUDUSD feed**: 9283 quotes → 55121-second store, days+=4, prov EMPTY=50803 S1_REAL_TICK=4318 (changed-quotes-only capture ⇒ genuinely sparse; every quiet second MARKED, none invented) |
| -subm1bench | 32/32 PASS (regression-clean) |

**Boundary honesty:** this is the headless CORE — pure fold + persistence + verification.
The always-on DAEMON LOOP (tail askbid.bin over port+100 continuously alongside GUI dev,
venue-offset injection from MetaTrader::time_offset, cursor file "rec_cursor", multi-symbol
routing, sim-cap enforcement on backfill writes) is the remaining #28 increment; it needs
the live bridge wired, which rides the RPC seams documented in the kickoff exploration.
Real S1 collection therefore starts accruing once the daemon loop lands and a terminal
runs; format/provenance guarantees are already production-shape.

### Task #29 — derive S5/S15/S30 from recorded S1 (2026-12-23) — DONE (headless core; GUI-wiring increment awaits Seppo)

**Exploration inputs (Explore agent, file:line-verified):**
- NO `AggregateBars` symbol exists; the -import fold machinery is FoldTickIntoBar (:588,
  open=earliest/close=latest/high=max/low=min/vol=sum), FoldBarIntoBar (:596), template
  CloseBarApply (:1619, carried-O/L/H forward-fill + is_new/exact-prov slot) — ALL inside
  HistoricalData.cpp's anonymous namespace (not linkable). Class-B stores need NONE of the
  carry-forward machinery anyway (no volume sum, close derives as next-open, every second
  slot always exists) => #29 ships its OWN small fold rather than exposing internal funcs.
- FloorBucket (:552) is wall-clock-fields-only ("source seconds are always 0") — useless
  here; class-B flooring is plain **epoch-divisible** (`t / gran`).
- Timeframe vocabulary traps (for the later GUI-wiring increment, NOT this headless core):
  periods[] unit is compile-time (minutes vs flagSECONDS seconds); PHASETF=9 offset; six
  indicators branch on GetMinutePeriod() (SpeculationOscillator :2599, PeriodicalChange
  :4699, VolatilitySlots :4999/:5048, VolumeSlots :5089/:5107, Anomaly :5854, Calendar
  :6692/:7186) and would misread sub-minute period numbers; PeriodSupported/InitTfPeriods
  skip mins<=1; CoreIO::cache_dir member override (CoreIO.cpp:128) is the cleanest seam to
  point a tf at a subm1 dir since NO load path branches on tf today. Charts themselves are
  duration-agnostic (zero tf math in GraphCtrl; most indicators pure row-index).
- V2 refusal rails confirmed again: dirty persistence (CoreIO::Put) and MergeRewriteWriter
  refuse sidecar'd targets by name — derived stores inherit both guards free.

**Design decisions:**
- **D-P5-29-1**: fold lives in SubM1Rec (pipeline module beside the tick fold); pure
  `FoldS1Columns(t[], o[], l[], h[], sprd[], cnt[] -> S1AggRow[])`, epoch-divisible
  buckets, gap-free inclusive span (interior empty buckets -> has_data=false rows).
- **D-P5-29-2**: bucket provenance rule (conservative under D6): ALL data-bearing
  constituents PROV_S1_REAL_TICK -> bucket PROV_S1_REAL_TICK; ANY PROV_S1_SIMULATED among
  them -> PROV_S1_SIMULATED (a sim-touched bucket may never masquerade as real tape);
  zero data-bearing constituents -> PROV_EMPTY. Sim content stays strippable because the
  marker travels with the row forever.
- **D-P5-29-3**: field rules: o=first data-bearing second's open, l/h=min/max of those
  opens' lows/highs across the bucket, sprd=LAST positive spread in the bucket (current
  market condition dominates), n=SUM of tick_counts (density preserved exactly; the
  thin-hour signal survives derivation), t=bucket-start epoch (divisible by gran).
- **D-P5-29-4**: daystamp passthrough — derived dirs copy the source's day-crossing list
  (same venue timeline; no re-derivation). Source time column read raw via the standard
  reader (buf4 never sidecar'd => size/8 rows).
- **Boundary honesty (recorded)**: GUI selection ("select S1 exactly like M1") requires
  pinning period-unit semantics + guarding the six GetMinutePeriod indicators + the
  cache_dir redirect — a decision-shaped increment awaiting Seppo (which unit convention:
  resurrect flagSECONDS seconds-as-number vs minutes-field extension). Headless core
  (#29-now) delivers the storage guarantee half complete and safe.

**Shipped (headless core):**
- `FoldS1Columns` (SubM1Rec): pure column fold, epoch-divisible buckets, gap-free
  inclusive span, D-P5-29-2/3 rules implemented verbatim; refuses unsorted/misaligned/
  zero-gran input BY NAME via `why`.
- `S1DerivePersist`: derived rows through the REAL CacheRowWriter compressed stack +
  Prov::Writer fed FROM THE FOLD (explicit Flush before scope exit — #27 lesson applied
  proactively this time).
- `-s1derive [seconds]` harness (default 90000 = ~25h tape anchored on verified midnight
  1735689600): golden fixtures G0/G1 (hand-computed, incl. bad-tick spread hold-out,
  thin-second-inside-bucket, any-sim-not-upgraded-by-real-tail) + refusal shapes +
  whole-corpus pipeline: synth mixed real/sim/thin content (integer-tick-space prices —
  see trail item 2) -> REAL writer persist -> ReadV2All/raw-time read-back -> exactness
  vs source -> RLE prov expansion -> per-gran fold -> INDEPENDENT push-pass rescan
  (different algorithmic shape from the fold's pull-walk state machine) -> persisted
  round-trip (sidecar presence, col0 exactness) -> prov census arithmetic -> daystamp
  passthrough equality. Audit tmp\s1derive.txt with section-boundary flushed checkpoints
  (earned their keep twice below; kept as permanent trail).

**Root cause of the "silent death" saga (the big one):**
The process was NOT crashing in the fold/persist code at all. `CreateBitmapVarintCodec()`
(and its Huffman sibling) hands out a function-static instance but calls
`CodecRegistry::Register(...)` on EVERY invocation, and Register THREW Exc on duplicate
tag/name. Every pre-existing harness happened to call a factory exactly once per process
(bench/v2rt/l1wire/s1rec single-store runs) — so the trap never fired. The moment any
process constructs TWO stores (this harness: warm corpus + derived dirs), the second
factory call threw an uncaught C++ exception inside the codec factory: release builds
surface it as fastfail 0xC0000409 with zero stdout, dbg.exe showed it as first-chance
0xe06d7363 with garbage symbolication. **Fix: Register is now idempotent for same-instance
re-registration (tag+name+codec pointer match => silent return); genuine conflicts still
throw.** Production significance: the #28 daemon loop writes MULTIPLE stores per process
(symbols × granularities) and would have died on its second store write — this was a live
production bug found by the harness, not harness noise.

**Build/harness trail (fixes along the way):**
1. Golden2 fixture sim-block placement (s>=6 leaked sims into bucket A) + corpus prices
   composed in float space (`tick/1e5 - 0.00003` lands ULPs off `(tick-3)/1e5`) + sec9
   same-bucket flooring expectation — three fixture bugs fixed pre-session-resume; goldens
   then passed 19/19 untouched.
2. Rescan expectation used `Vector<int>(n)` sized ctor WITHOUT zeroing — this fork leaves
   elements UNINITIALIZED (phantom SIM tallies flagged clean buckets). Explicit zero-fill
   added + comment. (Same-family trap as Vector operator= being deleted: fork containers
   demand explicit initialization discipline.)
3. Diagnostic scaffolding (noio arm-compare switch, warmup probe, sub-step DP checkpoints)
   added to localize the fault when checkpoint trails proved misleading (crash point MOVED
   between builds — classic layout-dependent detonation of an upstream throw/corruption;
   the empty derive dir + missing "# codec made" stamp finally pinned it to the factory
   call itself). ALL scaffolding removed after the root cause landed; remaining trail is
   section boundaries only.
4. `rt[j] = st[j]` build break confirmed AGAIN: Vector copy-assign deleted in this fork
   (move-ctor suppression) — element-wise copies required.

**Verification matrix (release build, bin\, post-cleanup binary):**
| run | result |
|---|---|
| -s1derive (90000s default) | **59/59 PASS** — gran5: 18000 rows prov REAL=17900/SIM=100; gran15: 6000 rows 5966/34; gran30: 3000 rows 2983/17 (sim-block bucket-touch arithmetic exact: ceil(500/gran)) |
| -subm1bench | 32/32 PASS (regression-clean) |
| -s1rec synth 8640 | 16/16 PASS (regression-clean) |
| -l1wire | 37/37 PASS (regression-clean) |
| -v2rt 5000 | 38 checks 0 fails (regression-clean) |

Note: debug-config exe beside which Overlook.log lives is STALE (built mid-diagnosis
before the registry fix); rebuild debug config if that lane is needed again. Release
entrypoint restored last (bin\Overlook.exe = release, per Seppo's rule).

**Boundary honesty:** headless storage half of #29 is COMPLETE and verified end-to-end.
Still outstanding under task #29: the GUI timeframe wiring increment (period-unit
semantics decision, six GetMinutePeriod guards, CoreIO::cache_dir redirect seam) — awaits
Seppo's unit-convention choice as recorded above. And #28's daemon-loop tail remains open
(it now benefits from the registry fix landing first).