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
   SUPERSEDED 2026-12-23: the final Stage A design APPENDS the S-rows after
   all existing indices, so no purge cycle is needed at all (zero cache
   invalidation). See Phase 2 execution record below.
3. Memory refreshed: superseded refusal note replaced by
   project/overlook-period-unit-seconds-canonical-c29.md (old c29 file
   removed; option c never shipped as code; direction replaced).

# Phase 2 execution record (#29) -- 2026-12-23

## Stage A -- committed 3442a31, build green, deployed

- **Table**: `AddPeriod("S1",1); AddPeriod("S5",5); AddPeriod("S15",15);
  AddPeriod("S30",30);` appended AFTER the H12/D1.N block in both the live
  registration and the offline-import fallback table. Append (not insert)
  keeps indices 0..13 byte-stable -> every existing corecache dir, IndCache
  key, and DataBridgeCommon.bin row stays valid. Live layout now
  [0..7 broker][8 H12][9..13 D1.2..D1.6][14 S1][15 S5][16 S15][17 S30].
- **IsPhaseTf**: name-based `System::IsPhaseTf(i)`
  (`GetPeriodString(i).Left(3)=="D1."`) replaced every index-based PHASETF
  comparison (8 indicator sites, DataBridgeCommon::SyncData,
  DataBridge::FilterFunction). The PHASETF define survives only for
  phase-NUMBER arithmetic (annotated in Common.h).
- **Guards**: DownloadHistory(int sym,int tf) bounds guard for Overlook-added
  rows; RefreshTimeBuffers sub-minute skip (`tf_secs < 60 -> continue` --
  terminal cannot serve sub-minute series; class-B store owns them).
- **Build**: release BLITZ green (p7-phase2-build-2.log), artifact 17:28:06
  (6,280,192 B).

## Merge re-overlay receipt verified + entrypoint deployed

- `-merge` (PID 29344, launched 16:47 on the seconds-binary) wrote MERGE
  RECEIPT at 16:48:46: merged_syms=2 skipped=117 (skip_reason="seed epoch
  offset unavailable" -- the documented coverage-gap state), patches=190,
  tf_rebuilt=16, HYGIENE ordering_violations=0 across the run. The process
  was teardown-idle residue afterwards (~56 s CPU over ~40 min wall); killed
  per standing precedent, then the 17:28 Phase-2A artifact copied over
  bin\Overlook.exe (entrypoint verified 17:28 / 6,280,192 B at 17:29).
  Note: the background shell wrapper (bg_1246d13b) later reported "failed,
  exit 1" -- benign, same pattern as bg_af99c7c7 above: the GUI-subsystem exe
  writes nothing to wrapped stdout (its redirected log file is empty; real
  facts went to merge-receipt.txt / merge-report.txt), so the non-zero code
  is the taskkill of the idle resident, not a merge failure. MERGE FINISH
  stands as the verdict.

## Stage B -- data-feed bridge (IN PROGRESS, design findings)

Goal: make S1/S5/S15/S30 charts actually show bars by bridging the class-B
SubM1Store dirs (bin\tmp\subm1\<venue>-<sym>-S<n>) into the chart rendering
pipeline. Findings so far:

1. **CoreIO::LoadCache requires a readable core.bin** (silent return without
   it), but core.bin carries only geometry/counted/bars metadata -- value rows
   are attached per buffer as lazy paged cache_file paths during Get(). A
   seeded/synthesized factory-0 core.bin (SeedWriteCoreBin pattern proven in
   HistoricalData.cpp ~L2227) plus correctly named value files would feed the
   standard read path UNCHANGED -- matches SubM1Store.h's contract ("every
   reader path sees them unchanged" once the directory mapping exists).
2. **File naming is identical**: CacheRowWriter writes "0-<buf>-0.bin" --
   byte-compatible with CoreIO::Put names. Buffer counts derive from file size
   (raw mode) or the V2Idx sidecar (compressed mode).
3. **COLUMN ROLE MISMATCH is the real work**: class-B roles are buf0=open
   buf1=low buf2=high buf3=SPREAD buf4=time(raw f64 forever) buf5=TICK_COUNT
   -- no stored close (derived next-row-open like class A) and no volume
   column. DataBridge registers Out(6,6) with its own role order; a plain dir
   redirect would paint spread where a price column belongs. The bridge needs
   either a role-mapping adapter or stores carrying renderer-role columns.
   Also found: src\Overlook\DataBridge.cpp is an EMPTY STUB (all methods
   default-value) -- the runtime OHLC feed lives elsewhere; an Explore agent
   is mapping the exact feed + authoritative role map (pending).
4. Existing subm1 stores on disk (harness era, pre-compress flip):
   weltrade-EURUSD-S1, EURUSD_LEG-S1, SYNTHUSD-S1, DERIVESRC-S{1,5,15,30},
   warmprobe-S5-S5 -- raw-span writer output.

Design candidates (decision deferred until the runtime-feed map lands):
(a) GetCacheDirectory redirect for period<60 -> SubM1DirOf + synthesized
    core.bin, with a role-translation layer at buffer attach time;
(b) materialize-on-demand copy into the standard cache slot (duplication +
    staleness vs the daemon tail -- disfavored);
(c) dedicated sub-minute source core feeding filters with explicit column
    mapping (cleanest ownership, more plumbing).

## Stage A runtime verification -- DONE on the deployed 17:28 binary

Headless `-diag` runs from bin\ (cwd-sensitive -- corecache resolves against
the launch cwd; one mis-cwd'd run correctly reported bars=0 and was rerun):

- `EURUSD,S1`: tf resolved BY NAME to index **14** (new row live), DataBridge
  core built (point=0.0001), 6 buffers present but count=0 -- exactly the
  honest Stage-A state: table entry + guards work, no data feed until Stage B.
  Paint path ran clean, rects=0, DONE. No crash from the 18-row table.
- `EURUSD,M5` regression: bars=**1,872,933**, first=0.9302 last=1.1746 -- 
  identical to the phase-1 smoke numbers; 233 candle rects painted, DONE.
  Zero behavioral change on normal TFs confirmed on the new binary.
- Bonus evidence for Stage B: the diag dump exposes the RENDERER buffer-role
  order as [0]=open [1]=low [2]=high [3]=volume-slot [4]=time(epoch s)
  [5]=is_new-flag. Class-B stores carry spread in slot 3 and tick_count in
  slot 5 -- a near-miss mapping, not a full remodel: open/low/high/time line
  up already; only the vol/is_new semantics need translation decisions.
- Teardown-idle residue after both diags killed per precedent; process table
  clean.
