# Worklog — task #24 Structured merge receipts (lab A6)

mgr phase 9 / task 24. Started 2026-12-23. Scheduled by §14: "Small additive
task; scheduled with phase 1 tooling or phase 3 migration, whichever lands
first" — both landed, so this executes now, fully headless.

## Binding contract (spec §11/A6 + §14, verbatim digest)

- BOTH renderings wanted, **structured-first**: a structured receipt file beside
  every -merge run, same audit stream as today's human lines, second rendering.
- Required receipt fields per symbol×TF: **rows_in/rows_out, ordering_violations
  count, duplicate_stamps count, gap census (count/max duration/top-N), coverage
  span first/last stamp, prov.bin reload result, named SKIP reasons WITH counts**.
- HARD requirement: the receipt describes the **POST-MERGE OUTPUT exactly as the
  consumer sees it** — never intermediate pipeline state. Wholesale rejection
  stays on the lab's loader side (M26 all-or-nothing); the receipt lets them
  triage/refuse BEFORE loading.

## Grounding in MergeServerHistory (HistoricalData.cpp:2485-3088)

Current per-symbol flow and what the receipt must capture:

- Candidates: M1-only .hst scan (tf_min==1), est_bars from file size; MapPairToSymbol
  mapping (-1 => series absent from server, silently dropped pre-grouping); group
  by id, richest file first.
- Per group: FindCacheDir -> health gate (Prov::Load + ValueFilesMatchRows) ->
  optional seeding (template + one-time g_seed_off pre-measurement) -> HstFile::Parse
  -> Sort(BarByTime) -> ShiftCursor epoch probe (price-agreement gated) -> ONE
  ordered march (MergePatchWriter; counters: patched/conflicts/missed_early/
  missed_late/server_done) -> post-patch size check -> Prov::Writer restamp
  (patched rows -> PROV_SERVER_REAL_M1) + Save + reload audit ("reload OK" /
  "RELOAD FAILED") -> MERGED line -> aggregate rebuild loop over tf_periods
  (per-TF: fresh M1 reader streams, grid from TF's own time column, fold buckets,
  CloseBarApply, tail carry, prov restamp + save + reload audit, TF REBUILT line).
- Named SKIP sites today (ReportLn only, no tallies): no cache dir (+why),
  prov.bin missing/corrupt, value files disagree, parse failed, seed offset
  unavailable, PROBE WEAK, probe buffers unopenable, value files not writable,
  post-patch size mismatch; SEED SKIP/FAIL variants; TF SKIP variants (dir empty,
  grid unreadable, empty grid, readers unavailable, writer unwritable).
- What does NOT exist yet anywhere (grep 'receipt' repo-wide = 0): ordering/
  duplicate accounting (bars are sorted blindly), gap census, span, structured
  output of any kind. All greenfield — clean slate like the EA-brief types.

## Design decisions

- **D-MR-1: MergeReceipt.{h,cpp} — pure builder/renderer module.** Struct trees
  (Receipt -> SymbolSection -> TfSection, Array<> throughout per fork discipline;
  NO Map<>, skip tally = linear-scan FindAdd-style aggregation over Array<SkipTally>)
  + `TallySkip` + `Render` (deterministic strict key=value block text, the
  structured-first rendering) + `MergeReceiptRun` harness decl. No IO in the
  module itself — the caller writes the returned string.
- **D-MR-2: POST-MERGE semantics pinned per field.** rows_in/rows_out describe
  the outputs AS CONSUMERS SEE THEM: M1 rows_out = timeline rows (merge never
  changes keys — receipt states the invariant explicitly); per-TF rows_out =
  rewritten grid rows. Gap census + span describe the LANDED SERVER BAR STREAM
  (bars that matched a timeline row, patched-or-conflict alike) — that is the
  post-merge payload's completeness shape; documented in the receipt header line
  itself so the lab cannot misread it. Gap duration = next_landed - prev_landed
  - 60 (missing-minutes count), only diffs > 60 recorded; top-3 rendered
  descending, ties by first occurrence (stable manual selection sort — no lambdas).
