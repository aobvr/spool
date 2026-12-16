<p align="center">
  <img src="docs/img/banner.svg" width="100%" alt="spool. A VST3 effect that treats audio like tape. Speed and pitch move together.">
</p>

<h3 align="center">Varispeed for the finished mix, live. No re-render.</h3>

<p align="center">
  Spool Deck plays whatever reaches it slower or faster, pitch following, like a record on a deck with Master Tempo off.<br>
  Put it on the master, choose a tempo, and the whole mix moves, effects and tails included. On export it writes the tape version too.
</p>

<p align="center">
  <a href="../../releases/download/v0.2.0/Spool-0.2.0-Windows-Setup.exe"><img src="https://img.shields.io/badge/Download-Windows%20x64-ECECEA?style=for-the-badge&labelColor=161B1E" height="34" alt="Download Spool 0.2.0 for Windows x64"></a>
  &nbsp;
  <a href="../../releases/download/v0.2.0/Spool-0.2.0-macOS.dmg"><img src="https://img.shields.io/badge/Download-macOS%20Intel-ECECEA?style=for-the-badge&labelColor=161B1E" height="34" alt="Download Spool 0.2.0 for macOS on Intel"></a>
</p>

<p align="center">
  <sub>Version 0.2.0, a VST3 effect for Windows x64 and Intel Macs. Tested in FL Studio 26.2 and smoke-tested in Ableton Live 12.1. See the <a href="#install">install notes</a> or <a href="../../releases">every release</a>.</sub>
</p>

<p align="center">
  <img src="docs/img/deck-demo.gif" width="100%" alt="The Spool Deck window, moving: THRU at 140 BPM, then TAPE. The result glides to 150.000 BPM, then STEP moves it a semitone at a time up to +3 st and down to -2 st while the key reading follows, from A min to C min and down to G min, and it glides back to THRU.">
</p>
<p align="center"><sub>Drawn frame by frame by the plugin's own window code, not a screen recording (<a href="#how-the-pictures-are-made">how</a>).</sub></p>

## Why

Changing a finished song's tempo the tape way usually means bouncing it, resampling the bounce and listening again, every time the number changes. Spool does it on the insert, while the song plays. Try 150 instead of 140, hear it, step it down a semitone, hear that, and render only when it is right. The same export can write the tape version for you.

<table>
  <tr>
    <td width="62%"><img src="docs/img/feature-speed.png" width="100%" alt="The Speed tab's readings: 140.000 to 150.000 BPM, +7.143 %, +1.194 st, +119.44 c, 1.071429 x, and the key A min (8A) becoming Bb min (3A) +19.4 c."></td>
    <td><b>Speed and pitch, together.</b> Type the tempo you want, or any other unit, and see the same speed in all of them: percent, semitones, cents, the ratio, and the key the song lands in.</td>
  </tr>
  <tr></tr>
  <tr>
    <td width="62%"><img src="docs/img/feature-step.png" width="100%" alt="The STEP row on the semitone grid at +3.000 st: A min (8A) becomes C min (5A) exactly."></td>
    <td><b>Step it.</b> STEP moves the speed by 1 %, by a semitone or to the next key, with its - and + buttons or the mouse wheel. Shift steps finely.</td>
  </tr>
  <tr></tr>
  <tr>
    <td width="62%"><img src="docs/img/feature-print.png" width="100%" alt="The Print tab: PRINT ON EXPORT armed at 150.000 BPM, the drop zone for a file, and the export print listed with its length and peak, ready to drag out."></td>
    <td><b>The file, from one export.</b> Arm PRINT ON EXPORT and the host's normal export also writes the varispeeded file, named with both tempos and the key. Or drop in any WAV, AIFF, FLAC or MP3.</td>
  </tr>
</table>

## What it does

