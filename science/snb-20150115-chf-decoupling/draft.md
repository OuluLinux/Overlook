# SNB CHF decoupling, 2015-01-15 — verification study (DRAFT SKELETON)

Status: skeleton 2026-12-28 (mgr task 46/50). Pilot study for the phase-17 pipeline.

## Question

Which published claims about the Swiss National Bank's unannounced removal of the
EURCHF minimum exchange rate on 2015-01-15 can be verified or refuted from market
data held locally?

## Local material relevant to this event

- MT4 terminal `.hst` archive corpus in the live Wine prefix history tree
  (~720 files; e.g. EURUSD M1 spanning 2013-06 → 2015-06, H4 series back to 2009,
  plus CHF-related symbols — exact inventory in verification.md §1)
- S1/Weltrade tick-grade recordings exist for Jul–Dec 2026 — do NOT cover this era;
  noted for completeness only.

### Extracted 2026-12-28 (EventDump pilot, mgr task 50) — data availability verdict

Extracts + provenance manifests: `/musiikki/science-extracts/` (outside repo per
convention). Window tested: Jan 2015 (epochs 1419984000–1422662400) plus a failed
SNB-week M1 attempt (1420934400–1421539200).

- **DAILY (D1) COVERS THE EVENT**: 21 weekday bars each for EURCHF_i, USDCHF,
  USDCHF_i, EURUSD_i, AUDCHF_i, CADCHF_i, GBPCHF_i, NZDCHF_i, CHFJPY_i
  (files `*-d1-snb-201501.tsv` / `usdchf-d1-*` / `eurusd-i-d1-*`). The Jan-15 bar
  itself is present: EURCHF_i O=1.20087 H=1.20102 **L=0.87616** C=0.97332 —
  the decoupling is directly visible in local data.
- **NO INTRADAY COVERAGE OF THE EVENT WINDOW**: M1/M15/H1/H4 probes returned zero
  rows for Jan 2015 on every CHF/EURUSD symbol. default/EURUSD1.hst holds only
  Jan 2, 5–8 2015 in that month (fragmented MT4 chunk downloads); Weltrade-Demo
  M1/H-series start late-2026. Intraday microstructure claims about Jan 15 2015
  are therefore UNVERIFIABLE-HERE unless external data is admitted.
- EURCHF exists locally ONLY as the broker synthetic feed `EURCHF_i*` (no plain
  EURCHF files) — flag as a feed-provenance threat in any verdict.
- Volume column on these D1 files is denormalized garbage (~4e-320): price-only
  verification on this corpus.
- Empty-window artifacts kept as gap evidence: `eurusd-m1-snb-20150115.tsv(.manifest)`
  records both EURUSD M1 sources' full coverage spans.

## Sections (placeholders)

1. Event chronology (timestamps, instruments, sources)
2. Claims under test (imported from refs.md)
3. Method & data windows (EventDump extraction manifests under `_data/`)
4. Results → verdicts (verification.md)
5. Threats to validity