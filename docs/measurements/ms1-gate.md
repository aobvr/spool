# MS1 gate: Spool Deck 0.1

Run on 2026-12-10, 16:39 to 17:20 (UK), after every MS1 build task had finished. The tree was `3703ea0` plus the uncommitted MS1 work, which is committed per task after this gate. Nothing else was building. FL Studio and Ableton Live were not running at any point of the gate, so the benchmark ran on a quiet machine and nothing could hold an installed module.

## Verdict

Every automated MS1 check is green. The full build and all 375 fast tests pass, and so do the reader benchmark, pluginval at strictness 10 (headless and with the GUI tests), Steinberg's validator and the static runtime check. The dev identity is installed in `C:\VST\VST3\Spool Dev`.

- **One fix.** The second of three fast-test runs found an intermittent failure in T1.12's validation runner, which is now fixed (see "Fix").
- **The task audit.** T1.01, T1.04, T1.06 and T1.12 are done. The other tasks are done with gaps: the open points carried over, and the steps that need FL.
- **Still to do.** The in-FL steps of T1.10, T1.13 and T1.14 and the MS1 checklist wait for a session with the user. The follow-up pass takes its open points before that session.

## Commands and results

The build and the tests ran through the build helper `lane.ps1`, which runs the plan's own `.cmd` scripts from the repository at below-normal CPU priority:

```
powershell -NoProfile -ExecutionPolicy Bypass -File lane.ps1 -Action plan -PlanArgs "build.cmd dev"
powershell -NoProfile -ExecutionPolicy Bypass -File lane.ps1 -Action plan -PlanArgs "test.cmd dev"
powershell -NoProfile -ExecutionPolicy Bypass -File lane.ps1 -Action plan -PlanArgs "test.cmd dev bench" -Priority Normal
```

The PowerShell scripts were run from the repository with `powershell -NoProfile -ExecutionPolicy Bypass -File tools\<script> ...`. They were started with `start /belownormal`, so they and their child processes ran at below-normal priority. The plan's form, `powershell -File`, is refused here, because Windows PowerShell's execution policy is Restricted (undefined in every scope). No policy was changed.

### Build: `tools\build.cmd dev`, from an empty `build\dev`

| | |
|---|---|
| Result | Exit 0 in 2 min 10 s. Configure 24 s, then 513 build steps |
| Warnings | None from the compiler or the linker. The only messages are from outside the project: `vcvars64.bat` reports that `vswhere.exe` is not recognised (harmless here), and libsamplerate's `CMakeLists.txt` raises a CMake deprecation warning |
| Pins | The configure checks the commit of JUCE 9.0.7, the VST3 SDK 3.8.1 and its four submodules, Catch2 3.16.1 and libsamplerate 0.2.2 against `cmake\deps.cmake`, and stops on any mismatch. It passed |
| Bundles | `Spool Deck (dev).vst3`, `Spool Probe Instrument (dev).vst3` and `Spool Probe Effect (dev).vst3`, each with `Contents\Resources\moduleinfo.json` |
| At the end | A second `build.cmd dev` reported `ninja: no work to do`, so the tree tested and installed is the one built |

### Fast tests: `tools\test.cmd dev` (every label but bench, fakehost-stress and matrix)

| Label | Run 1 (16:41) | Run 2 (16:50) | Run 3, after the fix (17:00) |
|---|---|---|---|
| core | 228 / 0 | 228 / 0 | 228 / 0 |
| deck | 61 / 0 | 61 / 0 | 61 / 0 |
| fakehost-deck | 36 / 0 | 36 / 0 | 36 / 0 |
| fakehost-self | 27 / 0 | 27 / 0 | 27 / 0 |
| install | 2 / 0 | 2 / 0 | 2 / 0 |
| probe | 18 / 0 | 18 / 0 | 18 / 0 |
| validator | 2 / 0 | 1 / 1 | 2 / 0 |
| pluginval | 2 / 0 | 1 / 1 | 2 / 0 |
| **All, passed / failed** | **375 / 0** (229 s) | **374 / 1** (224 s) | **375 / 0** (223 s) |

- The labels overlap in one test: `validation.selftest` carries both validator and pluginval, so the label rows add up to more than 375.
- The labels fakehost-host, fakehost-stress and matrix have no tests in MS1.
- fakehost-deck is 18 scenarios run under both `spool_fakehost_tests.exe` and `FLFakeHost.exe`: deck.1, 2, 3, 9, 10, 11, 13, 14, 15, 16, 17 and 18, plus construct, parameters, placement, smoke, "smoke.fl paths" and smoke.threads.
- No test was skipped.
- Run 2's failure was `validation.selftest`, in its case "runner: a time-out ends the program and what it started"; see "Fix".

The plan's by-hand T1.03 command, `build\dev\tests\fakehost\spool_fakehost.exe --plugin "<Deck dev bundle>" --scenario smoke --out build\dev\fakehost-out`, passed under both program names (11 assertions each). `SPOOL_LOG_DIR` was pointed into the build tree for that run.

### Reader benchmark: `tools\test.cmd dev bench`, at normal priority

6 of 6 passed in 13.5 s. FL was closed. By the benchmark's own reading, the machine was 7 to 21 % busy during the runs.

| Benchmark | Best, % of one core at 48 kHz (median) | Pass line |
|---|---|---|
| **64-tap reader, r = 1.12, one stereo voice** | **0.438 % (0.443 %)**, 228x real time | under 1 % (T1.05, 7.6) |
| 64-tap reader, r = 1.0714 / 1.0000 / 0.9333 / 0.7500 / 2.0000 | 0.426 / 0.283 / 0.279 / 0.411 / 0.721 % | figures only |
| 128-tap print kernel, r = 1.0714 / 0.9333 | 0.770 / 0.553 % (a 3:00 print takes 1.29 / 1.07 s of one core) | figures only |
| Deck engine: TAPE BEHIND at 14/15; LOCKED; THRU; 14/15 with a Return every 100 ms | 0.450 % (0.520 %); 0.147 %; 0.062 %; 0.453 % | TAPE under 1 % |
| Print of 3:00 stereo, rate 1.07143 / 0.93333 | 1.31 / 1.13 s of the thread's CPU (137x / 160x real time) | figures only |
| True-peak pass over 3:00 stereo | 0.28 s | figures only |
| Ratio pipeline: gliding on FL-like blocks; settled; one-sample blocks | 0.0503 %; 0.0247 %; 0.0735 % | under 0.25 % |

