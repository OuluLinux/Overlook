# Central-bank rate-event inventory (Tier A/B) — G4, window Jul–Dec 2026

Owner task: mgr 17/47. Status: PASS 1 populated 2026-12-28 from official sources
(fetched & read; URLs in §Sources). Window = locally recorded-data era: S1/Weltrade
recordings + recent .hst corpus coverage (Jul 1 – Dec 29 2026, epochs
1782864000–1798502400). Expanded banks / wider windows only on Seppo ruling.

**Headline finding: NO Tier-A (unannounced/unscheduled) rate action exists in the
window per official sources.** All G4 decisions below fall on published meeting
dates (BoJ meeting-hours reference sections verified inside the decision PDFs; FOMC/
ECB/BoE dates are their published calendars). H2 2026 was a synchronized GLOBAL
TIGHTENING phase — 7 hikes across the four banks.

**UPDATE (task 51, 2026-12-28): consensus data ADMITTED — surprise column now ASSESSED
for all 12 rows.** Source = locally harvested ForexFactory event pages (Aria FF-crawl),
normalized into `/home/sblo/ff-crawl/data/calendar-derived/rate-consensus-full.tsv`
(1,242 rows; Fed/ECB/BoE/RBA/BoC/RBNZ back to 2007, BoJ from 2016; per-event
actual/forecast/previous + FF's own `worse` marker). Result: **11 of 12 G4 decisions
had forecast==actual → zero expectation gap**; the ONE genuine surprise candidate in
the window = **BoE 2026-12-17 HOLD (act 4.00%) vs consensus HIKE (fcst 4.25%)** — also
FF's only `worse`-flagged G4 cell. Bonus beyond G4: RBNZ 2026-10-28 dovish surprise
(act 2.75% hold vs fcst 3.00%). Caveats: FF consensus = own aggregated contributor
estimates (opaque methodology, NOT the Reuters/Bloomberg polls academics use); ECB
page tracks the main-refi/MRO leg; ET-labeled times; no revisions. Vote splits remain
useful context but no longer the surprise proxy. Poll-grade provenance still an open
acquisition question (Trading Economics / NY Fed SME / LSEG-Bloomberg ladder).

## 1. Event ledger (chronological)

Times: BoJ exact (documented release times, JST→UTC). Fed/ECB/BoE use each bank's
standard announcement hour, CONVERTED per DST rules — flagged ⚠, verify per event if
a study depends on minute precision.

| # | Bank | Decision datetime (UTC) | Decision | Resulting level | Vote | Tier | Surprise basis | Papers | Local-data verifiability | Priority |
|---|------|------------------------|----------|-----------------|------|------|----------------|-------|--------------------------|----------|
| 1 | Fed | Wed 2026-07-29 18:00 ⚠ | HOLD | 3.50–3.75% | 9–3 (3 dissent FOR +25bp) | B | FF-ASSESSED: fcst=act — hold fully priced; hawkish dissent did NOT move FF consensus | gap (48) | EURUSD_i M1/M15/H1/D1 full; plain EURUSD M1 partial | med |
| 2 | ECB | Thu 2026-09-10 11:45 ⚠(task-53: CEST-season caveat applies — see §Sources stamp reconciliation; do not minute-align September rows on this stamp yet) | **+25bp** (eff. 09-16) | dep 2.50 / MRO 2.65 / MLF 2.90 | n/a | B | FF-ASSESSED: fcst 2.65=act — +25 expected, zero gap | gap (48) | EURUSD_i full set; EURUSD plain partial | HIGH |
| 3 | Fed | Wed 2026-09-16 18:00 ⚠ | **+25bp** | 3.75–4.00% | n/a (statement wording) | B | FF-ASSESSED: fcst 4.00=act — the July dissenters' move was ALREADY priced by consensus | gap (48) | EURUSD_i full; GBPUSD_i full; XAUUSD_i full | HIGH |
| 4 | BoE | Thu 2026-09-17 12:00 | HOLD | 3.75% | 6–3 (3 FOR +25bp) | B | FF-ASSESSED: fcst=act — hold expected despite 6–3 split | gap (48) | GBPUSD_i full; GBPUSD plain M1/M15/H1/H4/D1 | med |
| 5 | BoJ | Fri 2026-09-18 02:54 | **+25bp** (eff. 09-24) | call ~1.25% | 7–2 (Asada, Sato for hold) | B | FF-ASSESSED: fcst <1.25%=act — hike expected; dove dissents don't shift consensus | gap (48) | USDJPY_i full set; USDJPY plain partial | HIGH |
| 6 | BoJ | Fri 2026-10-30 ~03:0x ⚠(release time TBC) | HOLD + **ETF-pace change** | call ~1.25%; ETF sales ~¥860bn/yr from Jan 2027 (unanimous) | 8–1 (Takata FOR 1.5%) | B (+BS action) | FF-ASSESSED: fcst <1.25%=act — hold expected; the ETF-pace change was the non-rate surprise element | gap (48) | USDJPY_i full set | low-med |
| 7 | Fed | Wed 2026-10-28 18:00 ⚠ | HOLD | 3.75–4.00% | 2 dissent FOR +25bp (Cook, Hammack) | B | FF-ASSESSED: fcst=act — hold priced despite Cook/Hammack dissents | gap (48) | EURUSD_i full; XAUUSD_i full | med |
| 8 | BoE | Thu 2026-11-05 12:00 | **+25bp** | 4.00% | 8–1 (1 FOR +50bp) | B | FF-ASSESSED: fcst 4.00=act — FIRST hike in 3+ years was fully priced (media-snippet claim corroborated as EXPECTED, not surprising) | gap (48) | GBPUSD_i full; GBPUSD plain usable | **HIGHEST** |
| 9 | Fed | Wed 2026-12-09 19:00 ⚠ | **+25bp** | 4.00–4.25% | n/a | B | FF-ASSESSED: fcst=act — year-end hike priced | gap (48) | EURUSD_i full; XAUUSD_i full | HIGH |
| 10 | ECB | Thu 2026-12-17 11:45 ⚠(task-53: presser 14:45 CET CONFIRMED page-read; statement minute stays convention-derived — see §Sources) | **+25bp** (eff. 12-23) | dep 2.75 / MRO 2.90 / MLF 3.15 | n/a | B | FF-ASSESSED: fcst 2.90=act — **corroborates the 73/73 poll snippet from a second independent source** → NOT surprising, confirmed | gap (48) | EURUSD_i full set | med |
| 11 | BoE | Thu 2026-12-17 12:00 | HOLD | 4.00% | **5–4 HOLD — dissent direction CONFIRMED: the 4 dissenters voted FOR a hike.** FF MPC triplet decoded [hike-cut-hold] (evidence: ff-crawl lane, VOTES-SEMANTICS.md): actual `4-0-5` vs forecast `5-0-4` (consensus expected a 5-vote hike majority); triplets count by action, not magnitude — so Nov-5's 8-for-+25 + 1-for-+50 appears there as `9-0-0`, consistent with row 8 | B | **EXPECTATION GAP — the window's ONLY surprise: act HOLD 4.00% vs FF fcst HIKE 4.25%; dovish, FF 'worse'-flagged** | gap (48) | GBPUSD_i full | **HIGH — new top event-study target** |
| 12 | BoJ | Fri 2026-12-18 02:53 | **+25bp** (eff. 12-21) | call ~1.5% | 7–2 (Asada, Sato for hold) | B | FF-ASSESSED: fcst <1.50%=act — hike expected; same two dove dissents again | gap (48) | USDJPY_i full set | HIGH |

Not enumerated: scheduled-but-held meetings without decision drama (ECB/BoE/Fed
inter-meeting dates) — ECB press index returned 403; fill during task 48 if a study
needs the full control set. BoE had NO Aug/Oct 2026 meetings (search-confirmed
absence). BoJ June-16 guideline change (to ~1.0%, 7–1) predates the window; listed
here only because it sets the prior level for row-adjacent context.

Macro context relevant to every row (from BOJ Sep-18 document, read in full): Middle
East situation pushing crude prices up, AI-related demand expansion, JPY depreciation
— i.e., supply-shock-driven tightening everywhere. Event studies must control for
oil/AI-news confounds on these dates.

## 2. Local-data verifiability map (EventDump scan, 2026-12-28, rows in window)

Corpus root: live Wine-prefix history tree (/musiikki/wine-mt4-20261228/prefix/.../history).

| Feed family | M1 | M15 | H1 | H4 | D1 | Notes |
|-------------|----|----|----|----|----|-------|
| EURUSD_i / GBPUSD_i / USDJPY_i / XAUUSD_i | ~69.4–69.9k rows | ~11.3–11.9k | ~2.8–3.0k | (no file match) | 124 each | ~~near-complete H2-2026~~ **CORRECTED (task 49, 2026-12-28)**: M1 spans only **mid-Oct→Dec 24 2026**; M15 from Jan 26 2026; H1 from Mar 14 2025; D1 from Sep 14 2020 (EURUSD_i: 1627 rows total). Still primary study feeds — but minute-level claims hold for Q4-2026 only. Volume column denormalized garbage in all 2026 files (re-confirmed task 49). |
| EURUSD (plain) | 28,743 (2 srcs, deduped) | — | 2,144 | 0 in window | — | partial M1; H4 file exists but empty in window |
| GBPUSD (plain) | 8,611 | 11,869 | 2,968 | 743 (2 srcs) | 124 | usable |
| USDJPY (plain) | 12,043 (2 srcs) | — | 3,062 | 0 in window | 124 | partial M1 |
| XAUUSD (plain) | file matches, 0 rows in window | — | — | — | — | gold only via _i feed |
| S1/Weltrade tick-grade recordings (~/OuluLinux/Overlook/tmp/: subm1, l1wire, v2rt) | tick/S1..S30 stores | | | | | EURUSD-family, Jul–Dec 2026; Overlook store format — toolchain = OverlookCli/GraphDump verbs, NOT EventDump |

Caveats carried from pilot: broker-feed provenance (`_i` = Weltrade synthetic/index
feeds); volume-column integrity UNVERIFIED for 2026 files (Jan-2015 D1 volumes were
denormalized garbage — re-check per extract before using volume in any statistic);
D1 124-row series ≈ every trading day of the half-year (complete business-day
coverage). ERR cells above = no .hst file with that sym/tf in the corpus (probe
exit), not parse failures.

## 3. Priority shortlist (REVISED task 51, 2026-12-28: consensus data admitted —
ranked by REALIZED expectation gap, then structural interest)

