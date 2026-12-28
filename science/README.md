# science/ — scientific verification & pub drafts

Tracked layer started 2026-12-28 (mgr: OuluLinux/Overlook, phase 17). One directory per
study, named `<topic-slug>/`.

## Layout per study

- `draft.md` — manuscript draft (working-paper-style markdown)
- `verification.md` — claim-by-claim verdicts against data (format below)
- `refs.md` — sources ACTUALLY retrieved and read; full citation + one-line relevance note
- `_data/` — small extracted samples ONLY; large derived extracts stay outside the repo
  (e.g. `/musiikki/science-extracts/...`) and are referenced here by path + manifest

## Inventory

`_inventory/rate-events.md` — central-bank rate-event inventory + paper-coverage gaps
(mgr task 47). Tier A = unannounced shocks (surprise flag needs no consensus source);
Tier B = scheduled decisions (surprise = actual-vs-consensus, annotated manually).

## verification.md verdict format

One row per claim under test:

| # | Claim (exact quote) | Source | Measured statistic | Verdict | Data citation |
|---|---------------------|--------|--------------------|---------|---------------|

Verdict ∈ `PASS` / `FAIL` / `UNVERIFIABLE-HERE`. Failure-to-replicate is a finding, not a
failure of the study. Data citations name the extract manifest (source .hst files, epoch
bounds, row counts) so every number is re-derivable.

## Conventions

- Slugs: lowercase-hyphenated; event-anchored studies start with the event date
  (e.g. `snb-20150115-chf-decoupling`).
- Never invent citations: refs.md gets only sources opened and read.
- Every concrete science edit has an mgr task in phase 17 BEFORE the edit (house rule).