- **Tape speed on the finished signal.** Spool resamples, so speed and pitch move together: the "Master Tempo off" sound of a DJ deck. Envelopes, tails, transients and formants scale with the speed, and so do mixer effects and FL's own generators. It is not a time-stretcher and has no key lock.
- **THRU**, the default, passes audio through unchanged, bit for bit, 66 samples late. The window is then a calculator. It shows what a speed would do to tempo, pitch and key.
- **TAPE** resamples the live stream while the host stays at the original tempo. Slower works at once and falls behind. Faster needs audio that has already arrived, so it needs a loop or a lookahead.
- **One number, every unit.** The speed is stored once, in cents. The BPM pair, percent, semitones, cents, the ratio and a Hz pair are views of it, and each can be typed. The key is typed once, and what it becomes is shown. 140 to 150 BPM is +7.143 %, +1.194 st, +119.44 c and 1.071429 x; A min (8A) becomes Bb min (3A) +19.4 c.
- **Gestures.** Stop ramps the tape to a halt and back. Dip plays slow for a bar, then catches up and lands exactly on the input. Bend nudges like a jog wheel. Return brings the tape back to rest on the next beat or bar. Each is an automatable parameter and renders into an export as heard.
- **The file.** With PRINT ON EXPORT armed, one normal export gives two files: the host's own at the original tempo and Spool's print at the new one. A WAV, AIFF, FLAC or MP3 loaded on the Print tab can be printed too. Prints are unity gain, never limited or normalised. A 24-bit print that would clip is turned down by the overshoot, which its name states, or written as 32-bit float instead.

The window is built so that no mode drifts, plays stale audio or exports the wrong file without saying so.

## The window

One fixed window, 720 x 430, with four tabs. The top bar and the footer are the same on every tab. Warnings show in the footer on every tab, in a muted red.

<table>
  <tr>
    <td width="60%"><img src="docs/img/deck-hero.png" width="100%" alt="Speed tab: 140.000 to 150.000 BPM, +7.143 %, +1.194 st, +119.44 c, A min (8A) to Bb min (3A) +19.4 c, the STEP row, the speed ruler and PRINT ON EXPORT armed, in TAPE on a 4-bar loop."></td>
    <td><b>Speed.</b> The two tempos, the same speed in every unit, the key and what it becomes, STEP and the ruler.</td>
  </tr>
  <tr></tr>
  <tr>
    <td width="60%"><img src="docs/img/deck-live.png" width="100%" alt="Live tab: the tape ruler with the read head 4.05 s behind the newest input on a 6.86 s loop, the bar being heard against the host's bar, then lookahead, loop, Re-prime, hold: hear live, Return and the gestures Stop, Dip, Bend and Return."></td>
    <td><b>Live.</b> What only matters while the tape plays: where the read head is, lookahead, loop, the gestures.</td>
  </tr>
  <tr></tr>
  <tr>
    <td width="60%"><img src="docs/img/deck-print.png" width="100%" alt="Print tab: PRINT ON EXPORT armed at 150.000 BPM, the drop zone for a WAV, AIFF, FLAC or MP3 with Browse and PRINT, and one export print listed with its length and peak and the buttons drag me, Show and Copy path."></td>
    <td><b>Print.</b> PRINT ON EXPORT, the drop zone for a file, and the prints as tiles to drag out.</td>
  </tr>
  <tr></tr>
  <tr>
    <td width="60%"><img src="docs/img/deck-settings.png" width="100%" alt="Settings tab: the set-once options as labelled rows in two columns, with the export role, the print format, the latency (66 samples, 1.38 ms) and the version."></td>
    <td><b>Settings.</b> The set-once options, with the export role, the print format and the latency.</td>
  </tr>
</table>

All four pictures show one state, TAPE on a 4-bar loop at 140 to 150 BPM. The file name on the Print picture is example text. A real name carries the key the print lands in, here Bbm 3A.

### How the pictures are made

Every picture of the window on this page, the moving one included, is drawn by the window's own code, offscreen, from states the tests write: none is a capture from a host. The still ones come from `plugins/deck/tests/tab_layout_test.cpp` at 150 %. The moving one is the hidden test case `demo` in the same file, a scripted session drawn 25 times a second. To make it again, build `spool_deck_tests` in a release tree, run it with the argument `"[.demo]"`, then run `python tools/demo-media.py <build>/snapshots/demo`, which writes the GIF, an MP4 and a poster frame into `docs/img` (ffmpeg needed).

## Install

Download the installer for your computer from the [Releases](../../releases) page and run it. It installs Spool Deck, and only that, into the standard VST3 folder, which FL Studio and Live search.

