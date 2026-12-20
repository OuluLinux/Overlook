# Overlook

A silly project related to forex trading. It allows someone to tinker algos outside the limitations of MT4.

Don't do forex.

## What this is

Overlook is an Ultimate++ (U++) desktop application for forex algorithm research: live price ingestion from MetaTrader 4 through a local TCP bridge, historical M1 data import, ~75 hand-converted technical indicators plus custom oscillators, speculation/strategy aggregation, simulated brokerage, a multi-session server backend, and neural-experiment wiring on top of ConvNetCpp. The GUI uses the XP-era internal-subwindow design (`SubWindowCtrl`) that the author still prefers.

This branch (`main`) is the reconstructed, publishable history of the original repository. The untouched archive remains on `master`; full-fidelity history, dead ends and junk live there.

## History (2017–2026 — pre-LLM-craze era work)

- **2017-03-28** — Initial commit + import of the existing codebase (sppp): app skeleton, MT4 bridge sources, vendored HTML Tidy.
- **Apr–Oct 2017** — Core engine takes shape: indicators hand-converted from MQL4, DataBridge, System, SimBroker; the libmt MetaTrader/Brokerage client is implemented in June. Early experiments of this period (a NARX-library fork demo, the CommandBridge automation tool) did not survive; they are told here only.
- **2017-11-11** — SubWindowCtrl: "familiar MT4-like GUI" — floating subwindows inside one control, persistent profiles.
- **2018-01-14** — News & economic-calendar stack begins (Calendar + dynamic data; the cctz timezone vendor lands with its consumer). Myfxbook scraping lived Apr–Nov 2018 and was replaced by ForexSignal (squawk-signal scraper, Nov–Dec 2018); both were later deleted — the concept continues as the planned squawk→Whisper→agent pipeline.
- **Jun–Jul 2018** — Arbitrage module; peripheral-tools wave (MailClient, PushNotification, RemoteProto, Upkeeper) and the multi-session server layer.
- **Nov–Dec 2018** — Android remote-app burst (Gradle companion, "planned features completed") — excluded from this branch as a dead end, preserved on `master`.
- **Dec 2018 – Jan 2019** — Final pre-dormancy wave: Martingale, PatternMatch, webdriverxx vendor import, Scripts/GroupAutomation helpers, the Speculation signal engine.
- **2019–2025** — Dormancy (six years; zero meaningful activity).
- **2026-02-16/17** — AI-assisted revival: ConvNetCpp dependency port, Aria (undetected-geckodriver Firefox) scraping integration, test suites, build tooling, repo hygiene.
- **2026-09-10** — HistoricalData import module (Dukascopy-style ASCII zips → master timeline → DataBridge caches).
- **2026-12-20** — This reconstruction: staged clean history, documentation, hygiene.

**Provenance:** every commit on this branch was restamped on 2026-12-20 with the original author/committer dates of the era it represents; contents are the final cleaned versions from `master@b9a7c1a`. Similar commits on original dates — deliberate: the timeline is the evidence that this work predates the LLM craze. Untouched archive: `master` branch, plus the bundle snapshot `overlook-archive-2026-12-20.bundle` kept beside the checkout; tag `archive/pre-tidy-2026-12-20`.

## Running the MT4 bridge

1. Copy the released `MT4ConnectionDll.dll` into your MT4 `MQL4/Libraries` folder and `src/plugin/MQL4/MT4Connection.mq4` into `MQL4/Scripts` (DLLs ship as release artifacts; they are not tracked in-repo). Allow DLL imports in MT4 if asked.
2. Run the MT4Connection script ("Load Server History" workflow). The DLL starts an RPC server on port **42000** and a file server on port+100 (**42100**) inside `terminal.exe`. Verified against the current Weltrade build on 2026-12-20.
3. Start Overlook — it connects to 127.0.0.1:42000 when configured to wait for MT4. Restart MT4 after loading server history so the data is saved to disk.

## Historical data

Free M1 bars: histdata.com (MetaTrader 1-minute format). The built-in C++ downloader (`HistDataDownloader`) replaces the old Python/gdown flow — **no Python anywhere in the toolchain**. Zips are saved as `data/<SYMBOL>/HISTDATA_COM_MT_<SYMBOL>_M1<YEAR>.zip`; `HistoricalDataImport` (CLI `-import`) parses both the current comma/dot-date CSV dialect and the legacy semicolon GDrive-era format into DataBridge caches.

```
Overlook.exe -internetdata 1                      # sweep all trading-universe symbols
Overlook.exe -internetdata 1 -dlsymbol EURUSD     # one symbol (comma-separated list allowed)
Overlook.exe -internetdata 1 -import              # download, then import into caches
Overlook.exe -internetdata 0 -import              # import existing zips only
```

Downloads are resume-safe (existing zips are skipped, so an interrupted sweep just re-runs), spaced ~2.5 s apart as etiquette toward the free service, and retried with backoff. Verified live on HX90, 2026-12-20: full EURUSD 2000–2025 sweep, byte-identical to a PowerShell reference download.

## Building

The build driver is [`uppbuilder`](https://github.com/OuluBSD/UppBuilder) (Tier 2 meta-builder / umk orchestrator) over BazaarCore's foundation assemblies — natively on Windows (MSVC) and on POSIX. The legacy Python wrapper (`script/build.py`) is removed; **no Python in the toolchain**. From the repository root, with dependency roots pointing at your checkouts:

```
uppbuilder --bazaarcore=<BazaarCore> --add-root <sibling>/ConvNetCpp/src --add-root <Aria>/uppsrc Overlook -r
```

- `--bazaarcore` supplies the staged U++ foundation (Core, Ctrl/Core+Lib, Painter, Draw, plugin/zip/png, Core/Rpc, Core/SSL) plus `Docking` and `Core/AiCommon`.
- ConvNet/ConvNetCtrl resolve from the sibling `ConvNetCpp` checkout; Aria from `OuluBSD/Aria` — **never** from `ai-upp` (read-only archive; policy).
- Packages under `src/plugin/` take path-form target names: `plugin/libmt`, `plugin/tidy`, `plugin/cctz`, `plugin/webdriverxx`, `plugin/MQL4/MT4ConnectionDll`.
- On Windows, run from a vcvars-initialized prompt; if `umk` is not on `PATH`, pass `--umk <path>` (typical: `%USERPROFILE%\upp\umk.exe`). Smoke-proven 2026-12-20: `plugin/MQL4/MT4ConnectionDll` builds clean in ~11 s.
- Windows additionally needs the bundled 2018 libcurl import lib on the linker search path: `set LIB=%CD%\src\MailClient\lib;%LIB%` (MailClient.upp selects `LIBCURL.lib` for WIN32 MSC, system `curl` elsewhere). The vendored snapshot is due for replacement with a maintained curl (vcpkg install was blocked 2026-12-20 by no direct HTTPS egress); copy `src\MailClient\lib\LIBCURL.DLL` next to the built exe to run it.
- Verified 2026-12-20 on HX90 (Windows/MSVC): all 13 manifests resolve with zero `NOT FOUND`. Native compile-and-run verification of the full app is tracked as Phase D work.

## Repo rules

Agent-facing rules in [`AGENTS.md`](AGENTS.md), following the [OuluBSD/Map](https://github.com/OuluBSD/Map) conventions. Short version: plans and journals live OUTSIDE this repo (gitignored `tmp/` for scratch; the mgr project `OuluLinux/Overlook` for tracking); verify changes by building and running.

![Classic view](docs/classic.jpg)