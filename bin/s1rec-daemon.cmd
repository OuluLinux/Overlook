@echo off
rem Boot-persistence launcher for the always-on sub-M1 recorder daemon (mgr #28).
rem cwd MUST be the Overlook repo root: the daemon resolves tmp\subm1 (capture),
rem tmp\s1cap stores and tmp\s1ondemand.txt audit relative to the launch cwd.
cd /d C:\Users\sblo\OuluLinux\Overlook
setlocal
rem Guard: never let boot persistence stack a second daemon on a manual one.
tasklist /fi "imagename eq Overlook.exe" /fo csv /nh 2>nul | findstr /i "Overlook.exe" >nul && exit /b 0
set "EXE=bin\MSVS26x64-Blitz-Gui-Msc-Mt-Overlook_App-Release-Win32\Overlook.exe"
if not exist "%EXE%" set "EXE=bin\Overlook.exe"
start "" "%CD%\%EXE%" -s1rec daemon 60 0 venue=weltrade
endlocal