- **Windows** (x64): `Spool-0.2.0-Windows-Setup.exe`. The installer is not signed, so SmartScreen says "Windows protected your PC" the first time: choose **More info**, then **Run anyway**. It installs into `C:\Program Files\Common Files\VST3\Spool` and asks for permission only if that folder needs it. Spool then shows in Settings > Apps, where it can be uninstalled.
- **macOS** (13.3 or newer, Intel): open `Spool-0.2.0-macOS.dmg` and run **Install Spool**. The app is not notarised, so macOS refuses to open it the first time. Open System Settings > Privacy & Security, find the line about Install Spool near the bottom and choose **Open Anyway**. It installs into `~/Library/Audio/Plug-Ins/VST3/Spool` without a password. Open the installer again to remove Spool. Apple silicon Macs are not supported yet.

Then rescan. In FL Studio: Options > Manage plugins > Find installed plugins, then star Spool Deck; it is listed among the effects. In Live: rescan in the Plug-Ins settings.

The installer refuses while a host has Spool Deck loaded, and changes nothing then. It unpacks beside the old copy, checks every file against the build's SHA-256, and only then swaps them, so a scanner never meets a half-copied plugin. It never touches your settings or prints. To update, run a newer installer: a project saved with 0.1.0 opens with 0.2.0. `--silent` installs without the window, and `--silent --uninstall` removes; the exit code says what happened (0 done, 3 refused, 4 failed).

## Using it

1. Put Spool Deck in the last slot of the Master insert. It opens in THRU.
2. Leave the host at the original tempo and press **TAPE**. The plugin cannot set the host's tempo, so the footer says what it must be.
3. Set the speed: type the RESULT tempo, type any other unit, or move the ruler.
4. Play. Slower is heard at once. For faster, loop a section. The first pass of a new loop plays at 1.00x while the Deck records it. After that the speed-up runs for as long as the loop does. A loop the Deck has seen before starts after a short silent pre-roll instead, 0.51 s for 4 bars at 140 to 150.
5. Read the footer. It says TRUE VARISPEED only while varispeed is really heard. Otherwise it says what plays.

| The footer says | What is heard |
|---|---|
| `LOCKED` | Speed exactly 1: the input, delayed, bit for bit |
| `BEHIND` | Slower than 1. True varispeed; the lag grows and is shown |
| `HOLDING` | Speed back at 1 with a lag left from a slow-down: the input at 1.00x, late, until Return |
| `BANK` | Faster than 1, from banked audio. True varispeed; the time left is shown |
| `1.00x (STARVED)` | A speed-up was asked for and nothing is banked: the input at 1.00x |
| `PRE-ROLL` | Silence for a stated time, at the start of a known loop or while a lookahead fills |
| `1.00x (PRIMING)` | Faster than 1 on a loop not yet recorded in full: the input at 1.00x |
| `LOOP` | The loop is running faster. True varispeed; the age of the audio is shown |
| `STOPPED: 1.00x` | The transport is stopped: the delayed input at 1.00x |

A project saved in TAPE reopens in THRU with a resume button, so it does not come back pitching audio unseen. "reopen in TAPE" on the Settings tab changes that.

### Exporting

The Deck has two export roles, on the Settings tab.

- **MASTER**, the default. The held speed is left out of the render and gestures are in it. With FL's "Notify about rendering mode" on, its default, the host's own file is the complete song at its original tempo. Arm **PRINT ON EXPORT**, which never arms itself, and the same export also writes the tape version, named `<project> <yyyy-mm-dd hhmm> [140-150bpm +119c Bbm 3A].wav`, so the two files cannot be mistaken for each other. A render shorter than 10 s, such as a bounce of a clip or a pattern, is not printed, and a note says so.
- **EFFECT**, for a Deck used as an effect on a bus. The render gets what TAPE would play, speed and speed automation included, and no print is made. For a slow-down, set FL's export tail to "Leave remainder" so the slowed audio can play out after the last bar.

Until FL has announced one render since it was opened, TAPE with a speed shows a standing warning in red. It says to switch to THRU before exporting, or to check that "Notify about rendering mode" is still ticked. With that option off, up to 2 s of TAPE output can land at the start of FL's file. No print is made then, and a note says so.

The export print is taken at the Deck's insert slot, before the Master's fader, EQ and pan. Keep those neutral, or export first and load FL's file on the Print tab. That route is exact whatever the Master strip does. Prints go to `Documents\Spool\Prints\<project>` by default and never overwrite a file. The format, 24-bit or 32-bit float, and what to do with overs in a 24-bit print are asked once.

### Limits

