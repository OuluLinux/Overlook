@echo off
cd /d C:\Users\sblo\OuluLinux\Overlook
rem ============================================================================
rem Build the DecompWallStreet wrapper-main (uppsrc/DwsMain -> DwsMain.exe),
rem mgr task #36. Mirrors the repo-proven build_cachebudget_release.bat
rem recipe; deltas:
rem   - packages live under uppsrc/ (the conventional U++ root, one of
rem     uppbuilder's default local roots), so NO --add-root is needed for
rem     DwsPlugin/DwsMain -- bare names resolve like src\Overlook does.
rem   - target is DwsMain instead of src\Overlook.
rem Debug variant for crash diagnosis: drop --release (exe+pdb stay together
rem in the method output dir for dbg.exe symbolized stacks).
rem Run from anywhere; paths are absolute on purpose.
rem ============================================================================
call "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat" -arch=amd64 >nul
set "INCLUDE=C:\Users\sblo\vcpkg\installed\x64-windows\include;%INCLUDE%"
set "LIB=C:\Users\sblo\vcpkg\installed\x64-windows\lib;C:\Users\sblo\OuluLinux\Overlook\src\MailClient\lib;%LIB%"
Z:\home\sblo\OuluBSD\UppBuilder\uppbuilder.exe --umk C:\Users\sblo\upp\umk.exe --bazaarcore=Z:\home\sblo\OuluBSD\BazaarCore --add-root C:\Users\sblo\OuluLinux\ConvNetCpp\src --add-root Z:\home\sblo\OuluBSD\Aria\uppsrc --release DwsMain %*