1. **BoE 2026-12-17** — the window's ONLY expectation gap: HOLD 4.00% vs FF consensus
   HIKE 4.25%, dovish surprise, FF 'worse'-flagged; GBPUSD_i full Q4 feed + plain
   GBPUSD M1/M15/H1/H4/D1 available for the event-window study. TOP TARGET.
2. **BoE 2026-11-05** — first hike in 3+ years but FULLY PRICED (fcst=act): demoted
   from former #1; still useful as a priced-hike CONTRAST case against row 1.
3. **Fed 2026-09-16** — hike immediately following the 9–3 July hold whose three
   dissenters wanted exactly this move; consensus had it priced; cross-feed evidence
   (EURUSD_i, XAUUSD_i) but NOTE: intraday _i coverage starts mid-Oct → only D1/M15-era
   bars for this date.
4. **BoJ 2026-09-18 + 2026-12-18** — two 7–2 hikes with the SAME two doves dissenting,
   both consensus-priced; same D1-only caveat for Sep; USDJPY_i M1 covers Dec-18.
5. **Fed 2026-12-09** — year-end hike completing 3.50→4.25 within five months, priced.

Consensus source for all rows = FF derived store (§Sources); the former "gating input"
block is RESOLVED for flag purposes; poll-grade provenance remains an open acquisition
question (see header UPDATE caveats).

