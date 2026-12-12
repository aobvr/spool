# MS3 gate: the live master

Run on 2026-12-12, 12:35 to 14:10 (UK), after every MS3 build task (T3.01 to T3.08, and T3.09h, the harness part of T3.09) had passed its verifier. The tree was `91e4ad2` plus the uncommitted MS3 work, which was committed per task after this gate. Nothing else was running. FL Studio and Ableton Live were not running at any of the gate's checks (`Get-Process` before the first build, before the GUI pluginval run and before the install).

## Verdict

Green. Every automated MS3 check passes at the end:

- the clean build (568 steps, no compiler or linker warning);
- both fast-test runs, 640 of 640 each, with no difference between them;
- the benchmark, 9 of 9, on a quiet machine;
- pluginval at strictness 10, headless (25 of 25) and with the GUI tests (32 of 32);
- Steinberg's validator, 537 passed and 0 failed;
- the static runtime check, on the dev module and on a release build.

The release preset builds the Deck with its PDB beside the bundle, and the release-identity Deck passes both validators too. The dev identity is reinstalled in `C:\VST\VST3\Spool Dev` from the tree that was tested.

- **No check failed**, so the gate made no fix for a failed check.
- **The verifiers' minor points.** The gate fixed or closed 25 of the 42, some in part, each fix with a test that fails without it (shown by a mutation or by the old code), including two code changes: a one-block PPQ glitch just before FL's loop wrap is no longer a seek (MS1's behaviour, lost in T3.02), and a print is never named with the key of an older export of the same file. The rest are listed at the end, with the reason for each.
- **The task audit.** T3.08 is done. The other tasks are done with gaps: the steps that need FL, the user's ears or the user's look, and open design decisions.
- **Still to do.** The FL session (T3.07's screenshot, T3.09's test projects, renders and comparisons, the MS3 checklist and the Live smoke test), then T3.10.

## Commands

The build and the tests ran through the build helper `lane.ps1`, which runs the plan's own `.cmd` scripts from the repository at below-normal CPU priority:

```
Remove-Item -Recurse -Force build\dev
powershell -NoProfile -ExecutionPolicy Bypass -File lane.ps1 -Action plan -PlanArgs "build.cmd dev"
powershell -NoProfile -ExecutionPolicy Bypass -File lane.ps1 -Action plan -PlanArgs "test.cmd dev"      (twice)
powershell -NoProfile -ExecutionPolicy Bypass -File lane.ps1 -Action plan -PlanArgs "test.cmd dev bench" -Priority Normal
powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Preset dev -Plugin Deck
powershell -NoProfile -ExecutionPolicy Bypass -File tools\validator.ps1 -Preset dev -Plugin Deck
powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Preset dev -Plugin Deck -WithGui
tools\env.cmd && dumpbin /dependents "...\Spool Deck (dev).vst3\Contents\x86_64-win\Spool Deck (dev).vst3"
cmake --preset release -B build\gate-release, then cmake --build build\gate-release --target SpoolDeck_VST3
powershell -NoProfile -ExecutionPolicy Bypass -File tools\validator.ps1 -BuildDir build\gate-release -Plugin Deck -Validator build\dev\bin\validator.exe
powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -BuildDir build\gate-release -Plugin Deck
powershell -NoProfile -ExecutionPolicy Bypass -File tools\install.ps1 -Identity dev -Preset dev
```

- **Order.** A first clean build and one fast-test run came first, to find any failure early: 634 of 634 passed (460 s). The gate then made its fixes and checked them in its own tree, `build\gate-fix`. Everything below comes from a second clean build of `build\dev` with every fix in place.
- **Priority.** The PowerShell scripts ran through a small launcher at below-normal priority. The release tree was configured and built by a copy of the helper that uses the release preset.

## Results

### Build: `tools\build.cmd dev`, from an empty `build\dev`

| | |
|---|---|
| Result | Exit 0 in 2 min 25 s (13:33:49 to 13:36:14): configure 22.6 s, then 568 build steps (520 at the MS1 follow-up gate) |
| Warnings | None from the compiler or the linker. As before, `vcvars64.bat` reports that `vswhere.exe` is not recognised, and libsamplerate's `CMakeLists.txt` raises a CMake deprecation warning |
| Pins | The configure checked every pinned dependency against `cmake\deps.cmake` and passed |
| At the end | After the runs below, a second `build.cmd dev` reported `ninja: no work to do`: the tree tested and installed is the one built |

### Fast tests: `tools\test.cmd dev` (every label but bench, fakehost-stress and matrix)

| Label | First run, before the fixes (12:40) | Run 1 (13:37) | Run 2 (13:44) |
|---|---|---|---|
| core | 380 / 0 | 384 / 0 | 384 / 0 |
| deck | 131 / 0 | 133 / 0 | 133 / 0 |
| fakehost-deck | 58 / 0 | 58 / 0 | 58 / 0 |
| fakehost-self | 32 / 0 | 32 / 0 | 32 / 0 |
| flchecks | 2 / 0 | 2 / 0 | 2 / 0 |
| install | 2 / 0 | 2 / 0 | 2 / 0 |
| probe | 26 / 0 | 26 / 0 | 26 / 0 |
| validator | 2 / 0 | 2 / 0 | 2 / 0 |
| pluginval | 2 / 0 | 2 / 0 | 2 / 0 |
| **All, passed / failed** | **634 / 0** (460 s) | **640 / 0** (420 s) | **640 / 0** (423 s) |

- **The labels overlap** in one test: `validation.selftest` carries both validator and pluginval.
- **The 6 new tests** are the gate's: 4 core cases and 2 deck cases (see "The gate's fixes"). The gate's new sections inside deck.5 and deck.7 add no test of their own.
- **Skips and flaky tests.** No test was skipped, and the two runs agree test for test.
- **The timing-dependent scenarios** passed in both runs, under both fake-host programs. In run 1: deck.11.behind 3.05 s, deck.16 3.29 s, deck.12 19.7 s, deck.5 17.5 s (12 to 13 s before the gate's two new deck.5 checks).
- **fakehost-deck in parallel** (T3.02's verifier: SIGSEGV in 3 of 6 runs at `-j 4`). With T3.08's fix to the log folder's pruning in the tree, it passed 6 of 6 parallel runs in the gate's tree and 4 of 4 in `build\dev` (`CTEST_PARALLEL_LEVEL=4`, 41 to 56 s each). The plan's command runs it serially, as before.

### Benchmark: `tools\test.cmd dev bench`, at normal priority

9 of 9 passed in 21.4 s (7 in the MS1 follow-up gate; the new ones are T3.02's loop slip and T3.06's key analysis). FL was closed, and by the benchmark's own reading the machine was 7 to 17 % busy. Every pass line holds.

| Benchmark | MS1 follow-up gate (FL running, 47 to 60 % busy) | MS3 gate (quiet) | Pass line |
|---|---|---|---|
| **64-tap reader, r = 1.12, one stereo voice** | 0.452 % (median 0.464 %) | **0.428 % (0.428 %)**, 234x real time | under 1 % |
| 64-tap reader, r = 1.0714 / 1.0000 / 0.9333 / 0.7500 / 2.0000 | 0.455 / 0.291 / 0.300 / 0.426 / 0.738 % | 0.418 / 0.279 / 0.279 / 0.401 / 0.708 % | figures only |
| 128-tap print kernel, r = 15/14 / 14/15 | 0.817 / 0.566 %; a 3:00 print 1.37 / 1.09 s of one core | 0.775 / 0.547 %; 1.30 / 1.06 s | figures only |
| Building the tables (best of 5) | live 0.5 ms, print 8.5 ms | live 0.5 ms (65,544 bytes), print 8.3 ms (1,024,008 bytes) | under 0.25 s |
| Print of 3:00 stereo, rate 1.07143 / 0.93333 | 1.41 / 1.16 s (128x / 156x) | 1.31 / 1.09 s (137x / 165x) | under 10 s |
| **Deck engine:** TAPE BEHIND at 14/15; LOCKED; THRU; a Return every 100 ms | 0.446 % (0.462 %); 0.167 %; 0.063 %; 0.481 % | **0.433 % (0.435 %)**; 0.169 %; 0.075 %; 0.483 % | TAPE under 1 % |
| **Deck engine, LOOP, 1 bar at 140** (new, T3.02): 15/14; 2x; 14/15 | - | **0.635 % (0.636 %)**, 3 splices a run, longest block 352 us; 0.895 % (0.900 %), 11 splices, 552 us; 0.504 % (0.507 %), 2 splices, 265 us | 15/14 under 1 % |
| True-peak pass over 3:00 stereo | 0.30 s | 0.28 s | figures only |
| Ratio pipeline: gliding on FL-like blocks; settled; one-sample blocks | 0.0538 %; 0.0281 %; 0.0869 % | 0.0500 %; 0.0250 %; 0.0714 % | under 0.25 % |
| Key analysis of a 3:00 stereo file (new, T3.06): 48 / 96 kHz | - | 0.27 s (677x real time) / 0.64 s (280x) of the worker's CPU, A minor found | under 6 s |

- **Against the follow-up gate**, most figures are 3 to 10 % lower: the machine was quiet this time.
- **THRU** is 0.075 % against 0.063 %. MS3 added the hold-to-hear-live crossfade and the monitor trim to the processor's path, but THRU is the engine's figure. It stays far below any budget.
- **LOOP at 2x** costs 0.895 %, within DESIGN 7.6's 1 % on a quiet machine but close to it (T3.02's verifier measured 0.926 % with the machine 25 % busy). The fail line checks only 15/14 (see "Left open").

### Validators on the Deck (dev)

| Run | MS1 follow-up gate | MS3 gate |
|---|---|---|
| pluginval, strictness 10, headless | 25 of 25 | **25 of 25**, 0 errors (1.6 s, seed 0x1bd1549) |
| Steinberg's validator `-e` | 537 passed, 0 failed | **537 passed, 0 failed** (2.6 s) |
| pluginval with the GUI tests | 32 of 32 | **32 of 32** (17.7 s, seed 0x1551b52), including Editor, Open editor whilst processing, Editor Automation, Background thread state, the locale test, Editor stress and Editor DPI Awareness |

- **The GUI run** was made at 13:53:55, after `Get-Process` found neither `FL64.exe` nor Ableton Live running. It opened the plugin window on the desktop for about 18 s.
- **Skips.** pluginval skips "Process called with a larger than prepared block size" for the VST3 format, as before.
- **The Deck's own logs.** The five logs the Deck wrote into the runs' output folders hold no assertion, error or exception.

### Static runtime: `tools\env.cmd && dumpbin /dependents` on the dev module

Pass. The module depends on the same 23 DLLs as at the MS1 gates (KERNEL32 to dwmapi), and MSVCP140.dll and VCRUNTIME140*.dll are not among them.

### Release check: `build\gate-release`, the release preset, at below-normal priority

- **The build.** Configure 23.2 s (`CMAKE_BUILD_TYPE=Release`, `SPOOL_IDENTITY=release`), then 103 steps for `SpoolDeck_VST3`, with no warning.
- **The PDB.** `Spool Deck.pdb` (76.6 MB) sits beside the bundle in `...\SpoolDeck_artefacts\Release\VST3\`. The bundle holds only `moduleinfo.json` and the module.
- **Static runtime.** The release module lists 18 DLLs, with no MSVCP140 or VCRUNTIME140.
- **Both identities validated** (T3.05's verifier asked for this, since the Deck now answers `IAudioPresentationLatency` in release builds too). The release-identity Deck passed Steinberg's validator (537 passed, 0 failed, with the dev tree's `validator.exe`) and pluginval at strictness 10 headless (25 of 25).
- **Clean-up.** The tree was deleted. `build\release` and the installed release `C:\VST\VST3\Spool` were not touched.

### Dev install: `tools\install.ps1 -Identity dev -Preset dev`, at 13:57

Installed.

- **Nothing held the module.** No FL or Live process was running, and the script found no process with the installed module loaded.
- **What happened.** The script copied the bundle under a temporary name, verified it byte for byte, moved the old copy aside, renamed the new one into place, and deleted the old copy.
- **What is installed.** `C:\VST\VST3\Spool Dev\Spool Deck (dev).vst3` (0.1.0, built 2026-12-12 13:36, class ID `ABCDEF019182FAEB53706F6C53646476`), module SHA-256 `C813ADFAF15F7517C182AE584566FC19C11FF2DF46ECEDA60B2DE3C9F3D41DF9`, the same as the module in `build\dev`.
- **Left behind.** No `.tmp-` or `.old-` copy in `C:\VST\VST3`. The PDB stays beside the build.

### Clean-up

The gate deleted `build\lane-T3.01` to `build\lane-T3.08`, `build\lane-T3.09h`, and its own `build\gate-fix` and `build\gate-release`: about 29 GB. No `verify-*` folder was left. `build` now holds `dev`, `release` and `fl-session`; the gate did not touch `release` or `fl-session`.

`%LOCALAPPDATA%\Spool\logs` holds four logs. Three are from FL sessions on 2026-12-11. The fourth is from 13:15:50 today, a 10 s session of a host that prepared the Deck twice and asked for the Master's track name in bursts. No command of the gate was running then: it is not the gate's.

## The gate's fixes

No check failed, so the gate made no fix for a failed check. It fixed the minor points the task verifiers raised while passing their tasks. Each was checked in the gate's own tree first; all of them were in place for the clean build and the runs above.

**How the new tests were shown to work.** Each new test was run against a mutant of the code it guards, which it must fail.
- C++ mutants were applied in place in the gate's tree, with the files' bytes saved first and restored right after. Every file was compared byte for byte against its saved copy.
- `tools\fl-checks.ps1`'s mutants were copies run through the self-test's `-Script`. An unmutated copy at the same place fails one location-dependent assertion only; each mutant failed that one plus its own.
- The scripts and logs are in the gate's scratch folder.

| # | Point | Change | Shown by |
|---|---|---|---|
| 1 | T3.06: the exact-loop rule's 1-bar candidates untested | `analysis_tempo_test.cpp`: 96,000 samples at 48 kHz is exactly one candidate, {1 bar, 4 beats, 120.0}; a trimmed 1-bar loop, 82,286 samples, reads 140.000 | the mutant `bars = 2` fails it |
| 2 | T3.06: the stale-result guard of `AnalysisService::publishFile` untested | Development-only hooks: `pauseBeforeFilePublishForTest`, `waitForFilePublishPauseForTest` and `filePublishesForTest`. A new deck case stops the worker just before it publishes file a's key, asks for b, holds the worker after a's result is passed on, and requires the state to stay b's (`Running`) and `resultFor(a)` to read `None`. Then b's own result arrives | without the guard, 4 checks fail |
| 3 | T3.06: the detected key in a print's name can be out of date, part (b) | Code change. `FileResult` keeps the analysed file's size and modification time, and `keyFor()` gives the key only while the file on disk still matches them. The processor's 30 Hz timer looks at a Ready Print panel file once a second (`kAnalysisFollowTicks = 30`, two stat calls), so a file FL exported over again is analysed again without a new drop. The processor test exports over the analysed file without a drop: no key in the request, then the new key within the timer's look | `keyFor` without the check fails the "no key" check; the timer without the look times out |
| 4 | T3.09h: head alignment tested only for a late sidecar | `flchecks_selftest.ps1` gains run G. Its sidecar is one source frame early (the capture's first frame left out), and must fail on its head alone, at -14/15 of a print frame. `fl-checks.ps1` now says "early" or "late" with the size of the lag | the mutant without `[Math]::Abs` (X8) fails 3 assertions |
| 5 | T3.09h: `spool_wavtool diff`'s per-channel comparison untested | `--click <frame>:<dbfs>[:<channel>]` in `generate`, and `max_abs_difference_channel` in `diff`'s JSON. `wavtool_test.cmake` diffs a stereo pair that differs in the right channel only: exit 1, not identical, frame 30000, channel 1. A click channel outside the file is refused | a `diff` comparing channel 0 only fails it |
| 6 | T3.09h: no fixture for an incomplete header under a complete name, or for "the last state restored line decides" | Run G: a print renamed complete with its RIFF and data sizes left at the placeholders (0) must fail on "header is incomplete (PRINT INCOMPLETE)" alone; a log restored in THRU and then in TAPE must pass, TAPE | the mutants X12 and X14 fail them; 148 assertions in all, 134 before |
| 7 | T3.09h: the test projects need a restoreTape control | Nothing to change: T3.07's "reopen in TAPE" pill sets it, and the gate added a test of the pill (row 19) | - |
| 8 | T3.01: the loop memory across a stop, the next start and `restart()` untested | `loop_tracker_test.cpp`: after a confirmed loop, a stop and 20 stopped blocks, the memory holds, before and after the next start at the loop's start (plain, and 429 samples early behind a latent slot), and after `restart()`. A start elsewhere or with other loop points does not match | the mutants that clear the memory in `onStop`, `onStart` or `restart` (L44, L45, L46) each fail it |
| 9 | T3.01: unpinned rules (L40, T18, L39) | One +0.013 BPM step makes `tempoSteady` false. A backward jump of 15.95 or 15.9 beats with [0, 16) loop points, landing inside the 4,096-sample block before it, is a seek, while 16 beats is the wrap. A loop at about -80 dBFS on both sides is decided by its first window | the mutants with a 0.02 BPM step, a 0.1-beat tolerance and a -30 dBFS quiet line each fail one |
| 10 | T3.01: `LoopTracker.h` named `confirmedAt` | Now `decidedAt()` | text |
| 11 | T3.02: one-block PPQ glitch just before FL's loop wrap counted as a seek (a regression from MS1) | Code change. `CorridorEngine::detectSeek` also accepts, in its pending branch, the old trajectory folded through the host's loop points, as MS1 did. A new core case: 4 bars at 140, 512-sample blocks, +3 beats in the block holding the wrap, at 14/15 | without the fold: 1 seek and the lag 21,982 samples off; with it: 0 seeks, lag 38,400 |
| 12 | T3.02: `CorridorStatus::heard` and `nextSpliceIn` never asserted | A new loop-slip case, 1 bar at 15/14 for 62 s. `heard` is the musical position of the source sample under the head in every block away from pass starts, splices included, and the host's PPQ of `w - 66` through the first pass. `nextSpliceIn` never promises a splice earlier than the real one, falls by each block's length, and is exact once the splice is planned | `heard` left empty (V08), and an estimate 5,000 samples off, each fail it |
| 13 | T3.03: the loop pre-roll's MASTER-render guard untested (V08) | The core harness gains `loopSetting` and `typedLoopBars`. A new section of the offline lookahead case: a MASTER-role render with a held +119 c, 0.25 s reported and a typed 4-bar loop gives no pre-roll, and the input exactly `L_D + LA` late | without the guard the case pre-rolls 0.51 s: 3 checks fail |
| 14 | T3.04: Return's bar not tied to the host's time signature, and returnQuant BEAT unmapped at plugin level | A new deck.7 section with two variants. In 3/4 with BAR, and in 4/4 with BEAT, Return lands on beat 6 as heard, where 4/4's bar would be beat 8 | `beatsPerBar` always 4 (P07) and BEAT mapped to BAR (P08) fail one variant each, under both fake hosts |
| 15 | T3.04: Return pressed at rest (W14) | The case now reads the status right after the press and a beat later: nothing pending, LOCKED | without the at-rest check it arms and shows RETURNING |
| 16 | T3.05: the capture writer's last drain at shutdown (V03) | Development-only hooks: `holdCaptureWriterForTest` and `waitForCaptureWriterHeldForTest`, with `shutdown()` waking the hold. A new case pushes 11.9 s, holds the writer between two rounds, pushes the last 4,800 frames, then ends the capture and shuts down back to back. The print must hold every frame, bit for bit | the mutant `if (!stopping && drain(...))` loses the frames |
| 17 | T3.06: no task finished the capture's key and the Print panel's key lines | Checked, nothing to change. T3.05 feeds the analysis from the print writer (`beginCapture`, `pushCapture`), and "without a typed key the capture's own key names the print" passes. T3.07's Print panel draws `printKey`, the note, the tempos and LOCK | - |
| 18 | T3.02: fakehost-deck crashes in parallel | Checked, nothing to change: see "Fast tests" (10 of 10 parallel runs pass with T3.08's log fix) | - |
| 19 | T3.07: the window's "reopen in TAPE" pill and trim pills never clicked; restoreTape never turned off | `Editor` gains `restoreTapeButton()` and `trimButtons()` for the tests. `window_view_test` turns restoreTape off. `editor_v2` clicks the pill twice (off, then on) and each trim pill through its own button (0, -1, -3, -6 dB) | the mutants VE (always on), EB (pill never off) and EC (the step to the left) each fail |
| 20 | T3.07: the real-loop snapshot never showed TRUE VARISPEED | The test waits until LOOP plays at 150/140, then checks the badge, then takes the snapshot | a badge mutant fails it |
| 21 | T3.08: no fake-host scenario refuses a splice | A new deck.5 section: the input turns to noise that never repeats after the first splice. The near-wall splice due 96 s on correlates below 0.9 and is refused. Then LOOP NOT REPEATING to the end, a retry every beat or two, each refused, STARVED at the wall at 1.00x, the loop still confirmed | splices never refused (V1) fails it, under both fake hosts |
| 22 | T3.08: deck.5 compared the output only in windows | Each periodic section also compares the whole run after the first splice, in one window, against the same limits (-111.9 dB rms, -110.7 dB peak) | about 5 s more for deck.5 |

Rows 3 and 11 change the Deck's behaviour; the rest are tests, test hooks in development builds, and tooling.

Files changed by the gate:

- `libs/spool_core/CorridorEngine.cpp` (row 11), `libs/spool_core/LoopTracker.h` (row 10)
- `plugins/deck/AnalysisService.h`, `plugins/deck/AnalysisService.cpp`, `plugins/deck/Processor.h`, `plugins/deck/Processor.cpp` (rows 2, 3)
- `plugins/deck/PrintService.h`, `plugins/deck/PrintService.cpp` (row 16), `plugins/deck/Editor.h` (row 19)
- `plugins/deck/tests/analysis_service_test.cpp`, `export_print_test.cpp`, `window_view_test.cpp`, `editor_v2_test.cpp`
- `tests/core/analysis_tempo_test.cpp`, `loop_tracker_test.cpp`, `tag_table_test.cpp`, `loop_slip_test.cpp`, `corridor_transport_test.cpp`, `corridor_lookahead_test.cpp`, `gesture_engine_test.cpp`, `deck_harness.h`
- `tests/fakehost/scenarios/deck_05_loop_slip.cpp`, `deck_07_stop.cpp`
- `tools/spool_wavtool/main.cpp`, `tools/spool_wavtool/wavtool_test.cmake`, `tools/fl-checks.ps1`, `tests/flchecks/flchecks_selftest.ps1`
- this report

## Task audit

States: **done** means every automated check and done criterion holds, or waits only for the commit step. **Done with gaps** means the same, with known gaps: steps that need FL or the user, open design decisions, or verifier points left (see "Left open").

| Task | State | Evidence in the gate | Gaps |
|---|---|---|---|
| T3.01 Tag table and loop tracker | done with gaps | core [t301]: lookups over a 300 s ring at 96 kHz with 1- and 21-sample blocks; 4 bars at 140 exactly 329,142.857, split and unsplit, with and without loop points; loop points that seed but do not prove a loop (M4); the early wrap behind a latent slot, placed by the audio (M20); provisional loops confirmed and dropped on a seek back. The gate added rows 8 to 10 | Design decisions: the L samples after a seek behind latency are tagged with the new place; a one-block backward glitch without loop points drops a loop; the tag table's reach during FL's tempo ramps (0.84 of a 300 s ring at 96 kHz) |
| T3.02 Loop slip with checked splices | done with gaps | core [t302]: a periodic loop below -90 dB against the reference; the tuned jump at least 10 dB better than the fixed one; non-repeating input refused; splices 96 s apart at 15/14. Benchmark: LOOP at 15/14 0.635 %. The gate fixed the glitch-before-wrap regression (row 11) and pinned `heard` and `nextSpliceIn` (row 12) | The near wall's gapped speed-up case is not added; 2x close to the 1 % budget. FL: MS3 checklist items 1 to 3, listening to splices, the Live smoke test with a typed loop |
| T3.03 Lookahead, BANK and pre-roll | done with gaps | core: the bank's lifetime within a sample; PRE-ROLL of 0.51 / 0.96 / 0.89 / 1.72 s with no STARVED; the offline rule (unreported LA ignored, reported kept as delay); a bus aligned while stopped. deck.4 and deck.6 under both fake hosts. The gate pinned the MASTER-render guard (row 13) | Design decisions: in the EFFECT role the offline rule follows the setting, not the latency reported; bypass is not latency-preserving with a reported lookahead. Untested: a remembered loop too long for the ring, Re-prime with a lookahead, `bankLeft` during the sag. FL: checklist items 1, 4 and 5, exports and a command-line render with the lookahead reported |
| T3.04 Gestures | done with gaps | core [t304]: exact landings with a bank; `r T / 2` late without, then Return on the bar as heard; the dip returns exactly; a 1-sample pulse kept. deck.7 and deck.8 under both fake hosts; `stop`, `dip`, `bend` and `return` wired. The gate added the time signature and BEAT at plugin level (row 14), and Return at rest (row 15) | Untested: slip paused during a move, a press during a crossfade, an armed Return across a splice, the far-wall reset of the shadow, `findReturnPoint`'s stop rule. Design text: the two Returns (13.4 #18), and JUCE applying only a block's last automation point (6.7). FL: checklist item 5, exports with gestures, one-tick automation pulses |
| T3.05 Export print and render notes | done with gaps | deck: scenarios 10 (every variant), 11 and 12 under both fake hosts; head trim by source 1 or 2; back-pressure with nothing dropped; provisional finalise and rewrite; the 10 s rule; the title prefill rules (M28); the speed-moved note. The gate pinned the last drain at shutdown (row 16), and validated both identities | Four deviations from DESIGN 6.8.1 and 6.8.3 await the reviewer. The length check is per block (a tempo jump in a render is not measured). FL: checklist items 6, 7, 8 and 10, T3.09's renders, the prefill from FL's title |
| T3.06 Whole-file key analysis | done with gaps | core: tuning within 1.5 c at 0, +19 and +45 c; keys in all 24 keys; the exact-loop rule on trimmed loops (with the gate's 1-bar cases). deck: the worker, captures that never wait, keys in print names, unless a key is typed. `rekordbox_compare_test.py` runs on fixtures in the build tree. Benchmark: a 3:00 file in 0.27 s. The gate fixed rows 1 to 3 and checked row 17 | A print made while its file is still being analysed has no key in its name (the window shows "analysing"). The tempo candidates' /2 and x2 are not on the Print panel. DESIGN 9.4 and 9.8 should state the tuning bias of about -1 to -2 c on harmonic-rich tones. FL: checklist item 9. MS5: the rekordbox comparison (T5.02), with the user's permission |
| T3.07 Deck editor v2 and notifications | done with gaps | deck: the view-model tests; the window in the new style (Inter and Instrument Sans embedded); 50 offscreen snapshots (`build\dev\snapshots\v2-*.png`, 100 % and 150 %); open and close 25 times with the audio running, nothing left; the Windows notification for PRINT INCOMPLETE. **The GUI pluginval passed here** (32 of 32). The gate added rows 19 and 20 | The 1280 x 1036 fixed window (1920 x 1554 at 150 %) is for the user. FL: the screenshot against 8.7, a real PRINT INCOMPLETE notification, hear live by ear, the gesture buttons recorded as automation, and the user's look next to aobvr.com |
| T3.08 Deck verification in the fake host | done | fakehost-deck: scenarios 1 to 18 green under both programs in both runs (58 tests), and in parallel; pluginval (25 of 25) and the GUI run (32 of 32); the validator (537 of 537); 13.4 #12 (complete prints, joined threads) checked by deck.12 and by row 16. The gate added rows 21 and 22 | Design text: the one-block LOOP to BANK to LOOP at each wrap without loop points (6.6.3); 13.4 #5's bound reads a loop plus about 50 ms. FL: the MS3 checklist and the Live smoke test |
| T3.09h FL print checks: the harness | done with gaps | `spool_wavtool print` equals the Deck's file print bit for bit (`flchecks.print_parity`); `tools\fl-checks.ps1 -Set ms3` with `tests\fl\expect.json`; the self-test on fixtures in the build tree with the render faked (148 assertions, with the gate's run G) | Everything with FL: the four test projects, the renders, the comparisons and their thresholds, the checklist |

## Deferred to the FL session

Nothing here was done in FL. Each item needs FL Studio running, desktop control, the user's ears, or the user's permission.

- **Before anything else.** The dev Deck installed now is the tree checked here. In FL: Options > Manage plugins > Find installed plugins (Verify plugins ticked), and check "Spool Deck (dev)" is starred (PLAN 2.4).
- **T3.07: the screenshot of the Deck window in FL** compared with DESIGN 8.7: size, fonts and grain as FL renders them, typing with FL's focus. Also:
  - the user's look at the new style next to aobvr.com (`docs\design\deck-style.md`);
  - a real PRINT INCOMPLETE notification (no sound, no focus change, tray icon gone after; Focus Assist may hold it back);
  - hold to hear live by ear (no click at either end of the 10 ms fade);
  - the gesture buttons recorded as automation.
- **T3.09: the test projects, renders and comparisons**, with the user's go-ahead and FL closed for the renders:
  1. Make `tests\fl\print_clip_140.wav` with the `spool_wavtool generate` command in `expect.json`.
  2. Build `print_neutral.flp`, `print_nodeck.flp`, `print_fade.flp` and `print_nonotify.flp` from scratch with desktop control in FL 26.2 (48 kHz, Empty template). Save each with TAPE engaged and "reopen in TAPE" on (the window's pill), MASTER role, armed, RESULT 150 at 140, as `expect.json`'s holds lines say.
  3. Run `powershell -NoProfile -ExecutionPolicy Bypass -File tools\fl-checks.ps1 -Set ms3`, read `build\fl-checks\ms3-<time>\checks\report.md`. The `*.reopened` checks must pass first.
  4. Set `expect.json`'s thresholds to the measured values plus a margin, and correct `expect_extra_frames` if FL's length difference is not 66; re-check with `-Recheck`.
  5. In the window: the Print panel's pre-fader line (the fade row), and the sticky note when detector 3 found the render (the no-notify row).
- **The MS3 checklist** (PLAN section 5), items 1 to 10, with the window, and the Live 12.1 smoke test (a typed 4-bar loop in Session view; a wrong length shows LOOP NOT REPEATING after the pre-roll's bank). They cover the tasks' own deferred items:
  - T3.02: PRIMING "loop not yet known", splices without a click about 96 s apart, an edit heard within a loop, "pattern changed";
  - T3.03: PRE-ROLL 0.51 s at 140 to 150 on bars 33 to 36; 2 s of lookahead without a loop; a bus with 0.25 s reported;
  - T3.04: Stop, Start, Dip, Return on the Master and a tape start on the bar on a bus;
  - T3.05: the export print and its name, the fade, the speed automation note, EFFECT role with "Leave remainder";
  - T3.06: a dropped file's key with a confidence, and the key in the print's name.
- **Exports and renders to check with FL** (from the tasks' notes):
  - T3.03: exports with "Report lookahead" on in the MASTER and EFFECT roles (FL's file starts at the song's first sample, the latency shown is 66 + LA); a command-line render of a project saved in TAPE with the lookahead reported (does FL process stopped blocks between load and render?).
  - T3.04: an export with gestures (FL's file carries them, head and length unchanged; with 0.3 s reported the start lands exactly); a one-tick automation pulse on Tape stop, Dip and Return reaches the Deck; Return behind a latent plugin.
  - T3.05: an export with a tempo jump and an armed print (does FL step the PPQ there, which the per-block length check would call PRINT INCOMPLETE?); the prefill from FL's title after a save, empty during a command-line render.
- **Listening:** the stop's fade below 5 % speed, the start's spin-up, the dip's catch-up, a bend nudge, Return's cut on the bar; the 66-sample fade-out at a start with a lookahead over a ringing tail; splices on the user's own material, including the live-only sound FL's Master slots hear on every beat (M4/M20).

## Left open

Verifier points not fixed, with the reason. Most need a decision on the design, or FL.

- **T3.01**
  - **Seeks behind a latent slot (point 3).** The L samples after a seek are tagged with the new place while their audio is still the old one, unlike the L after an early wrap (rule 2). This affects "hearing bar" and "as heard" quantising for up to L after such a seek, not head trim. Decide: tag them with the old trajectory once L is known, or state the limit in 6.6.1.
  - **T16 (point 2).** That rule 2 ends early on a stop or a seek is left untested, because what the tags should be there is this same open question. T17 is equivalent in practice, as the verifier found.
  - **One-block backward glitch without loop points (point 4)** drops a confirmed loop. FL always sends loop points. Document it in 6.6.5, or hold such a jump for a block.
  - **The tag table's reach during FL's tempo ramps (point 5)**: 0.84 of a 300 s ring at 96 kHz. Accept and document it, size the table at `C fs / 128 + 4,096`, or raise the tempo step that makes an entry.
- **T3.02**
  - **The near wall's gapped speed-up case (point 2)** is not added. It needs a clip whose 20 ms before the quietest window repeat while the window does not, at 2x and 15/14. That is new test material rather than a small change.
  - **LOOP at 2x (point 5)**: 0.895 % on a quiet machine, close to DESIGN 7.6's 1 %. Add 2x to the fail line, or state in 7.6 that 2x may approach the budget.
- **T3.03**
  - **Untested rules (point 1).** A remembered loop longer than the ring less 1 s (V03) needs the ring changed between two plays, which the core harness cannot do yet. Re-prime with a lookahead (V19) and `bankLeft` during the sag (V13) are not added either.
  - **The offline rule in the EFFECT role (point 2)** follows the Report lookahead setting, not the latency actually reported. In a command-line render with no stopped blocks after the load, FL's EFFECT-role file would start LA late. This changes the Deck's behaviour in renders: decide it, and check it in the FL command-line render session.
  - **Bypass with a reported lookahead (point 3)** is not latency-preserving. This is from MS1; the gate leaves the decision.
  - **`classifyJump` (point 4)**: a wrap landing 0.99999999982 sample past the loop start after a 1-sample block is read as a seek. The verifier gave two rules, and they treat the same 1-sample landing differently depending on its rounding. FL's passes (0 to 0.43 sample, M4) never come near it. Leave it to T3.01's owner, with deck.6's second play at an arbitrary sample as the test.
- **T3.04**
  - **Untested behaviours (point 3).** Slip paused during a move (W08), a press during a crossfade (W13), an armed Return across a splice (W06), the far-wall reset of the shadow (V13) and `findReturnPoint`'s stop rule (V07). Only W14 was added (row 15).
  - **The two Returns (point 4).** The window keeps both: the gesture RETURN waits for the next beat or bar (the `return` parameter), and the corridor's "Return to rest" is immediate (`requestReturn`, HOLDING's link, as deck.18 checks). Amend 13.4 #18 to say so, or route HOLDING's link through the parameter.
  - **JUCE 9.0.7 applies only a block's last automation point (point 5)**, so a pulse inside one block is lost. DESIGN 6.7's text needs the builder's design note 2. The one-tick pulse check stays in the FL session.
- **T3.05**
  - **The per-block length check against a tempo jump (point 2)**: the FL session, above.
  - **Four deviations from 6.8.1 and 6.8.3 (point 3)** await the reviewer, with the builder's proposed text: no print for a render found only by detector 3; a float `.partial.wav` converted at the end; a provisional print rewritten rather than extended; the length check per block.
  - **Point 4 is done**: the Print panel draws the arming, the pre-fader line and the export tile (T3.07). **Point 5 is done**: both identities validated above.
- **T3.06**
  - **A print made while its file's analysis is still running (point 4a)** has no key in its name, and the window shows "analysing". Naming it with a note on the tile would need a PrintService change and a 9.7 decision. The builder's proposed 9.7 text should now say: the panel's file is looked at about once a second, and a key names a print only while the file on disk is the one analysed.
  - **The tuning bias (point 5)** of about -1 to -2 c on tones with many harmonics belongs in DESIGN 9.4 and 9.8, as design text.
  - **/2 and x2 for a dropped file's tempo candidates** (9.6 item 4) are not on the Print panel. The BPM row's /2 and x2 act on the Deck's own BPM.
- **T3.07: the window's size (point 2)**, a fixed 1280 x 1036 (1920 x 1554 at 150 %, taller than a 1440-pixel display), with reserved space in THRU and in the Print panel. For the user, with the style.
- **T3.08**
  - **The one-block LOOP to BANK to LOOP at each wrap without loop points (point 3)**, which deck.5 requires: keep LOOP through the held block, or amend 6.6.3.
  - **The log-prune test (point 4)** is acceptable as it is; an optional hook that changes a file's time between reads.
  - **13.4 #5 (point 5)** should read "a loop plus about 50 ms" (the builder's design note 1).
- **T3.09h: the in-fade window's start (X6)** is not pinned by a fixture (a nit; before-fade matching and in-fade difference are both asserted).
- **Decisions D1 to D3** are answered and untouched. MS4's fate is open with the user; nothing of MS4 or the Host was built.
