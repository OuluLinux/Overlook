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