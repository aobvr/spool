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
