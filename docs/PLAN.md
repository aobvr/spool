# Spool - implementation plan

Date: 2026-12-09. Source of truth: `docs/DESIGN.md` v2. Section numbers like "6.4.3" refer to DESIGN.md. Findings like "H2" or "PU4" refer to the reviews, resolved in DESIGN Appendix D.

This plan is for the team building Spool on this PC, with the user available for FL Studio sessions and decisions. It is organised as five milestones (MS1 to MS5) plus one optional experiment (E1). Every milestone ends in something the user can load in FL Studio 2026. Every task names its goal, its files, the exact commands, its automated checks and its done criteria, and says what it depends on and what can run beside it.

**Re-scoped on 2026-12-11** to the user's answers (section 11). MS1 is done and released as 0.1.0. MS2 (the Host) and E1 are parked; MS3 is next, then MS5. MS4 depends on the Host, and its fate is open with the user.

---

## 0. Ground rules

**Where things live**

- The project is `<repo>`. T1.01 makes it a git repository. It is local only: no remote, no push.
- The builds go to `build\<preset>\`, the fetched dependencies to `.deps\`, downloaded tools to `.tools\` and archived releases to `releases\`. All four are ignored by git.
- Planning documents stay in `docs\`. Measurement results go to `docs\measurements\`, and a running log of finished tasks goes to `docs\PROGRESS.md`: one line per task with the date, commit, and the test summary.

**Commits**

- One commit per task, or per coherent sub-step.
- The message says what changed and why, in the user's voice.

**Shells**

- PowerShell is the primary shell. Build scripts are `.cmd` files run from PowerShell with `cmd /c`.
- In Git Bash, MSYS path conversion rewrites `/c`, `/R` and similar switches. Run `MSYS2_ARG_CONV_EXCL='*' cmd.exe /c "<repo>\tools\build.cmd dev"`, and pass Windows paths.
- Write files containing backslashes or quotes with the editor tool, not with Bash heredocs. On this PC heredocs have collapsed `\\` and broken on odd apostrophe counts.
- Throwaway scripts stay outside the repository.

**Toolchain**

- `call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"` sets up MSVC 19.44 with Windows SDK 10.0.26100, and puts Build Tools' CMake 3.31.6 and Ninja 1.12.1 on the PATH. These were verified on 2026-12-09. `tools\env.cmd` does this.
- Nothing is installed system-wide, and nothing needs elevation.
- Downloads are only the pinned dependencies of T1.01 and the pinned tools of T1.12. Each is recorded with its tag, commit or SHA-256 in `cmake\deps.cmake` or `tools\tools.lock`.

**The user's VST3 folder**

- `C:\Program Files\Common Files\VST3` is a junction to `C:\VST\VST3`. Nothing is copied there except by `tools\install.ps1`.
- All testing uses the **development identity** ("Spool Host (dev)", "Spool Deck (dev)", codes `Shdv` and `Sddv`), which lives in `C:\VST\VST3\Spool Dev`.
- The release identity ("Spool Host", "Spool Deck", codes `Shst` and `Sdck`) is installed only by a milestone's release task, after the user says go.
- Release plugin codes, class IDs and parameter IDs never change once released (12.3, 12.4).

**FL Studio safety**

- **Never kill `FL64.exe`.**
- Before a command-line render, ask the user to save and close FL. `tools\fl-render.ps1` refuses to run while FL is open, because FL's launcher forwards the file to a running FL and once replaced the user's open project.
- Tests use the projects in `tests\fl\`. Never use the user's own projects or their master template, which contains the OTT VST2 that hangs headless renders.
- Warn the user that FL windows pop up during a command-line render and must not be closed.

**Driving FL**

- **The FL Studio MCP bridge.** Its tools `fl_play`, `fl_stop`, `fl_set_song_position`, `fl_set_loop_mode` and `fl_get_transport_status` drive the transport of a running FL. They need loopMIDI running and the "FL Studio MCP Controller" enabled in FL's MIDI settings. They cannot load plugins.
- **Desktop control.** Loading plugins, wrapper options and exports are done by desktop control.
  - On the 5120 x 1440 display, screenshots come back downscaled about 3.27x. To read small text, capture the FL window with `PrintWindow(hwnd, hdc, 2)` from a DPI-aware PowerShell helper, and click at `(windowRect + xy) / 3.2653`.
  - Ask before acting in the user's FL session, and say what will be clicked.

**Real-time rules** (DESIGN 6.11, 7.8)

- On the audio thread: no allocation, no lock another thread can hold, no file I/O, no logging, and no waiting except the two stated offline waits.
- Every thread is owned and joined. There are no detached threads, no `std::async`, and no `callAsync` capturing a raw `this`.
- Hosted lifecycle calls run on the message thread only.

**Tests first.** `spool_core` code is written test-first: the unit test from 13.3 is written and fails, then the code makes it pass. Plugin code is checked by fake-host scenarios (13.4) before anything is tried in FL.

**Done means.** A task is done when every automated check it lists is green in `ctest --preset dev`, its done criteria hold, the change is committed, and `docs\PROGRESS.md` has its line. A milestone is done when its gate passes and the user has run its checklist.

---

## 1. Milestones at a glance

| Milestone | The user gets | Elapsed days (3 to 4 in parallel) | Gate | Starts after |
|---|---|---|---|---|
| **MS1 Spool Deck 0.1** | A Deck on the Master that passes audio untouched, shows every number (BPM pair, %, cents, st, ratio, Hz, resulting key and Camelot), plays the live master **slower** as true varispeed with a visible lag, and writes the **exact varispeeded file** in both directions from a dropped export. Exports are safe | 4 to 6 | 13.3 and the MS1 scenarios green; pluginval and validator pass; MS1 checklist in FL 26.2 | - |
| **MS2 Spool Host 0.1**: parked (2026-12-11) | The synth re-render removed: Serum 2 (and Nexus, Spire) inside a Host plays in tape time at any ratio, live, edits heard at once, automatable from FL, saved with the project, exported correctly | 8 to 12 (its core tasks start on day 2, in parallel with MS1) | Serum 2 acceptance in FL 26.2; equivalence and cold-start renders; all Host scenarios including raw-VST3 threading | Not built now. The user: "i think this is good where its at i dont think it needs to host individual items" (section 4). Planned after MS1's T1.01 to T1.06 |
| **MS3 The live master** | The **faster** live master on a loop (a short pre-roll, then true varispeed for as long as the loop runs) and from a lookahead; tape stop, dip, bend and return; the armed export print named after the project; the key of dropped files and exports | 6 to 9 | All Deck scenarios; FL print checks; MS3 checklist | MS1 (done: released as 0.1.0). The next milestone (section 11) |
| **MS4 The whole-project route** | FL's tempo as the tape speed (route R5) with a guided checklist and the `spool-audit` tool; existing Serum channels adopted by one drop; key from the notes; FL's right-click items on hosted knobs; FX slots if wanted | 5 to 8 | R5 end to end on a synth project and an audio-only project | MS2, MS3. Depends on the Host (MS2, parked): fate open with the user, asked 2026-12-11 (section 6) |
| **MS5 Live and refinements** | Verified in the installed Live 12.1 (decision D3); live key detection on the master; tempo helpers. The crash guard around hosted plugins is parked with MS2 | 3 to 5 | Live checklist; detector check against rekordbox | MS3, and MS4 if MS4 is kept |
| E1 Spool Clock: parked (2026-12-11) | Only with consent: a driver experiment for a playhead-locked, sped-up, everything-included live master | 2 to 3 for the spike | Written go or no-go | User's consent. Parked by decision D1 (section 8) |

### Lanes

The tasks run in lanes, and work stays in a lane where possible:

| Lane | Owns |
|---|---|
| A | `spool_core` DSP and maths |
| B | The Deck plugin |
| C | The Host plugin and the hosting layer |
| D | Test infrastructure: the fake host, fixtures, validators |
| E | FL sessions: measurements, in-host checks |
| F | Tools: install, the audit tool |

Timeline of lanes in elapsed days. Each cell is a task; "|" separates sequential tasks.

```
day      1        2        3        4        5        6        7  ...      14       ...      22 ...
A   T1.01 | T1.04 | T1.05,T1.06 | T1.07 | T2.01 ............ | T3.01 | T3.02 | T3.03 ...
B                         T1.08 | T1.09 | T1.10 | T1.14 (MS1 drop) | T3.04 | T3.05 | T3.07 ...
C            T2.03 | T2.04 .............. | T2.05 | T2.06 | T2.07 | T2.08 | T2.12 (in FL) ...
D            T1.02 | T1.03 ...... | T1.12 | T2.02 | T2.09 | T2.10 | T2.11 | T3.08 ...
E            T1.13 (probe, then one FL session with the user) .......... | T2.12 with C ...
F            T1.11 ............................................................ | T4.02 ...
```

Parked (2026-12-11): lane C (the Host) is parked with MS2, and none of the T2.xx cells above runs; MS3 follows MS1 directly.

---

## 2. Bootstrap and the command reference

### 2.1 Pinned dependencies (`cmake\deps.cmake`)

| Dependency | Source | Pin | Notes |
|---|---|---|---|
| JUCE | `https://github.com/juce-framework/JUCE.git` | tag `9.0.7`; configure fails unless `git rev-parse HEAD` in the fetched tree equals `ae9ad0d7bc5f7a96d11c69b23c1560132aadb99a` (the release record). If it differs, stop and report; do not edit the expected value without the reviewer | Patch `cmake\patches\juce-9.0.7-spool.patch` applied once at populate (T2.03 creates it; until then the file is empty and skipped) |
| VST3 SDK | `https://github.com/steinbergmedia/vst3sdk.git` | the 3.8.1 tag found with `git ls-remote --tags https://github.com/steinbergmedia/vst3sdk "v3.8.1*"`, pinned by commit SHA | Submodules `base`, `cmake`, `pluginterfaces`, `public.sdk` only. Options: `SMTG_ENABLE_VSTGUI_SUPPORT=OFF`, `SMTG_ADD_VST3_PLUGINS_SAMPLES=OFF`, `SMTG_ADD_VST3_HOSTING_SAMPLES=ON` (for `validator`), `SMTG_RUN_VST_VALIDATOR=OFF`, **`SMTG_CREATE_PLUGIN_LINK=OFF`**, so the SDK never links anything into the VST3 folder. Used only by the fake host and the validator, never linked into a plugin |
| Catch2 | `https://github.com/catchorg/Catch2.git` | the newest `v3.*` tag at bootstrap, pinned by SHA | - |
| libsamplerate | `https://github.com/libsndfile/libsamplerate.git` | tag `0.2.2`, pinned by SHA | `BUILD_TESTING=OFF`, `LIBSAMPLERATE_EXAMPLES=OFF`; tests only |

`FETCHCONTENT_BASE_DIR` is `${sourceDir}/.deps`, so presets share one download. `FETCHCONTENT_UPDATES_DISCONNECTED=ON`.

### 2.2 Presets (`CMakePresets.json`)

| Preset | Binary dir | Build type | Cache variables |
|---|---|---|---|
| `dev` | `build\dev` | RelWithDebInfo | `SPOOL_IDENTITY=dev`, `SPOOL_TEST_FEATURES=ON` (`SPOOL_TEST_AUTOLOAD`, fixtures, allocation counter), `CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded`. `SpoolPlugin.cmake` adds `JUCE_LOG_ASSERTIONS=1` and a file logger for the dev identity |
| `release` | `build\release` | Release | `SPOOL_IDENTITY=release`, `SPOOL_TEST_FEATURES=OFF`, `CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded` |

T1.01 writes `CMakePresets.json` like this (preset schema 6 needs CMake 3.25; this PC has 3.31.6):

