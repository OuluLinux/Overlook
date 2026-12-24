@echo off
cd /d C:\Users\sblo\OuluLinux\Overlook
rem ============================================================================
rem Build the DecompWallStreet wrapper-main (dws/DwsMain -> DwsMain.exe) with
rem full debug symbols beside it (mgr task #36). Mirrors the repo-proven
rem ..\build_cachebudget_release.bat recipe exactly, with two deltas:
rem   - extra --add-root for this dws/ tree (not one of uppbuilder's default
rem     local roots: uppsrc/upptst/src/.)
rem   - target is DwsMain instead of src\Overlook
rem Run from anywhere; paths are absolute on purpose. Debug variant for crash
rem diagnosis: drop --release (keep exe+pdb together for dbg.exe stacks).
rem ============================================================================
call "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat" -arch=amd64 >nul
set "INCLUDE=C:\Users\sblo\vcpkg\installed\x64-windows\include;%INCLUDE%"
set "LIB=C:\Users\sblo\vcpkg\installed\x64-windows\lib;C:\Users\sblo\OuluLinux\Overlook\src\MailClient\lib;%LIB%"
Z:\home\sblo\OuluBSD\UppBuilder\uppbuilder.exe --umk C:\Users\sblo\upp\umk.exe --bazaarcore=Z:\home\sblo\OuluBSD\BazaarCore --add-root C:\Users\sblo\OuluLinux\ConvNetCpp\src --add-root Z:\home\sblo\OuluBSD\Aria\uppsrc --add-root C:\Users\sblo\OuluLinux\Overlook\dws --release DwsMain %*