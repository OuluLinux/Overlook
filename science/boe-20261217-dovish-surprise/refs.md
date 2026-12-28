# References — boe-20261217-dovish-surprise

Convention: only sources ACTUALLY retrieved and read land here. Original event study
(no external paper re-tested), so refs = data provenance + lane-produced artifacts.
Populated 2026-12-29 by mgr task 52.

## Primary event facts (read locally, 2026-12-29)

1. **ForexFactory solo page raws** (Aria FF-crawl harvest, `/home/sblo/ff-crawl/data/
   calendar-meta/`): `15-uk-official-bank-rate.raw` (decision datetime epoch 1797508800
   = 2026-12-17T12:00:00Z; latest act 4.00% / fcst 4.25% / prev 4.00%),
   `305-uk-mpc-official-bank-rate-votes.raw` (triplets actual `4-0-5` / forecast
   `5-0-4`), plus the same-day BoE packet pages `160-uk-boe-inflation-letter.raw` and
   `628-uk-monetary-policy-summary.raw`. Full Dec-17 calendar scan
   (26 harvested events) done from these raws for the confound section of draft.md.
   Methodology caveats per `calendar-derived/README.md`: FF aggregate contributor
   consensus, opaque method, not a Reuters/Bloomberg-lineage poll.
2. **MPC vote-triplet semantics**: [HIKE votes]-[CUT votes]-[HOLD votes], counting by
   action not magnitude; evidence table 98/98 majority-rule check over 2016–2026 —
   `/home/sblo/ff-crawl/data/calendar-derived/VOTES-SEMANTICS.md` (crawl-lane produced,
   relayed via Seppo 2026-12-28; cited as secondary lane artifact, its own evidence
   table read in the relay message).

## Data provenance (in-repo pointers)

3. `_inventory/rate-events.md` rows 8/10/11 (committed `fc092c6`): event ledger,
   consensus assessment, shortlist rank #1 designation for this event.
4. Extract + manifest: `/musiikki/science-extracts/gbpusd-i-m1-ito2006-2026q4.tsv`
   (+ `.manifest.txt`; source .hst = Weltrade-Demo EURUSD-family synthetic feed;
   volume column unusable). Sibling cross-feed extracts: eurusd/usdjpy/xauusd same dir.
5. Analysis script kept beside extracts: `/musiikki/science-extracts/
   boe-20261217-event-study.py` — every draft.md table number comes from it or from
   the inline probes described in the draft (daily frames, 14:00-bar anatomy,
   cross-feed windows, calmeta scan snippet pattern).

## Not yet consulted (queued follow-ups from draft.md §Recommended)

- S1/Weltrade tick recordings (`~/OuluLinux/Overlook/tmp/subm1` etc.) — gated on
  task-44 remnants; the decisive input for the 14:00-bar question.
- ECB primary-page announcement stamp (to reconcile row-10's 11:45 ⚠ vs FF's 13:15Z).
- Any news source for unscheduled 14:00Z GBP catalysts (crawl-lane Phase C bodies).