# AGENTS - Overlook Guide

> **Start here:** the shared agent rules and repository map live in [OuluBSD/Map](https://github.com/OuluBSD/Map) (`AGENTS.md`). Read it first; this file adds Overlook-specific rules.

**Scope:** root of `OuluLinux/Overlook` and all subpackages.

## Branch model (single branch: `master`)

- `master` is the ONE branch. Since 2026-12-23 it carries the reconstructed tidy history (date-stamped commits staged from the cleaned tree on 2026-12-20, preserving the original author/committer dates of each era — timeline preservation is a hard requirement, the early dates prove pre-LLM-craze authorship), followed by real-dated development commits. All new development happens on `master`.
- The original untouched messy history (683 commits) is preserved by the tag `archive/pre-tidy-2026-12-20` (pushed to origin 2026-12-23) and the bundle snapshot `overlook-archive-2026-12-20.bundle` beside the checkout. Never rewrite or force-push the tag; treat it as immutable.
- History note: the tidy work originally lived on a separate `main` while `master` held the archive; per the owner's decision (2026-12-23) `master` was moved to the tidy tip and `main` deleted — one branch only.
- Pushing anything to origin, changing the GitHub default branch, or releasing: reserved to the repository owner's explicit decision.

## Architecture notes

- **MT4 bridge:** `plugin/libmt` (U++ client) ↔ `plugin/MQL4` (MT4-side script + RPC/file-server DLL loaded by MetaTrader). Ports: RPC 42000, file server 42100 (= port+100, see `MT4ConnectionDll.cpp`). The bridge stays — it enables cheap automated trading. Prebuilt DLLs are release artifacts, never tracked content.
- **Vendoring convention:** third-party libraries live under `plugin/` inside the assembly (authoritative examples: BazaarCore `staged/uppsrc/plugin`, upstream U++ layout). MailClient currently bundles a 2018 libcurl snapshot — replace it before any security-sensitive use.
- **SubWindowCtrl:** the XP-era internal-subwindow UI base exists ONLY in this repo. It is scheduled for cleanup and move to `OuluBSD/BazaarCore/uppsrc` with a provenance record. The ai-upp→Eon/Vfs descendants were template-converted and are NOT equivalent — never source from them, and never copy anything back into ai-upp (read-only archive).
- **Neural wiring:** `Neural.*`, `Scripts.*`, `Speculation.*` depend on external ConvNet packages — resolve from the sibling ConvNetCpp checkout (`OuluLinux/ConvNetCpp`) or live OuluBSD repos, never ai-upp.
- **News/calendar stack:** AriaScraper + Calendar scrape ForexFactory (and planned Dukascopy news) through `OuluBSD/Aria` (undetected-geckodriver Firefox); output is destined for the SweAgent LLM integration (mgr backlog F1).

## Hard rules

- **No Python in the toolchain anymore** — forked U++ C++ only. The legacy umk wrapper `script/build.py` was removed with the D1 root repoint (2026-12-20); builds go through `uppbuilder` (see README → Building). The gdown-based `script/download_data.py` flow is deprecated; its replacement is a C++ histdata.com downloader (plan task D4).
- **Plans/journals/tasks stay outside the repo** — gitignored `tmp/` for scratch markdown, mgr project `OuluLinux/Overlook` for tracking (root `~/SeppoPakonen/Plans`).
- **Layering:** dependencies only on same-or-lower layers per OuluBSD/Map; no new dependencies on removed/archived repositories.
- **Verify by building and running.** State what was built and ran; do not report changes as working from reading code alone. Dependency roots are repointed onto `uppbuilder` (task D1 done 2026-12-20: BazaarCore staged+modular roots via `--bazaarcore`, sibling `ConvNetCpp/src` and `OuluBSD/Aria/uppsrc` via `--add-root`; all 13 manifests dump-deps clean, ai-upp gone with the old build.py). Native compile-and-run verification remains open (task D3) — track-build health is Phase D work, not something to paper over.
- Commit after every completed task; granular history, no batching.