# venv + pip runbook (Windows HX90 and Linux)

Standing rules this document serves:

- Python is **ops tooling only** — never part of any repo build or the
  Overlook/data pipeline (the no-Python-in-toolchain rule). Tools like
  yt-dlp, pefile, capstone live in a venv outside every repo.
- One venv per box, kept at the user home: `~/venv` on both platforms.
- Install new packages on demand; re-record them here so the environment
  stays reconstructable.

## Current environment facts (verified 2026-12-26, HX90 Windows)

- Interpreter: Python 3.15.3 (MSC v.1952 64-bit), venv at `C:\Users\sblo\venv`
- pip 26.3, online installs verified working
- Top-level packages (`pip list --not-required`):
  capstone 5.0.9, pefile 2024.8.26, pillow 13.0.0, pymupdf 1.28.2,
  pypdf 7.4.2, r2pipe 2.1.0 (radare2 BINARY not installed — unusable),
  yt-dlp 2026.12.12
- Old py314 venv preserved untouched at `C:\Users\sblo\venv_py314_old` —
  do not delete without asking Seppo.

## Windows (HX90)

### Create / recreate the venv

```bat
:: from any cmd.exe prompt — %USERPROFILE% expands natively, no Cygwin needed
py -3.15 -m venv %USERPROFILE%\venv
:: OR if launching python directly by full path:
C:\Python315\python.exe -m venv %USERPROFILE%\venv
```

Recreating wipes site-packages; reinstall from the package list above.

### Use it WITHOUT activating (preferred for scripts/automation)

Activation is only convenience; scripts should call the interpreter by path
so they never depend on shell state:

```bat
%USERPROFILE%\venv\Scripts\python.exe script.py
%USERPROFILE%\venv\Scripts\yt-dlp.exe <args>
```

Gotcha: on this box invoking an exe via Start-Process or direct call can leave
`$LASTEXITCODE` null in PowerShell wrappers — use the Start-Job capture pattern
(see memory powershell-startjob-cli-capture) when verdicts must key off exit codes.

### Activate interactively (cmd or PowerShell)

```bat
:: cmd.exe
%USERPROFILE%\venv\Scripts\activate.bat

:: PowerShell — one-time policy lift may be needed for the activate script
%USERPROFILE%\venv\Scripts\Activate.ps1
```

Deactivate with `deactivate`.

### pip usage

```bat
%USERPROFILE%\venv\Scripts\python.exe -m pip install <package>       :: add
%USERPROFILE%\venv\Scripts\python.exe -m pip uninstall <package>     :: remove
%USERPROFILE%\venv\Scripts\python.exe -m pip list --not-required     :: top-level audit
%USERPROFILE%\venv\Scripts\python.exe -m pip freeze > requirements.txt :: full snapshot
```

Always prefer `python -m pip` over the bare `pip.exe` shim — it cannot target
the wrong interpreter that way.

## Linux (.57 Gentoo and siblings)

Same layout, POSIX paths:

```sh
# create once
python3 -m venv ~/venv

# use without activating (script-safe)
~/venv/bin/python script.py

# activate interactively
source ~/venv/bin/activate
deactivate            # when done

# pip usage — identical verbs
~/venv/bin/python -m pip install <package>
~/venv/bin/python -m pip list --not-required
~/venv/bin/python -m pip freeze > requirements.txt
```

On Gentoo, if the system python lacks `ensurepip`, bootstrap with
`emerge-dev-python` variants or use `virtualenv` as fallback. (Unverified on
.57 specifically — check before relying.)

## Cross-platform hygiene

- Keep the package list above current: after ANY `pip install`, re-run
  `pip list --not-required` and paste the delta into this file's facts block.
- Reproduce a fresh box from scratch: create venv, then
  `python -m pip install -r requirements.txt` (generated from freeze).
- Never commit venv contents into a repo; never let a venv path leak into
  build manifests (umk/uppbuilder/CMake alike).
- Windows note: `%HOME%` is hijacked to `C:\cygwin64\home\sblo` system-wide —
  anything resolving "~" through Cygwin ssh/git looks in the wrong place. For
  Python tooling this rarely matters because paths above are absolute, but
  keep it in mind when a tool "loses" its config.