```json
{
  "version": 6,
  "configurePresets": [
    { "name": "base", "hidden": true, "generator": "Ninja",
      "binaryDir": "${sourceDir}/build/${presetName}",
      "cacheVariables": { "FETCHCONTENT_BASE_DIR": "${sourceDir}/.deps",
                          "FETCHCONTENT_UPDATES_DISCONNECTED": "ON",
                          "CMAKE_MSVC_RUNTIME_LIBRARY": "MultiThreaded" } },
    { "name": "dev", "inherits": "base",
      "cacheVariables": { "CMAKE_BUILD_TYPE": "RelWithDebInfo", "SPOOL_IDENTITY": "dev", "SPOOL_TEST_FEATURES": "ON" } },
    { "name": "release", "inherits": "base",
      "cacheVariables": { "CMAKE_BUILD_TYPE": "Release", "SPOOL_IDENTITY": "release", "SPOOL_TEST_FEATURES": "OFF" } }
  ],
  "buildPresets": [ { "name": "dev", "configurePreset": "dev" },
                    { "name": "release", "configurePreset": "release" } ],
  "testPresets":  [ { "name": "dev", "configurePreset": "dev", "output": { "outputOnFailure": true } },
                    { "name": "release", "configurePreset": "release", "output": { "outputOnFailure": true } } ]
}
```

The three wrappers, written exactly like this by T1.01:

```bat
@echo off
rem tools\env.cmd : MSVC x64 environment; puts Build Tools' CMake and Ninja on the PATH
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
where cmake >nul 2>nul || set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
```

```bat
@echo off
rem tools\build.cmd <preset> [targets...]
setlocal
call "%~dp0env.cmd" || exit /b 1
cd /d "%~dp0.."
cmake --preset %1 || exit /b 1
if "%~2"=="" (cmake --build --preset %1) else (cmake --build --preset %1 --target %2 %3 %4 %5 %6 %7 %8 %9)
```

```bat
@echo off
rem tools\test.cmd <preset> [label]
setlocal
call "%~dp0env.cmd" || exit /b 1
cd /d "%~dp0.."
if "%~2"=="" (ctest --preset %1 -LE "bench|fakehost-stress|matrix") else (ctest --preset %1 -L "^%2$")
```

### 2.3 Command reference

All commands are run from PowerShell in `<repo>`. PowerShell scripts run as `powershell -NoProfile -ExecutionPolicy Bypass -File tools\<script>.ps1`: Windows PowerShell's execution policy on this PC is Restricted, so a plain `powershell -File` refuses to run them, and the policy is never changed.

| Purpose | Command |
|---|---|
| Configure and build everything | `cmd /c tools\build.cmd dev` (calls `tools\env.cmd`, then `cmake --preset dev` and `cmake --build --preset dev`) |
| Build named targets | `cmd /c tools\build.cmd dev SpoolDeck spool_core_tests` |
| Run a test label | `cmd /c tools\test.cmd dev core`; the labels are `core`, `bench`, `fakehost-deck`, `fakehost-host`, `fakehost-stress`, `validator`, `pluginval`, `matrix` |
| All fast tests | `cmd /c tools\test.cmd dev` (every label except `bench`, `fakehost-stress`, `matrix`) |
| One fake-host scenario by hand | `build\dev\tests\fakehost\spool_fakehost.exe --plugin <bundle> --scenario deck.3 --out build\dev\fakehost-out` |
| Compare two WAVs | `build\dev\tools\spool_wavtool.exe compare --ref a.wav --test b.wav --lowpass 18000 --align subsample --json out.json` |
| pluginval | `powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Preset dev -Plugin Deck` (add `-WithGui` for the once-per-milestone desktop run) |
| Steinberg validator | `powershell -NoProfile -ExecutionPolicy Bypass -File tools\validator.ps1 -Preset dev -Plugin Deck` |
| Install (development) | `powershell -NoProfile -ExecutionPolicy Bypass -File tools\install.ps1 -Identity dev -Preset dev` |
| Install (release) | `powershell -NoProfile -ExecutionPolicy Bypass -File tools\install.ps1 -Identity release -Preset release -Version 0.1.0` (and `-Rollback` to restore the previous release) |
| FL command-line render | `powershell -NoProfile -ExecutionPolicy Bypass -File tools\fl-render.ps1 -Project tests\fl\probe_master.flp -Out build\fl-renders\probe_master` |
| Synth matrix | `powershell -NoProfile -ExecutionPolicy Bypass -File tools\matrix.ps1 -Preset dev` (report in `build\dev\matrix\report.md`) |
| Check the static runtime | `cmd /c "tools\env.cmd && dumpbin /dependents <path to the .vst3 DLL inside the bundle>"`. It must not list `MSVCP140.dll` or `VCRUNTIME140*.dll` |

