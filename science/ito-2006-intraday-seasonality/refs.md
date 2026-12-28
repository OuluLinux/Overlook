# References — ito-2006-intraday-seasonality

Convention: only sources ACTUALLY retrieved and read land here. Populated 2026-12-28 by
mgr task 49 (trading-paper verification pass).

## Retrieved & read

1. **Ito, Takatoshi & Hashimoto, Yuko (2006).** "Intra-Day Seasonality in Activities of
   the Foreign Exchange Markets: Evidence From the Electronic Broking System." NBER
   Working Paper No. 12413 (August 2006), DOI 10.3386/w12413. Journal version:
   *Journal of the Japanese and International Economies* 20(4): 637–664, December 2006.
   [page-read: nber.org/papers/w12413 landing page fetched 2026-12-28; title/authors/
   date/abstract verbatim/journal reference extracted from that page]
   Relevance: THE intraday-FX-seasonality anchor candidate for local re-testing — its
   pairs (USD/JPY, EUR/USD) match our `_i` M1 feeds exactly. Claims under test are taken
   from the abstract (see verification.md §Claims). NOTE: the PDF body itself returned
   HTTP 403 (Varnish) to both plain and browser-UA curl on 2026-12-28 → figure-level
   statistics (exact hourly magnitudes, sample year) were NOT read; verdicts therefore
   target abstract-level claims only. Promote by reading the JAPIE article or a reachable
   PDF mirror before any publication-grade use.

## Selection context (search level, not cited)

Candidate pool came from three task-49 searches (arXiv cat:q-fin.TR technical-rule query;
DDG academic FX-backtest replication query; DDG intraday-FX-seasonality query). Rejected
alternatives and why: Chinese-index rule papers (no CN data locally), VP-MACD/candlestick-
CNN/MACD papers (need US equity indices or volume integrity we lack), order-flow papers
(need L2/book data), RIBF-2022 momentum paper (sample through Apr 2020 — outside our
Q4-2026 window), Zhu-Jiang-Li-Zhou TRB papers (CN indexes). Ito-Hashimoto won on
data-match: same two currency pairs, claim shape testable from OHLC bars alone.