### Validators on the Deck (dev)

| Run | Command | Result |
|---|---|---|
| pluginval, headless | `tools\pluginval.ps1 -Preset dev -Plugin Deck` | **25 of 25 passed**, 0 failed, 0 errors at strictness 10 (seed 0x71cddf7). After the fix: 25 of 25 (seed 0x32c1667) |
| Steinberg's validator | `tools\validator.ps1 -Preset dev -Plugin Deck` | **537 passed, 0 failed** with `-e`, both before and after the fix |
| pluginval with the GUI tests, once for the milestone | `tools\pluginval.ps1 -Preset dev -Plugin Deck -WithGui` | **32 of 32 passed** (17.4 s, seed 0x337419d). After the fix: 32 of 32 (seed 0x5ed5c8e) |

- **The pinned pluginval.** pluginval is 2.0.0 beta 3, and its `pluginval.exe` matches the SHA-256 that `tools\tools.lock` pins. Nothing is disabled: `tools.lock` lists no known false alarm.
- **One skip.** pluginval skips "Process called with a larger than prepared block size" for the VST3 format itself, and counts it as passed.
- **The GUI run's extra tests.** The GUI run adds seven tests to the headless 25: Editor, Open editor whilst processing, Editor Automation, Background thread state, Ensuring that the locale does not change during execution, Editor stress, and Editor DPI Awareness.
- **The Deck's own logs.** The Deck logged into each run's output folder, and no line in those logs is an assertion or an error.

### Static runtime: `tools\env.cmd && dumpbin /dependents "...\Spool Deck (dev).vst3\Contents\x86_64-win\Spool Deck (dev).vst3"`

Pass. The DLL depends on KERNEL32, USER32, GDI32, SHELL32, ole32, OLEAUT32, COMDLG32, ADVAPI32, WININET, WS2_32, VERSION, SHLWAPI, WINMM, dbghelp, api-ms-win-shcore-scaling-l1-1-1, DWrite, d2d1, dxgi, d3d11, dcomp, IMM32, COMCTL32 and dwmapi. MSVCP140.dll and VCRUNTIME140*.dll are not among them.

### Dev install: `tools\install.ps1 -Identity dev -Preset dev`

Installed. The script:

- created `C:\VST\VST3\Spool Dev`;
- copied the bundle as `Spool Deck (dev).vst3.tmp-9e27825cfa00` and renamed it into place;
- checked the installed copy against the build byte for byte.

| | |
|---|---|
| Installed | `C:\VST\VST3\Spool Dev\Spool Deck (dev).vst3`: two files, `moduleinfo.json` and the module |
| Module SHA-256 | `D3752502E0040BAE9C0D1254111840D4E6497812760D4E3BC82152F2F5A8C569`, the same as the module in `build\dev` |
| Identity | Class ID `ABCDEF019182FAEB53706F6C53646476` (code `Sddv`), version 0.1.0 |
| Left behind | The PDB stays beside the build. Nothing with a temporary name is left in `C:\VST\VST3` |
| Not installed | The probes and the release identity |

No FL or Live process existed, so nothing held a module. The refusal path, a dummy process holding the module (directly and through a junction), is covered by `install.selftest`.

### Leak check of the editor in a Debug build (extra)

JUCE compiles its leak detector only into Debug builds (`JUCE_CHECK_MEMORY_LEAKS` follows `JUCE_DEBUG`). So the RelWithDebInfo dev build cannot report a leak itself, and the "without leaks" half of T1.10's check needed a Debug build.

The gate built the Deck and `spool_deck_tests` in its own `build\gate-debug`: the dev preset with `CMAKE_BUILD_TYPE=Debug` and `CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDebug`. It captured the debug output (`OutputDebugString`) while these ran:

- `spool_deck_tests.exe` (the editor, view-model, processor and print service tests): 61 of 61 test cases passed (11,502 assertions). No leak report and no assertion appeared, through to the end of the process, where JUCE's leak detector runs.
- pluginval `-WithGui` on the Debug Deck: 32 of 32 passed. Steinberg's validator `-e` on the same module: 537 passed, 0 failed. Neither run produced a leak report.
- One JUCE assertion fired during the pluginval run. It is a Debug-only DPI check at `juce_Windowing_windows.cpp:2441`, which fires when the editor window and JUCE's message window differ in DPI awareness. It came during pluginval's "Editor DPI Awareness" test, which opens the editor with DPI awareness switched off on purpose. It is not a Spool defect.

A Debug build needs the debug runtime. With the presets' `MultiThreaded`, the Deck's link fails with a `RuntimeLibrary` and `_ITERATOR_DEBUG_LEVEL` mismatch. No preset builds Debug, so this affects nothing in MS1. The Debug tree was deleted afterwards.

### Clean-up

The leftover build trees `build\lane-PROBE` and `build\lane-T1.02` to `build\lane-T1.12` (12 folders, about 14 GB) were deleted. `build` held no `verify-*` folder by then. The gate's own `build\gate-debug` was deleted too, so `build` now holds `dev` only. `%LOCALAPPDATA%\Spool\logs` is still empty: no run wrote a log there.

## Fix

**`tools\validation-common.ps1`: after a time-out, the runner now waits for every process it ends, not just the one it started.**