## Sources (fetched & read 2026-12-28)

- FOMC calendar: https://www.federalreserve.gov/monetarypolicy/fomccalendars.htm
- FOMC statements: federalreserve.gov/newsevents/pressreleases/ monetary20260729a.htm,
  monetary20260916a.htm, monetary20261028a.htm, monetary20261209a.htm
- ECB key-rates table: ecb.europa.eu/stats/policy_and_exchange_rates/key_ecb_interest_rates/html/index.en.html
- ECB PR URLs — **page-read 2026-12-29 (task 53)**: ecb.europa.eu/press/pr/date/2026/html/
  ecb.mp260910~314e508016.en.html, ecb.mp261217~97b834c192.en.html. Both quote verbatim
  "press conference starting at **14:45 CET** today" (the ONLY clock-time line on either
  page; statement minute NOT printed). Rates/effective dates confirmed: Sep-10 → dep
  2.50/MRO 2.65/MLF 2.90 eff. 16-09; Dec-17 → dep 2.75/MRO 2.90/MLF 3.15 eff. 23-12.
  **Stamp reconciliation (task 53):** FF's EZ dateline 13:15Z (= their own slot label,
  identical for Dec-17 and the Feb-2027 upcoming, sitting 30 min before FF's press-conf
  stamp 13:45Z which matches "14:45 CET" literally) is NOT an official statement time —
  do not use FF datelines for ECB minute-alignment. The ledger's uniform 11:45 UTC stays
  convention-derived (≈ presser−2h under the CET-fixed reading); residual ±ambiguity:
  the Sep page prints "14:45 CET" during CEST season, so if ECB meant local time the
  September presser/statement shift −1h. Q4-only minute work unaffected (Dec = CET).
