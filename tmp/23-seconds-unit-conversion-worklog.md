# 23 -- Seconds-based period unit (phase 1) -- worklog 2026-12-23

Directive (Seppo, superseding the #29 option-(c) named-refusal decision):
"that whole function might need to be changed... Most likely it should be
removed or changed to GetSecondPeriod and we would convert that period integer
to second based everywhere it currently uses M1." Plus: unit-explicit function
names so future MT4/MT5 import code never has to guess seconds-vs-minutes.
Confirmed via plan-mode questions: unit in every name; scope includes libmt.

## Why phase 1 is cache-safe

The periods table keeps the SAME row names and ORDER -- only the stored value
unit changes (minutes -> seconds). Every cache directory key embeds the tf
INDEX (`0-<sym>-<tfi>-...`), so all existing corecaches stay valid untouched.
Adding S1/S5/S15/S30 rows would shift indices and force a purge -- that is
deliberately deferred to phase 2 (rides with the GUI timeframe wiring).

Also established during exploration: the production release build never
defined `flagSECONDS` (artifact dir carries no Seconds token), so the entire
codebase ran minute-based with a dormant parallel seconds mode -- one branch
of which (DataBridgeCommon::RefreshTimeBuffers `minperiod * 60`) was even
internally inconsistent under flagSECONDS. The conversion makes the seconds
mode permanent and deletes the duality instead of maintaining two units.

## Changes (commit 9b2b3cb)

- System.cpp: live registration unconditional-seconds (MT TFs x60 at the one
  broker boundary; H12=720; D1.N phase placeholders 60 = old 1 minute);
  offline-import fallback table in seconds (M1=60 ... MN1=2592000);
  AddPeriod anchor rule "first==1(minute)" relaxed to period>0.
- Core.h/.cpp: GetMinutePeriod() -> GetSecondPeriod(); Core::GetTimeframe()
  documented as table INDEX (not a duration).
- Brokerage.h (libmt): GetTimeframe -> GetTimeframeMinutes (values UNCHANGED --
  mt_snapshot.bin + terminal RPC domain stay byte-compatible); MetaTrader.cpp
  reload ASSERT follows the rename. Overlook.upp: dead "GUI MT SECONDS"
  mainconfig row removed.
- DataBridgeCommon.cpp: SyncData ifdefs collapsed to the seconds side, both
  minute-only ASSERT(...second==0) deleted; RefreshTimeBuffers steps
  `time += tf_secs` (was minperiod*60).
- main.cpp: start-time backfill ifdef collapsed to the production branch
  (~2-month window).
- Indicators.cpp/.h (all 12 sites, numerically identical on minute TFs):
  SpeculationOscillator volume floor 10/3600*secs; PeriodicalChange + Anomaly
  Init/Start week buckets in seconds incl. seconds-of-bar term; VolatilitySlots
  + VolumeSlots slot maps in seconds; Calendar timestep (ifdef gone);
  SweetSpot news/volat delays stay MINUTES in the UI Arg (range 1..1000 kept),
  converted once against tf_secs. Members tfmin -> tfsecs.
- HistoricalData.cpp/.h: InitTfPeriods + PeriodSupported work in seconds
  (finest-skip secs<=60 also covers the D1.N placeholders); TfPeriod.mins ->
  .secs; FloorBucket KEEPS a documented minute-domain parameter with an
  explicit UNIT BOUNDARY comment (callers pass secs/60) because imported
  history is minute-granular and its constants are day/week/month keyed.
  Report labels m -> s.

## Verification state -- COMPLETE

- Residual sweep: zero occurrences of GetMinutePeriod / tfmin / tf_mins /
  flagSECONDS / min_period left in src.
- Release BLITZ build clean: p6-periodsecs-build-1.log -- "Build succeeded",
  artifact bin\MSVS26x64-Blitz-Gui-Msc-Mt-Overlook_App-Release-Win32\Overlook.exe
  (6,406,656 B, 16:44). Only pre-existing C4244 warning noise.
- Purge-rebuild import finished first (it held the exe lock): report ends
  `SUMMARY mapped=21 skipped=0` / `STAGE CLEANED` / `IMPORT FINISHED`, with
  `CORECACHE PURGED entries=1067` earlier in the run. Idle teardown residue
  (PID 27204) killed; entrypoint copied and verified (16:44 / 6,406,656 B).
- Harnesses on the NEW seconds-binary, both green:
  `-s1derive` -> checks=59 fails=0 PASS; `-indcache` -> checks=81 fails=0 PASS.
- Runtime smoke `-diag "EURUSD,M5,...": requested tf resolved by NAME to
  M5(index 1 -- index stability confirmed live), loaded 1,872,933 bars from
  the rebuilt cache (first=0.9302 last=1.1746), painted 233 rects, DONE.
- Known reported side effect: ActiveSession "symtf" wire dump now carries
  second-valued integers (TF names unchanged) -- any remote consumer must
  know the unit changed.

## Follow-ups

1. On import completion: copy artifact over bin\Overlook.exe (verify
   timestamp), run harnesses + smoke, commit docs.
   DONE 2026-12-23 (see Verification state above). Note: the background shell
   for the purge-rebuild import (bg_af99c7c7) later reported "failed, exit 1"
   -- benign: its log ends clean ("Import: cache export done -- mapped=21
   skipped=0", no ERROR/ASSERT lines) and the non-zero code is the taskkill
   of the idle teardown-resident process after IMPORT FINISHED, not a crash.
2. Phase 2 (#29): S-row table entries + GUI selector + cache-dir redirect
   seam + purge cycle for the index shift.
3. Memory refreshed: superseded refusal note replaced by
   project/overlook-period-unit-seconds-canonical-c29.md (old c29 file
   removed; option c never shipped as code; direction replaced).
