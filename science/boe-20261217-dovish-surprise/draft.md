# BoE 2026-12-17 dovish-surprise event-window study — DRAFT PASS 1

Owner task: mgr OuluLinux/Overlook 17/52. Executed 2026-12-29 on GBPUSD_i M1.
N=1 event; no generality claims. All numbers below re-derivable via
`python3 /musiikki/science-extracts/boe-20261217-event-study.py` (+ probes quoted inline).

## Event facts (sources: refs.md)

- Thu 2026-12-17 **12:00:00 UTC** (FF dateline epoch 1797508800; "2:00pm" GMT label):
  MPC **HOLD 4.00%**, vote triplet actual `4-0-5` = [hike-cut-hold] → **5–4 hold, the
  4 dissenters voted FOR a hike**; FF consensus forecast `5-0-4` = expected a 5-vote
  HIKE majority to 4.25%. Dovish surprise — the ONLY realized expectation gap in the
  H2-2026 G4 window (rate-events.md row 11). Same-day BoE packet: Inflation Letter +
  MPC Votes + MP Summary all stamped 12:00Z.
- Hypotheses under test:
  - **H1** textbook immediate repricing: vol spike + directional drop within minutes
    of T0 (dovish → GBP depreciates).
  - **H2** follow-through: sustained weakness into London close / next Asia session.

## Data & method

- Feed: Weltrade-Demo synthetic `GBPUSD_i` M1, 69,903 rows, span mid-Oct→Dec-24-2026;
  extract `/musiikki/science-extracts/gbpusd-i-m1-ito2006-2026q4.tsv` + manifest
  (volume column denormalized garbage — price-only). Cross-feed probes on the sibling
  `_i` extracts (EURUSD/USDJPY/XAUUSD, same dir).
- Baselines: (a) Thursday same-hour |ln(H/L)| means across the feed's 10 Thursdays;
  (b) daily-range percentile over the 49 Q4 business days; (c) same-day other-feed
  moves for confound separation.

## Findings

### H1 — immediate repricing: ABSENT on this feed

| Metric | Value | Read |
|---|---|---|
| σ(1-min ret) pre [T0−60, T0) vs post [T0, T0+60) | 1.16e-4 vs 1.08e-4, **ratio 0.93** | NO vol spike at announcement |
| Cum log-ret path T−60→T+60 | +1.3 → +1.1 → +2.5e-4 band; T±15 min swings ≤5.8e-4 | flat through the stamp |
| Hour-bucket 12–13Z mean \|ln(H/L)\| | 1.34e-4 vs other-Thursday median 1.28e-4 (**ratio 1.05**; 3/9 Thursdays ≥ event value) | indistinguishable from routine |

The 12:00 announcement left **no measurable mark** on minute granularity — against the
textbook expectation for a 5–4 split surprise versus a priced-in consensus.

### H2 — the day's shape: wide, two-legged, net UP

- Daily frame Dec-17: O=1.27367 H=1.28005 L=1.27140 C=1.27871; range 67.9e-4 =
  **75th percentile** of Q4 days (median 51.8); prev-close→close **+24.4e-4 (UP)**.
  Net direction contradicts naive "dovish → depreciate".
- BUT context: GBPUSD had already fallen **−67.3e-4 on Dec-16** (range 91.2e-4) and
  gapped down overnight into Dec-17 — the surprise landed on an already-depressed base.
- Afternoon: TWO legs down to ≈1.2724 (14:xx hr close) and ≈1.2727 (17:xx hr close)
  with recoveries between; by 22–23Z the pair closed 1.2795, **above the pre-event
  level** (~1.2782-84 at 12–13Z). Evening 17:00–24:00 recovery was BROAD USD softening:
  EURUSD +30.9e-4, XAUUSD +77.6e-4, USDJPY +0.7e-4 over the same hours → not a
  GBP-specific rebound signal.

### Feed-pathology markers (why minute-level causality cannot be claimed)

- The **14:00 bar**: O=1.27811 **H=O (zero upper wick)** L=1.27161 C=1.27237 —
  range 65.0e-4 = **38×** the other-Thursdays' median 14:00-bar range (1.7e-4), with a
  −45.1e-4 single-minute step. Textbook bad-tick/cascade signature on a synthetic feed.
- Whipsaw cluster 14:04–14:13 (±6–8e-4 alternating 1-min steps) right after.
- Midnight-roll artifacts: +11.0e-4 step at 00:10Z Dec-17; Dec-18 first bar at 00:15
  (16-min hole around the rollover; the "−12.1e-4 close→next-bar" figure spans that gap).
- Cross-feed check at 13:45–14:15Z: EURUSD −3.7e-4, XAUUSD +0.2e-4 while GBPUSD
  −36.2e-4 → GBP-only move (not a USD shock); consistent with either an unscheduled
  GBP catalyst OR feed glitch. Local data cannot adjudicate.

### Calendar context (FF-harvested calmeta scan, 26 events dated Dec-17-2026)

- **Nothing scheduled at 14:00Z.** Nearest: US 13:30Z cluster (Philly Fed mfg, Housing
  Starts, Building Permits, Import Prices), ECB Press Conference 13:45Z, US Pending
  Home Sales 15:00Z, UK MPC-member Mann speech 19:00Z.
- Scan completeness caveat: only events whose solo pages exist in the harvest are
  listed; unscheduled speeches/interventions would be invisible here.
- Timestamp discrepancy noted for a later correction pass: FF stamps **EZ Main
  Refinancing Rate at 13:15Z** Dec-17 while rate-events.md row 10 carries 11:45 ⚠ —
  reconcile against the ECB primary page before any minute-precision use of row 10.

## Verdict

**INCONCLUSIVE ON THIS FEED** (README convention: failure-to-detect logged, not
forced). The expected surprise signature (H1) is absent at minute granularity; the
day-wide volatility excess (75th pct) is real but unattributable given (a) the
pathology-grade 14:00 bar, (b) broad same-day confounds (ECB packet 13:15–13:45Z per
FF stamps, US 13:30Z data cluster, evening USD softening), (c) the Dec-16 pre-plunge
altering the baseline, and (d) N=1. Directional hypothesis H2 fails on net terms; the
afternoon weakness exists but reads as feed-noise-dominated chop.

## Recommended next inputs (ranked)

1. **Tick-grade re-test** from S1/Weltrade recordings (`~/OuluLinux/Overlook/tmp/`)
   via OverlookCli/GraphDump verbs — gated on task-44 remnants; would settle the
   14:00-bar question directly (real cascade vs synthetic-quote glitch).
2. **News cross-check** for an unscheduled 14:00Z GBP catalyst (crawl-lane FF forums/
   news bodies when Phase C runs; or targeted fetch).
3. Second broker feed for Dec-17 M1 if obtainable (cross-broker corroboration).
4. ~~Fix rate-events.md row-10 announcement stamp vs FF's 13:15Z (official ECB page).~~
   DONE task 53 (2026-12-29): both ECB PR pages page-read — presser "14:45 CET" verbatim;
   FF's 13:15Z is their slot label (presser−30min), not an official statement time; ledger
   keeps convention-derived 11:45 UTC with documented CEST-season caveat for September.
   See rate-events.md §Sources "Stamp reconciliation".