# Central-bank rate-event inventory (Tier A/B) — G4, window Jul–Dec 2026

Owner task: mgr 17/47. Status: PASS 1 populated 2026-12-28 from official sources
(fetched & read; URLs in §Sources). Window = locally recorded-data era: S1/Weltrade
recordings + recent .hst corpus coverage (Jul 1 – Dec 29 2026, epochs
1782864000–1798502400). Expanded banks / wider windows only on Seppo ruling.

**Headline finding: NO Tier-A (unannounced/unscheduled) rate action exists in the
window per official sources.** All G4 decisions below fall on published meeting
dates (BoJ meeting-hours reference sections verified inside the decision PDFs; FOMC/
ECB/BoE dates are their published calendars). H2 2026 was a synchronized GLOBAL
TIGHTENING phase — 7 hikes across the four banks — which makes expectation-vs-actual
surprise analysis the pivotal question, and that needs an expectations source (task
48 adjacency). Only one row carries direct poll evidence (ECB Dec: 73/73 economists
expected the hike → NOT surprising; media-snippet level, confirm against primary).

Vote splits are the best local proxy for surprise-proximity until consensus data is
admitted; the priority shortlist (§3) ranks on that.

## 1. Event ledger (chronological)

Times: BoJ exact (documented release times, JST→UTC). Fed/ECB/BoE use each bank's
standard announcement hour, CONVERTED per DST rules — flagged ⚠, verify per event if
a study depends on minute precision.

| # | Bank | Decision datetime (UTC) | Decision | Resulting level | Vote | Tier | Surprise basis | Papers | Local-data verifiability | Priority |
|---|------|------------------------|----------|-----------------|------|------|----------------|-------|--------------------------|----------|
| 1 | Fed | Wed 2026-07-29 18:00 ⚠ | HOLD | 3.50–3.75% | 9–3 (3 dissent FOR +25bp) | B | unassessed — hawkish dissent prefigures Sep hike | gap (48) | EURUSD_i M1/M15/H1/D1 full; plain EURUSD M1 partial | med |
| 2 | ECB | Thu 2026-09-10 11:45 ⚠ | **+25bp** (eff. 09-16) | dep 2.50 / MRO 2.65 / MLF 2.90 | n/a | B | unassessed | gap (48) | EURUSD_i full set; EURUSD plain partial | HIGH |
| 3 | Fed | Wed 2026-09-16 18:00 ⚠ | **+25bp** | 3.75–4.00% | n/a (statement wording) | B | unassessed — follows 9–3 hawkish-dissent hold | gap (48) | EURUSD_i full; GBPUSD_i full; XAUUSD_i full | HIGH |
| 4 | BoE | Thu 2026-09-17 12:00 | HOLD | 3.75% | 6–3 (3 FOR +25bp) | B | unassessed — split precedes Nov hike | gap (48) | GBPUSD_i full; GBPUSD plain M1/M15/H1/H4/D1 | med |
| 5 | BoJ | Fri 2026-09-18 02:54 | **+25bp** (eff. 09-24) | call ~1.25% | 7–2 (Asada, Sato for hold) | B | unassessed — two doves dissenting | gap (48) | USDJPY_i full set; USDJPY plain partial | HIGH |
| 6 | BoJ | Fri 2026-10-30 ~03:0x ⚠(release time TBC) | HOLD + **ETF-pace change** | call ~1.25%; ETF sales ~¥860bn/yr from Jan 2027 (unanimous) | 8–1 (Takata FOR 1.5%) | B (+BS action) | balance-sheet action, not rate | gap (48) | USDJPY_i full set | low-med |
| 7 | Fed | Wed 2026-10-28 18:00 ⚠ | HOLD | 3.75–4.00% | 2 dissent FOR +25bp (Cook, Hammack) | B | unassessed | gap (48) | EURUSD_i full; XAUUSD_i full | med |
| 8 | BoE | Thu 2026-11-05 12:00 | **+25bp** | 4.00% | 8–1 (1 FOR +50bp) | B | unassessed — media: FIRST hike since Aug 2023 (snippet-level, confirm) | gap (48) | GBPUSD_i full; GBPUSD plain usable | **HIGHEST** |
| 9 | Fed | Wed 2026-12-09 19:00 ⚠ | **+25bp** | 4.00–4.25% | n/a | B | unassessed | gap (48) | EURUSD_i full; XAUUSD_i full | HIGH |
| 10 | ECB | Thu 2026-12-17 11:45 ⚠ | **+25bp** (eff. 12-23) | dep 2.75 / MRO 2.90 / MLF 3.15 | n/a | B | **poll-evidenced: 73/73 expected → NOT surprising** (media snippet; confirm) | gap (48) | EURUSD_i full set | med |
| 11 | BoE | Thu 2026-12-17 12:00 | HOLD | 4.00% | 5–4 (dissent direction unconfirmed — snippet-level) | B | unassessed | gap (48) | GBPUSD_i full | med |
| 12 | BoJ | Fri 2026-12-18 02:53 | **+25bp** (eff. 12-21) | call ~1.5% | 7–2 (Asada, Sato for hold) | B | unassessed — same two doves again | gap (48) | USDJPY_i full set | HIGH |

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

