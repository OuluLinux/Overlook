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

## Stage B SHIPPED -- -seedsubm1 materializer (committed 7f9879b)

The Explore-agent feed map SETTLED the design choice by ruling out the
redirect route's premise: **there is no runtime bar writer at all** --
DataBridge.cpp is a deliberate stub ("resurrect nothing here", per the
SubM1Rec.h banner), charts render ONLY cached rows seeded by -import/-merge/
seeding passes, and nothing promotes subm1 data anywhere. So candidate (b)-
shaped materialization is not just acceptable but the ONLY architecture that
fits: an explicit headless pass writes standard-shape dirs, exactly like the
P3 seeding path does for M1/aggregate TFs. Candidate (a) would have built a
live-refresh mechanism the app fundamentally does not have.

Implementation (`SeedSubm1Run` in HistoricalData.cpp, `-seedsubm1 [SYMBOL]`
CLI token):
- Enumerates bin\tmp\subm1\<venue>-<sym>-S<n> dirs (right-anchored name
  parse; unparseable/multi-dash names refused by name).
- Reads all six class-B columns through the REAL readers (ReadV2All when a
  .idx sidecar exists, raw span otherwise); codec registry bootstrapped via
  the writer-side factories first (lazy registration -- pure-reader passes
  must call CreateBitmapVarintCodec/CreateHuffmanDeltaCodec or ByTag returns
  null; cost one debug cycle to find).
- Role translation onto the class-A contract [open low high vol time is_new]:
  buf3 vol-slot <- tick_count (activity proxy; spread stays OUT per
  D-P5-27-2), buf5 is_new <- filled-second flag (tick_count>0). Renderer
  reads only 0/1/2/4 + derives close as next-row-open, so candles paint from
  untouched columns.
- Targets written RAW fixed-width f64 (CoreIO lazy page-in derives counts
  from file size); core.bin = SeedWriteCoreBin template poke from the
  symbol's healthy M1 dir; prov.bin re-emitted run-for-run verbatim + reload
  audit. Whole-file writes documented fine <= ~10M rows/buffer.
