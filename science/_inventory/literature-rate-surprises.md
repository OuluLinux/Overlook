# Literature inventory — central-bank rate announcements & surprises (cross-study)

Owner task: mgr 17/48. Pass 1 populated 2026-12-28 via active web search (official
pages, RePEc/EconPapers records, publisher PDF first pages, GitHub READMEs fetched &
read). Feeds the Papers column of `_inventory/rate-events.md` and any future study
slug. Same convention as science/README.md: entries below were retrieved-and-read at
the stated level; anything shorter-lived sits in §5 leads-quarantine. Verification
levels: **page-read** = publisher/repository page fetched; **search-page** = full
bibliographic record read on a fetched search-results page.

## 1. Method lineage (high-frequency identification of policy surprises)

- **Kuttner, Kenneth N (2001).** "Monetary Policy Surprises and Interest Rates: Evidence
  from the Fed Funds Futures Market." *Journal of Monetary Economics* 47(3): 523–544.
  WP version: NY Fed Staff Report No. 99. [search-page; URLs incl.
  newyorkfed.org/research/staff_reports/sr99.html]
  The canonical ±30-min fed-funds-futures surprise window — baseline methodology every
  G4 row in rate-events.md would be measured against.
- **Gürkaynak, Sack & Swenson (2005).** *International Journal of Central Banking* 1:
  55–93 — two-factor (target + path) decomposition. Title NOT captured in any fetched
  record → §5 lead only; cited here second-hand via the Springer item below. Do not
  promote without page-read.
- **Nakamura, Emi & Steinsson, Jón (2018).** "High Frequency Identification of Monetary
  Non-Neutrality." *Quarterly Journal of Economics* 133(3): 1283–1330. NBER w19260.
  [search-page: econpapers RePEc:oup:qjecon:v:133:y:2018:i:3:p:1283-1330 + nber.org/papers/w19260]
  Collapses the two-factor design into ONE policy-news shock (first PC of five rate
  futures, 30-min window); scale = 100bp per 1yr-Treasury effect. Modern default for
  path-aware surprises.
- **"Constructing high-frequency monetary policy surprises from SOFR futures"** — FEDS
  Discussion Paper 2024-034, Federal Reserve Board. [search-page: title+URL verified on
  fetched results page; authors NOT captured → §5]
  Critical for H2-2026 rows: post-ZIRP-era surprise construction must use SOFR futures
  (fed funds futures thin/absent as benchmark); the paper contrasts GSS vs NS designs.

## 2. Bank-specific announcement-effect clusters

### ECB
- **Conrad, Christian & Lamla, Michael J (2010).** "The High-Frequency Response of the
  EUR-USD Exchange Rate to ECB Communication." *Journal of Money, Credit and Banking*
  42(7): 1391–1417. DOI 10.1111/j.1538-4616.2010.00346.x.
  [page-read: ideas.repec.org/a/wly/jmoncb/v42y2010i7p1391-1417.html]
  Content-analysis indicators from the Governing-Council press conference; price-stability
  communication moves EUR on impact; activity/M3 talk does not. Template for decomposing
  our ECB Sep-10/Dec-17 rows into statement-vs-QA components.
- **"Monetary transmission with frequent policy events"** — *Journal of Monetary Economics*
  2026 (PII S0304393226001017); introduces the **Euro Area Extended Monetary Policy
  Event-Study Database (EA-EMPD)**: intraday changes around ECB announcements across a
  broad asset cross-section. [search-page: abstract snippet on fetched results page;
  authors NOT captured → §5] Most directly reusable ECB event database found.
- **ECB WP No. 167**, "Identifying the effects of monetary policy shocks on exchange rates
  …" (eurodollar-contract FOMC-day surprises in an international VAR). [search-page:
  ecb.europa.eu/pub/pdf/scpwps/ecbwp167.pdf surfaced; body/authors not read → §5]
  Cross-spillover design (US surprises → EUR-area variables) relevant to synchronized
  tightening rows.