- **What failed.** Run 2 of the fast tests failed `validation.selftest`, in its case "runner: a time-out ends the program and what it started". The error was "The process cannot access the file '...\selftest\timeout.log' because it is being used by another process".
- **Cause.** On a time-out, `Invoke-SpoolTool` runs `taskkill /T /F` on the program, then waits up to 10 s for the program itself, here `cmd.exe`. taskkill only starts the ending of each process. `ping.exe`, the child it had just ended, still held the redirected log while it exited. `ReadAllLines` then met a writer that had not let go and failed with a sharing violation.
- **The change.**
  - A new helper, `Get-SpoolChildProcesses`, lists the program's child processes, and theirs, before taskkill runs. It opens a handle on each, so a reused process id is never mistaken for one of them. It counts a process as a child only if it was created after its parent.
  - The time-out path waits for each of them, within the same 10 s.
  - The test is unchanged, and so is the normal path.
- **Checked.**
  - The helper found `cmd -> cmd -> ping` (two levels) and waited until both had exited. It returns an empty list for a program that has finished.
  - The time-out case was repeated 12 times with the fix, with no failure and no process left behind.
  - `validation.selftest` passed 5 runs in a row.
  - Run 3 passed all 375 fast tests, and the three validator runs above passed again.
- **Not reproduced.** The failure did not come back on demand. 35 rounds of the old code passed, 20 of them under full CPU load. The change addresses the one ordering that produces this exact error.

## Task audit

States: **done** means every automated check and done criterion holds, or is only waiting for the commit step, which adds the `PROGRESS.md` line. **Done with gaps** means the same, but known gaps remain. Most of those gaps are the open points of passed checks, held for the follow-up pass. "Waits for FL" items are in the next section.