- Named refusals (D12): unknown symbol, multi-venue ambiguity for one
  (sym,gran) pair (class-A slots carry NO venue dimension -- refuse ALL
  copies rather than pick), missing M1 template, row-count mismatch, prov
  load shortfall, write verify fail. Report trails tmp\seedsubm1-report.txt
  (GUI-subsystem builds have no console; borrows this TU's ReportLn sink).
- Dispatch sits AFTER LoaderWindow init (early dispatch resolved zero symbols
  and refused everything -- same lesson as the diag harness placement) with
  Deinit+ShutdownThreads teardown; CacheBudget disabled for the mode.

### Verification (deployed entrypoint, cwd=bin)

- Full sweep: stores_seen=8 seeded=1 refused=7.
  - AUDUSD-S1 OK: 55,121 rows, v2-compressed source decoded, prov census
    EMPTY=50803 S1_REAL_TICK=4318, nonmono=0, reload audited.
  - EURUSD-S1 REFUSED "prov load failed/short": the store is actually the
    -subm1bench FIXTURE corpus (SubM1Store.cpp writes bench data to exactly
    ("weltrade","EURUSD",1); 150,000 rows = bench default) whose prov.bin
    covers only 157 rows. Refusal is CORRECT behavior -- blank graph beats
    poisoned rows. (Fixture stores under real broker names are a #27-harness
    wart worth renaming later.)
  - DERIVESRC/SYNTHUSD/EURUSD_LEG/AUDUSD... refused as unknown symbols -- 
    honest: they are not in the broker symbol table (AUDUSD IS; it seeded).
- **End-to-end money shot**: `-diag "AUDUSD,S1,..."` on the NEW binary --
  bars=55121, buffers populated (first=0.64627 last=0.64952, time
  1797638339..1797899271), paint rects=233, DONE. The S1 chart pipeline is
  alive end to end: class-B store -> materializer -> corecache slot 0-5-14-*
  -> CoreIO lazy page-in -> GraphCtrl candlestick paint.
- Data-quality observation for #28 (NOT a bridge fault): the seed's prov says
  50,803 of 55,121 seconds are PROV_EMPTY, and their value columns hold
  zeros -- visible as autoscale drag (paint lo=-0.03 against a 0.646..0.650
  price band). The bridge materializes the store faithfully and prov labels
  every row; filtering EMPTY seconds at render time is a candidate follow-up
  (ViewBoundary/render-layer decision, not silently dropped here).

### Remaining Stage-B-adjacent work (queued, not blocking #29 closure)

1. Recorder (#28 daemon tail) should keep prov aligned with value rows as it
   grows stores (EURUSD fixture exposed a stale-prov shape); re-running
   -seedsubm1 after any recorder flush refreshes the view (idempotent).
2. Empty-second rendering policy (skip/draw/gap) belongs to the render-boundary
   owner (#34 contract) -- surfaced here, decided there.
3. Bench fixture rename (store dirs under fake broker symbols) to keep the
   subm1 root free of look-alike real stores.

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

## #28 daemon tail -- SHIPPED d842dcc, first real S1 tape recorded 2026-12-23

Implementation (-s1rec daemon [poll_secs] [total_minutes=0=forever] [venue]):
dedicated capture tmp\s1cap\askbid.bin through the public DownloadRemoteFile
seam (offset-resume built in; shared GUI/spread tmp\askbid.bin NEVER touched --
isolation proven by mtime after live runs), whole-capture per-symbol re-fold +
whole-store rewrite each pass (writer truncates on Open -- documented
idempotence contract), rec_cursor gates NEW-record accounting only (truncated
capture resets to 0), venue-local daystamps via LIVE bridge offset with
cross-pass dedup beyond newest stamp, 30d span ceiling logs-and-skips, and
connection loss degrades to logged refold passes from the local capture --
observed live: mt=DOWN passes still persisted 113 stores correctly (pass 12),
never process death. RPC warm-up takes several minutes: passes 1-7 reported
mt=DOWN before the handshake settled; pass 8 connected and processed all 113
symbols (27,512,264 bytes fetched, 1,058,164 quote records parsed).

### Fold completeness bug caught PRE-SHIP (fixed same session)

First smoke wrote EURUSD rows=205,031 against a true capture span of 411,862 s
(Dec 18 23:58Z .. Dec 23 18:23Z, verified by direct byte scan). Root cause:
hourly batch folding -- FoldTickSourceFeed fills gaps WITHIN its input, but
the ~57 h weekend silence BETWEEN batches vanished silently instead of being
emitted as PROV_EMPTY thin seconds (D5 violation hiding in plain sight; the
day-crossing stamps proved the crossings saw the full span while the fold did
not). Fix: one contiguous FoldTickSourceFeed call per symbol (RAM non-issue --
parsed capture already fully resident); audit line gained span= metric so
rows==span+1 is an operator-visible completeness alarm. Re-verified: 1,356/
1,356 symbol lines exact across 12 passes (113 syms x 12), daystamp dedup held
(EURUSD n=8 stable, no pile-up), checks=9492 fails=0 PASS. Rows total grew
14.2M -> 21.9M exactly by the reclaimed dead-air seconds.

### Daystamp forensics note

EURUSD-S1/daystamp.bin carries 3 stale Jan-2025 stamps from the SubM1Store
selftest triple (t0, t0+86400, t0+5*86400+3600 at SubM1Store.cpp:205-207) that
ran into the real dir name earlier. Harmless for binary-search consumers but
flagged under queued item 3 (bench fixture rename): selftest dirs should never
share names with production stores. The 5 daemon stamps (Dec 19-23 venue-local
midnights, off_h=-2) are arithmetically exact.

### Always-on launch -- two defects caught in the first detached run, fixed pre-declare (05fa56c)

First `start /min` launch with `venue=weltrade` exposed: (1) the token parser
took tokens[3] RAW -- "venue=" landed literally in store dir names (113
misnamed `venue=weltrade-*-S1` dirs; removed after kill, prefix strip added);
(2) worse, `venue_offset_hours` falls back to 0 when the bridge is DOWN, so
offline write passes would stamp UTC-midnight day-crossings into otherwise
venue-local (-2h) grids -- mixed conventions poisoning binary-search consumers.
Fix: stamping skipped entirely while mt is down (rows + cursor still persist;
the next online pass recomputes crossings over the whole span and backfills in
order). Relaunched detached, PID-verified: clean `weltrade-*` names, rows==span
exact, offline pass logs days+=0 without touching stamp files. The daemon now
runs always-on at poll_secs=60, total_minutes=0 (feed tops out ~1 Hz; faster
polls only add whole-store rewrite churn).

### CRITICAL polarity fix (c56b820) -- the smoke sessions were lying

Deploying always-on exposed an inversion the smokes masked: MetaTrader::Init
returns !init_success (ZERO = connected; the main loader trusts exactly this).
The daemon assigned the raw result to mt_up, so it recorded only during
UNHEALTHY warm-up ("failure" passes fetched via the file-server port, which
serves regardless of login state) and FROZE every pass once the terminal went
fully healthy. Symptom that broke the cover story: 8 consecutive mt=DOWN
passes on a perfectly healthy terminal (RPC confirmed listening on 42000 +
file server on 42100). Fix: negate per loader idiom. Post-fix proof within one
pass: instant mt=up, capture growing through offset-resume (+7,150 B between
consecutive passes), parsed count climbing (1,058,164 -> 1,068,910), rows==span
exact, off_h=-2 live venue stamps. The earlier "RPC warm-up takes several
minutes" narrative in this worklog was actually this bug plus genuine brief
warm-up at first-ever connect.

## On-demand S-granularity derivation (Seppo-selected next increment) -- IMPLEMENTED d6a0098, BUILD-BLOCKED

Directive 2026-12-23: derive from real tape, on-demand -- "when user selects
S5 in graph, it's calculated then from S1". Implementation: System::CreateCore
gains a sub-minute hook (< 60 s rows only); EnsureSubMinuteSlotForTf locates
the symbol's ONE class-B S1 store (multi-venue = named refusal, D12), reads
six columns + per-row prov through the real readers, and either materializes
directly (S1) or folds via FoldS1Columns into the class-A slot (S5/S15/S30,
bucket prov rule D-P5-29-2 verbatim). The stage-B sweep was refactored onto
one shared emitter (SeedEmitTranslatedSlot) so both paths write through a
single audited codepath. Freshness gate: per-process registry keyed on source
rec_cursor + time-column size -- repeat selections skip the fold, daemon-tape
growth invalidates on the next selection; restarts rebuild once (registry is
memory-only by design; no sidecar files inside cache slots). One static mutex
serializes registry + slot writes against concurrent CreateCore workers.
Import mode is guarded out wholesale. Audit lands in tmp\s1ondemand.txt via
the g_import_report borrow discipline. Headless exercise path identified for
after-unblock: `-diag "EURUSD,S5,<out>"` drives CreateSingle -> the same hook.

### TOOLCHAIN BLOCKER (external cause) -- all builds down until resolved

C:\Users\sblo\upp was re-cloned to upstream master today between the 18:47
successful build and ~21:50, wiping its UNTRACKED artifacts that the whole
Windows build chain depends on: umk.exe AND the MSVS26x64.bm build method
(uppbuilder's CollectMethods scans %USERPROFILE%\upp for *.bm). Neither is
recoverable from git nor any backup found on this machine (searched upp tree,
vcpkg, OuluBSD, recycle bin). Local reconstruction done:
- umk.exe rebuilt with cl from mkumk_nolzma.cpp (upstream plugin/lzma now
  needs external liblzma which no offline source provides; F103 entry stripped
  + loud Panic stub lzma_stub.cpp; /bigobj; vcpkg libs; shell32 added).
- MSVS26x64.bm reconstructed from the surviving Cuda reference .bm + VS18/SDK
  paths; uppbuilder resolves it correctly (ConfigKey matches every historical
  output byte-for-byte: MSVS26x64-Blitz-Gui-Msc-Mt-Overlook_App-Release-Win32).
- BUT the new-master umk misbehaves on this host: manual invocation of the
  exact uppbuilder command exits 0 with ZERO output and produces nothing;
  spawned from uppbuilder it AVs (0xC0000005). Basic usage/bogus-package paths
  respond fine, so the failure sits after method+package resolution. Likely
  an IdeContext/config-tree assumption in current upstream that the old
  prebuilt binary did not have here.
UNBLOCK OPTIONS: (a) restore the original umk.exe/.bm from wherever the old
environment came from (networked machine / install media / backup); (b) pin
the clone to a revision whose umk behaves as the old one did and rebuild
(that tree also vendors lzma); (c) authorize deeper debugging of new-master
umk under dbg.exe. Daemon recording is UNAFFECTED throughout (runs the 18:47
binary; passes 197-206 verified mid-blocker, capture 29.5 MB growing).

### Remaining before "always-on" is fully hardened

- Boot persistence (scheduled task / startup shortcut) -- process dies with
  logoff/reboot today.
- Capture growth management once spans approach the 30d ceiling (rotation
  policy was explicitly deferred as future work).
- Optional: re-run -seedsubm1 for AUDUSD view refresh per queued item 1 above.

## On-demand S-granularity derivation - SHIPPED (Seppo: user-select computes then from S1)
-, System::CreateCore hook: any sub-minute TF selection ensures its corecache slot via EnsureSubMinuteSlotForTf before Init/LoadCache. Fresh-slot rule: reuse when prov + cursor unchanged + every store time-col covers the cursor.
-, Fold path: single S1 store -> FoldS1Columns -> SeedEmitTranslatedSlot emitter extracted from the seed sweep - byte-identical emit shape: raw f64 spans, template core.bin, prov re-emit, reload audit. Direct translate only for S1 itself.
-, Bring-up caught three bugs: v1 decode fail = reader paths need CreateBitmapVarintCodec/CreateHuffmanDeltaCodec bootstrap before ByTag; false row-mismatch = nrows known at first column check so guard is nrows>=0 AND equality; refusals invisible in release = borrowed g_import_report sink audit to tmp/s1ondemand.txt per D12 discipline.
-, EVIDENCE diag-s5-run4.log + tmp/s1ondemand.txt: ONDEMAND OK sym=EURUSD 46 tf=S5 gran=5 src=weltrade-EURUSD-S1 venue=weltrade rows=86071 first=1797638335 last=1798068685 cursor=29954106 tbytes=3442808; chart diag paints bars=86071 buffers open/low/high 1.06686..1.06777 latest-bar coherent. Daemon recording live underneath.
-, Toolchain blocker solved en route: umk.exe wipe after external upp re-clone; generalist agent rebuilt via UppBootstrap rewrite - native Win32 branch, methods/MSVS26x64.bm with BUILDER=MSC26X64, lzma_stub_win.cpp - commit 5c75355 pushed. Chain self-heals from clean clone: bash build.sh then bin/uppbuilder.exe.

## Boot persistence for the always-on recorder daemon - REGISTERED (closes last #28 gap)
-, Launcher wrapper bin/s1rec-daemon.cmd: cds to repo root FIRST (cwd-sensitivity: tmp/subm1 + s1cap + s1ondemand audit all resolve against launch cwd), prefers the current release artifact exe and falls back to bin/Overlook.exe, and guards against stacking a second daemon on an existing Overlook.exe (guard test-passed live against PID 27552).
- Delivery: Startup-folder shortcut Overlook-S1Recorder.lnk (minimized window). schtasks ONLOGON registration was tried first but refused with access-denied - this shell is not elevated; Startup folder needs no admin and survives reboot+logon, which matches the daemon reality anyway (MT4 RPC bridge only lives inside the user session).
- Note: bin/Overlook.exe staged copy could not be refreshed while the daemon holds it mapped; task points at the artifact-dir exe instead. Refreshing/retiring the stale staged copy needs a maintenance window (daemon restart; offset-resume makes that safe by design).

## S15/S30 on-demand derivation - VERIFIED (completes the fold coverage)
-, From bin (live daemon writes bin/tmp/subm1): S15 diag -> ONDEMAND OK gran=15 rows=29733, chart bars=29733 EXACT match, prices 1.06686..1.06867 coherent, latest-bar open/low/high aligned, 233 rects painted.
-, S30 diag -> ONDEMAND OK gran=30 rows=14867, chart bars=14867 EXACT match. Both newer than the S5 evidence (last=1798084290 vs 1798068685) - folding tracks the live capture cursor.
-, Arithmetic sanity: span 445,980 s / 15 = 29,732+1 rows; / 30 = 14,866+1 rows. Fold math correct for all three derived TFs (S5 was 86,071 = span/5+1).
-, Renderer-role translation confirmed working on derived slots: buf3 (vol-slot) carries tick_count 1-4 per bucket as designed (renderer buffer-role memo).
- Gotcha re-confirmed the hard way: running -diag from the REPO ROOT makes the fold look at root tmp/subm1 - a stale partial copy there (prov short) -> named REFUSE. The live store lives under bin/tmp/subm1; all diag runs belong in bin (cwd pitfall memo).
- Note: bin/tmp/s1ondemand.txt audit file truncates per process launch, so one TF per launch when collecting evidence.

## Bench fixture rename hygiene - DONE (queued item 3 closed)

- All synthetic/fixture store writes moved to a __bench venue namespace so they can never collide with production dirs:
- SubM1Store.cpp -subm1bench: weltrade/EURUSD -> __bench/BENCHUSD (+ BENCHUSD_LEG legacy sibling).
- SubM1Rec.cpp synth: SYNTHUSD -> __bench/SYNTHUSD; derive goldens: DERIVESRC S1/S5/S15/S30 -> __bench/*.
- SubM1Rec.cpp REPLAY hardened: was writing REAL capture content into weltrade-first_sym-S1 -- the writer truncates on Open, so replaying EURUSD would have clobbered the LIVE daemon store. Now __bench/first_sym. Unflagged latent footgun found while sweeping every SubM1DirOf call site.
- Verification (release build): SUBM1BENCH 32/32 PASS, S1REC synth 16/16 PASS, S1DERIVE 59/59 PASS; new run created only __bench-* dirs.
- Cleanup: six stale fixture dirs deleted from bin/tmp/subm1 (weltrade-DERIVESRC-S1/S5/S15/S30, weltrade-EURUSD_LEG-S1, weltrade-SYNTHUSD-S1). Production stores untouched: 120 dirs remain incl. live weltrade-*-S1 family + new __bench fixtures.
- Residual (maintenance window, daemon restart needed): the three stale Jan-2025 selftest daystamps inside real weltrade-EURUSD-S1/daystamp.bin -- documented earlier under Daystamp forensics; harmless for binary-search consumers but purge when the store is next rewritten offline.
## Capture rotation forensics + span-ceiling policy change (2026-12-24)

Rotation investigation conclusion -- LITERAL CAPTURE ROTATION IS IMPOSSIBLE under the current fetch protocol; the ceiling refusal was therefore demoted from kill-switch to warning:

- Resume keys off LOCAL FILE SIZE: DataBridgeCommon::DownloadRemoteFile opens FileAppend, SeekEnd, sends offset=local_size, server streams bytes beyond it. Any local trim/restructure desyncs: trimming prefix B makes the next fetch duplicate records [size-B, size) into the capture -> tick_count inflation = corrupted density signal. Deleting the capture just re-downloads the identical server-side file (same span -> same ceiling -> non-progress loop). The writer of MQL4 Files askbid.bin lives terminal-side (Seppo: "B is mine and it's in the point of fix or remove" -- an MQL-side rollover may still arrive, which would make segments servable cleanly).
- Stores cannot be trimmed independently either: every pass rewrites each store WHOLE from the parsed capture (CacheRowWriter truncates on Open), so capture must always be superset-of-store content. The capture is the lossless source of truth; stores are derived views.
- Growth facts: capture 34.6 MB after ~21h (~6 MB/day). Disk is fine for years; the real damage is per-pass work O(capture) every 60 s, and the old 30d span SKIP silently ended folding at day 30 exactly when the corpus gets precious.
- POLICY CHANGE SHIPPED: daemon span gate now WARN-and-CONTINUE (was log-and-SKIP). Audit line: "daemon WARN sym: span Nd exceeds 30d ceiling -- CONTINUING (rotate-pending...)". Correctness untouched; fold cost grows linearly with age. Header doc updated (SubM1Rec.h). Release build green, -s1rec synth 16/16 PASS.
- REAL FIX tracked separately (mgr): tail-scan + append-persist daemon redesign -- persistent capture cursor, tail-only parse, PROV_EMPTY seam bridge between store-last and tail-first, append-mode compressed writer (blob stacking + .bin.idx extension) + Prov run-concatenation, overlap-dedup for self-healing crash recovery. Steady-state work becomes O(new bytes).

Note: the RUNNING daemon (PID 27552) still carries the OLD skip behavior -- it only picks up warn-and-continue on its next restart (boot persistence launcher b2377b9 covers future boots; manual restart whenever convenient -- offset-resume makes it lossless).
## EMPTY-second rendering policy - DECIDED + SHIPPED (#34-contract follow-up; queued item 2 closed)

Policy = GAP (decided 2026-12-24, options were skip/draw/gap from the Stage-B findings above):

- Rows STAY in the buffers (timeline integrity, hole-free principle; prov untouched in stores). The RENDER layer excludes them from autoscale and paints nothing -- an empty pixel column IS the gap marker. X-alignment survives because candle geometry indexes i, not pos (same trick as the existing bounds-skip; skip_zero/DRAW_SECTION was the in-tree precedent for value-driven row exclusion).
- Render-layer emptiness proxy (prov does not travel to the renderer): tick-slot(buf3) <= 0 AND low==0 AND high==0. Real bars never satisfy all three at once (FX prices nonzero, real vol/tick counts positive) -> M1+ class-A cores are provably untouched. Helper GraphThinRow() in GraphCtrl.cpp.
- Implementation points: GetDataRange gained thin_mask param (candlestick autoscale calls at Paint pass true for low/high); PaintCandlesticks skips thin rows; close-synthesis guard bridges ACROSS gaps to the next real bar's open so a candle adjacent to an EMPTY second never draws a body plunging to zero (MT4-style continuous line).
- Diag instrumentation kept (TEMP(diag) family): paint line now carries thins_skipped/win_lo/win_hi.

Verification (release build, one diag launch per TF):
- S15: thins_skipped=43 of 233, win_lo=0 PROVES zero rows lived in the window; autoscale before [hi=1.1235 lo=-0.0535] -> after [hi=1.07005 lo=1.06912]. Contamination eliminated.
- S1: thins_skipped=217 of 233 (evening dead air); paint stays in the 1.0697..1.0699 real-price band instead of collapsing to the zero floor.
- M1 regression: thins_skipped=0, identical tight band hi=1.175393 lo=1.172907 -- class-A behavior byte-for-byte unaffected.

Build-note gotcha re-encountered: uppbuilder can exit non-zero while the cmd &-chain still prints BUILD_EXIT=0 (ERRORLEVEL captured across & is unreliable) -- always confirm via the build log tail ("Build succeeded" / "There were errors"), not the echoed code. One compile error caught this way (GetBufferValue is not const -> helper takes Core& not const Core&).
## StartOverlook() embedding entry - SHIPPED (PluginEmbeddingStrategy route-3 prerequisite #1)

- The entire GUI_APP_MAIN body (~410 lines: ini setup, loader window, every CLI/headless dispatch, GUI event loop, teardown) extracted BYTE-FOR-BYTE into Overlook::StartOverlook(); main.cpp now ends with a one-line GUI_APP_MAIN { StartOverlook(); } wrapper. Semantics unchanged; bare `return;` early-exits carry over verbatim (void contract identical to the old main-shaped block).
- New header src/Overlook/OverlookEntry.h: declares ::Overlook::StartOverlook() for external packages plus the convenience macro #define OVERLOOK_MAIN GUI_APP_MAIN { ::Overlook::StartOverlook(); }. Documents the external-dev repo shape (plugin pkg + new main pkg, Overlook pkg loses flagMAIN ownership) and flags the DLL-useflag mainconfig variant as NOT yet implemented (tracked with the strategy memory).
- Verification: release build green; -viewbound 29/29 PASS (post-loader dispatch intact); EURUSD S5 diag through the new entry: ONDEMAND OK rows=98045 rendered, GAP policy live in the same shot (thins_skipped=165, paint band 1.06981..1.07045).
- Not done here (deliberately): flagMAIN/GUI_APP_MAIN strip from the Overlook pkg and the DLL-useflag build variant -- those land when an actual external main package exists to test against (DecompWallStreet agent's repo). StartOverlook()+macro are the enabling pieces they asked for.