- CEPR VoxEU column "The Euro Area Monetary Policy Event-Study Database"
  (cepr.org/voxeu/columns/euro-area-monetary-policy-event-study-database) — data-access
  pointer for EA-MPED. [search-page]

### Bank of England
- **UKMPD — Braun, Miranda-Agrippino & Saha (2023).** "Measuring monetary policy in the
  UK: The UK Monetary Policy Event-Study Database." BoE Staff Working Paper No. 1050.
  [RePEc handle boeewp/1050 + bankofengland.co.uk WP page surfaced; author attribution
  via charlescoverdale.github.io/mpshock reference page — MEDIUM confidence, confirm on
  page-read before citing.] GSS-style three-factor rotation of HF surprises in OIS,
  gilts, short-stirling futures, FTSE 100 around MPC announcements + MPR pressers;
  monthly series, no-announcement months coded zero. Direct hit for the BoE Nov-5 row
  (check coverage end-date — WP is 2023-vintage).
- **Cesa-Bianchi, Thwaites & Vicondoa (2020).** "Monetary policy transmission in the
  United Kingdom: A high frequency identification approach." *European Economic Review*
  (PII S0014292120300076). First UK HF surprise series (3-month sterling interbank tight
  window, Kuttner-style), Stock-Watson/Mertens-Ravn transmission. [search-page: authors
  from coverdale reference-page title; venue inferred from PII prefix — confirm]
- `mpshock` R package (CRAN; rdrr.io/cran/mpshock) bundles ukmpd + related UK/GS-style
  shock series programmatically — practical ingestion route for verification work.

### Bank of Japan
- **Ikkatai, Kota; Kawamoto, Takuji; Sakura, Kenichi (2024).** "Japan's Unconventional
  Monetary Policy and the Exchange Rate Dynamics." BOJ Research and Policy Review / WP
  Series 2024-E-23 (20 Dec 2024). [page-read: boj.or.jp/en/research/wps_rev/wps_2024/wp24e23.htm]
  USD/JPY responses over 25 years: non-interest-rate-differential channels (future FX
  expectations) dominate conventional rate-differential channel; state-dependent on
  global financial conditions. Directly relevant to BoJ Sep-18/Dec-18 hike rows in a
  depreciating-yen regime.
- **Nakamura & Sudo (2023).** "Assessing monetary policy surprises in Japan by high
  frequency identification." *Japan and the World Economy* (PII S0889158323000552).
  [search-page: authors via Semantic Scholar slug; abstract gist = HFI review of STIR-based
  BOJ surprises] Method reference for JPY-market surprise measurement.
- **"High-frequency identification of monetary policy shocks in Japan"** — Springer
  (link.springer.com/article/10.1007/s42973-021-00110-x): GSS-strategy event study on
  Japanese rate futures during the unconventional period. Authors/journal NOT captured
  → §5.
- **IMF WP (2025-11-06 listing):** "Macroeconomic effects and spillovers from Bank of
  Japan unconventional monetary policy" — HF FG/LSAP shocks, spillovers to international
  sovereign yields; journal version in *Journal of International Money and Finance* (PII
  S0261560626001865). imf.org page returned 403; authors NOT captured → §5.

## 3. Equity / futures spillovers & political context (Seppo emphasis areas)

- **Knox, Benjamin & Vissing-Jorgensen, Annette (2026).** "The Effect of the Federal
  Reserve on the Stock Market: Magnitudes, Channels and Shocks." FEDS Discussion Paper
  2026-023, Federal Reserve Board. [page-read: PDF first page, federalreserve.gov/econres/
  feds/files/2026023pap.pdf] Framework + magnitudes for Fed→equity transmission; anchor
  for XAUUSD_i/equity-proxy rows in the priority shortlist.
- **Drechsel, Thomas (2024).** "Estimating the Effects of Political Pressure on the Fed:
  A Narrative Approach with New Data." NBER WP No. 32461 (May 2024). DOI 10.3386/w32461.
  [page-read: nber.org/papers/w32461] Narrative political-pressure shocks (calibrated to
  Nixon–Burns; President–Fed interactions dataset 1933–2016) → persistent inflation /
  inflation-expectations rises distinct from conventional easing. The political-context
  backbone; pairs with Bianchi-Gomez-Cram-Kind-Kung (2023) on Trump pressure shifting
  market expectations (cited INSIDE the NBER abstract — itself still a §5 lead).