- A lasting speed-up of audio that does not repeat is not possible on a live insert. The audio it would need has not been produced yet, and no plugin can make the host play its timeline faster. The Deck then plays 1.00x and says STARVED. A lookahead buys a head start. The output is silent for that long after a start, and 2 s then lasts 28 s at 140 to 150.
- TAPE does not stay in step with the host's playhead. A slow-down falls behind steadily, 4.0 s per minute at 150 to 140. The lag is shown. The stored audio that holds it, the ring, is 60 s long by default.
- A held speed on a track or bus drifts that track against the rest of the mix. Held speeds belong on the master. On a track, use the gestures.
- Ableton Live does not show the loops of launched clips to plugins. There the loop length is typed in bars, and the Deck checks it against the audio. On Live's Main track the Deck does not find out where it sits, so Placement on the Settings tab is set by hand. The window's texts still name FL.
- Measured on 2026-12-13: in a 96 kHz FL Studio project, a faster loop whose wrap lands inside an audio clip played at 1.00x for about four passes before the speed-up started. At 48 kHz it takes one pass.
- Not yet measured in a host: the Deck on a bus, whether a loop splice can be heard, and a file dropped from Explorer onto the window. Browse is the sure route for a file.

## How it works

<p align="center">
  <picture>
    <source media="(max-width: 600px)" srcset="docs/img/signal-path-narrow.svg">
    <img src="docs/img/signal-path.svg" width="100%" alt="How audio goes through the Deck. In TAPE: input, a ring that holds 60 s by default, a read head moved by SPEED, a 64-tap sinc resampler, output. With PRINT ON EXPORT the input also feeds the print: the exact file, 128-tap sinc, one constant ratio.">
  </picture>
</p>

In TAPE the incoming audio is written into a ring that holds the last 60 seconds by default. A read head follows behind and plays it back at the chosen speed.

- **Slower:** the read head falls further behind the newest input. **Faster:** it catches up, and can only go as far as what is already in the ring.
- **On a loop:** when the head is about to run out it steps back one loop length, at a quiet spot and behind a 20 ms crossfade. The music at both ends of the step is the same, so the speed-up carries on. If the two passes do not match, the Deck refuses the splice and says LOOP NOT REPEATING.
- **THRU** is not in the picture. There the input goes straight to the output.
- **The print** is a path of its own. The whole export, or a loaded file, is resampled at one constant ratio with a longer filter. The file is the right length whether the speed is slower or faster.

<details>
<summary>For engineers</summary>