JUCE places each built bundle under `build\<preset>\plugins\<name>\<Target>_artefacts\<Config>\VST3\`. The scripts find bundles by globbing `build\<preset>\**\VST3\*.vst3` and refuse if they find more or fewer than they expect.

### 2.4 Rescanning in the hosts

- **FL Studio 2026:**
  1. Options > Manage plugins.
  2. Check that the VST3 system folder is in the search paths.
  3. Press "Find installed plugins" with "Verify plugins" ticked.
  4. In the list, tick the star next to "Spool Deck (dev)" (and later "Spool Host (dev)") so they appear in the mixer slot menu (effects) and the Channel rack's add menu (generators).
  
  The release identities are starred at their release tasks.
- **Ableton Live 12:** Preferences > Plug-Ins, "Use VST3 Plug-in System Folder" on, then Rescan (hold Alt while clicking for a full rescan). Live checks run on the installed Live 12.1, smoke loads and MS5's verification alike (decision D3, answered 2026-12-11; section 11).

---

## 3. MS1: Spool Deck 0.1 (the first drop)

**What the user can do at the end.**

- Put "Spool Deck" on the Master and read every number for any speed: BPM pair, percent, cents, semitones, ratio, three kinds of Hz, and the resulting key with Camelot code and equivalent A4.
- Hear the master slower as true varispeed, with the lag and the bar being heard shown, and return to sync.
- Drop FL's export on the Deck and get the exact varispeeded file, faster or slower, named and in a chosen format.
- Export with confidence: the held speed never gets into FL's own file, and the window says so.

### T1.01 Repository and toolchain bootstrap

- **Lane** A. **Depends on** nothing. **Parallel with** nothing (everyone waits for it, about half a day).
- **Goal.** An empty but real build: the JUCE effect skeleton "Spool Deck (dev)" builds as a VST3, the Catch2 test runner builds and runs, and every dependency is pinned.
- **Files:**
  - `.gitignore` (`build/`, `.deps/`, `.tools/`, `releases/`, `*.user`);
  - `CMakeLists.txt` (C++20, `cmake_minimum_required(VERSION 3.22)`, policy CMP0091 NEW);
  - `CMakePresets.json`;
  - `cmake\deps.cmake`, `cmake\SpoolPlugin.cmake` (identity helper: names, codes, bundle IDs from 12.3), `cmake\patches\` (empty);
  - `tools\env.cmd`, `tools\build.cmd`, `tools\test.cmd`;
  - `libs\spool_core\` (empty library exposing `spool::version()`);
  - `plugins\deck\` (JUCE processor that passes audio, empty editor);
  - `tests\core\` (Catch2 runner with one test);
  - `docs\PROGRESS.md`.
- **Commands:**
  - `git init`, then `git add -A` and commit "Start the Spool repository with pinned dependencies".
  - `cmd /c tools\build.cmd dev`.
  - `cmd /c tools\test.cmd dev core`.
- **Automated checks:**
  - The configure step verifies the JUCE commit.
  - `ctest -L core` passes.
  - `dumpbin /dependents` on the Deck DLL shows no `MSVCP140.dll` or `VCRUNTIME140*.dll`.
  - The build output contains `moduleinfo.json` (JUCE's manifest step loaded the module).
- **Done when:**
  - a clean clone builds with the two commands;
  - every dependency has a tag and SHA in `deps.cmake`;
  - `.deps\` is shared by both presets;
  - nothing has been written outside the repository.

### T1.02 Test audio library and runners

- **Lane** D. **Depends on** T1.01. **Parallel with** T1.03, T1.04, T1.11, T1.13.
- **Goal.** The shared measurement code every later test uses (13.3, 13.5).
- **Files:**
  - `libs\spool_testaudio\`: WAV read and write (float32, int24); residual in dB (peak and rms); an 18 kHz linear-phase low-pass; sub-sample alignment by cross-correlation with a parabolic peak; fundamental estimation (sine fit); click detection (high-passed sample-to-sample step against a threshold); sideband measurement around a partial;
  - `tools\spool_wavtool\` (a CLI over it);
  - the ctest labels in `tests\CMakeLists.txt`.
- **Commands:** `cmd /c tools\build.cmd dev spool_testaudio_tests spool_wavtool` and `cmd /c tools\test.cmd dev core`.
- **Automated checks:**
  - an alignment of a known 0.37-sample shift is recovered within 0.01 sample;
  - the residual of identical files is at the -inf floor;
  - a 440 Hz sine is estimated within 0.01 cent;
  - a planted click of -60 dBFS is found.
- **Done when** these checks pass and `spool_wavtool compare` writes the JSON report described in 2.3.

### T1.03 The fake host (raw VST3)

- **Lane** D. **Depends on** T1.01. **Parallel with** T1.02, T1.04 to T1.08.
- **Goal.** A scripted headless VST3 host on the Steinberg SDK 3.8.1 hosting helpers (13.1, H7). It loads a built bundle and drives it under a scripted transport, block pattern and thread plan.
- **Files:** `tests\fakehost\` with:
  - `FakeHost` (module load through `VST3::Hosting::Module`, factory, component and controller, connection proxy, bus setup, `setupProcessing`, `setActive`, `setProcessing`, `process`, state get and set);
  - `Transport` (tempo map with steps and ramps, PPQ, playing, loop range, time signature, the validity flags of `ProcessContext`, quantised PPQ option);
  - `BlockPlan` (fixed N; FL-like ticks plus buffer edges, as in the DSP review's model; random splits; all-1-sample; empty flush calls; flush with samples and no buses);
  - `ThreadPlan` (any lifecycle or state call on a chosen worker thread while `process` runs on another);
  - `ParamRecorder` (`performEdit`, `beginEdit`, `endEdit`, `restartComponent`, and a "read back every parameter after a values-changed notice" mode that models Live);
  - `spool_fakehost.exe` (CLI); a scenario test executable (Catch2) with labels `fakehost-deck` and `fakehost-host`;
  - the same program also built as `FLFakeHost.exe`.
- **Commands:**
  - `cmd /c tools\build.cmd dev spool_fakehost FLFakeHost spool_fakehost_tests`;
  - `build\dev\tests\fakehost\spool_fakehost.exe --plugin <Deck dev bundle> --scenario smoke`.
- **Automated checks.** The smoke scenario loads the T1.01 Deck skeleton, processes 10 s of a sine in FL-like blocks, takes and restores state, and unloads, with zero errors. The same works under `FLFakeHost.exe`.
- **Done when:**
  - a scenario can be written in under 30 lines using the four builders;
  - the host never links JUCE;
  - `validator.exe` from the same SDK build is produced.

### T1.04 Core part 1: Fix, units, keys, taper

- **Lane** A. **Depends on** T1.01. **Parallel with** T1.02, T1.03.
- **Goal.** The exact arithmetic everything else stands on (6.4.1, 8.1 to 8.5, 9.1, 6.14).
- **Files:** `libs\spool_core\` `Fix.h/.cpp` (with `fromDouble` clamped; 128-bit add; `ceilSnap` with `EPS = 2^44`), `Units.h/.cpp` (every conversion of 8.2 including the three Hz readings and presets, the BPM pair, length, turntable), `KeyMath.h/.cpp` (transposition with `floor(total/100 + 0.5)`, residual, Camelot, equivalent A4, the 37/33 c hysteresis helper, nearest-key landing and the advice texts of 9.1), `Taper.h` (`cents = 2400 * sinh(5.3 (2x - 1)) / sinh(5.3)` and its inverse); tests in `tests\core\`.
- **Commands:** `cmd /c tools\build.cmd dev spool_core_tests` and `cmd /c tools\test.cmd dev core`.
- **Automated checks:** 13.3 rows "Fix", "Units, key maths": every row of 8.3 to the displayed precision; round trips to 1e-12; Camelot for all 24 keys; rounding at +/-50 and +/-150 c; the taper's 41 / 46 / 51 / 59 % lane coverage for 6 / 8 / 10 / 16 % and a 2.00 c centre step at 7 bits; `Fix` sums equal big-integer references for random partitions.
- **Done when** all of the above are green and `spool_core` builds with warnings as errors.

### T1.05 Core part 2: the reader and its benchmark

- **Lane** A. **Depends on** T1.04, T1.02. **Parallel with** T1.06, T1.03.
- **Goal.** The 64-tap and 128-tap Kaiser sinc reader with the slow-down cutoff scale (7.1), position-addressed and stereo, with a bit-exact unity path.
- **Files:** `SincTable.h/.cpp`, `SincReader.h/.cpp`, `tests\core\reader_*.cpp`, `tests\core\bench_reader.cpp` (label `bench`).
- **Commands:** `cmd /c tools\test.cmd dev core`, `cmd /c tools\test.cmd dev bench`.
- **Automated checks:**
  - 13.3 "Reader": residual at or below -100 dB for tones up to 20 kHz at 150/140;
  - alias rejection at 2x as in 7.2;
  - image rejection with the cutoff scale: at least 100 dB for 20 to 22 kHz content and at least 70 dB for 23 kHz at 48 kHz, below rate 0.8;
  - the error stays at the floor while the cutoff moves per sample;
  - band-limited comparison against libsamplerate "best", with the threshold recorded from the first run (expect about -90 dB rms and -75 dB peak);
  - unity at integer positions is bit-exact;
  - the benchmark shows under 1 % of one core per stereo voice at 48 kHz at r = 1.12 (fail otherwise).
- **Done when** the checks pass and the measured CPU figures are written into `PROGRESS.md`.

### T1.06 Core part 3: control knots and the ratio pipeline

- **Lane** A. **Depends on** T1.04, T1.02. **Parallel with** T1.05.
- **Goal.** Knots at true block-start times, delayed linear interpolation by `D`, a reset at discontinuities, the two-pole glide (5 to 2000 ms), "settled" detection with bit-stable output (7.3).
- **Files:** `ControlKnots.h/.cpp`, `RatioPipeline.h/.cpp`, tests.
- **Commands:** as T1.05.
- **Automated checks:**
  - 13.3 "Ratio pipeline": the sideband table of 7.3 within 3 dB on FL-like blocks, for the tempo ramp and the octave dive;
  - settle time 1.1 x Glide;
  - bit-stable output when settled;
  - a discontinuity gives a step;
  - output independent of block partition for constant controls.
- **Done when** all are green.

### T1.07 Deck engine, slice 1: slow tape

- **Lane** A. **Depends on** T1.05, T1.06. **Parallel with** T1.08.
- **Goal.** The parts of `CorridorEngine` that MS1 needs (6.6.1, 6.6.3, 6.6.5, 7.4):
  - the ring with guard zones, allocated on a worker;
  - per-sample walls (newest input `w0 + n`), with the near wall at `L_D = 66`;
  - the resting lag with the offline and stopped rules;
  - the states IDLE, STOPPED, LOCKED, BEHIND, HOLDING, STARVED (a speed-up glides to 1.00x) and RING FULL;
  - seek detection (`max(10 ms, 2.5 ticks)`, persisting into the next block);
  - resync with the normalised fast-attack crossfade;
  - reads back to `wD - d0` at a start;
  - Return as an immediate resync;
  - the stop cut and flush.
- **Files:** `CorridorEngine.h/.cpp`, `SourceRing.h/.cpp`, a core-level transport harness `tests\core\deck_harness.h`, tests.
- **Commands:** `cmd /c tools\test.cmd dev core`.
- **Automated checks:**
  - 13.3 "Corridor": lag 12.000 s after 180 s at 14/15 within one sample;
  - unity and THRU bit-exact, including across a transport start;
  - identical outputs for five block partitions, including the STARVED onset;
  - HOLDING after a return to 0;
  - normalised crossfade power within 0.1 dB of flat on uncorrelated noise;
  - zero allocations in `process` (counting allocator in the test executable).
- **Done when** all are green.

### T1.08 Print writer and file print

- **Lane** B. **Depends on** T1.05. **Parallel with** T1.07.
- **Goal.** The streaming constant-ratio print (6.8.1, 6.8.2, 6.8.5).
- **Behaviour:**
  - the 128-tap kernel;
  - `ceil(N / rho)` frames;
  - `.partial.wav` then rename, never overwriting (counter suffix);
  - float32 or int24;
  - the first-print format question and the overs rule, stored in `settings.json` (atomic write under the `Local\Spool.Settings` mutex);
  - names as in 6.8.5;
  - a list of speeds;
  - decoding of WAV, AIFF, FLAC and MP3 through JUCE's `AudioFormatManager` on a worker;
  - an owned writer thread joined in the destructor.
- **Files:** `libs\spool_core\PrintWriter.*`, `plugins\deck\PrintService.*`, `plugins\common\SettingsStore.*`, tests.
- **Commands:** `cmd /c tools\test.cmd dev core` and `cmd /c tools\test.cmd dev fakehost-deck` (scenario 13).
- **Automated checks:**
  - 13.3 "Print" and 13.4 #13: lengths 8,064,000 and 9,257,143 for 3:00 at 48 kHz;
  - band-limited comparison with libsamplerate and with the real-time reader below 18 kHz;
  - gain unity;
  - no overwrite;
  - a killed writer leaves only a `.partial.wav`;
  - speed 0 refused;
  - the 24-bit trim rule applied and named.
- **Done when** all are green.

### T1.09 Deck plugin, processor

- **Lane** B. **Depends on** T1.07, T1.08, T1.04. **Parallel with** T1.11.
- **Goal.** The Deck's processor (6.2, 6.6, 6.8.4, 6.13, 6.14, 11.2):
  - parameters `amount` (tapered), `stop`, `dip`, `bend`, `return` and `bypass`, all declared now so IDs never change; the gesture parameters stay inert until MS3;
  - its own bypass through `getBypassParameter()`;
  - the THRU path delayed 66 samples;
  - TAPE driven by the engine of T1.07;
  - latency fixed at 66;
  - the tail fixed at activation from mode and role;
  - state `SPLD` with unknown chunks kept;
  - a Deck saved in TAPE reopens in THRU with the resume data;
  - render detection: the offline flag, `process` on the message thread, and calls faster than 1.5x wall-clock for 2 s, each logged;
  - MASTER-role offline output (the delayed input, the held speed ignored);
  - the session-wide "notification seen" flag and the standing-warning data;
  - placement from the host's track name if it arrives;
  - no file writes in the constructor.
- **Files:** `plugins\deck\Processor.*`, `plugins\common\Notifications.*` (stub for MS3), `plugins\common\Log.*`.
- **Commands:** `cmd /c tools\build.cmd dev SpoolDeck` and `cmd /c tools\test.cmd dev fakehost-deck`.
- **Automated checks.** Deck scenarios 1, 2, 3, 9, 11, 14, 15, 16, 17, 18 of 13.4, and the MS1 part of #10: MASTER role with the flag, and with speed automation during the render leaving FL's output unchanged.
- **Done when** these scenarios are green under `spool_fakehost.exe` and `FLFakeHost.exe`.

### T1.10 Deck plugin, editor

- **Lane** B. **Depends on** T1.09. **Parallel with** T1.12 (setup).
- **Goal.** The Deck window for MS1 (8.1, 8.4, 8.5, 8.7, 8.8, 9.1):
  - the mode buttons and badge rules;
  - the "FL is at" switch with its question and the reverse-flip rule;
  - the BPM row with SOURCE (= host or typed) and RESULT;
  - the TOTAL row, Hz pair with presets, and the key row with typed key, sounding key, Camelot, A4, both neighbours with hysteresis, and landing advice;
  - the speed fader (linear in % inside 6, 8, 10, 16, WIDE and custom ranges, fine steps with Shift, double-click reset) with snap as input quantisation;
  - glide;
  - the state line (LOCKED, BEHIND with "hearing bar X, FL at Y" once the tag table exists in MS3, and seconds only in MS1; HOLDING with Return; STOPPED; "1.00x (STARVED)");
  - the simple lag meter;
  - the Print panel: drop zone, Browse, PRINT, speeds list, format, last print tile with peak and source peak, Show and Copy path, drag tile, folder and size;
  - the instruction lines, placement-aware, including the standing export warning;
  - the latency shown in samples and ms;
  - `plugins\common\Strip*` components, so the Host reuses them in MS2.
- **Files:** `plugins\deck\Editor.*`, `plugins\common\Strip*.*`, `plugins\common\KeyView.*`.
- **Commands:** as T1.09, then `powershell -NoProfile -ExecutionPolicy Bypass -File tools\install.ps1 -Identity dev -Preset dev` for a look in FL.
- **Automated checks:**
  - unit tests for the view-model (typing each field gives the right offset and never changes a declared BPM: X6);
  - the flip rules;
  - snap and hysteresis;
  - a pluginval run with GUI (T1.12) opens and closes the editor without leaks.
- **Done when** the view-model tests pass and a screenshot of the editor in FL shows every field of 8.7's MS1 subset.

### T1.11 Install script and identities

- **Lane** F. **Depends on** T1.01. **Parallel with** T1.02 to T1.08.
- **Goal.** Safe installs (12.4, H10).
- **Behaviour of `tools\install.ps1 -Identity dev|release -Preset <p> [-Version x.y.z] [-Rollback]`:**
  - finds the bundles;
  - refuses if `FL64.exe` or a Live process has the module loaded (`Get-Process` and its `.Modules`);
  - copies to `<dest>\<name>.vst3.tmp-<guid>`, then renames;
  - for dev, the destination is `C:\VST\VST3\Spool Dev\`;
  - for release, it archives to `releases\<version>\` first, then installs to `C:\VST\VST3\Spool\`;
  - `-Rollback` reinstalls the previous archive;
  - PDBs stay beside the build.
- **Files:** `tools\install.ps1`, `tools\common.ps1`.
- **Commands:** `powershell -NoProfile -ExecutionPolicy Bypass -File tools\install.ps1 -Identity dev -Preset dev`.
- **Automated checks:**
  - a dry-run mode lists actions;
  - a self-test copies to a temporary folder;
  - with a dummy process holding a copy of the DLL loaded, the script refuses.
- **Done when** dev and release installs and a rollback work against a temporary target, and a real dev install lands in `C:\VST\VST3\Spool Dev\`.

### T1.12 Validation for MS1

- **Lane** D. **Depends on** T1.03, T1.09, T1.10, T1.11. **Parallel with** T1.13.
- **Goal.** pluginval and Steinberg's validator in the test suite (13.7).
- **Tools:**
  - Download pluginval's Windows release asset (2.0.0 beta 3 of 2026-10-14, or the newest 2.0 pre-release if newer) from `https://github.com/Tracktion/pluginval/releases` into `.tools\pluginval\`, and record its SHA-256 in `tools\tools.lock`.
  - Check its command-line syntax with `pluginval.exe --help`. The research recorded `pluginval.exe validate --strictness-level 10 --skip-gui-tests --output-dir <dir> <bundle>`.
- **Files:** `tools\pluginval.ps1`, `tools\validator.ps1`, ctest labels `pluginval` and `validator`.
- **Commands:** `cmd /c tools\test.cmd dev pluginval` and `cmd /c tools\test.cmd dev validator`; once per milestone, `powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Preset dev -Plugin Deck -WithGui` on the desktop.
- **Automated checks:**
  - pluginval at strictness 10 passes on the Deck (dev);
  - the validator passes with `-e`;
  - the GUI run passes.
- **Done when** all three pass. Any test disabled as a known false alarm is listed with its reason in `tools\tools.lock`.

### T1.13 The probe and the first FL session (measurements)

