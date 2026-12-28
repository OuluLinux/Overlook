# Verification — Ito & Hashimoto (2006, NBER w12413) vs local Weltrade `_i` M1 bars

Owner task: mgr OuluLinux/Overlook 17/49. Executed 2026-12-28. Format per science/README.md:
one row per claim; verdict ∈ PASS / FAIL / UNVERIFIABLE-HERE (+ PARTIAL/SPLIT where a
claim resolves differently across the paper's own two pairs — flagged explicitly).

## Data & method

- **Feeds:** Weltrade-Demo synthetic `_i` M1 `.hst` series, extracted with `src/EventDump`
  (`/tmp/eventdump`, built from Overlook repo): SYM=`EURUSD_i|USDJPY_i|GBPUSD_i|XAUUSD_i`,
  TFRANGE=`m1`, wide probe window [1600000000,1798700000]. True spans & row counts in
  manifests below. EURUSD/USDJPY = the paper's own pairs (primary); GBPUSD/XAUUSD =
  robustness cross-checks only.
- **Extracts + provenance** (large data stays outside the repo):
  - `/musiikki/science-extracts/{eurusd,usdjpy,gbpusd,xauusd}-i-m1-ito2006-2026q4.tsv`
    + one `.manifest.txt` each (per-source .hst path, epoch coverage, rows, volume-integrity note).
  - EURUSD_i: 69,891 rows, 1792194900..1798156080 (2026-10-16T23:55Z..2026-12-24T23:48Z)
  - USDJPY_i: 69,889 rows, 1792380180..1798156140 (2026-10-19T03:23Z..2026-12-24T23:49Z)
  - GBPUSD_i: 69,903 rows · XAUUSD_i: 69,419 rows (same Q4-2026 span family)
  - Weekday sanity: zero weekend bars; Mon–Thu ≈14k minute-returns each, Fri ≈12.8–14.4k.
- **Metrics** (script kept at `/musiikki/science-extracts/ito2006-2026q4-analysis.py`;
  rerun `python3 ito2006-2026q4-analysis.py` for all tables quoted here):
  - `cc_std(h)` = std-dev of 1-min close-to-close log returns per UTC hour bucket.
  - `hl_MAD(h)` = mean |ln(high/low)| per M1 bar per UTC hour (range-based activity proxy).
  - Friday contrast: mean |r| over Fri hours {19,20,21} UTC vs Mon–Thu same hours,
    ratio with day-pooled bootstrap 95% CI (2000 reps, seed 49).
- **Session windows used** (DST caveats in §Caveats): Tokyo ≈ 00–08 UTC (JST fixed);
  London ≈ 07/08–16 UTC (BST→GMT switch Oct 25); NY ≈ 12/13–21/22 UTC (EDT→EST Nov 1).

## Hourly volatility curves (cc_std ×1e-4, per UTC hour)

| h | EURUSD | USDJPY | GBPUSD | XAUUSD |
|---|--------|--------|--------|--------|
| 00 | 0.88 | 0.89 | 1.41 | 2.19* |
| 03 | 0.85 | 1.14 | 0.77 | 6.13 |
| 05 | 0.61 | 0.86 | 0.57 | 3.80 |
| 06 | **0.55** | **0.77** | **0.52** | **2.84** |
| 08 | 0.72 | 0.93 | 0.71 | 3.74 |
| 10 | 1.20 | 1.07 | 1.13 | 3.63 |
| 13 | 0.85 | 0.78 | 0.89 | 2.80 |
| 15 | **1.62** | **1.35** | **1.46** | 6.71 |
| 17 | 1.39 | 1.20 | 1.38 | 5.54 |
| 19 | 0.84 | 0.84 | 0.85 | 3.52 |
| 21 | 0.95 | 0.82 | 0.95 | 4.42 |
| 23 | 0.51 | 0.55 | 0.63 | 2.60 |

(*hour-00 XAUUSD n=294 — partial-day bucket; full table incl. hl_MAD in script output.)
hl_MAD curves track cc_std hour-for-hour (rank correlation visually ~1) — conclusions do
not hinge on estimator choice.

## Claims under test (abstract-level, verbatim quotes in refs.md)

| # | Claim (abstract quote) | Measured statistic | Verdict | Notes / data citation |
|---|------------------------|--------------------|---------|----------------------|
| 1a | "The U-shape of intra-day activities … and return volatility is confirmed for Tokyo and London participants" | Cross-session curve: Asian lull trough 05–07 UTC (EURUSD 0.55e-4 = 1.6× below midnight), ramp 08–09 UTC (London open), overlap peak cluster 14–17 UTC (EURUSD max 1.62e-4 @15) | **PARTIAL PASS** | Between-session structure replicates strongly on both primary pairs + checks. BUT the within-Tokyo "U" is not clean: the trough sits at Tokyo *close*-side (06 UTC ≈ 15:00 JST) rather than mid-session, and the right arm merges into the London-open ramp. Session-participation elevation (Tokyo-hours > inter-session lull) holds: EURUSD 0.88e-4@00 vs 0.55e-4@06; USDJPY 1.22e-4@02 vs 0.77e-4@06. Extract manifests above. |
| 1b | "… but not for New York participants" | Post-overlap decay: EURUSD 1.62→0.84e-4 from h15→h19 monotone-ish; no terminal-hour rise at 21–22 (EURUSD 0.95/0.68, USDJPY 0.82/0.70) | **PASS** | No NY end-of-day U in any of the four feeds; volatility bleeds away after the London/NY overlap instead of rebounding. Same manifests. |
| 2 | "Activities and volatility do not increase toward the end of business hours in the New York market, even on Fridays" | Fri-vs-MonThu mean-\|r\| ratio, hours 19–21 UTC (inside both EDT & EST NY sessions): EURUSD **0.882** [0.834,0.932]; GBPUSD **0.860** [0.813,0.906]; USDJPY **1.089** [1.021,1.159]; XAUUSD **1.089** [1.028,1.155] | **SPLIT → overall FAIL-as-universal** | Replicates direction for EUR/GBP (Friday late-NY is *quieter*, CIs entirely <1) but reverses for USDJPY/XAUUSD (CIs entirely >1). USDJPY decomposition shows this is NOT one outlier day: Oct-23→Nov-20 Fridays run 1.13–1.68× pooled-Friday mean while Nov-27→Dec-18 Fridays run 0.40–0.68× — a regime/time-trend inside our 10-week window (9 Fridays). Paper's claim was established on ~multi-year ECN data; ours cannot adjudicate era/pair generality. |
| 3 | "high positive correlation between volatility and activities and a negative correlation between volatility and the bid-ask spread" | Activities proxy unavailable: 2026 Weltrade-Demo `.hst` volume column carries denormalized-garbage values (~1e-322 magnitude — same defect as Jan-2015 D1, noted in every manifest); spreads absent from bar format entirely | **UNVERIFIABLE-HERE** | Would require tick-grade stores (`~/OuluLinux/Overlook/tmp/` subm1/l1wire/v2rt S1 recordings) via OverlookCli/GraphDump verbs — gated on task-44 remnants; out of scope this pass. |
| 4 | "negative correlation … between the number of deals and the width of bid-ask spread during business hours" | Same blockers as #3 (no deal counts, no spreads in `.hst`) | **UNVERIFIABLE-HERE** | Same route as #3. |

## Caveats

1. **Window**: Q4-2026 only (~10 weeks, 9–10 Fridays) vs the paper's longer ECN sample —
   hourly buckets hold ~2.8–3k minutes each, adequate for std estimates but Friday CIs are
   wide by construction; regime drift (claim 2) may be an artifact of window length.
2. **Feed provenance**: Weltrade synthetic/index feed, broker-side aggregation — not
   Dealing-2000-2 firm quotes. Bar gaps/rolls can inflate specific hours (GBPUSD's
   0.000141 spike at 00 UTC smells like daily-roll spread widening, not Tokyo activity).
3. **DST straddle**: EU switched Oct 25, US Nov 1 inside our window — session boundaries
   shift 1h mid-sample; hour-bucket analysis is DST-agnostic by design, session-window
   language inherits ±1h slop.
4. **Abstract-only claims**: PDF body 403-blocked (refs.md) — figure-level replication
   (exact hourly profiles, deal-count distributions) not attempted; if Seppo wants
   depth, obtain the JAPIE 20(4) article or a reachable mirror first.
5. Volume-integrity defect independently re-confirms the Jan-2015 finding: treat ALL
   2026 Weltrade-Demo `.hst` volume columns as unusable until a clean feed exists.

## Headline

On our own recorded bars, the *shape* of Ito-Hashimoto's intraday FX volatility clock
(represents itself clearly: Asian lull → London ramp → overlap peak → NY decay, no NY
terminal rebound) survives translation to a 2026 synthetic broker feed, but the
Friday-specific null ("no end-of-Friday rise") is **pair-dependent** here — supporting
for EUR/GBP, contradicting for JPY/GOLD — and the activity/spread correlations are simply
not testable without tick-grade data. Failure-to-replicate on claim 2 is logged as a
finding, not a defeat (README convention).