- **D-MR-3: ordering_violations/duplicate_stamps counted PRE-SORT** on the raw
  parsed stream (strictly-decreasing transitions = violations; equal adjacent
  stamps = duplicates) — the only place the pre-sort order still exists. Counts
  ride the receipt even though the merge then sorts defensively.
- **D-MR-4: named SKIP reasons WITH counts aggregated globally** across symbols
  (TallySkip), each site passing its existing ReportLn reason text family; the
  receipt's SKIP REASONS block lists reason -> count in first-appearance order.
  Per-symbol/per-TF skip_reason fields ALSO carried inline (receipt must let the
  lab refuse before loading WITHOUT reading the human log).
- **D-MR-5: emission is unconditional** — the receipt file (tmp\merge-receipt.txt
  beside merge-report.txt via GetOverlookFile) is written at MERGE FINISH on
  EVERY path incl. abort/exception (mode line says which), so the lab's loader
  always gets a parseable artifact rather than absence-as-signal.
- **D-MR-6: harness `-mergereceipt`** (~20 goldens): empty receipt renders header
  + zero summary; full symbol section exact key lines; gap top-3 sorting from
  deliberately unsorted input; TallySkip aggregation (same reason twice -> one
  line count 2; distinct reasons separate; first-appearance order stable); TF
  rebuilt-vs-skipped rendering + NOT_STORED reload token; multi-symbol order
  preserved; double-render byte-identical (determinism).

## Boundary honesty (pre-registered)

- **No destructive -merge run this increment**: emission is proven via the safe
  all-skip smoke path (`-merge <nonexistent dir>` -> abort-mode receipt, zero
  cache touches) + builder goldens. A full merged-output receipt will materialize
  on the NEXT real merge run (Seppo-scheduled); the wiring is reviewable line by
  line at every hook site.
- **Epoch stamps rendered as int64 Unix seconds** (house convention — Time::Now()
  absent in this fork and wall-clock stamps in receipts would be non-reproducible);
  unit stated in the receipt header.
- **The -7h server offset story stays in the human log** (PROBE lines); the
  receipt carries the resolved offset_s per merged symbol only.

## Implementation records

### #24 structured merge receipts (2026-12-23)

- **MergeReceipt.h/.cpp** (new, registered in Overlook.upp after ViewBoundary):
  pure builder/renderer per D-MR-1..6. Receipt -> SymbolSection -> TfSection
  trees; TallySkip linear-scan aggregation; deterministic Render (strict
  key=value blocks); harness decl MergeReceiptRun. Local LLM()/ToStr64()
  long-long formatters (fork-safe, no %lld dependency).
- **HistoricalData.cpp wiring** (all inside MergeServerHistory, ~20 hook sites,
  every one additive next to an existing ReportLn): receipt accumulator at top;
  abort/exception modes set on their paths; one SymbolSection per processed group
  (identity filled from cand/group_n); PRE-SORT hygiene scan (ordering_violations =
  strictly-decreasing transitions, duplicate_stamps = equal adjacent stamps —
  counted before Sort destroys the raw order); landed-stream gap census + span
  tracked INSIDE the march loop (every timeline-matching bar counts, patched OR
  conflict; gap = diff - 60 missing minutes, only >60 recorded); rows_in==rows_out
  invariant stated; prov reload restructured into an explicit bool so the receipt
  carries OK / RELOAD FAILED / NOT_STORED + census/rows/runs for BOTH M1 and each
  TF; every named SKIP site (9 M1-side incl. seed-template/seed-skeleton, 6 TF-side)
  tallies its reason family AND stores it inline on the section; UNCONDITIONAL
  emission at FINISH writes tmp\merge-receipt.txt beside merge-report.txt with a
  byte-count ReportLn.