| Task | State | Evidence in the gate | Gaps |
|---|---|---|---|
| T1.01 Repository and toolchain bootstrap | done | Clean configure and build with the two commands. Every pin checked at configure. core 228/228. No MSVCP140 or VCRUNTIME140 in dumpbin. `moduleinfo.json` in the bundle. Every dependency has its tag and commit in `deps.cmake`. `.deps` is shared through the base preset | None for MS1. Before MS2 fills the JUCE patch: add a `.gitattributes` rule (`*.patch -text`), because `core.autocrlf=true` could check the patch out with CRLF. The clean-clone build was T1.01's own check; the gate built from an empty `build\dev`, not a fresh clone |
| T1.02 Test audio library and runners | done with gaps | testaudio 78/78, including the four T1.02 checks by name: 0.37-sample shift within 0.01, identical files at -inf, 440 Hz within 0.01 c, the -60 dBFS click. `wavtool.end_to_end` writes the JSON report | **Major:** sub-sample alignment is biased when the audio runs through the file edges. Until that is fixed, bit-exact delay checks must use `--align integer`. Minor: a periodic signal can't be aligned past half its period; `Clicks.h` overstates the margin for a -60 dBFS step; the tests' `scratchDirectory()` uses the current directory |
| T1.03 The fake host | done with gaps | fakehost-self 27/27. smoke, "smoke.fl paths" and smoke.threads pass under both programs, and the by-hand smoke passed under both names. A configure-time guard keeps JUCE out of the host. `build\dev\bin\validator.exe` is built. The README's example scenario uses the four builders in 27 lines, includes and all | `requireBundle()` only checks the bundle folder, which CMake creates at configure. smoke.threads' recorder checks are met by `load()` alone. The harness's own error detectors have no self-tests. The no-JUCE guard does not walk the three executables' own link lists |
| T1.04 Core part 1: Fix, units, keys, taper | done | core.Fix (10 cases), core.Units (6), core.KeyMath (10) and core.Taper (5) pass. `spool_core` builds with /W4 /WX and no warning | Minor: no test pins `KeyReading::exact()`'s 1e-6 c threshold. DESIGN 8.3 and 8.5 still print +2.570 / -3.019 st and +257.0 / -301.9 c; the exact values are +2.569 / -3.018 and +256.9 / -301.8 |
| T1.05 Core part 2: the reader and its benchmark | done with gaps | core.Reader (7 cases), core.SincReader (9) and core.SincTable (3) pass. The benchmark is under 1 %: 0.438 % at r = 1.12. The CPU figures are in T1.05's progress line, which the commit step adds | The 2x alias test passes at -105 / -50 dB, looser than 7.2's -112 / -56 (T1.05 measured -112.2 / -56.0). The 128-tap print kernel reaches about -120 dB at 15 to 20 kHz through the 512-point table, short of 7.1's "about -136 dB"; the user chose a finer print table on 2026-12-10. `SincTable`'s notes should warn about thread-safe statics on the audio thread |
| T1.06 Core part 3: knots and the ratio pipeline | done | core.ControlKnots (8 cases) and core."Ratio pipeline" (14) pass: the 7.3 sideband table within 3 dB on FL-like blocks, settling in 1.1 x Glide, bit-stable output, a step at a discontinuity, and partition independence | Minor: `maxAbsDifference` in `ratio_test_support.h` can't see a NaN and compares only the overlap of two spans. DESIGN 7.3 should state the second snap and the knot clamp |
| T1.07 Deck engine, slice 1: slow tape | done with gaps | core.Corridor (27 cases), plus the SourceRing, RingMailbox and counting-allocator tests: lag 12.000 s after 180 s at 14/15, five partitions identical through the STARVED onset, HOLDING after a return to 0, crossfade power within 0.1 dB, 0 allocations in `process()`. TAPE costs 0.450 % of one core | **Before the FL session:** 7.3's discontinuity rule is not wired in. `CorridorEngine` never calls `RatioPipeline::stepTo`, so a speed change that arrives with a transport start, a seek or a reset acts only after the knot delay. MS1 limitation: FL reports loop points only after the first loop, so for checklist item 3 use song mode |
| T1.08 Print writer and file print | done with gaps | core."Print file", "Print lengths" (8,064,000 and 9,257,143 frames), "Print names", "Print quality" (libsamplerate, and equal to the real-time reader below 18 kHz) and "Print resampler" (unity gain, speed 0 refused) pass, as do core."True peak", deck."Print service" (12 cases) and deck."Settings store" (8). **deck.13 now runs at its committed source level of 0.18 and passes under both fake hosts in every run, which closes that open point** | The print kernel falls short of 7.1's -136 dB, as in T1.05. `TruePeak.h` says `process()` allocates nothing, which is wrong but harmless: the meter runs on the worker. Two items wait for decisions: 13.4 #12 (destroying the Deck during a file print leaves a `.partial.wav`; decide before T3.08), and deck.13 comparing against the exact signal rather than libsamplerate (accept) |
| T1.09 Deck plugin, processor | done with gaps | fakehost-deck 36/36: scenarios 1, 2, 3, 9, 11, 14, 15, 16, 17, 18 and the MS1 part of 10, plus construct, parameters and placement, under `spool_fakehost` and `FLFakeHost`. Also deck.processor, the 5 "render detection" cases, settings and state, the validator at 537/0, and pluginval at 25/25 and 32/32 | **Before the FL session:** (1) in the dev identity, a JUCE assertion raised on the audio thread is written to the log file on that thread, which is file I/O and a mutex; (2) the timer and `releaseResources()` can drain the audio-thread event FIFO at once; (3) a failed ring build is never retried, so TAPE stays PREPARING; (4) an offline render in the EFFECT role reports a 60 s tail in THRU, where 6.13 says 0; (5) by-hand fake-host runs log to `%LOCALAPPDATA%\Spool\logs`. Test gap: no scenario covers the MASTER-render override |
| T1.10 Deck plugin, editor | done with gaps | deck."view-model" (22 cases): typing each total field never declares a tempo (X6), the three flip rules, snap as input quantisation, and the key readout's hysteresis. deck.editor (5), deck.strip (3). 18 offscreen snapshots in `build\dev\snapshots` show the MS1 states. The GUI pluginval opens and closes the editor (32/32). In Debug: no leak report in the editor tests or the GUI run | **Waits for FL:** the done criterion's screenshot of the editor in FL. The round-1 points (release build of the tests, notes cut off, tempo hint with a typed SOURCE) were fixed in round 2 and are covered by tests |
| T1.11 Install script and identities | done with gaps | install.selftest 28/28: the dry run lists actions; installs, reinstalls, release archives and rollbacks go to temporary targets; the script refuses while a dummy process holds the module, directly and through a junction. install.build_tree passes. **The real dev install landed in `C:\VST\VST3\Spool Dev`** | The plan's `powershell -File tools\install.ps1 ...` fails on this PC (Restricted policy). Use `powershell -NoProfile -ExecutionPolicy Bypass -File ...` until PLAN 2.3 and the runbook say so. Test gaps: no case covers a holder the module scan can't see (elevated FL), and the tests use the code's own list of build-only extensions |
| T1.12 Validation for MS1 | done (after the gate's fix) | pluginval strictness 10, headless: 25/25. Validator `-e`: 537/0. GUI run: 32/32. The pluginval and validator labels are green in runs 1 and 3. No test is disabled. The SHA-256 pin is checked on every run | The time-out race above, fixed. Minor: in T1.12's verification, one mutation of the scripts survived the self-test: a runner that stops clearing pluginval's option variables |
| T1.13, its tasks without FL (probe, report tool, runbook) | done with gaps | probe 18/18: unit tests, both processors in-process, Steinberg's validator on both probes, the report's self-test and its check of the validator logs. `fl-26.2.md` (every M pending) and `fl-session-runbook.md` are written | **Before the FL session:** no regression test for changing Latency while running (M5 depends on it); `ProbeWriter::drain()` releases held records even when it stopped with a backlog; `probe-report.py selftest` writes to the system temp folder; the window title is read with `InternalGetWindowText` only. Leftovers: an empty `tools\__pycache__`, and the FIFO comment in `ProbeWriter.h` (21.8 s, not 10.9 s). The measurements themselves wait for FL |

## Waits for the FL session with the user

- **Rescan and star.** Rescan in FL (Options > Manage plugins > Find installed plugins, with Verify plugins ticked), then star "Spool Deck (dev)" (PLAN 2.4). The dev install is in place.
- **T1.13, the in-FL steps 1 to 7** of `fl-session-runbook.md`:
  - install the probe (`install.ps1 -Identity dev -Plugin Probe`);
  - build `tests\fl\probe_gen.flp` and `tests\fl\probe_master.flp`;
  - run the FL MCP bridge's transport sequences;
  - make two GUI exports;
  - run the command-line render with FL closed, snapshotting and restoring `WAVRenderForm` around it;
  - set the latency to 1, 5, 12 and 30 s;
  - replace a generator;
  - read the window title and the track names.
- **T1.13, after the session:**
  - run `probe-report.py` and paste its tables into `fl-26.2.md`;
  - give every M its answer, or say why it could not be measured;
  - write `tools\fl-render.ps1` with the `WAVRenderForm` values M21 finds;
  - restore the user's FL settings;
  - remove the probe from `C:\VST\VST3\Spool Dev`.
- **T1.10:** the screenshot of the editor in FL showing every field of 8.7's MS1 subset.
- **T1.14:**
  - build the release preset;
  - run `tools\test.cmd release core` and the validators against the release bundle;
  - install the release identity (`-Identity release -Preset release -Version 0.1.0`) only after the user says go;
  - star it in FL, walk the checklist and log the results in `PROGRESS.md`.
- **The MS1 manual checklist:**
  - the ten items in FL 26.2 with the Deck on Master slot 10, including the FL 2025 smoke test;
  - the Live 12.1 smoke test: load on Main, THRU and a TAPE slow-down, a file print, save and reopen.

## Notes

- **The `powershell -File` rows.** PLAN 2.3, the command lines of T1.10 to T1.13 and the runbook's wrap-up (`powershell -File tools\install.ps1 -Identity dev -Remove -Plugin Probe`) still say `powershell -File`. On this PC that needs `-NoProfile -ExecutionPolicy Bypass`, or pwsh. The follow-up pass makes the change.
- **Run 1's detailed log.** While run 1 was going, a `ctest -N` listing in the same tree rewrote `build\dev\Testing\Temporary\LastTest.log`. Run 1's console output, with every test's result, is intact. Run 2 was made to get a complete detailed log, and that is how the time-out race surfaced. Run 3's detailed log is complete.
- **T1.12's label commands.** `tools\test.cmd dev pluginval` and `tools\test.cmd dev validator` are T1.12's commands. Their tests are part of every `tools\test.cmd dev` run, and the scripts were also run directly, as above.

## Follow-up pass (2026-12-10)

The follow-up pass fixed the open points of the MS1 checks in eight packages: CORE, PRINT, DECK, FAKEHOST, TESTAUDIO, PROBE, TOOLING and DOCS. Each package was checked by its own verifier. This gate then checked the whole tree, from 21:33 to 22:10 (UK), with nothing else running.

- **FL Studio was running.** Two `FL64.exe` processes ran throughout the gate, started before it, and the user may have been making music. The gate never touched FL. Ableton Live was not running.
- **Priority.** Every build, test run and validator ran at below-normal priority, except the benchmark, which ran at normal priority.
- **Load.** The machine was about 50 % busy, so the benchmark figures below are provisional, beside the first gate's quiet-machine figures.

### Verdict

Green.

- **The checks.** These all pass:
  - the clean build;
  - both fast-test runs, 415 of 415 each, with no difference between them;
  - the benchmark, 7 of 7;
  - pluginval at strictness 10, headless (25 of 25) and with the GUI tests (32 of 32);
  - Steinberg's validator, 537 passed and 0 failed;
  - the static runtime check.
- **Release PDBs.** A release build keeps its PDB beside the build.
- **The dev install.** The dev identity is reinstalled in `C:\VST\VST3\Spool Dev`.
- **The packages.** All eight are done.
- **The gate's fixes.** The gate fixed the minor points its package verifiers raised, each with a test where one applies (see "The gate's fixes"). What is left is listed at the end.

### What each package changed

| Package | What changed | Spot check in the gate | State |
|---|---|---|---|
| CORE | `CorridorEngine` applies 7.3's discontinuity rule. A transport start, a confirmed seek (`detectSeek` now reports one) and a host reset or gap call `RatioPipeline::stepTo`, so a speed that arrives with one of them acts from that sample. Other changes: a new `corridor_discontinuity_test.cpp`; `maxAbsDifference` returns infinity for spans of different lengths or any NaN; a KeyMath case pins `kExactCents` (1e-6 c) | Read the engine diff: start, seek and reset step the speed; a stop does not. The discontinuity cases pass per sample and over the five partitions | done |
| PRINT | `SincTable::print()` has a 4000-point table of its own (1,024,008 bytes), built on the print worker; the 64-tap live table is unchanged. Other changes: the reader, print and alias pins are raised to the measured values (the 2x alias lines are now -111 / -55 dB); SincTable.h states the thread rule; `TruePeak` sizes its buffers at construction and allocates nothing after; new benchmarks for building the tables, the 128-tap kernel and the 3:00 print | Only the engine's constructor fetches `live()`, and only `print::Resampler`'s constructor, on the print worker, fetches `print()`. `TruePeak::process()` takes long blocks a piece at a time | done |
| DECK | Lines logged off the message thread go into a fixed lock-free queue that the 30 Hz timer drains, so an assertion on the audio thread no longer writes the file there. Other changes: the event FIFO's readers are serialised; a failed ring build is retried; the tail is 0 in THRU in an EFFECT-role render and while a reopened TAPE save waits for its resume; a new scenario, deck.11.behind (the MASTER-render override with TAPE behind); Log.h's wrong claim is corrected; the "no host tempo" note is in the "FL is at" row | Read the Processor and Log diffs. The new snapshot `12-no-host-tempo.png` shows the note in the "FL is at" row, and the editor test "with no host tempo the tempo-step hint shows whole, beside the note" passes | done |
| FAKEHOST | By-hand runs set `SPOOL_LOG_DIR` to `<out>\logs`. Other changes: `requireBundle()` checks for the module binary; smoke.threads clears the recorder after `load()`; the run's three error detectors have self-tests; the no-JUCE guard walks the three programs' own link lists | Read the smoke and self-test diffs. `%LOCALAPPDATA%\Spool\logs` was still empty after every run | done |
| TESTAUDIO | Sub-sample alignment is refined on a tapered interior with a normalised correlation, so audio running through the file edges no longer biases it. Other changes: a lag range (`expectedLag`, `maxLag`) in the API and in `spool_wavtool compare`; `compare()` keeps a whole-sample lag that nulls at least as well; Clicks.h's margin is corrected; `scratchDirectory()` uses the build tree | The 87 testaudio tests (label core) pass. The gate corrected Align.h's accuracy notes (below) | done |
| PROBE | New tests: the Latency moved while the probe processes (M5), and `drain()` keeping its held calls after a pass that stopped at its budget. The report's self-test takes `--dir` (ctest passes one in the build tree) and runs with `-I -B`. For M28 the probe logs the titles of the message thread's windows both ways (`msgWindows`). The FIFO comment is corrected | `tools\__pycache__` is gone. probe 26 of 26, with the gate's two new tests | done |
| TOOLING | The validation self-test now checks three things: that pluginval's option variables are cleared, that a GUI verdict needs the editor tests, and that its time-out case runs safely beside another self-test. The install tests now cover a holder the module scan cannot see, and use their own build-only list. Other changes: `.gitattributes` (`*.patch -text`); Release keeps its PDBs (`/Zi`, `/DEBUG:FULL /OPT:REF /OPT:ICF`) | `git check-attr` gives `text: unset` for the JUCE patch. The release PDB check is below | done |
| DOCS | DESIGN 6.12, 7.1, 7.3, 8.3, 8.5, 12.3 (Build types), 13.4 #13 and 13.7, a new Appendix E and one sentence in the status paragraph. `-NoProfile -ExecutionPolicy Bypass` in PLAN 2.3, every task block and the runbook. The song-mode note for the BEHIND stopwatch check | No plain `powershell -File` is left in PLAN.md or the runbook. D1 to D3 and 13.4 #12 are untouched | done |

### Commands

```
powershell -NoProfile -ExecutionPolicy Bypass -File lane.ps1 -Action plan -PlanArgs "build.cmd dev"     (after deleting build\dev)
powershell -NoProfile -ExecutionPolicy Bypass -File lane.ps1 -Action plan -PlanArgs "test.cmd dev"      (twice)
powershell -NoProfile -ExecutionPolicy Bypass -File lane.ps1 -Action plan -PlanArgs "test.cmd dev bench" -Priority Normal
powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Preset dev -Plugin Deck
powershell -NoProfile -ExecutionPolicy Bypass -File tools\validator.ps1 -Preset dev -Plugin Deck
powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Preset dev -Plugin Deck -WithGui
tools\env.cmd && dumpbin /dependents "...\Spool Deck (dev).vst3\Contents\x86_64-win\Spool Deck (dev).vst3"
cmake --preset release -B build\gate-release, then cmake --build build\gate-release --target SpoolDeck_VST3
powershell -NoProfile -ExecutionPolicy Bypass -File tools\install.ps1 -Identity dev -Preset dev
```

- **How they ran.** `lane.ps1` is the build helper of the first gate. The three validator scripts were started through a small launcher at below-normal priority, as the first gate's `start /belownormal` did.
- **The release tree.** It was configured and built the same way, by a copy of the helper that uses the release preset.

### Results beside the first gate

**Build.**

- **Result.** `tools\build.cmd dev` from an empty `build\dev` ended with exit 0 in 3 min 6 s: configure 28.6 s, then 520 build steps (513 in the first gate).
- **Warnings.** None from the compiler or the linker, and the same two messages from outside the project as before.
- **At the end.** A second `build.cmd dev` reported `ninja: no work to do`, so the tree tested and installed is the one built.

**Fast tests: `tools\test.cmd dev`**

| Label | First gate, run 3 | Run 1 (21:57) | Run 2 (22:01) |
|---|---|---|---|
| core | 228 / 0 | 247 / 0 | 247 / 0 |
| deck | 61 / 0 | 67 / 0 | 67 / 0 |
| fakehost-deck | 36 / 0 | 38 / 0 | 38 / 0 |
| fakehost-self | 27 / 0 | 32 / 0 | 32 / 0 |
| install | 2 / 0 | 2 / 0 | 2 / 0 |
| probe | 18 / 0 | 26 / 0 | 26 / 0 |
| validator | 2 / 0 | 2 / 0 | 2 / 0 |
| pluginval | 2 / 0 | 2 / 0 | 2 / 0 |
| **All, passed / failed** | **375 / 0** (223 s) | **415 / 0** (219 s) | **415 / 0** (225 s) |

- **The 40 new tests:**
  - core: +19, of which 9 are testaudio;
  - deck: +6;
  - fakehost-deck: +2, deck.11.behind under both programs, so 19 scenarios now;
  - fakehost-self: +5;
  - probe: +8, of which 2 are the gate's.
- **Skips and flaky tests.** No test was skipped, and the two runs agree test for test.
- **The timing-dependent scenarios.** deck.11.behind took 3.08 / 3.07 s in run 1 (under `spool_fakehost_tests` / `FLFakeHost`). deck.16 took 3.31 / 3.30 s.

**Benchmark: `tools\test.cmd dev bench`, at normal priority**

7 of 7 passed in 14.3 s. By the benchmark's own reading the machine was 47 to 60 % busy, because FL Studio was running. In the first gate it was 7 to 21 % busy. Every pass line holds.

| Benchmark | First gate (quiet) | Follow-up (FL running) | Pass line |
|---|---|---|---|
| **64-tap reader, r = 1.12, one stereo voice** | 0.438 % (median 0.443 %) | **0.452 % (0.464 %)**, 221x real time | under 1 % |
| 64-tap reader, r = 1.0714 / 1.0000 / 0.9333 / 0.7500 / 2.0000 | 0.426 / 0.283 / 0.279 / 0.411 / 0.721 % | 0.455 / 0.291 / 0.300 / 0.426 / 0.738 % | figures only |
| **128-tap print kernel, r = 1.0714 (15/14) / 0.9333 (14/15)** | 0.770 / 0.553 %, through the 512-point table | **0.817 / 0.566 %**, through its own 4000-point table. A 3:00 print takes 1.37 / 1.09 s of one core (first gate: 1.29 / 1.07 s) | figures only |
| Building the tables (best of 5) | - | live: 0.5 ms, 65,544 bytes. Print: 8.5 ms, 1,024,008 bytes (0.98 MiB) | under 0.25 s |
| **Print of 3:00 stereo, rate 1.07143 / 0.93333** (finer print table) | 1.31 / 1.13 s of the thread's CPU (137x / 160x) | **1.41 / 1.16 s (128x / 156x)** | figures only |
| Deck engine: TAPE BEHIND at 14/15; LOCKED; THRU; a Return every 100 ms | 0.450 % (0.520 %); 0.147 %; 0.062 %; 0.453 % | 0.446 % (0.462 %); 0.167 %; 0.063 %; 0.481 % | TAPE under 1 % |
| True-peak pass over 3:00 stereo | 0.28 s | 0.30 s | figures only |
| Ratio pipeline: gliding on FL-like blocks; settled; one-sample blocks | 0.0503 %; 0.0247 %; 0.0735 % | 0.0538 %; 0.0281 %; 0.0869 % | under 0.25 % |

Against the first gate's figures:

- most run 2 to 8 % higher;
- the smallest run 14 to 18 % higher: TAPE LOCKED, and the ratio pipeline settled and on one-sample blocks;
- TAPE BEHIND runs 1 % lower.

That is the spread the extra load explains. PRINT's own before-and-after runs found the 4000-point table no slower than the 512-point one (DESIGN 7.1). The gate cannot re-measure on a quiet machine while FL runs.

**Validators on the Deck (dev)**

| Run | First gate | Follow-up |
|---|---|---|
| pluginval, strictness 10, headless | 25 of 25 | **25 of 25**, 0 errors (2.5 s, seed 0x7881ffd) |
| Steinberg's validator `-e` | 537 passed, 0 failed | **537 passed, 0 failed** (2.7 s) |
| pluginval with the GUI tests | 32 of 32 (17.4 s) | **32 of 32** (18.4 s, seed 0x1978fa3), including the seven editor tests |

- **Skips.** pluginval skips "Process called with a larger than prepared block size" for the VST3 format, as before.
- **The Deck's own logs.** The five logs the Deck wrote into the runs' output folders hold no assertion, error or exception.

**Static runtime.** Pass. The dev module depends on the same 23 DLLs as in the first gate, and MSVCP140.dll and VCRUNTIME140*.dll are not among them.

**Release PDBs: `build\gate-release`, the release preset, at below-normal priority**

- **The build.** The Deck built in 87 steps. `Spool Deck.pdb` (about 77 MB) sits beside the bundle in `...\SpoolDeck_artefacts\Release\VST3\`, not inside it.
- **Static runtime.** `dumpbin /dependents` on the release module lists 18 DLLs, and no MSVCP140 or VCRUNTIME140.
- **The debug record.** `dumpbin /headers` shows the module's CodeView (RSDS) record:
  - as TOOLING left it, the record named the PDB by its full build path, Windows user name included;
  - with the gate's `/PDBALTPATH:%_PDB%` (below), it names `Spool Deck.pdb` alone, with the same GUID as the PDB beside the bundle.
- **The install tests.** `install_tests.ps1` in its build-tree mode passed 5 of 5 on the release tree: the PDB beside its module with a matching GUID, the dry run, the install, the reinstall, and the refusal while a dummy process holds the module. Everything went into a folder inside the tree.
- **Clean-up.** The tree was deleted.

**Dev install: `tools\install.ps1 -Identity dev -Preset dev`, at 22:07.** Installed.

- **Nothing held the module.** "In use: no". FL Studio was running but had no installed Deck loaded.
- **What happened.** The script copied the bundle under a temporary name, verified it byte for byte, moved the old copy aside, renamed the new one into place, and deleted the old copy.
- **What is installed.** `C:\VST\VST3\Spool Dev\Spool Deck (dev).vst3`: `moduleinfo.json` and the module.
- **Module SHA-256.** `1320C6C203B6A226C469A08B0AC4F256BB45EE24C0D634CBB21A724C1FDAB43A`, the same as the module in `build\dev`.
- **Left behind.** No `.tmp-` or `.old-` copy in `C:\VST\VST3`. The PDB stays beside the build.

**Clean-up.** The gate deleted these build trees:

- the packages' `build\lane-CORE`, `-DECK`, `-FAKEHOST`, `-PRINT`, `-PROBE`, `-TESTAUDIO` and `-TOOLING`;
- its own `build\gate-fix`, `build\gate-mut` and `build\gate-release`.

That is about 17 GB. `build` now holds `dev` only, and no `verify-*` folder was left.

### The gate's fixes

The gate ran no check that failed, so it made no fix for a failed check. It fixed the minor points the package verifiers had raised while passing their packages. The code and test changes were tried in the gate's own trees first, and all of them were in place for the clean build and the two runs above.

1. **CORE: a stop is not a discontinuity, now pinned.** A new case in `corridor_discontinuity_test.cpp`:
   - **The session.** Half speed arrives with a stop at E, and the transport starts again at E + 1000, before that change's knot is read.
   - **What it checks.** The requested rate stays 1.0 through the stop and leaves it on the start sample. It matches a pipeline stepped at the start only, sample for sample. The five partitions give the same output, with no allocation.
   - **Mutation.** The engine already kept the rule. The verifier's mutant, a stop made a discontinuity, was built from a copy of `CorridorEngine.cpp` outside the repository. It fails 8 of the new case's assertions: the rate leaves 1.0 at the stop, sample 24000, not at 25000. The unchanged copy passes.
2. **PROBE: M28's answers in two edge cases.** `probe-report.py` now records the message threads from every `msgWindows` line, an empty list included. When FL's main window is not in the message thread's lists, the answer compares the window snapshots' owner with those threads:
   - if another thread owns it: "belongs to thread X, not to the message thread Y";
   - if the message thread owns it: "it is not in that thread's logged window lists (more than 24 windows, or not visible then)".

   Two new self-test cases cover an empty list and a window missing from the list. A copy of the script with the old function fails both.
3. **PROBE: an instance that is only constructed writes nothing.** A new processor test, under both probes, shows the test windows and runs six rounds of a 50 ms timer with no prepare. It then requires that no `.jsonl` exists.
   - **Mutation M4c.** The guard in `Processor::logMessageThreadWindows` was removed in place, with the file's bytes saved first, then restored and compared. The new test then failed in both probes.
4. **PROBE: `--since` keeps the `msgWindows` lines.** The self-test loads its logs with `since` 14:00:01, after the line was logged, and expects M28's row and answer for pid 100. A copy of the script with `msgWindows` dropped from the kept lines (the verifier's P8) fails both checks.
5. **FAKEHOST: the `--help` text** now says what `setLogFolder()` does:
   - an unset or empty `SPOOL_LOG_DIR` is set to `<out>\logs`;
   - a relative value is made absolute;
   - an absolute one is kept.
   
   This is text only, so it has no test.
6. **FAKEHOST: the no-JUCE guard runs after the whole tree.** It is now called through `cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" ...)`.
   - **Mutation.** A temporary line in `tests/validation/CMakeLists.txt` linked `juce::juce_core` into `spool_fakehost_lib`, with the file's bytes saved, restored and compared. With that line:
     - the old guard let the configure through;
     - the deferred one stopped it: "the fake host must never link JUCE, but it links 'juce::juce_core' (spool_fakehost -> spool_fakehost_lib -> juce::juce_core)".
   - **Without the line**, the configure passes.
7. **TESTAUDIO: Align.h's accuracy notes are corrected.**
   - **Full-band material** (white noise) aligns within about 1e-5 sample, not 5e-6.
   - **`align()` alone** is not exact for identical or whole-sample-shifted full-band signals: 6.7e-6 off, or 66.0000065 for a delay of 66. Only `compare()` snaps those to the whole sample, and not for signals of a few hundred frames.
   - **Several channels** share one lag exactly only at the same gain on every channel: about 7e-7 sample off with one channel at half gain, and 2e-8 at a 1 % mismatch.
   
   These were documented as the verifier allowed. The code alternatives were not taken.
8. **TOOLING: release modules no longer carry the build path.**
   - **The change.** `cmake\SpoolPlugin.cmake` links Release plugin modules with `/PDBALTPATH:%_PDB%`, so the debug record names the PDB by its file name alone. Before, every release module carried the build folder and the Windows user name in it.
   - **The test.** The PDB case of `install_tests.ps1` now requires exactly that of a Release tree.
   - **Mutation.** With the option removed (bytes saved, restored and compared), that case failed on the release tree. With it, all 5 build-tree cases pass.
   - **Docs.** DESIGN 12.3 and Appendix E say so. Dev builds keep the full path.
9. **PRINT: the wording of the table's accuracy.** "Within about 1 dB of the exact kernel down to about -140 dB; below that the float table's own rounding adds up to 2 dB." It is used in `SincTable.h`, in `reader_quality_test.cpp`'s comment and in DESIGN 7.1.
10. **DECK: the comment in `Log.cpp`.** Only JUCE's assertions (`JUCE_LOG_ASSERTIONS`) go through `Log::write`. DBG calls `Logger::outputDebugString` directly, and NDEBUG builds compile it out.
11. **DECK: the `OutputDebugStringA` caveat.** A JUCE assertion on the audio thread of a dev build still calls `OutputDebugStringA` there, and it waits on the system's DBWin mutex while DebugView listens. DESIGN 7.8 now has a bullet on this, and the runbook a rule: no DebugView while FL plays.
12. **DECK: DESIGN 8.8's mock** shows the note "the host sends no tempo" in the "FL is at" row, where the window puts it.
13. **DOCS: the verifier's points and the carried items:**
    - **Appendix E's 8.3 / 8.5 cell** now gives the exact values (+2.5694977 / -3.0184652), which round to +2.569 / -3.018.
    - **Appendix E's 7.3 cell** now reads "`D - L + 1` samples late (41 ms in the core test)".
    - **The status sentence** now reads "MS1 has since been built; Appendix E lists the corrections made after it (2026-12-10)".
    - **The runbook's probe count** is 26 (it said 18). That is the PROBE package's 24 plus the gate's 2.
    - **DESIGN 13.6's "Lag and Return"** has the song-mode note.
    - **DESIGN 7.2's -16 % bandwidth** reads 19.6 kHz: `r * s * fs / 2` with `s` = 0.97 at r = 0.84. It said 20.2 kHz.
    - **`units_test.cpp`'s comments** now say that DESIGN prints the exact CDJ figures.
    - **Appendix E** has rows for 7.2, 7.8 and 8.8, and mentions 13.6 and the PDB path.

Files changed by the gate:

- `tests/core/corridor_discontinuity_test.cpp`
- `tests/core/units_test.cpp`
- `tests/core/reader_quality_test.cpp`
- `tools/probe-report.py`
- `plugins/probe/tests/processor_tests.cpp`
- `tests/fakehost/main.cpp`
- `tests/fakehost/CMakeLists.txt`
- `libs/spool_testaudio/Align.h`
- `libs/spool_core/SincTable.h`
- `plugins/common/Log.cpp`
- `cmake/SpoolPlugin.cmake`
- `tests/install/install_tests.ps1`
- `docs/DESIGN.md`
- `docs/measurements/fl-session-runbook.md`
- this report

### Left open

- **This report's T1.04 row.** The row in "Task audit" above still says that DESIGN 8.3 and 8.5 print +2.570 / -3.019 and +257.0 / -301.9. Since the follow-up they print +2.569 / -3.018 and +256.9 / -301.8. The earlier sections of this report are kept as written.
- **Timing-dependent scenarios.** deck.11.behind and deck.16 depend on real-time pacing. They passed both runs, under both programs, at about 50 % load. A failure that does not repeat points to load first.
- **The benchmark figures are provisional.** They were taken with FL Studio running. The pass lines hold with room, and the first gate's quiet-machine figures stand.
- **TESTAUDIO's code alternatives.** Two were not taken: a whole-sample check inside `align()`, and a per-channel normalised correlation. The behaviour is documented in Align.h instead.
- **The FL session.** Everything under "Waits for the FL session with the user" above is unchanged. The runbook's probe count is now 26.
- **Open decisions.** DESIGN 13.4 #12 and decisions D1 to D3 stay open.
