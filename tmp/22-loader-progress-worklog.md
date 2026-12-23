# Worklog 22 — loader progress bar/label + zip-corpus verdict (2026-12-23)

Seppo's three-part order: (1) download the missing zips immediately, (2) put a
progress bar + label on the loading window so imports are visible, (3) delete
the old caches assuming zips can be re-downloaded. This file records (1)'s
verdict, (2)'s implementation incl. a build-system landmine found en route, and
the state (3) is left in.

---

## 1. Zip-corpus verdict: NOTHING IS MISSING (earlier claim corrected)

The earlier status doc claimed "the zips to rebuild from do not exist for most
symbols". Two resume-safe sweeps against histdata.com (old binary + new binary,
logs `bin\tmp\zip-sweep-2026-12-23.log`, `bin\tmp\zip-sweep-smoke.log`) both
finished with identical numbers:

    saved=0  skipped=477  unavailable=21  failed=0

Reading: **all 477 year-zips for the FULL 21-pair allowed universe
(System.cpp allowed_symbols) are already on disk** in `bin\data\<SYM>\`. The
corpus was kept. `unavailable=21` = exactly one year-page per symbol where
histdata.com serves no download form (the in-progress current year) — nothing
to fetch, re-running cannot help.

Where the "missing zips" impression came from: corecache carries ~118 symbol
dirs, but only 21 were ever histdata symbols. The other ~97 (stocks, energies,
CFD-ish names, recent-month `_i` series) entered the caches via the P3 MT4
`.hst` server-history merge — they NEVER had histdata zips. They are rebuildable
from the Weltrade-Demo `.hst` files (still in %APPDATA%) via `-merge`, not via
the downloader. Egress itself is confirmed healthy today (both sweeps ran live;
HTTP 200 on every page/POST).

## 2. LoaderWindow progress bar + label — IMPLEMENTED

Layout exactly as Seppo specified: **full-width progress bar flush at the
bottom edge, status label centered directly above it**, splash image filling
the area above. Controls: `Upp::ProgressIndicator` + `Upp::Label` (qualified —
`Overlook::Label` in Common.h shadows the CtrlLib control under
`using namespace Overlook`).

Structural change that makes progress VISIBLE at all: previously the loader
thread finished at `System::Init()` and the window closed BEFORE any download
or import ran — there was nothing to show. Now, for CLI batch modes
(`-import` / `-merge` / `-internetdata` without `-import`), the loader thread
continues past Init into the actual phases while the window stays open:

- download phase → per-year-zip updates with REAL totals (year lists harvested
  up front, one listing page per symbol), each label showing
  `SYM YEAR: saved/already present/not offered/FAILED (done/total)`;
- `-import` parse sweep → per-symbol-folder staging updates (folder count
  pre-scanned so the total is real);
- `-import` export → per-symbol M1 fill/store updates + per-TF derive updates;
- `-merge` runs with the window up as well (report file remains the completion
  signal).

Bridge: `LoaderProgress(done,total,text)` declared in Common.h, implemented in
main.cpp's GUI section; pipeline code calls it head-free. Null-window no-op
keeps every harness mode untouched. Worker→UI marshalling goes through
`Ctrl::PostCallback(Function<void()>)` with by-value capture (this fork's
`TopWindow::Execute` does NOT accept a callback — first attempt failed C2660).
`-import` keeps its `ExitProcess(0)` teardown-stall workaround, now issued from
inside the worker after Deinit+ShutdownThreads; merge/download-only close the
window normally (`cli_done` flag short-circuits main). Plain GUI launches keep
the legacy init-only loader behavior byte-for-byte.

## 3. Build-system landmine: BLITZ unity compile vs duplicated statics

First rebuild after touching Common.h failed (p6-build-1.log): uppbuilder's
BLITZ path concatenates EVERY package .cpp into ONE translation unit
(`C:\Users\sblo\upp\out\Overlook\...\Overlook$blitz.cpp` #includes them all),
and IndCache.cpp (P7) deliberately duplicates five ScratchStore.cpp (P6)
file-scope names — `g_touches`, `TouchStampOf`, `BufGetU32`, `BufGetI64`,
`KeyDirRealized`. Separate TUs never noticed; the unity TU dies with C2371
redefinitions. Incremental builds hid this because the blob wasn't regenerated
until a HEADER changed (Common.h did).

Fix: renamed the IndCache-side internals with a Man-prefix (`g_man_touches`,
`ManTouchStampOf`, `ManBufGetU32`, `ManBufGetI64`, `ManKeyDirRealized`) —
internal linkage, zero external references, behavior identical; comment at the
helper block records why names must be package-unique. ScratchStore keeps the
canonical names.

Verification: p6-build-2 BUILD_EXIT=0; `-indcache` harness re-run after the
rename: **81/81 PASS**; download-only smoke run: clean exit 0, window lifecycle
correct, no teardown hang.

## 4. Old-cache deletion (job c) — state

The purge machinery is unconditional inside `ExportToCache` ("CORECACHE PURGED
entries=..."): ANY `-import` run deletes the entire corecache tree first, then
rebuilds from the `bin\data` zips. So the destructive half of #23 executes by
running `-import` — no separate deletion step exists or is needed. Approved by
Seppo 2026-12-23 ("Delete old, assuming that zips can be re-downloaded");
section 1 proves the assumption holds for all 21 FX pairs. The ~97 MT4-merge
symbol dirs will vanish from the cache tree; they are recoverable via `-merge`
from the still-present Weltrade-Demo `.hst` history (receipt-proven path).

`compress_v2` stays OFF for this rebuild (no explicit order to flip it); the
migration it was gated on is now executing, so flipping it is the natural NEXT
step pending Seppo's go.

## 5. Branch consolidation (Seppo caught the stale GitHub view — same session)

Seppo opened github.com/OuluLinux/Overlook, saw NO changes, and found both
`master` and `main`. Diagnosis: default branch = `master`, still parked at the
pre-tidy archive tip `b9a7c1a`; all 63 tidy commits (incl. today's) were on
`main`. The two histories diverged completely at the 2026-12-20 reconstruction
(master's 683 old-format commits are NOT ancestors of main), so merging was
impossible — but nothing was at risk: the old tree is exactly the tag
`archive/pre-tidy-2026-12-20`.

Executed per Seppo's "only master" order (2026-12-23):
1. Pushed the archive tag to origin FIRST (it existed only locally).
2. Force-moved `master` b9a7c1a -> 36932d1 (tidy tip); default stays master,
   so the GitHub front page shows current work with zero web-side fiddling.
3. Deleted remote `main`; local repo switched to master (upstream origin/master),
   local `main` deleted. A mid-checkout timeout (interactive unlink prompt over
   the Okular-locked tmp/21 md) left a stale index.lock + half-applied tree —
   recovered via `branch -f` + `symbolic-ref` + `reset --hard` (no worktree
   churn on the locked file; trees identical at the shared tip).
4. README.md + AGENTS.md rewritten for single-branch reality (stale two-branch
   wording removed; README reordered per Seppo: image near top, History LAST;
   added a 2026-12-21...23 history line and the BLITZ build caveat). Commit
   e7555d6, pushed.

Also killed: zombie `Overlook.exe -merge` PID 13088 (started 14:42:56 by the
earlier receipt-verification run; its work completed — receipt verified — but
the process sat in the known exit-idle teardown stall ever since).

Note: tmp/21-status-and-decisions.md could not be edited repeatedly (EPERM on
atomic rename) — RestartManager named **okular (PID 28364)** as the holder.
Seppo ordered it killed / closed it himself (file writable again); the
plain-language #29 rewrite landed with his option-(c) decision recorded
(2026-12-23), plus section-1/section-4 updates marking all three former
decision blockers resolved (#23 purge executing, #29 = option c, E2 = single
master branch).

## 6. Post-consolidation actions

- Purge-and-rebuild `-import` LAUNCHED (background, from bin\, log
  bin\tmp\import-purge-2026-12-23.log) — first live run of the new progress
  window through the parse sweep; CORECACHE PURGED fires at ExportToCache start.
- mgr synced + pushed (Plans 16de28d): task #10/E2 -> done (branch decision),
  task #23 -> in-progress with the zip-corpus verdict and migration state.
- Memory saved: uppbuilder BLITZ unity-collision pitfall (project memory).

## 7. Files touched

- src/Overlook/main.cpp — LoaderWindow controls/layout, CLI-phase-in-worker
  restructure, LoaderProgress bridge, arg wiring (dl_filter/do_merge/...).
- src/Overlook/Common.h — LoaderProgress declaration (+comment).
- src/Overlook/HistoricalData.cpp — hooks in DownloadAll (rewritten loop with
  up-front year harvest), Import scan loop (pre-counted folders), ExportToCache
  (purge/M1/TF phases).
- src/Overlook/IndCache.cpp — unity-safe internal renames (5 symbols + comments).
- Logs outside repo: C:\Users\sblo\OuluLinux\p6-build-1.log (failed),
  p6-build-2.log (green); bin\tmp\zip-sweep-2026-12-23.log,
  zip-sweep-smoke.log, indcache-rename-check.log.

## 8. Addendum -- stale-exe incident (2026-12-23, late)

Seppo reported: "LoaderWindow is on currently and it doesnt show progressbar
nor label." Diagnosis: bin\Overlook.exe was the OLD 14:42 build; the fresh
16:21 loader-UI build had linked into the config directory but the entrypoint
copy never landed. Root cause: uppbuilder's entry-copy step is not guaranteed
(project memory uppbuilder-windows-invocation, "Entry-copy is NOT guaranteed").
Fix applied: killed the running Overlook.exe (Windows locks the image), copied
the config-dir artifact over bin\Overlook.exe, relaunched -- Seppo confirmed:
"now i can see the progressbar and label, all good."

Standing rule reinforced: after EVERY build, compare bin\Overlook.exe
mtime/size against the "Build succeeded:" artifact path from the log before
declaring anything verified. It bit again during the seconds-unit conversion
(commit 9b2b3cb): the entrypoint stayed at the 16:21 loader build while the
fresh 16:44 artifact waited on the purge-rebuild import (PID 27204) holding
the lock; the copy is queued for import completion.