- **Build iterations** (recorded honestly): (1) token `I64` as helper name got
  eaten by some header macro (C2146/C2371 cascade) → renamed ToStr64; (2) the
  fork's Array<>-bearing sections are NOT copy-addable (Vcont.h deleted-copy
  path, C2280) → harness restructured to the fill-in-place Add()-by-reference
  repo idiom (verified against Vcont.h:321 — Array stores T* pointers, Add()
  default-add returns stable T&, deep-copy via MoveableAndDeepCopyOption; this
  also RETIRES the reference-stability worry for production refs: sec/ts refs
  never relocate); (3) one stale MkFullSym call site left after rename → C3861
  caught it. Final build clean, warnings pre-existing only.

## Verification matrix

| Harness | Result | Notes |
|---|---|---|
| `-mergereceipt` (#24) | **19/19 PASS** | R1 empty receipt (header + zero summary, no block lines); R2 full symbol section exact lines incl. gap top-3 STABLE descending from deliberately unsorted input (top=500,120,60), hygiene counts, span, prov fields; R3 skipped symbol inline named reason + (-1,-1) sentinel span; R4 TallySkip aggregation (same reason twice -> count 2 first-appearance order); R5 TF rebuilt-vs-skipped + NOT_STORED token; R6 multi-symbol processing order + summary echo; R7 double-render byte-identical determinism + exception-mode line |
| Emission smoke (live) | PASS | `-merge <nonexistent dir>` -> tmp\merge-receipt.txt written with `mode=abort:directory not found`, zero-summary SUMMARY line — unconditional-emission doctrine proven on a real process run with ZERO cache touches |
| Regressions (9) | ALL GREEN | viewbound 29/29, orderroute 27/27, winpolicy 29/29, scratchbench 82/82, indcache 81/81, subm1bench 32/32, s1derive 59/59, v2rt 40/40, l1wire 37/37 |

Audits: bin\tmp\mergereceipt.txt + tmp\merge-receipt.txt (abort-mode smoke) +
the nine regression audits refreshed 2026-12-23. Build: release MSVS26x64 via
tmp/build-rel.bat; clean.

## Phase status

Task #24 DONE 2026-12-23. First FULL merged-output receipt materializes on the
next real -merge run (wiring reviewable line-by-line above); all field plumbing
is exercised by goldens + the live abort-path emission proof.

### Addendum: first LIVE merged receipt + one caught defect (2026-12-23)

Seppo ordered the real `-merge` against the live Weltrade-Demo history dir
(119 M1 candidates scanned; run log bin\tmp\merge-run-2026-12-23.log). Result:
merged_syms=2 skipped=117 patches=190 tf_rebuilt=16 -- identical outcome shape
to the 2026-12-21 run (EURUSD accepted=84/conflicts=64915/missed_after=29836;
USDJPY accepted=106/conflicts=47180/missed_after=10268; offset_s=-25200 both;
every prov.bin reload OK across M1 + all 8 TFs per symbol). The other 117
candidates (stocks, energies, _i recent-months series) all refused PROBE WEAK
by name with zero writes -- exactly the doctrine working at scale, and the
receipt renders every one of those named refusals inline (51,925 bytes, 119
sections, single aggregated SKIP line count=117).

**DEFECT CAUGHT BY THE FIRST LIVE RUN**: fully merged symbols rendered
`M1 merged=no`. Root cause: the wiring set every receipt FIELD but never set
`sec.merged = true` -- the golden harnesses test the renderer, not the
production flag-setting, so only a live run could surface it. Fixed by setting
the flag at the MERGED report site (past every named refusal, march completed,
prov outcome recorded either way); receipt regenerated on a second run
(merge-run-2026-12-23b.log -- re-patch is idempotent: rows already carry
SERVER_REAL_M1, identical values rewritten, restamps agree).

Receipt semantics note for readers of the gap numbers: the huge top-gap values
(e.g. EURUSD max 6,191,340 missing minutes) are HONEST post-merge payload
shape -- the accepted server bars land sparsely inside the 2014-2015 deep-
history span (span first=1419414480 last=1434018120), so consecutive landed
bars sit years apart. The census describes what IS there, not a defect.