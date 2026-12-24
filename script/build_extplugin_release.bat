@echo off
setlocal enabledelayedexpansion
rem ============================================================================
rem Build the external wrapper-main (uppsrc/ExtPluginMain -> ExtPluginMain.exe),
rem mgr task #36 (generic naming per Seppo 2026-12-24). Portable shape per
rem Seppo (2026-12-24): NO absolute user
rem paths -- everything derives from %USERPROFILE%, the repo root, or the
rem VS installer probe. Repo-relative convention: scripts live in ./script/.
rem
rem Tool discovery order (each overridable by env var, see below):
rem   uppbuilder : %EXT_UPPBUILDER% > %USERPROFILE%\OuluBSD\UppBuilder >
rem                Z:\home\<user>\OuluBSD\UppBuilder (Samba share of the
rem                Linux box; only place it exists today)
rem   umk        : %EXT_UMK% > %USERPROFILE%\upp\umk.exe
rem   BazaarCore : %EXT_BAZAARCORE% > %USERPROFILE%\OuluBSD\BazaarCore
rem   ConvNetCpp : %USERPROFILE%\OuluLinux\ConvNetCpp\src
rem   Aria       : %USERPROFILE%\OuluBSD\Aria  (repo ROOT is the add-root --
rem                packages sit directly there; its uppsrc/ subdir is stale)
rem   MSVC       : vswhere -latest installationPath > VsDevCmd.bat
rem
rem Debug variant for crash diagnosis: drop --release (exe+pdb stay together
rem in the method output dir for dbg.exe symbolized stacks).
rem Usage:  script\build_extplugin_release.bat [extra uppbuilder args]
rem ============================================================================

rem -- repo root = two levels up from this script (script/ sits at repo root)
for %%i in ("%~dp0..") do set "ROOT=%%~fi"
cd /d "!ROOT!" || (echo [ext-build] repo root not found: !ROOT! & exit /b 1)

rem -- uppbuilder (meta-builder driver)
set "UPPB=%EXT_UPPBUILDER%"
if not defined UPPB if exist "%USERPROFILE%\OuluBSD\UppBuilder\uppbuilder.exe" set "UPPB=%USERPROFILE%\OuluBSD\UppBuilder\uppbuilder.exe"
if not defined UPPB if exist "Z:\home\%USERNAME%\OuluBSD\UppBuilder\uppbuilder.exe" set "UPPB=Z:\home\%USERNAME%\OuluBSD\UppBuilder\uppbuilder.exe"
if not defined UPPB (echo [ext-build] uppbuilder.exe not found; set EXT_UPPBUILDER or clone OuluBSD/UppBuilder under %%USERPROFILE%%\OuluBSD & exit /b 1)

rem -- umk compiler driver
set "UMK=%EXT_UMK%"
if not defined UMK if exist "%USERPROFILE%\upp\umk.exe" set "UMK=%USERPROFILE%\upp\umk.exe"
if not defined UMK (echo [ext-build] umk.exe not found; set EXT_UMK or place it under %%USERPROFILE%%\upp & exit /b 1)

rem -- foundation assemblies + sibling roots (all under %USERPROFILE%; the
rem    build is fully local -- no Z: share needed once these clones exist)
set "BC=%EXT_BAZAARCORE%"
if not defined BC if exist "%USERPROFILE%\OuluBSD\BazaarCore" set "BC=%USERPROFILE%\OuluBSD\BazaarCore"
if not defined BC (echo [ext-build] BazaarCore not found; set EXT_BAZAARCORE & exit /b 1)
if not exist "!BC!" (echo [ext-build] BazaarCore path missing: !BC! & exit /b 1)
set "CVNET=%USERPROFILE%\OuluLinux\ConvNetCpp\src"
rem Aria packages sit DIRECTLY at the repo root (Aria\Aria.upp -- the
rem "staged/<name>" layout of OuluBSD/Aria tip 3652c2e); its uppsrc/ subdir
rem is stale, so add-root must be the repo root, NOT ...\Aria\uppsrc.
set "ARIA=%USERPROFILE%\OuluBSD\Aria"
if not exist "!CVNET!" echo [ext-build] warning: ConvNetCpp src not found: !CVNET!
if not exist "!ARIA!\Aria\Aria.upp" echo [ext-build] warning: Aria clone incomplete: !ARIA! (git clone git@github.com:OuluBSD/Aria.git %%USERPROFILE%%\OuluBSD\Aria)

rem -- MSVC environment via vswhere probe (no hardcoded VS version/edition)
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSPATH="
if exist "!VSWHERE!" for /f "usebackq delims=" %%p in (`"!VSWHERE!" -latest -products * -property installationPath`) do set "VSPATH=%%p"
if defined VSPATH (
	call "!VSPATH!\Common7\Tools\VsDevCmd.bat" -arch=amd64 >nul
) else (
	echo [ext-build] vswhere not found or no VS install; assuming prompt already vcvars-initialized
)

rem -- vcpkg runtime/build deps (PATH for DLLs at run time too)
set "INCLUDE=%USERPROFILE%\vcpkg\installed\x64-windows\include;%INCLUDE%"
set "LIB=%USERPROFILE%\vcpkg\installed\x64-windows\lib;!ROOT!\src\MailClient\lib;%LIB%"
set "PATH=%USERPROFILE%\vcpkg\installed\x64-windows\bin;%PATH%"

rem -- build target: our wrapper main (bare name resolves via the conventional
rem    uppsrc local root -- no --add-root needed for ExtPlugin/ExtPluginMain)
"!UPPB!" --umk "!UMK!" --bazaarcore="!BC!" --add-root "!CVNET!" --add-root "!ARIA!" --release ExtPluginMain %*
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" (echo [ext-build] FAILED rc=%RC% & exit /b %RC%)

rem -- runtime deploy: umk/uppbuilder have no post-build DLL step, but the
rem    exe imports libcurl.dll (pulled in transitively by Overlook). Place
rem    it beside every built ExtPluginMain.exe so debug runs under dbg.exe
rem    and plain launches both work without PATH surgery. Source mirrors
rem    the LINK order above: vcpkg's libcurl.lib wins when installed (it is
rem    first on LIB), else fall back to the repo-vendored pair -- keeps the
rem    .lib/.dll provenance consistent. Install via: vcpkg install curl.
set "CURLDLL=%USERPROFILE%\vcpkg\installed\x64-windows\bin\libcurl.dll"
if not exist "!CURLDLL!" set "CURLDLL=!ROOT!\src\MailClient\lib\LIBCURL.DLL"
if not exist "!CURLDLL!" (
	echo [ext-build] warning: no libcurl.dll source found; exe needs it on PATH at run time
) else (
	if exist "bin\ExtPluginMain.exe" copy /y "!CURLDLL!" "bin\libcurl.dll" >nul
	for /d %%d in ("bin\*") do if exist "%%d\ExtPluginMain.exe" copy /y "!CURLDLL!" "%%d\libcurl.dll" >nul
)
echo [ext-build] OK -- entrypoint: bin\ExtPluginMain.exe
endlocal