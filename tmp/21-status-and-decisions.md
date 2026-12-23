# Status & decisions — Overlook storage-v2 and beyond (2026-12-23)

Verbose companion to the chat-side queue summary. Sections: (1) full queue with
evidence, (2) the live merge-receipt run just executed, (3) the Plans-path survey
Seppo pointed at (both mounts), (4) what needs his decision vs what proceeds
autonomously.

---

## 1. What is left in the queue (detailed)

### DONE and committed (no action needed)

Storage-v2 phases P1-P9 (mgr tasks #17-#34) plus the #24 structured-merge-receipt
add-on. Every phase shipped headless-first with its own golden harness and was
regression-checked against all prior harnesses before commit:

| Phase | Task(s) | Commit | Harness |
|---|---|---|---|
| P1 registry | #17,#18 | cc4b8c4, 782209a | -venues live-verified |
| P2 codecs | #19,#20,#21 | 624ce56..222e081 | -codecbench A/B, default bitmapvarint |
| P3 class-A v2 | #22,#23(protective),#24 | 33bf4d2..+receipts | -v2rt 40/40, -v2audit CLEAN census |
| P4 L1 tiering | #25,#26 | (P4 commits) | -l1bench 36, -l1wire 37/37 |
| P5 sub-M1 | #27,#28(core),#29(core) | (P5 commits) | -subm1bench 32/32, -s1rec, -s1derive 59/59 |
| P6 windowing+scratch | #30,#31 | 4d6d7e2 | -winpolicy 29/29, -scratchbench 82/82 |
| P7 IndCache | #32(module) | 6901671 | -indcache 81/81 |
| P8 routing | #33 | 81ff5a6 | -orderroute 27/27 |
| P9 render boundary | #34 | bfc89e4 | -viewbound 29/29 |
| receipts add-on | #24 wiring | d4608df+ea2e38c | -mergereceipt 19/19 + live proof |

mgr statuses synced for all of the above; Plans repo committed through
`33b31ad`/merge `4b0e4bf`.

### RESOLVED 2026-12-23 (all three former "awaits decision" items settled by Seppo)

**#23 P3 destructive purge half — UNBLOCKED, EXECUTING.** Seppo ordered
"Delete old, assuming that zips can be re-downloaded" (2026-12-23). The earlier
fact-base claim ("zips do not exist for most symbols") was WRONG and is
corrected: two live resume-safe sweeps proved the histdata corpus COMPLETE —
`saved=0 skipped=477 unavailable=21 failed=0`, i.e. all 477 year-zips for the
full 21-pair allowed universe are on disk in bin\data\. The ~97 extra cached
symbol dirs are MT4 `.hst`-merge symbols that never had histdata zips; they are
recoverable via `-merge` from the Weltrade-Demo history dir (still present).
The purge is unconditional inside ExportToCache ("CORECACHE PURGED"), so the
D1 migration = run `-import`: launched 2026-12-23 (first live run of the new
loader-window progress UI), followed by a `-merge` re-overlay. compress_v2 stays
OFF until Seppo explicitly flips it after the rebuild verifies.

**#29 GUI timeframe increment — what is left, and the decision (now MADE).**

What is DONE: the sub-minute timeframes (S1 = 1-second bars, plus S5/S15/S30)
are already derived correctly server-side from the recorded tick stream and
proven headless (`-s1derive` 59/59 PASS). The bars exist; nothing about the
derivation itself is open.

What is MISSING: the GUI timeframe selector cannot show or open S1...S30 charts
yet — and before that wiring can ship safely, one question about an existing
helper had to be answered.

The question, plainly: several indicators ask the system *"how many minutes is
one bar of this chart?"* (`GetMinutePeriod`) and then branch on the answer —
e.g. skipping computation when the chart is too fast, or scaling a threshold by
bar length. Until now every chart was M1 or slower, so that number was always
a whole number >= 1. If users can open an S1 chart, the honest answer for it is
"one second" = 1/60 of a minute — a fraction none of the six guarded
indicators has ever seen. Three candidate meanings were on the table:

- **(a) Round up to whole minutes** (S1 reports 1 minute): guards keep working
  untouched, but the reported granularity lies (an S1 chart looks exactly like
  an M1 chart to every indicator).
- **(b) Report true fractional minutes** (S1 reports 0.0167): exact, but all
  six guards must be audited for divide-by-zero / threshold behaviour below 1
  before shipping.
- **(c) Refuse sub-minute charts to those indicators** (guards named-refuse
  S1..S30): smallest change, fails safe and visibly.

**SUPERSEDED — Seppo changed direction later the same day (2026-12-23):**
instead of refusing sub-minute charts, change the fundamental unit itself —
*"that whole function might need to be changed... Most likely it should be
removed or changed to GetSecondPeriod and we would convert that period integer
to second based everywhere it currently uses M1."* Plus, for future MT4/MT5
import code: unit-explicit function names so nobody ever has to guess
"is it seconds or is it minutes". Options (a)/(b)/(c) above are moot: in a
seconds-based world S1 is simply `1` — no fractions, no refusals needed.

**PHASE 1 EXECUTED — commit 9b2b3cb (2026-12-23).** Seconds is now the single
canonical period unit:
- Periods table registered in seconds unconditionally — one explicit x60 lives
  at the broker boundary (`System.cpp`). The dormant `flagSECONDS` build
  variant is collapsed/removed everywhere (including its now-meaningless
  `GUI MT SECONDS` mainconfig row in Overlook.upp); offline-import fallback
  table converted to seconds; `AddPeriod`'s "first period == 1 (minute)"
  anchor relaxed to `period > 0` (grep-verified nothing reads periods[0]).
- `GetMinutePeriod()` -> `GetSecondPeriod()`; all 12 indicator arithmetic
  sites converted with numerical identity on every existing minute TF; the
  week-slot bucket math now carries seconds-of-bar too, so it stays exact
  when sub-minute rows arrive.
- Unit-explicit names (Seppo's rule for future import code): broker layer
  `GetTimeframe` -> `GetTimeframeMinutes` (VALUES unchanged — mt_snapshot.bin
  and the terminal RPC domain stay byte-compatible); `Core::GetTimeframe`
  documented as table INDEX, not a duration; ambiguous `tfmin`/`tf_mins`
  locals+members renamed `tfsecs`/`tf_secs`.
- Import layer (`HistoricalData`) works in seconds end-to-end; `FloorBucket`
  deliberately keeps a documented MINUTE-domain parameter (callers pass
  `secs / 60`) because imported history is minute-granular and its constants
  are day/week/month keyed.
- Verification: release BLITZ build clean (p6-periodsecs-build-1.log,
  "Build succeeded"); entrypoint copy to bin\Overlook.exe deferred while the
  purge-rebuild import (PID 27204) holds the lock. Runtime harnesses + smoke
  ride with that completion.
- **No cache impact by design:** TF row names and ORDER are unchanged, so
  every existing tf index — and therefore every cache directory key
  (`0-<sym>-<tfi>-...`) — stays valid. Zero purge needed for this change.

**PHASE 2 (stays with #29):** add S1/S5/S15/S30 rows to the periods table +
GUI timeframe-selector wiring + the per-TF cache-dir redirect seam + whatever
purge/rebuild an index shift requires. Until that lands, sub-minute charts
simply cannot be selected (no refusal machinery was ever built — none is
needed now).

The second, smaller piece needs NO decision: derived-TF caches must live under
their own cache-directory key so S1..S30 data can never collide with M1 files
(the "cache_dir redirect seam"). Mechanical — it rides with phase 2.

**Cleanup-project stragglers (phases 3-6, open since 2026-12-20):**
- E1 mirror sync both sides — Windows/Z: and Linux sides of the repos; mechanical
  once scheduled (this session already exercised the Z: side heavily).
- E2 GitHub default-branch — **DECIDED+EXECUTED 2026-12-23**: ONE branch only
  (`master`, per Seppo). Master force-moved from the archive tip to the tidy
  tip (was on separate `main`); `main` deleted locally+remotely; untouched
  683-commit history preserved under tag `archive/pre-tidy-2026-12-20` (pushed)
  + bundle. Default stays master → front page shows current work. README/AGENTS
  rewritten for single-branch reality (commit e7555d6).
- C-X extract SubWindowCtrl to BazaarCore — code move across repos; no decision,
  just sequencing (touches build roots on both machines).
- D4 C++ HistData downloader — the histdata.com fetcher exists inside Overlook
  (HistDataDownloader in HistoricalData.cpp, protocol verified live); this task
  is standing it up as its own tool if wanted. Mostly redundant now.
- F1-F4 (Aria/SweAgent news integration, squawk-Whisper pipeline, MQ4 byte-compiler
  spike, literature pass) — research-line tasks, no decisions pending, all parked
  behind the trading-science direction.

### BLOCKED ON LIVE INFRASTRUCTURE (work ready, environment not)

**#28 S1 recorder daemon-loop tail.** The pure fold (gap-free, PROV_EMPTY-marked
thin seconds), deterministic synth tape, venue-offset day stamps, and the REAL
AUDUSD askbid replay (10/10 PASS, 9283 quotes -> 55k-second store) all shipped.
The always-on daemon loop (port+100 RPC tail + cursor persistence + venue offset +
multi-symbol fan-out) needs a LIVE MT4 bridge session — i.e., the Weltrade terminal
running with the script loaded. Also gated by the CodecRegistry idempotency fix
(0765d75) which removed the multi-store crash that would have hit it immediately.
**No decision needed — needs the terminal up when Seppo wants recording to start.**

### WIRING INCREMENTS (seams recorded, ride the next live windows)

**#32 IndCache production wiring into CreateCore.** Module + validity machine +
cap sweep done (81/81). Wiring seams recorded in tmp/17-p7-worklog.md:
SystemQueue.cpp:383-384 (CreateCore LoadCache funnel), StoreCache sites,
ScriptCore automation queue as IDC_AUTOMATED stamper. Today Process ALWAYS
Refreshes, so caches never skip recomputation — MT4-parity fast restart materializes
only after this wiring. Value-tier capping + restamp-token source deferred to the
wiring increment WITH live verification. **No decision needed.**

**#25 residual production-Pin wiring.** L1 Pin/Unpin refcounts proven hostile-sweep
hard (37/37); remaining piece is pinning real chart-band cores through CacheBudget
priority bands in the live GUI path. Rides with #32's live window.

**ViewBoundary first consumer.** Contract shipped (#34); the graph overhaul (§9,
lab-owned timing) designs its API against it. Nothing to decide now.

### OPEN LAB-REPORTED ISSUE

**Issue #1**: all-symbols lockstep iterator untested — needs block-and-queue write
semantics defined. Sits with the lab side of the EA brief; no Overlook action until
their contract detail lands.

---

## 2. The live merge-receipt run (added per request)

Executed 2026-12-23 on Seppo's order: `-merge` against the live Weltrade-Demo
history dir (`%APPDATA%\MetaQuotes\Terminal\92DAB...\history\Weltrade-Demo`,
119 M1 .hst candidates). Logs: bin\tmp\merge-run-2026-12-23.log and -23b.log.

**Outcome (identical across both runs — second run regenerated the corrected
receipt):** merged_syms=2, skipped=117, patches=190, tf_rebuilt=16.

- **EURUSD** (sym 46): merged=yes, offset_s=-25200, rows_in==rows_out=9,326,202
  (timeline invariant), accepted=84, conflicts=64,915 (histdata outranks server
  feed), missed_before=1, missed_after=29,836; hygiene clean (0 ordering violations,
  0 duplicate stamps); gap census 124 gaps, max 6,191,340 missing minutes, top
  6191340/2517180/176460; span 1419414480->1434018120 (Dec 2014-Jun 2015);
  prov reload OK, census EMPTY=605539 IMPORT_REAL_M1=8720579 SERVER_REAL_M1=84;
  all 8 aggregate TFs rebuilt, every prov reload OK, AGG_MIXED buckets counted
  per TF (M5:81 ... W:11).
- **USDJPY** (sym 102): same shape — accepted=106, conflicts=47,180,
  missed_after=10,268, reload OK everywhere.
- **117 skipped** (stocks, energies, crypto-ish CFDs, recent-months _i series):
  every one refused PROBE WEAK by name with zero writes; receipt renders each
  refusal inline + one aggregated `SKIP count=117` line. Receipt: 51,927 bytes,
  119 sections, at bin\tmp\merge-receipt.txt.

Gap-number caveat (documented in tmp/20-merge-receipts-worklog.md addendum): the
huge top-gap values are honest post-merge payload shape — accepted server bars
land sparsely inside the 2014-2015 deep-history window, so consecutive landed
bars sit years apart. The census describes what IS there.

**Defect caught by the live run** (why live proofs matter): fully merged symbols
first rendered `merged=no` — the wiring set every field but never `sec.merged = true`
(goldens test the renderer, not the production flag path). Fixed in ea2e38c,
regenerated receipt verified merged=yes with all figures unchanged (re-patch
idempotent: rows already SERVER_REAL_M1).

Measurement-layer note (standing rule): these numbers describe DATA integrity of
the merged cache — they say nothing about strategy behaviour; no backtest claims
are made or implied anywhere in this document.

---

## 3. Plans-path survey (both mounts, per Seppo's pointer)

The six paths resolve to THREE real directories: `Z:\home\sblo\...` (HX90 Windows
view) and `~/...` on macmini-gentoo (192.168.1.57) are the SAME ext4 filesystem
seen from two machines — so ssh-side and Z:-side listings agree by construction
(verified side-by-side this session).

- **~/SeppoPakonen/Plans** (= Z:\home\sblo\SeppoPakonen\Plans) — THE mgr data
  root (github.com:SeppoPakonen/Plans). Contains README.md, AGENTS.md, org dirs
  OuluBSD/, OuluLinux/, personal/, SeppoPakonen/, scratch-notes/. Shared with
  other agents: currently holds 20 uncommitted FOREIGN edits (DeepCFR task x5,
  ai-upp package deletions x9, DeepCFR memory files x6 untracked) alongside our
  committed Overlook sync.
- **~/OuluLinux/Plans** — separate, smaller: `v2/` and `gnusima/` trees. Not the
  mgr root; untouched by mgr workflows.
- **~/OuluBSD/Plans** — AGENTS.md + OuluBSD/ subtree; another agent's planning
  area, likewise outside mgr.

**Plans-root git incident + recovery (recorded honestly):** committing our task
sync hit a non-fast-forward (another party pushed MercorReviewer work). The
`pull --rebase` autostash then failed mid-reset on the Z: mount ("File exists"
on the ai-upp package paths) and the autostash dropped from the stash list —
costing the foreign DeepCFR task edits from the working tree. Recovered exactly:
the dangling autostash object (0960e2a) still held them; surgical path-scoped
`git diff | git apply` restored the 5 DeepCFR files byte-identical (verified:
diff vs stash = 0 lines), stale `.git/rebase-merge` metadata cleared, foreign
dirty set returned to its pre-incident 20 entries. Integration finished via
targeted MERGE (not rebase — merge only checks out the incoming MercorReviewer
paths, never touching foreign dirty files): pushed as 4b0e4bf containing our
task sync (33b31ad) + their first-review outcome.

**Lesson adopted:** never `pull --rebase` (even with autostash) in shared repos
mounted over Z:/Samba while foreign uncommitted edits exist — path-scoped merge
instead. Saved to project memory.

---

## 4. Does this need decisions? (Seppo's question, answered per item)

**Nothing — all three former blockers were settled by Seppo on 2026-12-23:**
1. **#23 purge**: "Delete old" ordered; zip corpus proven complete beforehand;
   purge-rebuild `-import` EXECUTED+VERIFIED 2026-12-23 (`CORECACHE PURGED
   entries=1067`, `IMPORT FINISHED`; section 1 has the detail). compress_v2
   micro-decision **SETTLED**: Seppo flipped it ON 2026-12-23 (runtime ini
   `bin\tmp\overlook.ini` + code default both true). `-merge` P3 re-overlay
   launched on the seconds-binary afterwards.
2. **#29 period-unit semantics**: option (c) was chosen, then SUPERSEDED the
   same day — Seppo ordered the underlying unit changed to seconds
   (`GetSecondPeriod` everywhere, unit-explicit names for future MT4/MT5
   imports). Phase 1 executed 2026-12-23 (commit 9b2b3cb, full write-up in
   section 1); S-row entries + GUI timeframe wiring remain as #29 phase 2.
3. **E2 default-branch**: single branch `master` executed (section 1 stragglers).

**NO — proceed autonomously whenever you want them scheduled:**
- #32/#25 production wirings (live-window work, seams documented; I can take them
  when a GUI/live session is available).
- #28 daemon tail (needs only the MT4 terminal running; zero design freedom left).
- C-X SubWindowCtrl extraction, E1 mirror sync (mechanical), D4 downloader
  stand-up (mostly redundant — existing embedded HistDataDownloader may close it).
- F1-F4 research line (parked by direction, not by questions).
- Issue #1 lockstep iterator (lab-side contract detail pending).

**Already decided and executing:** everything in section 1's DONE table + the
receipt add-on; no reopening intended.