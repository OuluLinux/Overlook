@echo off
rem Boot-persistence launcher for the always-on sub-M1 recorder daemon (mgr #28).
rem 2026-12-25 corrections (bid-fold ruling 49d1dd9):
rem  - cwd MUST be Overlook\bin: that is where the production corpus actually
rem    resolves (tmp\subm1 stores, tmp\s1cap capture, tmp\s1rec.txt audit). The
rem    old repo-root pin pointed at a tree holding only __bench fixtures --
rem    verified 2026-12-25: root tmp\subm1 has 8 fixture dirs, bin\tmp\subm1
rem    has the 120 production dirs and the live rec_cursor timestamps.
rem  - exe is the CONSOLE build: the GUI entrypoints in bin\ predate the bid
rem    fold (Overlook.exe 12-23, OverlookApp.exe 12-24) and would silently
rem    re-write ask-side rows over the rewritten bid-side stores. The CLI
rem    entrypoint is rebuilt with every core change and carries the same
rem    BatchEngine daemon tail. Refuse to fall back to a stale GUI exe.
setlocal
cd /d C:\Users\sblo\OuluLinux\Overlook\bin
rem Guard: never stack a second daemon (console or GUI-spawned).
tasklist /fi "imagename eq OverlookCli.exe" /fo csv /nh 2>nul | findstr /i "OverlookCli.exe" >nul && exit /b 0
tasklist /fi "imagename eq Overlook.exe" /fo csv /nh 2>nul | findstr /i "Overlook.exe" >nul && exit /b 0
set "EXE=C:\Users\sblo\OuluLinux\bin\OverlookCli.exe"
if not exist "%EXE%" (
    echo s1rec-daemon: %EXE% missing -- rebuild OverlookCli before enabling the daemon. >&2
    exit /b 1
)
start "" "%EXE%" s1rec daemon 60 0 venue=weltrade
endlocal