## 3. Priority shortlist (Seppo order: unexpected-first; no Tier A found, so ranked
by surprise-proximity proxies)

1. **BoE 2026-11-05** — first hike in 3+ years (media-snippet claim to confirm), came
   one month after a 6–3 HOLD with three hikers dissenting; GBPUSD_i M1 available.
2. **Fed 2026-09-16** — hike immediately following the 9–3 July hold whose three
   dissenters wanted exactly this move; cross-feed evidence (EURUSD_i, XAUUSD_i).
3. **BoJ 2026-09-18 + 2026-12-18** — two 7–2 hikes with the SAME two doves dissenting;
   sustained normalization away from the zero-rate era; USDJPY_i M1.
4. **Fed 2026-12-09** — year-end hike completing 3.50→4.25 within five months.

Expectations/consensus data for rows 1–4 = the gating input for any Tier-A upgrade;
routed to task 48 (literature search) + a possible expectations-source task on ruling.

## Sources (fetched & read 2026-12-28)

- FOMC calendar: https://www.federalreserve.gov/monetarypolicy/fomccalendars.htm
- FOMC statements: federalreserve.gov/newsevents/pressreleases/ monetary20260729a.htm,
  monetary20260916a.htm, monetary20261028a.htm, monetary20261209a.htm
- ECB key-rates table: ecb.europa.eu/stats/policy_and_exchange_rates/key_ecb_interest_rates/html/index.en.html
- ECB PR URLs (from search results; bodies not yet read): ecb.europa.eu/press/pr/date/2026/html/
  ecb.mp260910~314e508016.en.html , ecb.mp261217~97b834c192.en.html
- BoE: bankofengland.co.uk/monetary-policy , .../monetary-policy/upcoming-mpc-dates
- BoJ statements index: boj.or.jp/en/mopo/mpmdeci/state_2026/index.htm ; meeting
  schedule: boj.or.jp/en/mopo/mpmsche_minu/index.htm ; decision PDFs fetched:
  k260731a.pdf, k260918a.pdf (re-read locally incl. meeting-hours reference),
  k261030a.pdf, k261218a.pdf, k260616a.pdf
- Media SNIPPETS ONLY (not read in full — do not cite in publications until confirmed):
  Guardian/CNBC BoE Nov-5 & Sep-17 items, Reuters poll 73/73 (Yahoo mirror), bcis 5–4
  vote, Euronews/CNBC ECB "third hike of 2026", pfxhub ECB Sep item.

Convention reminder (science/README.md): only retrieved-and-read sources become refs;
snippet-level facts above stay quarantined here until task 48 promotes them.

## 4. Literature status (task 48 update, 2026-12-28)

Papers column resolved by pass 1: cross-study survey now lives in
`_inventory/literature-rate-surprises.md` (method lineage Kuttner→GSS→Nakamura-Steinsson
+ SOFR-futures construction FEDS 2024-034; per-bank clusters incl. EA-EMPD (ECB),
UKMPD/Braun-Miranda-Agrippino-Saha (BoE), BOJ RP 2024-E-23 Ikkatai-Kawamoto-Sakura;
equity/political-context anchors Knox-Vissing-Jorgensen FEDS 2026-023, Drechsel NBER
w32461). SNB-study-specific refs populated in
`snb-20150115-chf-decoupling/refs.md`. Expectations-data map (USMPD/FRBSF, Dataverse
updates, mpshock R package) in §4 of the survey; **consensus-poll source still an open
gap** blocking true Tier-A flags. Local fallback candidate (self-computed HF surprises
from `_i` M1 bars around announcement stamps) awaits Seppo ruling.