- **Lane** E. **Depends on** T1.01, T1.11. **Parallel with** everything in MS1.
- **Goal.** Answer the MS1 measurements of DESIGN Appendix B: M1 to M7, M11, M12, M15, M16 (WAV drops), M17, M20, M21 and M25 to M28.
- **The probe** (13.2): `plugins\probe\`, an instrument and an effect logging to `%LOCALAPPDATA%\Spool\probe\` from a non-audio thread, with a test parameter that sets its reported latency.
- **The FL session.** With the user present, and asking before each action in their FL:
  1. Install the probe with `powershell -NoProfile -ExecutionPolicy Bypass -File tools\install.ps1 -Identity dev -Preset dev -Plugin Probe`, rescan, and build `tests\fl\probe_gen.flp` (the probe on a generator with a 4-bar pattern; a second pattern of 2 bars) and `tests\fl\probe_master.flp` (the probe last on the Master over a looping audio clip) from scratch with desktop control.
  2. With the FL MCP bridge, run the scripted transport sequences. Play 10 s, stop 5 s, play; seek to bar 9 while playing; loop 4 bars three times in song mode; pattern mode with a switch between the two patterns; tempo automation 140 -> 150 over 2 bars.
  3. Export through the GUI twice, once with the wrapper defaults and once with "Notify about rendering mode" ticked.
  4. With the user's go-ahead and FL closed, run `FL64.exe /R /Ewav /F<temp folder>` from PowerShell for M21 and M26. Snapshot and restore `HKCU\Software\Image-Line\FL Studio 26\General\WAVRenderForm` around it.
  5. Set the probe's latency to 1, 5, 12 and 30 s on the Master for M5.
  6. For M12, replace a test channel's generator and note what survives.
  7. Check whether FL's main window title can be read with `GetWindowText`, and whether the track name arrives, for M28.
- **Files:** `plugins\probe\`, `tests\fl\probe_*.flp`, `tools\probe-report.py` (summarises the logs; Python 3.12 standard library only), and `docs\measurements\fl-26.2.md` (one section per M, with the answer, the evidence file and what it decides).
- **Automated checks.** `tools\probe-report.py` runs on the logs and its summary tables are pasted into the report.
- **Done when:**
  - every listed M has an answer or a stated "could not be measured because...";
  - `tools\fl-render.ps1` is written with the `WAVRenderForm` values M21 found;
  - the user's FL settings are restored;
  - the probe is removed from `C:\VST\VST3\Spool Dev`.

### T1.14 MS1 release

- **Lane** B. **Depends on** T1.09 to T1.13.
- **Steps:**
  1. Build the `release` preset.
  2. Run `cmd /c tools\test.cmd release core` and the validators against the release bundle.
  3. Install with `powershell -NoProfile -ExecutionPolicy Bypass -File tools\install.ps1 -Identity release -Version 0.1.0`, after the user says go.
  4. Star it in FL.
  5. Walk the checklist below with the user.
  6. Log the results in `PROGRESS.md`.
- **Done when** the checklist passes, or its failures are filed as tasks and the user accepts the drop.

### MS1 manual checklist

FL Studio 2026, in a test project, with the Deck on Master slot 10:

1. **It appears.** After the rescan, "Spool Deck" is among effects. Loaded on the Master it passes audio unchanged: bypass A/B shows no level or timing change, and the latency reads "66 smp" with the right milliseconds for the project rate.
2. **Readouts.** At 140, type RESULT 150. It shows +7.143 %, +119.44 c and +1.194 st. With key A min typed, it reads "Bb min (3A) +19.4 c, A4 = 445.0".
   - The Hz preset 440 -> 432 gives -31.77 c.
   - The range buttons 6, 8, 10, 16, WIDE and custom set the fader span.
   - Flipping "FL is at" asks its question.
3. **Slower.** TAPE at RESULT 140 with FL at 150: BEHIND grows 4.0 s per minute against a stopwatch.
   - Check this in song mode, playing straight through an arrangement longer than the time measured. Pattern mode should keep the lag across wraps too, but it was not walked in FL: FL 26.2 sends its loop points from the first block, with the cycle flag on while playing (M4), and the MS1 Deck takes a jump onto them for the loop wrap, not a seek (core test "Corridor: the host's loop wrap is not a seek"). Behind plugins with more latency than the seek threshold (2.5 ticks, about 11 ms at 140 BPM) the wrap comes early, at a negative PPQ (M20), and the MS1 Deck takes it for a seek; MS3's loop tracker (T3.01) handles that.
   - Speed back to 0 shows HOLDING.
   - Return goes back to LOCKED with no click.
4. **Faster.** TAPE at RESULT 160 shows "1.00x (STARVED)" with the fader's upper part shaded and the instruction line offering MS3's routes.
5. **Stopped.** Stop shows "STOPPED: 1.00x". Play starts from rest.
6. **Exports.** "Notify about rendering mode" is ticked by default in FL 26.2 (M7); leave it so.
   - Before the session's first export, TAPE with a speed shows the standing export warning.
   - Export with TAPE at -119 c: FL's file is the original, and nulls against an export with the Deck in THRU.
   - The warning clears for the session after that first, notified export (it did on 2026-12-11).
7. **Print.** Drop FL's export on the Print panel. The format question appears once. PRINT writes `Documents\Spool\Prints\<project>\<project> <date> [140-150bpm +119c ...].wav`, 2:48.000 long for a 3:00 export. The tile shows both peaks and can be dragged to the Playlist (M16).
8. **Reopening.** Save with TAPE engaged and reopen: the Deck is in THRU with "TAPE ...: resume".
9. **Automation.** An automation clip on Speed: +/-8 % takes about half the clip's height.
10. **FL 2025 smoke.** Load, THRU, TAPE slow-down, save and reopen. Dropped (2026-12-11): FL 2025 is not installed here, and the user accepted the drop: "yeah if fl 2026 works then fl 2025 is assumed to be working". The same holds for later FL 2025 smoke items.

Live 12.1 (smoke only, labelled 12.1):

- Load the Deck on Main.
- THRU, and a TAPE slow-down.
- A file print.
- Save and reopen.

---

## 4. MS2: Spool Host 0.1 (synth parts in tape time)

**Parked (2026-12-11).** Asked whether to build the Host, the user answered: "i think this is good where its at i dont think it needs to host individual items". MS2 is not built now. Its tasks and checklist are kept below for the record, and none of them is scheduled. MS3 follows MS1 directly: the part of T2.11 it needs, the FL render checks harness, is now part of T3.09.

**What the user can do at the end.**

- Put Serum 2 (or Nexus, Spire, any VST3 instrument that passes the matrix) inside "Spool Host" in FL's Channel rack.
- Type the tempo the part should sound "performed at", or dial a pitch offset.
- Hear the render-then-Resample sound live in both directions, with every edit heard at once.
- Automate the synth's knobs through FL's Last tweaked, save and reopen the project, and export it correctly.

The core tasks T2.01 to T2.04 start during MS1, in lanes A, C and D.

### T2.01 Core: time map, event mapper, virtual transport

- **Lane** A. **Depends on** T1.04 to T1.06. **Parallel with** T1.07, T1.08, T2.02, T2.03.
- **Goal.** The Host engine's arithmetic (6.4):
  - the 64.64 map with `qHist` (`L_H + maxBlock + 1` entries);
  - `need` and `rendered`, including the gated branch, which writes silence, drops chunk events, tracks the note-offs of sounding notes and raises an all-notes-off flag;
  - event placement with the carry list;
  - the latency formula `L_H = ceil((H + 35) / rho_floor)`;
  - the reader at `q(t - L_H) + H` with the debug-assert counter;
  - the unity micro-glide;
  - `VirtualTransport`: `vppq`, the `vbpm` rules, `vtime` with re-anchoring, and discontinuity detection with the larger of 1/192 beat and 1 ms;
  - keep-key note transposition, with each note-off matched to its note-on.
- **Files:** `TimeMap.*`, `EventMapper.*`, `VirtualTransport.*`, `tests\core\host_engine_*.cpp` (a core-level host harness with block plans).
- **Commands:** `cmd /c tools\test.cmd dev core`.
- **Automated checks** (13.3 "Time map", "Event mapper", "Reader reach"):
  - the invariants at eight ratios on FL-like blocks;
  - exact rational placement;
  - totals over 3 minutes;
  - 3 h precision;
  - zero clamped reads over `[floor, 4]` for steps of +/-2400 c at Glide 5 ms, at 44.1, 48 and 96 kHz, `H` in {0, 64, 240, 2048}, floors 0.25, 0.5 and 0.75;
  - the gate close and reopen keeps `need` within 1 of `sum(rho)`;
  - unity bit-exact after 0 -> +100 c -> 0;
  - `vtime` continuous between discontinuities.
- **Done when** all are green.

### T2.02 Fixtures

- **Lane** D. **Depends on** T1.01. **Parallel with** T2.01, T2.03.
- **Goal.** The test instruments of 13.2: `TestSynth` (band-limited marker, 2 ms attacks, LFOs, latency parameter, restart-flag triggers, gesture-spam mode, large-state mode, logs), `SlowLoadSynth`, `CrashSynth` and `LoopSampler`. Each has its own plugin code and goes to `C:\VST\VST3\Spool Dev` only for FL sessions.
- **Files:** `tests\fixtures\`.
- **Commands:**
  - `cmd /c tools\build.cmd dev TestSynth SlowLoadSynth CrashSynth LoopSampler`;
  - `spool_fakehost.exe --plugin <TestSynth bundle> --scenario fixture.selftest`.
- **Automated checks:**
  - the self-test renders a known note pattern and its log matches;
  - the marker's spectrum is below -100 dB above 16 kHz;
  - `CrashSynth` crashes only on the chosen call;
  - pluginval at strictness 5 passes on `TestSynth`.
- **Done when** all fixtures load in the fake host and pass their self-tests.

### T2.03 The JUCE patch: hosted restart routing

- **Lane** C. **Depends on** T1.01. **Parallel with** T2.01, T2.02.
- **Goal.** `cmake\patches\juce-9.0.7-spool.patch` (6.5.3, H2).
- **What the patch does:**
  - It adds an optional callback to the hosted VST3 instance, reachable through `AudioPluginInstance::getVST3Client()`.
  - When the callback is set, `VST3HostContextHeadless::restartComponent` hands the flags to it instead of to JUCE's `ComponentRestarter`.
  - When it is not set, behaviour is unchanged.
- **Wiring.** Applied once at fetch with `git apply`. The configure step fails clearly if the patch does not apply.
- **Files:** the patch, `cmake\deps.cmake`, `tests\fakehost\` scenario `host.n` (it runs once T2.04 exists).
- **Commands:** `cmd /c tools\build.cmd dev` from a clean `.deps\juce-*` (delete only that folder, with PowerShell `Remove-Item -Recurse -Force`).
- **Automated checks:**
  - a minimal JUCE host test, built in the tests, loads `TestSynth` and triggers each restart flag;
  - with the callback set, the callback receives the flags and JUCE's reset and prepare do not run;
  - without it, JUCE's behaviour is unchanged.
- **Done when** the patch applies cleanly to the pinned commit and the test passes. The patch's size and the files it touches are noted in `PROGRESS.md`, so a later JUCE update knows what to re-apply.

### T2.04 HostedSlot: lifecycle, gate, offline rules, safety

- **Lane** C. **Depends on** T2.03, T1.03. **Parallel with** T2.01 (late part), T2.02.
- **Goal.** 6.5.2, 6.5.3, 6.5.5 and 6.5.6 as specified:
  - **States and gate.** The state machine with every state. The gate uses seq_cst atomics, never works while `inAudio` is set, retries from a timer, and shows "waiting for the audio thread" after 200 ms. A re-entrant request queue.
  - **Restarts.** The restart-callback handling: close the gate, do the work, re-read channels and latency, rebind slots.
  - **Buffers.** 64-channel scratch buffers sized from the current hosted totals.
  - **Outer callbacks.** An idempotent prepare. Reset forwarded as the hosted raw `setProcessing(false)` then `(true)` on the same thread. Synchronous restore on the message thread; posted restore elsewhere. Our own latency notice posted after `setState`.
  - **State cache.** The cached `.vstpreset` blob, refreshed on events only and returned byte for byte until a change.
  - **Offline.** Per-block `setNonRealtime`. A re-prepare only when the setup arrives on the message thread. The offline wait for LOADING or a pending re-prepare, capped at 20 s, with RENDER INCOMPLETE.
  - **Teardown.** Hosted destruction on the message thread, editor first. Module pinning with `GetModuleHandleExW` and `GET_MODULE_HANDLE_EX_FLAG_PIN` on the bundle's DLL.
  - **Crash markers.** Per-call markers with pid and creation time, and the first-seconds marker. Quarantine per identity and call.
- **Files:** `plugins\host\HostedSlot.*`, `plugins\common\CrashMarkers.*`.
- **Commands:** `cmd /c tools\build.cmd dev SpoolHost`, then `cmd /c tools\test.cmd dev fakehost-host` (scenarios h, j, l, m, n, o) and `cmd /c tools\test.cmd dev fakehost-stress`.
- **Automated checks:**
  - Host scenarios h (raw-VST3 threading, under both fake-host names), j, l, m, n and o of 13.4;
  - the 10^8-iteration gate stress test against a canary;
  - JUCE assertion logs empty after the scenarios.
- **Done when** all are green. Each risky call has its marker, which the scenario l log confirms.

### T2.05 Host processor

- **Lane** C. **Depends on** T2.01, T2.04. **Parallel with** T2.07.
- **Goal.** `plugins\host\Processor` (6.2, 6.4.3, 6.4.4, 6.5.8, 6.5.12, 6.5.13, 6.13):
  - **Engine wiring.** The engine of 6.4.3 with the hosted chunks, the `VirtualPlayHead` and the MIDI remap.
  - **Parameters.** `amount` (tapered), slots registered with 128 stable IDs, and its own `bypass`, which keeps MIDI flowing and fades the output.
  - **Settings.** LOCK rules exactly as 6.2: typing SOURCE switches to TEMPO, and a mode switch never changes `r`. The lowest-speed floor (PENDING until stop). MANUAL tempo. Keep key.
  - **Sampler status.** From the VST3 sub-category or the user's tick, with the drift computed from the offset.
  - **Host-facing values.** Latency `L_H`; the tail at activation; the constant-bend hint.
  - **Allocations.** The allocation counter excludes the hosted call, and event lists are pre-sized at prepare.
- **Files:** `plugins\host\Processor.*`, `VirtualPlayHead.*`.
- **Commands:** as T2.04, scenarios a to g, k and p.
- **Automated checks:** Host scenarios a (golden null at or below -120 dB on the commensurate grid), b, c, d, e, f, g, k and p; zero allocations outside the hosted call.
- **Done when** all are green.

### T2.06 Parameter slots

- **Lane** C. **Depends on** T2.05. **Parallel with** T2.07, T2.08.
- **Goal.** `SlotMap` (6.5.4, 6.5.7):
  - **Touch rules.** A touch needs the mouse down over the hosted editor (`GetAsyncKeyState` and the window under the cursor) or a mouse-down within the last 300 ms. More than 8 gestures in 50 ms is a bulk change. The Learn button.
  - **Assignment.** Assign on touch; driven flags; least-recently-touched recycling; SLOTS FULL; Clear and Map all with confirmations listing driven slots.
  - **Directions.** Pushes from host to hosted at chunk starts. Gestures from hosted to host on the message thread only, with an echo guard.
  - **Bulk changes.** Rate-limited edits, at most 8 per 30 ms.
  - **Text.** Value text cached on the message thread.
  - **State.** Unmapped values stored. Slot names "Serum 2: Filter Cutoff" announced with a title-change notice.
- **Files:** `plugins\host\SlotMap.*`.
- **Commands:** `cmd /c tools\test.cmd dev fakehost-host` (scenario i).
- **Automated checks:**
  - scenario i in full, including the 129th touch, gesture spam, SLOTS FULL, the Live-style read-back after every notice, and the burst rate;
  - pluginval's parameter tests at strictness 10 on the Host with `TestSynth` autoloaded.
- **Done when** all are green.

### T2.07 Host state, files and the plugin list

- **Lane** C. **Depends on** T2.04. **Parallel with** T2.05, T2.06.
- **Goal:**
  - the `SPLH` container of 11.1, with `HSTA` as the `.vstpreset` blob and `SMAP` with values, driven flags and order;
  - unknown chunks kept;
  - MISSING and FAILED keep the blob byte for byte;
  - Import of a dropped `.vstpreset`, and Unwrap (save as `.vstpreset`);
  - the plugin list: a walk of `C:\VST\VST3` and the settings folders for `*.vst3` names without loading, with search, recents and favourites; JUCE `FileBrowserComponent` for other folders;
  - the UID-to-path map;
  - relocation: stored path, then the map, then a name match;
  - `settings.json` written atomically with the named mutex;
  - no file writes in constructors.
- **Files:** `plugins\host\HostState.*`, `PluginList.*`, `plugins\common\SettingsStore.*`.
- **Commands:** `cmd /c tools\test.cmd dev fakehost-host` (scenario g) and `cmd /c tools\test.cmd dev pluginval`.
- **Automated checks:**
  - scenario g;
  - a state with an unknown chunk survives a round trip;
  - pluginval strictness 10 on the Host empty and on the Host with `TestSynth` via `SPOOL_TEST_AUTOLOAD`, including the byte-identical state test at level 8 and above;
  - the plugin list of `C:\VST\VST3` loads no module (checked by listing loaded modules before and after).
- **Done when** all are green.

### T2.08 Host editor

- **Lane** C (or B, sharing `plugins\common`). **Depends on** T2.05, T1.10. **Parallel with** T2.06, T2.07.
- **Goal.** The Host window of 8.6:
  - the plugin box with search and drop zone;
  - Edit, Learn, LOCK, SOURCE or the FIXED sentence, HOST/MANUAL;
  - lowest speed with the latency shown in samples and ms;
  - the TOTAL row, Hz pair, offset fader and ranges, snap, glide, keep key;
  - the KEY line, the instruction line, the slot line, the status words;
  - the floating hosted editor tied to the Host window's life and visibility, with its position per monitor layout;
  - the embedded editor behind a toggle (the default decided by M9);
  - three editor faces;
  - MISSING and FAILED banners with Locate, Retry once and Load anyway;
  - Windows notifications at project load for MISSING and FAILED, and after RENDER INCOMPLETE (`Shell_NotifyIcon` from a hidden message-only window owned by the module, removed after display).
- **Files:** `plugins\host\Editor.*`, `plugins\common\Notifications.*`.
- **Commands:** `cmd /c tools\build.cmd dev SpoolHost` and `powershell -NoProfile -ExecutionPolicy Bypass -File tools\install.ps1 -Identity dev -Preset dev`.
- **Automated checks:**
  - view-model tests for the LOCK rules (the +392 c trap of PU6 cannot happen) and for typing;
  - pluginval with GUI;
  - opening and closing the editor 100 times in the fake host leaks nothing (JUCE leak detector clean in the dev build).
- **Done when** all are green and a screenshot in FL shows the 8.6 layout.

### T2.09 Host verification in the fake host

- **Lane** D. **Depends on** T2.02 and T2.04 to T2.08.
- **Goal.** All Host scenarios of 13.4, a to p, green under `spool_fakehost.exe` and `FLFakeHost.exe`; pluginval and validator on the Host.
- **Commands:**
  - `cmd /c tools\test.cmd dev fakehost-host`;
  - `cmd /c tools\test.cmd dev fakehost-stress`;
  - `cmd /c tools\test.cmd dev pluginval`;
  - `cmd /c tools\test.cmd dev validator`;
  - `powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Preset dev -Plugin Host -WithGui`.
- **Done when** everything is green and the scenario logs are archived under `build\dev\fakehost-out\` with a summary in `PROGRESS.md`.

### T2.10 Real-synth matrix

- **Lane** D. **Depends on** T2.09.
- **Goal.** `tools\matrix.ps1` (13.7). For each VST3 instrument in `C:\VST\VST3` (from the plugin list), a child process with a 60 s time-out:
  1. loads the synth into Spool Host (dev) through `spool_fakehost.exe` with `SPOOL_TEST_AUTOLOAD`;
  2. checks that A4 measures `440 * r` at r = 1 and 1.12, and that the note ends;
  3. checks that a state round trip works;
  4. logs restart flags, their threads, and the gesture traffic during a preset change (M22).
  
  A stall is reported as "inconclusive (dialog?)".
- **Files:** `tools\matrix.ps1`, the fake-host scenario `matrix.one`.
- **Commands:** `powershell -NoProfile -ExecutionPolicy Bypass -File tools\matrix.ps1 -Preset dev`.
- **Done when** `build\dev\matrix\report.md` lists every instrument with a verdict, Serum 2, Nexus and Spire pass, and M22 is written into `docs\measurements\fl-26.2.md`.

### T2.11 FL automated renders

- **Parked (2026-12-11) with MS2.** Its harness, `tools\fl-checks.ps1` with `tests\fl\expect.json`, moved to T3.09 for the Deck's print rows of 13.5, without this task's projects. Equivalence and cold start are the Host's and stay parked here.
- **Lane** D with E. **Depends on** T2.09, T1.13.
- **Goal.** The 13.5 tests "Equivalence" and "Cold start".
- **Steps:**
  1. Build `tests\fl\equiv_A.flp` (`TestSynth` at 125 BPM with a fixed note pattern on the 96-PPQ grid), `equiv_B.flp` (150 BPM, Spool Host (dev) hosting `TestSynth`, SOURCE 125, the same notes), `equiv_C.flp` (A's render as a Resample clip at 150) and `coldstart.flp` (a Host with `SlowLoadSynth` set to 8 s). Build each once with desktop control, from scratch.
  2. Render each with `tools\fl-render.ps1` while FL is closed. Ask the user first.
  3. Compare with `spool_wavtool compare --lowpass 18000 --align subsample` against A resampled by 6/5 with our reader.
- **Files:** `tests\fl\*.flp`, `tests\fl\expect.json` (thresholds), `tools\fl-checks.ps1`.
- **Commands:** `powershell -NoProfile -ExecutionPolicy Bypass -File tools\fl-checks.ps1 -Set ms2`.
- **Done when:**
  - B matches within the threshold of scenario b plus 6 dB;
  - the cold-start render contains the part from the first note;
  - C's difference from B is reported (information).

### T2.12 In FL: the fix loop and acceptance

- **Lanes** C and E, with the user. **Depends on** T2.09 to T2.11.
- **Goal.** The MS2 checklist below, run in FL 26.2 by desktop control with the user, fixing what fails. Measurements M8 to M10, M12 (migration timing), M13, M14, M16 (`.vst3` and `.vstpreset` drops), M23 (FL) and M24 are taken in the same sessions.
- **Commands.** For each fix: `cmd /c tools\build.cmd dev SpoolHost`, `cmd /c tools\test.cmd dev fakehost-host`, then `powershell -NoProfile -ExecutionPolicy Bypass -File tools\install.ps1 -Identity dev -Preset dev`. Ask the user to remove the Host from the test project or close FL first, because the installer refuses while the DLL is loaded.
- **Done when** every checklist item passes or is filed and accepted by the user. The embedded-editor default is decided from M9.

### T2.13 MS2 release

As T1.14, with version 0.2.0 for both plugins. The Deck's release is rebuilt from the same tree so the two share `spool_core`.

### MS2 manual checklist

FL Studio 2026, in a test project at 140 BPM:

1. **Serum 2.**
   - Add Spool Host to the Channel rack and pick Serum2 from the searchable list. Serum's editor opens floating, tied to the Host's window.
   - Make a patch and play from the Piano roll and the keyboard, stopped and playing. At offset 0 it sounds as the bare synth.
   - Type SOURCE 125: LOCK becomes TEMPO, and it reads +12.000 %, +196.20 c and "B min (10A) -3.8 c" for A minor written.
2. **The tape sound.** It is the tape sound: envelopes faster, pitch up.
   - Edit notes while playing: heard at once.
   - Pattern mode and song mode, loops and seeks: in time.
   - Tempo automation 140 -> 150: pitch follows.
3. **LOCK.** Press FIXED, then TEMPO: the sound never changes on the click.
4. **Automation.** Move Serum's cutoff with the mouse, then FL Tools > Last tweaked > Create automation clip, and play: the knob follows. The slot line names the parameter, or at least numbers it (M8).
   - Browse Serum presets for a minute: no slots are assigned by preset loads, and FL's undo history is not flooded (M23).
5. **Saving.** Save, close FL, reopen: the patch and the automation are intact. Autosave during playback causes no glitch. "Save new version" works.
6. **Export.** Export the song: the part is in the file from the first note. A command-line render of the same project matches.
7. **Migration.** Migrate an existing Serum channel by the recipe shown in the empty Host, then by `.vstpreset`. Record the time taken and what survived (M12).
8. **Native alongside.** Load the same Serum2 natively on another channel, then delete the Host channel. FL does not crash (M10).
9. **CPU.** At 1.07x and 1.12x against the bare synth: within `rho` times native plus the reader budget (M14).
10. **Tails.** With Smart disable on and a long release at a slow ratio, the tail is not cut, or the documented fallback works (M6).
11. **Nexus and Spire.** Items 1 to 6 again with Nexus and with Spire.
12. **Editors.** Floating and embedded for Serum 2, Nexus, Spire, Vital and Omnisphere at this display's scaling (M9).
13. **Sampler drift.** `LoopSampler`, or a real sampler, playing a 4-bar loop in TEMPO lock at offset 0 stays on the grid. At +1 st the status shows the drift.
14. **Bridged.** FL's Make bridged on the Host with this PC's ASIO chain: playback, focus, stability (M13). Recommend it only if this passes.
15. **FL 2025 smoke.** Load the Host with Serum 2, play, save and reopen.

Live 12.1 (smoke only): the Host on a MIDI track with Serum 2; play; save and reopen.

---

## 5. MS3: the live master

**What the user can do at the end.**

- Loop a section with the Deck in TAPE at a faster speed, press play, and after a stated pre-roll (0.5 to 1.7 s) hear true varispeed from the first note for as long as the loop runs, with the audio's age and the bar being heard shown.
- Set a lookahead for faster playback from any point.
- Make tape stops, starts, dips, bends and returns that render into the export.
- Arm "print on export" and get FL's original plus the exact tape version, named after the project, in one export.
- See the key of a dropped file or an export.

### T3.01 Tag table and loop tracker

- **Lane** A. **Depends on** T1.07. **Parallel with** T3.06.
- **Goal.**
  - `TagTable`: stride-256 entries plus discontinuities, sized from the ring, with PPQ interpolated inside a stride.
  - `LoopTracker`: loop sources in order; snapping to 16ths; provisional loops confirmed or dropped by normalised correlation over 50 ms; loop memory `{start PPQ, length, mode}`.
  - "Hearing bar X, FL at Y" (6.6.1, 6.6.4).
- **Files:** `TagTable.*`, `LoopTracker.*`, tests.
- **Commands:** `cmd /c tools\test.cmd dev core`.
- **Automated checks:**
  - lookups across a full 300 s ring at 96 kHz with 1-sample and 21-sample block plans;
  - loop length exact for 4 bars at 140 (329,142.857 samples), with wraps split and unsplit, with and without host loop points;
  - host loop points present from the first block with no loop at all (FL 26.2 then sends the whole song, and its cycle flag is the play flag): the points seed the loop length, but no loop is assumed until a wrap or the audio confirms one (M4);
  - a detector behind a latent plugin, whose PPQ wraps `L` samples before the audio does, to the loop start minus `L`: the wrap is recognised, and the splice place comes from the audio and `Lambda`, not from the wrap block (M20);
  - provisional loops confirmed on repeating input and dropped on a user seek back.
- **Done when** green.

### T3.02 Loop slip with checked splices

- **Lane** A. **Depends on** T3.01. **Parallel with** T3.04.
- **Goal:**
  - slip at both walls;
  - the splice placed in the quietest window of the last beat;
  - the correlation search within +/-2 samples, with a parabolic peak;
  - gains from the correlation `c` (`ga^2 + gb^2 + 2 c ga gb = 1`), and a refusal below 0.9 (LOOP NOT REPEATING);
  - PRIMING for unknown loops, with the reasons shown;
  - Re-prime (6.6.4, 7.4).
- **Files:** `CorridorEngine.*` (loop parts), tests.
- **Commands:** `cmd /c tools\test.cmd dev core`.
- **Automated checks:**
  - 13.3 "Loop slip": an ideal periodic input stays below -90 dB against the reference;
  - with whole-sample events, the tuned jump beats a fixed jump by at least 10 dB;
  - non-repeating input is refused;
  - splices fall 96 s apart at 15/14 for 4 bars.
- **Done when** green.

### T3.03 Lookahead, BANK and pre-roll

- **Lane** A. **Depends on** T3.02.
- **Goal:**
  - `LA` applied at stop (PENDING otherwise);
  - the report switch (latency `66 + LA`, with the reader at `d0` while stopped when it is on);
  - silence for `LA` after starts and seeks, and the BANK state with the sag;
  - the offline rule: `d0 = L_D` while the lookahead is not reported, `d0 = L_D + LA` while it is, because FL trims exactly the reported latency from the export's head (6.6.1, M5). `CorridorEngine::computeRestLag()` still rests at `L_D` in every offline render;
  - the automatic pre-roll `(Lambda + 1 beat)(1 - 1/r) + 20 ms` at a start at the remembered loop's start, or for a typed loop;
  - the data for fader-reachability shading (6.6.2, 6.6.3, 6.6.4).
- **Files:** `CorridorEngine.*`, tests.
- **Commands:** `cmd /c tools\test.cmd dev core` and `cmd /c tools\test.cmd dev fakehost-deck` (scenarios 4, 6).
- **Automated checks:**
  - bank lifetime equals `LA / (r - 1)` minus the sag within one sample;
  - PRE-ROLL of 0.51 / 0.96 / 0.89 / 1.72 s, then LOOP with no STARVED;
  - an offline render ignores an unreported `LA` and keeps a reported one as delay;
  - a reported `LA` keeps a bus aligned while stopped.
- **Done when** green.

### T3.04 Gestures

- **Lane** A. **Depends on** T3.01. **Parallel with** T3.02.
- **Goal:** `GesturePlan` (6.7):
  - Stop and Start with a head start of `r * T / 2`;
  - Dip with a 2x catch-up lasting `(1 - x)` of its length;
  - Bend;
  - Return on the next beat or bar as heard, behind the normalised crossfade;
  - latched trigger edges;
  - offline planning from the offline `d0` of 6.6.1: `L_D`, or `L_D + LA` while the lookahead is reported (M5).
  
  The parameters `stop`, `dip`, `bend` and `return` are wired in the Deck processor.
- **Files:** `GesturePlan.*`, `plugins\deck\Processor.*`, tests.
- **Commands:** `cmd /c tools\test.cmd dev core` and `cmd /c tools\test.cmd dev fakehost-deck` (scenarios 7, 8).
- **Automated checks:**
  - landings exact with enough bank;
  - `r * T / 2` late with none, then a bar-quantised return;
  - the dip returns exactly;
  - a 1-sample trigger pulse is not lost.
- **Done when** green.

### T3.05 Export print (sidecar) and render notes

- **Lane** B. **Depends on** T1.08, T1.09, T3.01. **Parallel with** T3.06.
- **Goal** (6.8.3, 6.8.4):
  - **The capture.** Arming; the conditions; the capture FIFO with offline back-pressure; streaming into the print writer.
  - **End and length.** The end rules: offline only on mode exit, re-prepare, reset or destruction; a provisional finalise after 2 s idle, reopened and extended if the render resumes. The length check against the tag table's PPQ span, giving PRINT INCOMPLETE and a notification.
  - **Head trim and names.** Head trim (6.8.3 step 5) from the last input presentation latency received before the first offline block, never the output value (the device's latency) (M7); else from the first offline block that is playing and whose PPQ reaches the render's start within a small tolerance (M20); otherwise none, with a note. The project-name field (6.8.5), prefilled while empty from FL's main window title, read on the message thread at a file print as well as at render start, and never during a project load (construction, `setState`, the first prepare); the name is the text before " - FL Studio", without ".flp", and "FL Studio 2026" or "Rendering: ..." mean no name (M28). The file-print prefill belongs here too, although file prints shipped in MS1: MS1 item 7 printed to "untitled". Renders under 10 s skipped.
  - **Speed-moved note** at the start value.
  - **EFFECT role.** As heard; tail equal to the ring capacity at activation, for other hosts; backlog and starve notes. FL 26.2 does not read the tail (M6), so an EFFECT-role export with "Leave remainder" must confirm that the backlog reaches FL's file (M27): MS3 manual checklist, item 10.
  - **Browse at the last folder used.** There is no "Print FL's last export": M27 found no record of FL's last export folder.
  - **Pre-fader line** in the Print panel.
- **Files:** `plugins\deck\PrintService.*`, `Processor.*`.
- **Commands:** `cmd /c tools\test.cmd dev fakehost-deck` (scenarios 10, 11, 12).
- **Automated checks:**
  - scenario 10 with all its variants;
  - scenario 11 (no flag);
  - scenario 12 (pause, length mismatch, destroy 10 ms after a render, destroy during a file print, module unload with the process kept alive for 10 s).
- **Done when** green.

### T3.06 Whole-file key analysis

- **Lane** A. **Depends on** T1.04, T1.08 (decoder). **Parallel with** T3.01 to T3.05.
- **Goal:**
  - `Analysis`: tuning (9.4, batch form), chroma, Faraldo and Krumhansl profiles, top two with a margin (9.3);
  - run on a worker for dropped files and for a copy of export-capture frames, never slowing the print writer;
  - the detected key into print names and tiles;
  - the tempo helpers for dropped files: metadata, a file-name token, the exact-loop rule, `/2` and `x2` (9.6, items 1 to 4).
- **Files:** `Analysis.*`, `plugins\deck\AnalysisService.*`, tests on synthetic audio, `tools\rekordbox-compare.py` (read-only: it reads keys from the user's rekordbox collection export or `master.db` through a read-only path, analyses the matching files, and reports agreement; it never writes rekordbox data).
- **Commands:** `cmd /c tools\test.cmd dev core`.
- **Automated checks:**
  - tuning recovered within 1.5 c on synthetic tones at 0, +19 and +45 c;
  - keys correct on synthetic triad progressions in all 24 keys;
  - the exact-loop rule on trimmed loops.
- **Done when** green. The rekordbox comparison runs in MS5 (T5.02), with the user's permission.

### T3.07 Deck editor v2 and notifications

- **Lane** B. **Depends on** T3.02 to T3.05.
- **Goal:** the full 8.7 window:
  - the corridor meter with "hearing bar X, FL at Y", age and splice timer;
  - PRE-ROLL and PRIMING with causes, and the fader shading;
  - the badge rules;
  - hold-to-hear-live;
  - the TAPE output peak and monitor trim;
  - the lookahead and loop controls, and the gesture buttons;
  - the Print panel v2 (arming with the target, project, role, folder size);
  - the "speed automation not rendered" lines;
  - Windows notifications for RENDER INCOMPLETE and PRINT INCOMPLETE (8.8). With MS2 parked (2026-12-11), this task builds the notification window that T2.08 was to build first for the Host: `Shell_NotifyIcon` from a hidden message-only window the module owns, removed after display, in `plugins\common\Notifications.*` (MS1's stub only logs). RENDER INCOMPLETE is the Host's (6.5.5) and is parked with it; the Deck raises PRINT INCOMPLETE.
- **Files:** `plugins\deck\Editor.*`, `plugins\common\*`.
- **Commands:** `cmd /c tools\build.cmd dev SpoolDeck`.
- **Automated checks:**
  - view-model tests;
  - pluginval with GUI;
  - an editor open and close loop with no leaks.
- **Done when** green and a screenshot in FL matches 8.7.

### T3.08 Deck verification in the fake host

- **Lane** D. **Depends on** T3.02 to T3.07.
- **Goal.** All Deck scenarios 1 to 18 of 13.4, green under both fake-host names; pluginval and validator on the Deck.
- **Commands:**
  - `cmd /c tools\test.cmd dev fakehost-deck`;
  - `cmd /c tools\test.cmd dev pluginval`;
  - `cmd /c tools\test.cmd dev validator`;
  - `powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Preset dev -Plugin Deck -WithGui`.
- **Done when** green.

### T3.09 FL print checks and acceptance

- **Lanes** D and E, with the user. **Depends on** T3.08, and T1.13 (`tools\fl-render.ps1`). It depended on T2.11 for the FL render harness; T2.11 is parked with MS2 (2026-12-11), so this task builds the harness, without the Host's projects (`equiv_*.flp`, `coldstart.flp`) and fixtures (`TestSynth`, `SlowLoadSynth`).
- **Goal.** The 13.5 rows "Print, neutral Master", "Print, Master fader automated" and "No render notification", plus the MS3 checklist.
- **Test projects:** `tests\fl\print_neutral.flp` (audio clips, the Deck (dev) last on the Master, armed, MASTER role, +119.44 c), `print_fade.flp` (the same with a Master fader fade-out) and `print_nonotify.flp` (the Deck's wrapper option off).
- **The harness** (moved from T2.11). Writing the script and its thresholds needs nothing from MS3, so lane D can start them beside T3.01 to T3.07.
  1. Build each test project once with desktop control, from scratch.
  2. Render each with `tools\fl-render.ps1` while FL is closed. Ask the user first.
  3. Compare with `spool_wavtool compare --lowpass 18000 --align subsample`: the sidecar against FL's file resampled at the same speed with our reader.
- **Files:** the test projects, `tests\fl\expect.json` (thresholds) and `tools\fl-checks.ps1`, with the `ms3` set only.
- **Commands:** `powershell -NoProfile -ExecutionPolicy Bypass -File tools\fl-checks.ps1 -Set ms3`, with FL closed and the user asked first.
- **Done when:**
  - neutral: the sidecar matches the resample of FL's file below 18 kHz, head aligned;
  - fade: it differs exactly in the fade, and the pre-fader line is shown;
  - no-notify: the log names the detector and FL's file follows 6.8.4;
  - the checklist passes.

### T3.10 MS3 release

As T1.14, with version 0.2.0. (0.2.0 was planned for MS2; with MS2 parked on 2026-12-11, MS3 takes the next minor version.)

### MS3 manual checklist

FL Studio 2026:

1. **A faster loop.** With the Deck on the Master in TAPE at RESULT 150 and the project at 140, loop bars 33 to 36 on the Playlist and press play.
   - The first play shows PRIMING, with "loop not yet known".
   - Stop and play again from the loop start: PRE-ROLL 0.51 s, then 150 from the first note.
   - The age and "hearing bar" are shown, and the first splice comes about 96 s in without an audible click.
2. **An edit.** Tweak an insert effect: heard within one loop. Hold "hear live": the live signal, then back.
3. **Pattern mode.** Switch patterns while playing: PRIMING with the cause "pattern changed".
4. **Lookahead.** Without a loop, set 2 s: silence of 2 s at each start, then 28 s of 150 at 140 -> 150, then the glide to 1.00x and STARVED.
5. **A bus.** On a bus with placement "track" and 0.25 s of lookahead reported, a tape start lands on the bar. On the Master, Stop and Start, Dip and Return behave as 6.7.
6. **The export print.** Arm the print and export.
   - FL's file is the original.
   - The print is `<project> <date> [140-150bpm +119c ...]` in the project's print folder, at the length and format chosen.
   - A short bounce is skipped with a note.
7. **A fader fade.** Automate a fade-out on the Master fader and export: the Print panel's pre-fader line is shown. Dropping FL's file gives the exact print.
8. **Speed automation.** Automate the Deck's speed in MASTER role and export: the "not rendered" note appears, and FL's file is the original.
9. **Key.** A dropped file shows its detected key with a confidence, and the key appears in the print's name.
10. **EFFECT role.** With the Deck in EFFECT role, TAPE at RESULT 140 and the project at 150, export with "Leave remainder": FL's file runs on past the song's end until the slowed backlog has played out. FL 26.2 never asks for the tail (M6), so this is what keeps the backlog (M27).

Live 12.1 (smoke): TAPE with a typed 4-bar loop in Session view. A wrong typed length shows LOOP NOT REPEATING.

---

## 6. MS4: the whole-project route

**Open (2026-12-11): MS4 depends on the Host, which is parked with MS2 (section 4).** The user answered "yeah" to MS4, but route R5 needs Hosts so that synth parts follow FL's tempo as tape. T4.01 (Link) is Deck-to-Host; T4.03 (Adopt), T4.04 (key from notes), T4.05 (the JUCE patch, part 2), T4.06 (the embedded editor) and T4.07 (FX slots) are Host features; T4.08's synth project is built on three Hosts. Only T4.02 (`spool-audit`) needs no Host. The user has been asked whether to drop MS4 too, with no answer yet, so MS4 is neither scheduled nor removed, and the text below is unchanged.

**What the user can do at the end.**

- Make FL's tempo the tape speed for a whole beat (route R5), guided step by step.
- Have `spool-audit` check a saved project for what a plugin cannot see.
- Bring an existing Serum channel into a Host by dropping its FL preset.
- Read the key of a part from its notes.
- Right-click hosted knobs for FL's own menu items.
- Use FX slots inside the Host, if decision D2 asks for them.

### T4.01 Link and the R5 checklist

- **Lane** B. **Depends on** T2.05, T1.09. **Parallel with** T4.02 to T4.05.
- **Goal** (6.9):
  - the shared block `Local\Spool.Link.<pid>` with a sequence lock, roster and heartbeats;
  - stamps that change only on user edits;
  - the newest stamp wins at load;
  - "LINK unavailable (bridged)";
  - the Deck's THRU panel with "FL is at the new tempo": the roster and the ordered checklist of 6.9;
  - the rewritten instruction lines (no Main pitch: M11 found that it resamples Resample-mode clips).
- **Files:** `plugins\common\LinkBlock.*`, both editors.
- **Commands:** `cmd /c tools\test.cmd dev fakehost-host` and `cmd /c tools\test.cmd dev fakehost-deck`, with new scenarios `link.*`: two Hosts and a Deck in one fake-host process; edits propagate; stamps survive save and load without changing.
- **Done when** green.

### T4.02 The `spool-audit` tool

- **Lane** F. **Depends on** test projects only. **Parallel with** everything in MS4.
- **Goal.** `tools\spool_audit\spool_audit.py` (Python 3.12, standard library only, read-only). It reads a saved `.flp` and lists:
  - audio-clip channels not in Resample mode, or with TIME not locked;
  - channels opted into Main pitch;
  - generators that are not wrapped in Spool Host;
  - each Spool Host's lock state and source tempo, read from its state chunk;
  - each Spool Deck's settings.
  
  The FL 26 event layouts are documented in the user's own FL tools (read it as a reference only; copy no code without the user's say-so). It refuses to write anything.
- **Files:** `tools\spool_audit\`, `tests\fl\audit_*.flp` (hand-made with desktop control: one clean R5 project, one with each kind of mistake), `tools\spool_audit\test_audit.py`.
- **Commands:** `python -I tools\spool_audit\test_audit.py` and `python -I tools\spool_audit\spool_audit.py tests\fl\audit_mistakes.flp`.
- **Done when:** every planted mistake is reported; the clean project reports none; the tool runs in under 2 s on the user's largest recent project (read-only).

### T4.03 Adopt from FL presets

- **Lane** C. **Depends on** T2.07. (Its other dependency, M12 from T1.13, is met: FL's Replace re-targeted no automation.) **Parallel with** T4.01.
- **Goal** (6.5.11). Drop an FL channel preset (`.fst`) of a VST3 instrument on an empty Host. The Host:
  1. parses the VST3 identity and the component and controller state;
  2. loads that plugin;
  3. applies the state through the raw component and controller.
  
  Adopt keeps its own slot order: FL re-targets no automation on Replace (M12), so there is nothing to lay out for existing clips.
- **Files:** `plugins\host\FstImport.*`, tests with `.fst` files saved from FL for `TestSynth` and Serum 2.
- **Commands:** `cmd /c tools\test.cmd dev fakehost-host` (scenario `adopt.*`).
- **Done when** a `TestSynth` channel preset round-trips exactly (rendered output null below -120 dB at offset 0 after alignment by `L_H`). A Serum 2 channel preset adopted in FL shows every hosted parameter value equal to the native channel's, and sounds the same by ear. Serum's random phases rule out a null test there.

### T4.04 Key from MIDI and KEY snap

- **Lane** A. **Depends on** T2.05.
- **Goal:** the MIDI pitch-class histogram with a 60 s half-life and Reset (9.5); KEY snap (8.5); "(from notes, 91 %)" in the KEY line.
- **Commands:** `cmd /c tools\test.cmd dev core`.
- **Done when** synthetic parts in all 24 keys are detected, a two-note stab is reported with a low confidence, and KEY snap lands exactly on the key.

### T4.05 The JUCE patch, part 2

- **Lane** C. **Depends on** T2.03.
- **Goal:**
  - **Context menu.** Answer the hosted plugin's `IComponentHandler3::createContextMenu` by mapping its parameter to a slot (assigning one if needed) and returning the outer host's menu for that slot (m7).
  - **Flush flag.** Only if M18 later shows it is needed, a flush flag (m11).
  - **Bulk notices.** Only if M23 showed undo floods or Live write-back, the controller resync with one `kParamValuesChanged` (6.5.4).
- **Commands:** as T2.03, plus `cmd /c tools\test.cmd dev fakehost-host`.
- **Done when** right-clicking a Serum knob inside the Host in FL shows FL's items, and they act on the right slot.

### T4.06 Embedded editor by default

- **Lane** C. **Depends on** T2.12 (M9).
- **Goal.** Make embedded the default for every hosted plugin that passed M9, with the one-line strip option for the 1440-pixel display, and the choice remembered per plugin.
- **Done when** Serum 2, Nexus and Spire open embedded by default in FL, with no focus or scaling problems.

### T4.07 FX slots (only if decision D2 is "with insert effects")

- **Lane** C. **Depends on** T2.04, T2.05.
- **Goal** (6.5.10):
  - up to four hosted VST3 effects after the instrument, in source time, sharing the lifecycle and gate;
  - `H` summed and mapped;
  - the latency shown with a suggestion to raise the floor for a lookahead plugin;
  - their parameters in the same slots.
- **Commands:** `cmd /c tools\test.cmd dev fakehost-host` (scenarios `fx.*`, including `H = 2048` at floors 0.5 and 0.75).
- **Done when** a hosted reverb's tail scales by `1 / r`, timing stays at `L_H` for every ratio at or above the floor, and FL's PDC compensates the larger latency.

### T4.08 Acceptance of route R5

- **Lanes** E and B, with the user. **Depends on** T4.01, T4.02, and T4.03 if available.
- **Projects:**
  - `tests\fl\r5_synth.flp`: three Hosts with Serum 2, Nexus and Spire, linked; two Resample clips; one Sampler drum channel; a reverb on a bus.
  - `tests\fl\r5_audio.flp`: audio clips and Samplers only.
- **Steps:**
  1. Follow the Deck's checklist at the original tempo.
  2. Run `spool-audit`: it must report nothing.
  3. Change the tempo 140 -> 150 and play.
- **Done when:**
  - every wrapped synth, clip and Sampler hit is varispeeded in step with the playhead (checked by ear, and by exporting at 150 and comparing a wrapped part with a print of the 140 export);
  - the audit reports the planted mistakes in a copy with errors;
  - the instruction lines are correct.

### T4.09 MS4 release

As T1.14, with version 0.4.0.

### MS4 manual checklist

FL Studio 2026:

1. **A synth project.** Link three Hosts; the Deck's roster lists them.
   - Following the checklist and changing FL's tempo varispeeds the beat in step.
   - The Deck's line says mixer effects are not scaled.
2. **An audio-only project.** The same with no Host; `spool-audit` confirms the setup.
3. **Adopt.** Adopt an existing Serum channel by dropping its FL preset: the patch is identical; the automation is intact, or re-pointed as the window says.
4. **Keys and menus.** Key from notes on a chord part. FL's right-click menu on a hosted knob creates an automation clip for the right slot.
5. **FX slots** (if built). A reverb and a delay inside the Host scale with the tape; FL compensates the latency.

Live 12.1 (smoke only):

- Two linked Hosts on two MIDI tracks share the source tempo, and a Deck on Main lists them.
- A tempo change in Live varispeeds both.
- Full Live acceptance waits for MS5.

---

## 7. MS5: Live and refinements

### T5.01 Live 12.1 verification (the installed Live; decision D3)

- **Lanes** E and B, with the user (C while the Host was planned; it is parked with MS2).
- **Live 12.1 (decision D3, 2026-12-11).** The user: "i dont think version number matters here". So this runs on the installed Live 12.1, with no update first. Plug-in fixes landed between 12.1 and 12.4 (R-host 9), so a later Live update may change these results.
- **Goal:** M18, the Live half of M23, the Live loop brace of M4, M1 in Live, and M16 in Live, then the Live checklist below. Fix what fails. Add the patch's flush flag only if M18 shows flushes with samples and no buses.
- **Parked with MS2 (2026-12-11):** the Live half of M23 and M18's MPE pass-through, which are the Host's, and item 1 of the checklist. The JUCE patch is T2.03's and is parked too, so a flush flag would be the patch's first change.
- **Commands:** as T2.12, but for the Deck: `cmd /c tools\build.cmd dev SpoolDeck`, `cmd /c tools\test.cmd dev fakehost-deck`, then `powershell -NoProfile -ExecutionPolicy Bypass -File tools\install.ps1 -Identity dev -Preset dev` with Live closed, because the installer refuses while Live has the DLL loaded. `tests\live\*.als` are made by hand.
- **Done when** the checklist passes and `docs\measurements\live-12.1.md` is written.

### T5.02 Streaming key detection and the rekordbox comparison

- **Lane** A.
- **Goal:**
  - the streaming analysis of the Deck's input (9.3 streaming form, 9.4 normalised, 9.7 hysteresis), shown as provisional until about 30 s have been heard;
  - with the user's permission, `tools\rekordbox-compare.py` on 50 to 100 tracks of the user's library (read-only), reporting agreement with rekordbox's keys, exact and within one fifth or relative.
- **Done when** synthetic tests pass and the comparison report is written to `docs\measurements\key-vs-rekordbox.md`. The "provisional" mark is removed from file analysis only if agreement is at least 60 % exact.

### T5.03 Tempo helpers and detector

- **Lane** A.
- **Goal:** the optional detector of 9.6 (onset flux, autocorrelation with harmonic summing, a hard range selector, a grid fit, an integer offer), used only as a suggestion for dropped files.
- **Done when** synthetic drum loops at 70 to 180 BPM are found within 0.05 BPM inside the selected range.

### T5.04 Crash guard around hosted calls

- **Parked (2026-12-11) with MS2.** It guards only calls into a hosted plugin, and there is no Host. The task is kept for the record.
- **Lane** C.
- **Goal:** a structured-exception guard (`__try` / `__except`) around every call into the hosted plugin. On an access violation:
  - the instance is abandoned without further calls;
  - the output fades;
  - CRASHED is shown, with "save and restart FL";
  - a crash marker is left for that identity.
- **Commands:** `cmd /c tools\test.cmd dev fakehost-host` (scenario `crash.guard` with `CrashSynth` in `process`).
- **Done when** the fake host survives `CrashSynth` crashing in `process`, `setState` and the editor, and FL survives it in a test project.

### T5.05 Release 1.0

As T1.14, with version 1.0.0, after the Live checklist (on Live 12.1, decision D3) and a final full run of every label. While MS2 is parked, 1.0.0 is the Deck's alone.

### MS5 manual checklist

Live 12.1, the installed version (decision D3):

1. **The Host** on a MIDI track with Serum 2 (parked with MS2, 2026-12-11):
   - notes and MPE pass-through;
   - slot automation;
   - save and reopen with Live's read-back: nothing jumps;
   - freeze, and export.
2. **The Deck** on Main:
   - THRU;
   - TAPE with a typed loop length in Session view;
   - the Live loop brace in Arrangement;
   - a print from a dropped export;
   - drag a print to the Arrangement (M16).

FL Studio 2026: the streaming key on the master converges within about 30 s on a known track.

---

## 8. E1: the Clock experiment (only with the user's consent, decision D1)

**Parked (2026-12-11), decision D1.** The user: "maybe not idk lets park this idea temporarilyt". E1 is not started and may come back later; its tasks are kept below for that.

| Task | Goal | Done when |
|---|---|---|
| T6.01 | Console ASIO test host and the shim wrapping the Focusrite USB ASIO driver (13.8 step 1). Built in `experiments\clock\`, never linked into the plugins. The driver is registered under `HKLM\SOFTWARE\ASIO`, which needs one elevated step **that the user performs** | Bit-transparent at 1.0; FIFO statistics at fixed and moving ratios; one hour without a dropout |
| T6.02 | FL on an empty project through the shim on the Focusrite driver (step 2) | The questions of 13.8 step 2 answered in `docs\measurements\clock.md` |
| T6.03 | The user's Voicemeeter chain, only with the user's go-ahead, after they export Voicemeeter's settings and note FL's mixer routing (step 3) | The go or no-go rule of 13.8 applied and written down; the uninstall script tested |

---

## 9. Traceability: the asks, the design and the tasks

| Ask | What answers it | DESIGN sections | Tasks that build it | How it is verified |
|---|---|---|---|---|
| **A1** Follow the DAW's BPM | Host TEMPO lock `r = Bh / Bs * 2^(offset/1200)`; tempo knots; Deck result BPM and "FL is at" | 2.1, 6.2, 6.4.3, 6.4.4, 7.3, 8.1 | T1.06, T1.10, T2.01, T2.05, T2.08 | 13.3 ratio pipeline; Host scenarios d and e; MS2 checklist item 2 |
| **A2** Manual BPM (none from the host; the source differs) | MANUAL host tempo; Host SOURCE; Deck SOURCE in TAPE and ORIGINAL with FL at the new tempo; FL's TIME menu for clips with Spool's numbers | 2.1, 6.2, 8.1, 8.8, 10.3 | T1.10, T2.05, T2.08 | Host scenario d (no tempo); Deck scenario 15; MS1 checklist item 2 |
| **A3** Capture buffer, "as it's going" | The Deck's ring and corridor: slower with a lag; faster from a bank or on a loop with pre-roll; tape moves | 4.1, 4.2, 6.6, 6.7 | T1.07, T3.01 to T3.04 | Deck scenarios 3 to 8 and 18; MS1 item 3; MS3 items 1 to 5 |
| **A4** Faster as well as slower | Hosted generation in tape time; print; loop slip with pre-roll; lookahead; R5; E1. The one impossible case is stated and shown (STARVED, shading) | 2.3, 4.1 to 4.5, 6.4, 6.6.3, 6.6.4, 6.8 | T1.07, T1.08, T2.01, T2.05, T3.02, T3.03, T4.01, E1 | Host scenarios a, b and e; Deck scenarios 4 to 6 and 13; MS1 item 4; MS2 item 2; MS3 items 1 and 4 |
| **A5** Percent, cents, semitones, Hz | One cents value per plugin with a taper; every unit a view; CDJ ranges 6, 8, 10, 16, WIDE, custom | 6.14, 8.1 to 8.5 | T1.04, T1.09, T1.10, T2.08 | 13.3 units and taper; view-model tests; MS1 items 2 and 9 |
| **A6** Key detection, "etc." | Resulting key, cents, Camelot, A4 by arithmetic from a typed key; detection from files and exports (MS3), from notes (MS4), from the stream (MS5) | 9 | T1.04, T1.10, T3.06, T4.04, T5.02 | 13.3 key maths; analysis tests; MS3 item 9; the rekordbox comparison |
| **A7** A better architecture | Generation in tape time for parts, a buffer for existing audio, a file for the master, FL's tempo where every source can follow it | 1.4, 5, 6.1 | All | The milestones' gates |
| **A8** FL Resample as a plugin, no re-render: **synth parts** | Spool Host. Parked (2026-12-11) with MS2 (section 4) | 2.2, 4.3, 6.4, 6.5 | T2.01 to T2.13, T4.03, T4.07 | Host scenarios a to p; the equivalence render (T2.11); MS2 checklist |
| **A8**: **the full master** | R1 print (file and sidecar); R2 to R4 TAPE; R5 FL's tempo with Hosts, Resample clips and pitched Samplers; R6 approximation with the user's shifter (numbers only); R7 Clock | 2.2, 4.1 to 4.5, 6.6 to 6.10, 7.7 | T1.07 to T1.10, T3.01 to T3.09, T4.01, T4.02, T4.08, E1 | Deck scenarios 1 to 18; FL print checks (T3.09); MS1, MS3 and MS4 checklists |

Parked (2026-12-11): the T2.xx tasks, Host scenarios and MS2 checklist items named in the other rows are parked with MS2, and E1 with decision D1. The T4.xx tasks that need the Host wait for the user's answer on MS4 (section 6).

---

## 10. Measurement schedule

Each measurement of DESIGN Appendix B is taken by one task, and its result goes into `docs\measurements\`.

| Task | Measurements |
|---|---|
| T1.13 (FL session 1, probe) | M1 (FL), M2, M3, M4 (FL), M5, M6, M7, M11, M12, M15, M16 (WAV), M17, M20, M21, M25, M26, M27, M28 |
| T2.10 (matrix) | M22. Parked (2026-12-11) with MS2 |
| T2.12 (FL sessions with the Host) | M8, M9, M10, M13, M14, M16 (`.vst3`, `.vstpreset`), M23 (FL), M24. Parked (2026-12-11) with MS2 |
| T5.01 (Live 12.1, decision D3) | M1 (Live), M4 (Live loop brace), M16 (Live), M18, M23 (Live). M23 (Live) is the Host's: parked with MS2 (2026-12-11) |

M19 is dropped with the Direct engine.

---

## 11. Decisions still open, and what each changes in this plan

**Answered on 2026-12-11.** D1 to D3 are no longer open. The first table keeps the options as they were planned; the second records the user's answers in their own words, with the milestone answers given at the same time, and what each changes in this plan. One question is still open: whether to drop MS4 (asked 2026-12-11).

| Decision (DESIGN 15) | If yes | If no | Default until answered |
|---|---|---|---|
| D1. A driver for the live sped-up master (E1) | E1 runs in parallel from MS1, on the plain Focusrite driver first | E1 is never started | Not started |
| D2. Synth parts rendered with their insert effects today | T4.07 FX slots are built in MS4 | T4.07 waits for a request | Deferred |
| D3. When to check Live (needs the user's update to 12.4) | Earlier: T5.01 moves to after MS2. As planned: MS5 | Not at all: T5.01 dropped; Live stays smoke-only | As planned (MS5) |

| Question | The user's answer (2026-12-11) | What it changes in this plan |
|---|---|---|
| D1. A driver for the live sped-up master (E1) | "maybe not idk lets park this idea temporarilyt" | E1 is parked: not started, and it may come back later (section 8). Nothing waits for it |
| D2. Synth parts rendered with their insert effects today | "i tend to do full exports of everything to slow down temporarily, so practically everythign is post effects" | The user's real workflow is full-mix exports, with effects, slowed down afterwards, and the Deck's Print covers it. T4.07 (FX slots) is moot while there is no Host |
| D3. When to check Live | "i dont think version number matters here" | Live checks run on the installed Live 12.1 (Ableton Live 12 Suite 12.1), with no update to 12.4 first: T5.01 stays in MS5, on 12.1 (sections 2.4 and 7). Plug-in fixes landed between 12.1 and 12.4 (R-host 9), so a later Live update may change the results |
| MS2 (the Host) | "i think this is good where its at i dont think it needs to host individual items" | MS2 is parked: not built now, and section 4 is kept for the record. MS3 follows MS1. T2.11's FL render harness, without the Host's projects, is now part of T3.09. T5.04 is parked with MS2 |
| MS3 (the live master) | "right" | MS3 is the next milestone, after MS1 |
| MS4 (the whole-project route) | "yeah" | Open, asked 2026-12-11: MS4 is built on the Host (every task but T4.02, `spool-audit`), so the user has been asked whether to drop it too. Until then it is neither scheduled nor removed (section 6) |
| MS5 (Live and refinements) | "okay" | Kept. It starts after MS3, and after MS4 if MS4 is kept. T5.01 runs on Live 12.1 (D3); T5.04 is parked with MS2 |

---

## 12. Schedule risks and how the plan absorbs them

| Risk | Effect | Absorbed by |
|---|---|---|
| Parked (2026-12-11) with MS2. The JUCE patch does not apply or misbehaves | T2.04 stalls | 6.5.3's unpatched fallback (64-channel buffers, a logging listener) lets MS2 ship. The patch becomes a follow-up task |
| A user unticks FL's render notification (on by default in FL 26.2, M7) | Users could export TAPE output | MS1 already ships the three detectors and the standing warning |
| Parked (2026-12-11) with MS2. A synth fails inside the Host | That synth stays unwrapped | The matrix (T2.10) says which. Serum 2, Nexus and Spire are the acceptance set |
| The in-FL fix loop is slow (serial, needs the user) | MS2 slips. With MS2 parked (2026-12-11): MS3's FL checks (T3.09) and MS5's Live checks (T5.01) | Fake-host coverage first (T2.09; for the Deck, T3.08). FL sessions are batched, and each fix is checked headless before the next FL session |
| Measurements contradict an assumption | A default changes | DESIGN states the behaviour for either outcome. Only defaults and texts change |
| The user is unavailable for FL sessions | E-lane tasks wait | Lanes A to D and F continue. MS1's Deck can be validated headless up to its checklist |