**The reader.** One position-addressed, variable-cutoff, Kaiser-windowed sinc reader serves the live path and the print ([DESIGN 7.1](docs/DESIGN.md#71-the-reader)).

| | Live and offline render | Print |
|---|---|---|
| Taps at or below unity | 64 | 128 |
| Window | Kaiser, 100 dB | Kaiser, 120 dB |
| Residual at 48 kHz, ratio 150/140 | about -110 dB or better up to 20 kHz | about -136 dB or better; the worst listed at another ratio is -129.0 dB (20 kHz at 14/15) |

- The same 64-tap kernel runs live and in offline renders, so an export does not differ from what was heard.
- For speed-ups the cutoff scales with 1 / rate and is always on, so what would fold back is filtered out first. The aliases it leaves in the transition band are at -112 dB for 21 kHz content and -56 dB for 22 kHz content. A slow-down rolls off the top at about r * fs / 2, where r is the speed ratio and fs the sample rate: 22.4 kHz at 150 to 140 in a 48 kHz project.
- At a rate of exactly 1 and a whole-sample position a fast path copies the sample, so unity is bit-exact. The reported latency is 66 samples in THRU and in TAPE, 1.38 ms at 48 kHz, plus the lookahead if that is reported to the host.
- Positions are 64.64 fixed point and audio is 32-bit float.

**The ring and the blocks** ([DESIGN 6.6](docs/DESIGN.md#66-spool-deck-the-engine)).

- The ring is stereo float, one allocation with mirrored guard zones, 22 MiB at 60 s and 48 kHz. It is allocated on a worker thread the first time TAPE is chosen, so a Deck that stays in THRU costs no memory.
- Everything is decided per sample. FL Studio hands plugins blocks of varying length, down to one sample. For the same input and events the output does not depend on how the host cuts the blocks.
- The speed arrives once per block. Each value is a knot at its true time; the engine interpolates between knots and then applies a glide (5 to 2000 ms, 80 by default), so automation does not zipper on irregular blocks ([7.3](docs/DESIGN.md#73-ratio-smoothing)).
- The audio thread does not allocate, lock, log or touch files. The one stated exception: an offline render waits for room in the print FIFO rather than drop audio.

**Loop slip** ([DESIGN 6.6.4](docs/DESIGN.md#664-loop-slip)).

- A backward jump of the song position is a provisional loop. It is confirmed when the audio after the jump matches the audio one loop earlier, with a normalised correlation of at least 0.9 over 50 ms.
- Each splice goes in the quietest 20 ms window of the last beat before the wall. The jump is tuned within 2 samples either way to the best correlation c, and the crossfade gains follow ga^2 + gb^2 + 2 c ga gb = 1. Below c = 0.9 the splice is refused.
- The loop length is kept as an exact fractional number of samples (4 bars at 140 BPM and 48 kHz is 329,142.857), never as a wrap-to-wrap count.

**Host parameters.** Speed (cents, -2400 to +2400, with a taper that gives the range from -10 % to +10 % about half of an automation lane), Tape stop, Dip, Bend, Return and Bypass. Everything else is plugin state, so no automatable parameter can move another ([6.14](docs/DESIGN.md#614-parameters-and-stored-settings)).

**Measured** in FL Studio 26.2 and Live 12.1, at 48 kHz. The records are the [first](docs/measurements/ms1-checklist-fl-26.2.md) and [second](docs/measurements/ms3-checklist-fl-26.2.md) host checklists.

- With the Master strip neutral, the armed export print equalled FL's own file resampled at 140 to 150 by the Deck's print code, every sample. FL's own file was the untouched original.
- With a fade on the Master fader the export print differs inside the fade, as the window warns. The file print of FL's faded export matched, every sample.
- A faster 4-bar loop: PRIMING for one pass (6.86 s) on the first play; on the next play a PRE-ROLL of 0.510 s, then true varispeed from the first note; a splice every 96 s.
- A 2 s lookahead with no loop: 1.97 s of silence, then 28.0 s at 150 BPM from a 140 project, then STARVED.
- An EFFECT-role export of a slow-down with "Leave remainder" ran 4.72 s past the song's end and matched the slowed original to -113 dBr below 16 kHz.
- In Live 12.1, TAPE at 140 with Live at 150 fell behind 3.99 s per minute, and a file print was bit-identical to the FL print of the same file.

</details>

## Status

| Part | State on 2026-12-16 |
|---|---|
| Spool Deck 0.2.0: faster on a loop, pre-roll, lookahead, the gestures, PRINT ON EXPORT, key analysis of files, the four-tab window, stepping | Released on 2026-12-16, with installers for Windows and macOS |
| Spool Deck 0.1.0: the calculator, slow tape, Return, the file print | Released on 2026-12-11 |
| macOS, Intel | Builds and passes its tests; not yet tried in a host on a Mac |
| Ableton Live | Smoke-tested in Live 12.1; the full checklist is a later milestone |
| Spool Host, an instrument that would run a hosted synth in tape time | Parked, not built |
| Spool Clock, an experimental ASIO driver that would pace the whole DAW | Parked, not started |

"Spool" is a working name. Hosts list the plugin as "Spool Deck". VST3 only, for Windows x64 and Intel Macs. FL Studio 2025 is not tested. The installers are on the Releases page; the plugin can also be built from this repository.

## Build it

Needs:

- Windows, x64.
- Visual Studio 2022 Build Tools: the MSVC compiler, with the CMake and Ninja that come with it. `tools\env.cmd` calls `vcvars64.bat` at the Build Tools default path. Edit that one file for another edition or location.
- CMake 3.25 or newer, which the presets file needs. Last verified with MSVC 19.44, CMake 3.31.6 and Ninja 1.12.1.
- git, and a network connection for the first configure.

From a cmd prompt in the repository:

```cmd
tools\build.cmd dev
```

From PowerShell, put `cmd /c` in front.

- `tools\build.cmd <preset> [targets...]` sets up the compiler, then runs `cmake --preset` and `cmake --build --preset`.
- `dev` is RelWithDebInfo and builds the plugin "Spool Deck (dev)".
- `release` is Release and builds "Spool Deck".

A host sees the two as different plugins, so a test build never collides with projects that use the release.

The first configure clones the dependencies into `.deps\` at the commits pinned in `cmake\deps.cmake`: JUCE 9.0.7, Catch2 3.16.1, libsamplerate 0.2.2, and the VST3 SDK 3.8.1 for the test host and Steinberg's validator. Nothing is vendored and nothing is installed system-wide. Later configures do not look for updates.

The build copies nothing out of `build\`. To put the plugin where a host finds it, first as a dry run, then for real:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\install.ps1 -Identity dev -DryRun
powershell -NoProfile -ExecutionPolicy Bypass -File tools\install.ps1 -Identity dev
```

The release download is made from a release build: `tools\build.cmd release`, then `powershell -NoProfile -ExecutionPolicy Bypass -File tools\package-windows.ps1`, which writes `dist\Spool-<version>-Windows-Setup.exe`. The installer is its own component, `installer\` ([docs/design/installer.md](docs/design/installer.md)), and carries the Deck bundle of the same build.

By default the script installs into `C:\VST\VST3\Spool Dev`, or `C:\VST\VST3\Spool` for the release identity. That is not the standard VST3 folder. Where `C:\VST\VST3` does not exist the script refuses and changes nothing, and `-Destination <folder>` names a folder your host scans instead.

The script also refuses while FL Studio, Live or any other process has the installed plugin loaded. It copies under another name and then renames, so a scanner never meets a half-copied bundle. Then rescan in the host. In FL Studio: Options > Manage plugins > Find installed plugins.

### Build on macOS

The macOS port is new: it builds and passes its tests on an Intel Mac, but it has not been tried in FL Studio or Live on a Mac yet.

Needs:

- macOS 13.3 or newer to run it, Intel (x86_64). Apple silicon and universal builds come later. Verified on macOS 15.7.
- The Command Line Tools (`xcode-select --install`). Full Xcode is not needed. Verified with Apple clang 17 (Command Line Tools 16.4).
- git, curl and python3, which come with macOS and the Command Line Tools, and a network connection for the first fetch and configure.
- About 3 GB of free disk for the tools, `.deps/` and one dev build tree with its test output.

From Terminal in the repository:

```sh
tools/fetch-tools.sh
tools/build.sh dev
tools/test.sh dev
tools/install-macos.sh --dry-run
tools/install-macos.sh
```

- `tools/fetch-tools.sh` downloads CMake 3.31.6 and Ninja 1.12.1 into `~/.local/spool-tools`, and pluginval into `.tools/pluginval-macos`. It keeps each download only if its size and SHA-256 match `tools/tools-macos.lock`. No Homebrew, no sudo, nothing system-wide.
- `tools/build.sh <preset> [targets...]` and `tools/test.sh <preset> [label]` take the same arguments as `build.cmd` and `test.cmd`. On macOS `dev` and `release` mean the presets `mac-dev` and `mac-release`: Ninja, Apple clang, x86_64, macOS 13.3 and later, built into `build/mac-dev` and `build/mac-release`. `SPOOL_JOBS` sets the parallel jobs (default 4, at most 6). A long build survives a dropped SSH session and a sleeping Mac with `mkdir -p build && nohup caffeinate -i tools/build.sh dev > build/build-dev.log 2>&1 &`, which keeps its log in the ignored `build/` folder.
- The dev bundle is `Spool Deck dev.vst3` on macOS. JUCE 9.0.7's post-build steps break on the parentheses of `Spool Deck (dev).vst3` there. Hosts still list it as "Spool Deck (dev)".
- `tools/install-macos.sh` installs the dev build into `~/Library/Audio/Plug-Ins/VST3/Spool Dev`, your own VST3 folder. Like `install.ps1`, it refuses while FL Studio or Live runs or any process has the installed module loaded. It copies under another name, checks every file and the signature, and then renames. Then rescan in the host. It does not install the release identity yet.
- `tools/pluginval.sh` runs the pinned pluginval at strictness 10, headless. `tools/test.sh dev pluginval` runs it from ctest.
- `tools/build.sh release` and then `tools/package-macos.sh` make the release download, `dist/Spool-<version>-macOS.dmg` with `Install Spool.app` in it.

On macOS the Deck logs to `~/Library/Logs/Spool` and keeps its settings in `~/Library/Application Support/Spool/settings.json`. Prints go to `~/Documents/Spool/Prints`, and "Show" reveals a print in Finder.

Not on macOS yet:

- the probe, the benches and the FL render checks (`fl-checks.ps1` and FL's command-line render);
- the PowerShell installer and validation self-tests;
- system notifications: a notification is a log line there, and the window's export tile still shows PRINT INCOMPLETE;
- the project name from FL's window title, so a print is not named after the project by itself: type it in the Print tab's project field, whose tooltip says so;
- signing for other Macs. A local build carries an ad-hoc signature, made after the build writes the bundle's `moduleinfo.json`, which is enough on the Mac that built it. A build for other Macs needs a Developer ID signature and notarisation.

## Tests

Fetch pluginval once, before the first run. Without it the pluginval tests fail and say so. Every run checks the fetched copy against a pinned SHA-256.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Fetch
```

Then, from a cmd prompt:

```cmd
tools\test.cmd dev
tools\test.cmd dev core
```

The first line runs everything except benchmarks and stress runs. The second runs one label: `core`, `deck`, `fakehost-deck`, `fakehost-self`, `validator`, `pluginval`, `install`, `flchecks`, `probe` or `bench`.

On macOS it is `tools/fetch-tools.sh pluginval` once, then `tools/test.sh dev` or `tools/test.sh dev core`. There the labels are `core`, `deck`, `fakehost-deck`, `fakehost-self`, `validator`, `pluginval` and `flchecks` (print parity only), and `validator` also checks the built bundle's signature and that it exports only the VST3 entry points (`bundle.deck`). The fake host's FL-flavoured program is `OsxFLFakeHost`, the name JUCE takes for FL on macOS.

- **Unit tests** for the engine, with libsamplerate as a reference converter.
- **A fake host** ([`tests/fakehost`](tests/fakehost/README.md)): a scripted raw-VST3 host that loads the built plugin the way FL does and controls every call. It replays FL-like blocks, including empty and one-sample ones, loops, seeks and offline renders, and makes state calls from other threads.
- **Plugin and window tests** in process, then **pluginval** at strictness 10 and **Steinberg's validator**.
- **FL render checks**, run on their own with FL Studio closed. The projects in `tests\fl` are rendered through FL's command line, and FL's file, the Deck's print and the Deck's log are compared.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\fl-checks.ps1 -Set ms3
```

## Repo map

| Path | What is there |
|---|---|
| `libs/spool_core` | The engine: a C++20 static library with no framework types |
| `libs/spool_testaudio` | WAV reading and audio comparison for tests and tools |
| `plugins/common` | Window parts, settings, notifications and logging |
| `plugins/deck` | Spool Deck: processor, print service, window, fonts |
| `plugins/probe` | A logging probe for host measurements, development only |
| `installer` | The installer: its window, the install and removal, and its tests |
| `tests/core` | Unit tests for the engine |
| `tests/fakehost` | The scripted raw-VST3 host and its scenarios |
| `tests/fl` | FL Studio test projects and their expected results |
| `tests/flchecks` | Self-tests of the FL render checks |
| `tests/install` | Self-tests of the install script |
| `tests/validation` | The pluginval and validator runs |
| `tools` | Build, test, install, packaging, validation and FL render scripts |
| `site` | The one-page site: its page, style and script, put together by `tools/build-site.py` |
| `cmake` | Pinned dependencies and the plugin identities |
| `docs` | Design, measurements, pictures |

## Docs

- [`docs/DESIGN.md`](docs/DESIGN.md): the full design, from intent and limits to DSP and testing. It also covers Spool Host and Spool Clock, which are parked and not in this repository.
- [`docs/design/deck-layout.md`](docs/design/deck-layout.md): the window, tab by tab, and why it is laid out that way.
- [`docs/design/deck-style.md`](docs/design/deck-style.md): how it looks, from colour and type to the ruler.
- [`docs/measurements/`](docs/measurements): what FL Studio 26.2 does to a plugin, and the checklists walked in it.
- [`tests/fakehost/README.md`](tests/fakehost/README.md): the fake host and how to write a scenario.

## Credits and licences

- JUCE 9.0.7, under the AGPLv3 or the JUCE EULA.
- The Steinberg VST3 SDK, under the MIT licence.
- Instrument Sans and Inter, both under the SIL Open Font License 1.1. The licence texts are in [`plugins/deck/fonts`](plugins/deck/fonts).
- For tests only, and not part of the plugin: Catch2, libsamplerate, pluginval and Steinberg's validator.

- VST is a registered trademark of Steinberg Media Technologies GmbH.

## Licence

&copy; 2026 aobvr. All rights reserved. The source is published to read; no licence is granted to copy, modify or redistribute it.