- BoE: bankofengland.co.uk/monetary-policy , .../monetary-policy/upcoming-mpc-dates
- BoJ statements index: boj.or.jp/en/mopo/mpmdeci/state_2026/index.htm ; meeting
  schedule: boj.or.jp/en/mopo/mpmsche_minu/index.htm ; decision PDFs fetched:
  k260731a.pdf, k260918a.pdf (re-read locally incl. meeting-hours reference),
  k261030a.pdf, k261218a.pdf, k260616a.pdf
- Media SNIPPETS ONLY (not read in full — do not cite in publications until confirmed):
  Guardian/CNBC BoE Nov-5 & Sep-17 items, Reuters poll 73/73 (Yahoo mirror), bcis 5–4
  vote, Euronews/CNBC ECB "third hike of 2026", pfxhub ECB Sep item.
- **FF consensus (task 51, parsed & verified locally 2026-12-28):** derived store
  `/home/sblo/ff-crawl/data/calendar-derived/rate-consensus-full.tsv` (+ README with
  slug map, depth stats, caveats; parser `ff_rate_deep_parse.py` rerunnable) from the
  Aria FF-crawl harvest (`data/calendar-meta/*.raw` + `raw-history/<slug>-i*.json`);
  underlying pages = forexfactory.com calendar solo pages for Fed funds / EZ main-refi /
  UK official bank rate / BoJ policy rate / RBA cash / BoC overnight / RBNZ OCR.
  Cross-checked 2026-12-28 against the crawl lane's independent mirror
  `rate-decisions-final.tsv` (same dir): zero discrepancies on any G4 row incl. the
  BoE Dec-17 gap; MPC-votes triplets rebuilt there in `rate-votes.tsv` (201 meetings,
  full Actual/Forecast/Previous columns, per-row provenance). Triplet semantics decoded
  by the crawl lane from local data alone (98/98 majority-rule check): slots =
  [HIKE votes]-[CUT votes]-[HOLD votes], counting by action not magnitude; evidence
  writeup `/home/sblo/ff-crawl/data/calendar-derived/VOTES-SEMANTICS.md`. Known data
  quirks there: 18 rows sum to 8 (vacant-seat clusters May–Sep 2017 + Aug–Sep 2021),
  two empty Forecast cells for Mar-2020 emergency meetings. Crawl-lane accumulators
  (`deeprate-harvest.py`, `finalize-rate-store.py`; idempotent/resumable) rerun after
  each meeting cycle keep both stores current. "Dec-17" in crawl-lane files = Dec 2026.

Convention reminder (science/README.md): only retrieved-and-read sources become refs;
snippet-level facts above stay quarantined here until task 48 promotes them. Task-51
note: the Reuters 73/73 snippet is now INDEPENDENTLY corroborated by the FF consensus
row for ECB Dec-17 — treat the ECB-Dec "not surprising" claim as double-sourced, still
not publication-grade until a poll primary is read.

## 4. Literature status (task 48 update, 2026-12-28)

Papers column resolved by pass 1: cross-study survey now lives in
`_inventory/literature-rate-surprises.md` (method lineage Kuttner→GSS→Nakamura-Steinsson
+ SOFR-futures construction FEDS 2024-034; per-bank clusters incl. EA-EMPD (ECB),
UKMPD/Braun-Miranda-Agrippino-Saha (BoE), BOJ RP 2024-E-23 Ikkatai-Kawamoto-Sakura;
equity/political-context anchors Knox-Vissing-Jorgensen FEDS 2026-023, Drechsel NBER
w32461). SNB-study-specific refs populated in
`snb-20150115-chf-decoupling/refs.md`. Expectations-data map (USMPD/FRBSF, Dataverse
updates, mpshock R package) in §4 of the survey; **consensus-poll source RESOLVED for
flag purposes by task 51** — FF derived store now feeds the surprise column (see header
UPDATE); poll-grade provenance (Reuters/Bloomberg-lineage polls: Trading Economics /
NY Fed SME / LSEG ladder) remains the open acquisition question. Local fallback
candidate (self-computed HF surprises from `_i` M1 bars around announcement stamps)
awaits Seppo ruling.