- Snippet-level-only (quarantined, do not cite): JME "Threats to central bank independence:
  High-frequency identification…" (PII S0304393223000077 — Trump tweets → long-bond yield
  effects); FPPI "Independence under pressure" (FRL PII S1544612326005714 — monthly
  presidential-pressure index 1980–2025 from 68,850 articles); IMF wpiea2026040
  "Macroeconomic Consequences of Undermining Central Bank Independence"; Annual Reviews
  "Central Banks, Stock Markets, and the Real Economy" (annurev-financial-082123-105900);
  promarket.org summary of Drechsel. All → §5 until page-read.

## 4. Expectations / surprise-DATA sources (the Tier-A upgrade gating input)

Hub: **github.com/paulbousquet/MPsurprise** — "centralized repository for information on
data and replications of all major monetary policy surprise series" [page-read: full
README fetched]. Its map:
- **USMPD (FRBSF)** — US Monetary Policy Event-Study Database: all relevant HF futures +
  asset pricing data since 1994 (frbsf.org data page). Prime candidate for Fed-row
  surprise values; CHECK whether it extends through Dec 2026.
- **Bauer & Swanson** updates through 2023 (FRBSF link in README).
- **Nakamura-Steinsson** series: updated Harvard Dataverse doi:10.7910/DVN/WUXWHS
  (Acosta replication); originals at eml.berkeley.edu/~enakamura.
- **Bu-Rogers-Wu**: updates via Wenbin Wu (UCSD) site + Dataverse doi:10.7910/DVN/MQMJHT.
- **Miranda-Agrippino-Ricco**: GBMPSurprise replication + riccardo-degasperi/info-policy-
  surprises updates + ICPSR original (project 116841).
- Earlier US data: github.com/marekjarocinski; consolidated structural-shock series:
  github.com/jonathanjadams/structuralshocks.
- UK: UKMPD (BoE WP1050; XLS appendix mirrored at service.betterregulation.com) +
  `mpshock` CRAN package. ECB: EA-MPEDatabase (VoxEU column; JME 2026 paper).
- **OPEN GAP:** no survey/consensus-poll source fetched yet for true expected-vs-actual
  flags (Reuters/Bloomberg poll archives not located this pass; CME FedWatch historical
  not attempted; NY Fed SME not found in these queries). Until one is admitted, Tier-A
  upgrades stay blocked on vote-split proxies (§3 of rate-events.md).
- **Local fallback worth ruling on:** our own corpus can compute self-made HF surprises
  (announcement-window M1 moves in EURUSD_i/GBPUSD_i/USDJPY_i/XAUUSD_i — near-complete
  H2-2026 coverage per task-47 scan) even if published DBs lag the window. Caveat:
  self-computed window moves ≠ consensus surprises; they measure realized reaction, not
  expectation deviation. Position as secondary evidence, Seppo ruling needed.

## 5. Leads quarantine (surfaced, NOT fully verified — no citation rights yet)

GSS 2005 IJCB 1:55-93 (title uncaptured); FEDS 2024-034 authors; EA-MPED/JME-2026
authors; ECB WP167 authors+body; JME S0304393223000077 ("Threats to central bank
independence"); FRL S1544612326005714 (FPPI); IMF wpiea2026040 authors; IMF WP/JIEF
S0261560626001865 (BOJ spillovers) authors; springer s42973-021-00110-x authors+journal;
Bianchi-Gomez-Cram-Kind-Kung 2023 (via NBER internal citation); Keio DP 2025-015
(candlestick BOJ surprise measure, marginal relevance); AR "Central Banks, Stock Markets,
and the Real Economy"; SNB-speech bodies; researchgate FX-interventions paper (see SNB
refs.md §"Search-page level"). Promote each by fetching its authoritative page before
any study cites it.