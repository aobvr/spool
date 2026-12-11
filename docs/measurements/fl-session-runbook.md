# FL session runbook: the probe measurements (T1.13)

The script for T1.13's session in FL Studio 26.2 with the user, steps 1 to 7 of PLAN T1.13, so the session goes quickly. It fills in `fl-26.2.md` (M1 to M7, M11, M12, M15, M16, M17, M20, M21, M25 to M28). Allow about three hours; the steps after step 1 can be split over two sittings.

The steps keep PLAN T1.13's numbers but run in the order 1, 2, 3, 5, 6, 7, 4: the command-line render comes last, because it needs FL closed, and FL's export settings, which every GUI export changes, are then restored once, after the last export.

If the Deck's MS1 checklist (PLAN 3, T1.14) is walked in the same session, check its item 3 ("BEHIND grows 4.0 s per minute") in song mode, playing straight through an arrangement longer than the time measured. FL 26.2 sends its loop points from the first block (M4, `fl-26.2.md`), and the MS1 Deck takes a jump onto them for the loop wrap, not a seek, so pattern mode should keep the lag too. It has not been walked, though, and behind plugins with more latency than the seek threshold (about 11 ms at 140 BPM) the wrap comes early (M20) and resyncs the head until MS3's loop tracker (T3.01).

## Rules for the whole session

- **Ask the user before every action in their FL**, and say what will be clicked or changed. The user may be making music: they save their own work first and say when FL is free.
- **Never kill or force-close `FL64.exe`**, and never close FL's windows. Only the user closes FL (step 4).
- **Test projects only.** Build `tests\fl\probe_*.flp` from FL's empty template (File > New from template > Minimal > Empty, or whatever empty template the user names). Never the user's own projects, and never their default template: it contains the OTT VST2, which hangs headless renders.
- **The command-line render runs only with FL closed** (step 4): with FL open, the launcher forwards the file to the running FL, and once replaced the user's open project.
- **No DebugView (or another debug-output listener) while FL plays.** A dev build sends a JUCE assertion raised on the audio thread to `OutputDebugString` there, and while a listener runs, that call waits on the system's DBWin mutex (DESIGN 7.8). The Deck's log file has the same lines.
- **Write down the local time of every action** in `build\fl-session\<date>\notes.md` (date as `yyyy-mm-dd`). The report prints local times, so the notes and the tables line up.
- **Restore every setting you change**; the list is at the end. The probe leaves `C:\VST\VST3\Spool Dev` at the end of the session.
- Desktop control on this PC (PLAN 0): screenshots of the 5120 x 1440 display come back about 3.27x smaller. To read small text, capture the FL window with `PrintWindow(hwnd, hdc, 2)` from a DPI-aware PowerShell helper, and click at `(windowRect + xy) / 3.2653`.
- The FL MCP bridge (`fl_play`, `fl_stop`, `fl_set_song_position`, `fl_set_loop_mode`, `fl_get_transport_status`) needs loopMIDI running and "FL Studio MCP Controller" enabled in FL's MIDI settings. If its tools do not answer, that is the cause, not the server. Read each tool's description for its units before the first use.

## Before the session (no FL needed)

1. Build and test the probe:
   ```
   cmd /c tools\build.cmd dev SpoolProbeInstrument_VST3 SpoolProbeEffect_VST3 spool_probe_tests spool_probe_Instrument_tests spool_probe_Effect_tests
   cmd /c tools\test.cmd dev probe
   ```
   All 26 `probe` tests must pass (unit tests, both processors driven in-process, Steinberg's validator on both probes, the report's self-test and log check).
2. Make the session folder `build\fl-session\<date>\` and the loop clip. The clip's rate must be the FL project's rate (step 1c); 48 kHz is assumed here:
   ```
   python tools\probe-report.py make-clicks tests\fl\probe_loop_140.wav --bpm 140 --bars 4 --rate 48000
   ```
   It is 4 bars at 140 BPM: a one-sample click on every beat (-3 dBFS on the bar, -6 dBFS otherwise) on whole samples of the file, over a 997 Hz tone at -26 dBFS.
3. If `%LOCALAPPDATA%\Spool\probe` holds logs from earlier runs, move them into a dated subfolder, so the session's report starts clean. Note the session's start time; the report's `--since` uses it.

## Step 1: install, rescan, build the two test projects

**1a. Install the probe** (FL may stay open: the probe is not loaded yet):
```
powershell -NoProfile -ExecutionPolicy Bypass -File tools\install.ps1 -Identity dev -Preset dev -Plugin Probe
```
Check that `C:\VST\VST3\Spool Dev\` now holds `Spool Probe Instrument (dev).vst3` and `Spool Probe Effect (dev).vst3`.

**1b. Rescan in FL** (PLAN 2.4), after asking: Options > Manage plugins; check that the VST3 system folder is among the search paths; "Find installed plugins" with "Verify plugins" ticked; star both probes so they appear in the Channel rack's add menu (the instrument) and in the mixer slot menus (the effect). The scan itself creates and drops the probes; their logs show what FL's scanner calls.

**1c. Read and note FL's settings, without changing them**: audio device, sample rate and buffer (Options > Audio settings); "Reset plugins on transport" (Audio settings; expected off); Smart disable, global (expected on); the autosave setting (expected "Frequently"); the PPQ of a new project. These go in the Setup table of `fl-26.2.md`.

**1d. Snapshot FL's export settings** (read-only; for step 4 and the restore at the end):
```
reg export "HKCU\Software\Image-Line\FL Studio 26\General\WAVRenderForm" build\fl-session\<date>\WAVRenderForm-before.reg /y
reg query "HKCU\Software\Image-Line\FL Studio 26\General\WAVRenderForm" > build\fl-session\<date>\WAVRenderForm-before.txt
```

**1e. Build `tests\fl\probe_gen.flp`** by desktop control, from the empty template:
- Tempo 140, 4/4. Note the project's PPQ.
- Channel rack: add "Spool Probe Instrument (dev)". In its window: Tag A, Signal "click on bars", Latency 0, Tail 0. Open the wrapper settings (the cog on the plugin window) and note the defaults of "Allow smart disable" (M6), "Notify about rendering mode" (M7), "Use time offset" (M3) and "Send loop position" (M4). Do not change them yet.
- Route the instrument to mixer insert 1 and name the insert "Probe gen". Put "Spool Probe Effect (dev)" on insert 1 too, Tag E (M28: does it get the insert's name?).
- Pattern 1, 4 bars: a note on every beat (C5, D5, E5, G5 in turn), plus three notes off the grid (a triplet in bar 3). Pattern 2, 2 bars: a different note on beats 1 and 3, and one note on the last beat of bar 2.
- Master: "Spool Probe Effect (dev)" in the last slot (slot 10), Tag B, Signal off, Latency 0. This is the detector.
- Playlist: pattern 1 at bar 1, pattern 2 at bar 5. A song loop over bars 1 to 4.
- Save as `tests\fl\probe_gen.flp`.

**1f. Build `tests\fl\probe_master.flp`**, from the empty template:
- Tempo 140, 4/4.
- Drag `tests\fl\probe_loop_140.wav` onto the Playlist at bar 1. Its channel volume at 100 % and its mixer track at 0 dB, so the clicks reach the probes above their -16.5 dBFS detection level. The file carries no tempo information, so FL should not stretch it; check that it spans exactly bars 1 to 4.
- Master slot 9: "Spool Probe Effect (dev)", Tag C, Latency 0 (it gets latencies in steps 2i and 5). Master slot 10: "Spool Probe Effect (dev)", Tag D, Signal off, Latency 0, Capture off: the detector.
- A song loop over bars 1 to 4. Save as `tests\fl\probe_master.flp`.

## Step 2: scripted transport sequences (FL MCP bridge)

Check the bridge with `fl_get_transport_status`. Note the local time at the start of each sequence. Unless stated, use `probe_gen.flp` first and then `probe_master.flp`.

- **2a. Play and stop (M2, M25, M1).** Play 10 s, stop 5 s, play 10 s, stop.
- **2b. Seek (M25, M15).** Play from bar 1; after 4 s seek forward to bar 4 with `fl_set_song_position`, then back to bar 2; play 5 s; stop. Keep both seeks inside the song: FL clamps a seek past the song's end (`probe_master.flp` ends at bar 5), and the bridge tool's mode table is off by one (`fl-26.2.md`, deviation 4), so check the position after each seek.
- **2c. Song loop (M4).** Song mode, the loop over bars 1 to 4 on: play three passes (about 21 s at 140 BPM), stop. In `probe_master.flp`, set the detector's (Tag D) Capture to on before playing and back to off after stopping: its capture WAV goes to the log folder.
- **2d. Pattern mode (M4).** `probe_gen.flp`, pattern mode: play pattern 1 for two passes, switch to pattern 2 while playing, two more passes, stop.
- **2e. Tempo automation (M15).** In `probe_gen.flp`, an automation clip on the tempo, 140 to 150 over bars 1 to 2 (right-click the tempo display, "Create automation clip"). Play bars 1 to 4, stop. Delete the clip afterwards (or keep it in a copy of the project).
- **2f. Slow tempo (M15).** Tempo 60, play 10 s, stop, tempo back to 140.
- **2g. "Reset plugins on transport" on (M25).** Ask first: switch it on in Options > Audio settings, repeat 2a and 2b, then switch it **off** again (its value on this PC, step 1c).
- **2h. A latent generator, "Use time offset" (M3).** In `probe_gen.flp`, the instrument's Latency to 1024 smp. Play from bar 1 for two bars, stop. Then the instrument's wrapper option "Use time offset" on (FL 26.2's default is off, M3), play again, stop; then back off. Instrument Latency back to 0.
- **2i. Latent plugins before the Master detector (M20).** In `probe_master.flp`, slot 9 (Tag C) Latency 1024 smp: play one pass of the loop, stop. Then 0.25 s: play one pass, stop. Then back to 0.
- **2j. Smart disable and tails (M6).** In `probe_gen.flp`: note "Allow smart disable" on the instrument (from 1e). Instrument Tail 10 s; a short note on the last beat of pattern 2; play bars 5 to 6, stop right after the note, wait 15 s. Then Tail "infinite", the same again. Then the Tag E effect on a mixer insert with no input, Signal "tone": play 10 s and stop 10 s. Settings back to Tail 0 and Signal off.
- **2k. Main pitch (M11).** Ask first. While pattern 1 plays: FL's Main pitch knob (toolbar) to +1 semitone, then -1 semitone, then back to 0. Note the instrument channel's "Enable main pitch" (channel settings). Then in `probe_master.flp`, with the clip's channel in Resample mode (channel settings, time stretching), Main pitch +1 semitone: export once (WAV, step 3's settings) to `build\fl-session\<date>\mainpitch.wav`; Main pitch back to 0, clip channel back to its mode before.
- **2l. Autosave (M17).** `probe_gen.flp` playing its song loop for 3 minutes, then stopped for 3 minutes. Nothing to click; FL's autosave does the work.
- **2m. Track names (M28).** With `probe_gen.flp` loaded, rename mixer insert 1 from "Probe gen" to "Renamed", wait 5 s, rename it back. Change its colour once.

After step 2, check that the probe is logging what is expected: `python tools\probe-report.py summary --since <start>` and look at the M2 and M4 sections.

## Step 3: exports through the GUI (M7, M26, M27, M5's and M11's export side)

Every export: File > Export > WAV file, into `build\fl-session\<date>\`. Note the dialog's settings each time. Use 32-bit float, no dither, "Trim PDC silence" on (the default), tail "Leave remainder", unless stated.

1. **Wrapper defaults (M7).** `probe_master.flp` with both probes' wrapper options untouched: export to `master-defaults.wav`.
2. **"Notify about rendering mode" (M7).** FL 26.2 ticks it by default for a new VST3, so step 3.1 already exported with it on. Untick it in both probes' wrapper settings; export to `master-notify-off.wav`; then tick it again and keep it ticked in the test project.
3. **Tails at the song's end (M27).** `probe_gen.flp` with the instrument's Tail at 10 s and the note on the last beat (2j): export with "Leave remainder" to `gen-leave.wav`, then with "Cut remainder" to `gen-cut.wav`. Tail back to 0.
4. **FL's last export folder (M27)**, read-only:
   ```
   reg query "HKCU\Software\Image-Line\FL Studio 26" /s /f "fl-session"
   ```
5. After each export:
   ```
   python tools\probe-report.py wav build\fl-session\<date>\<file>.wav --bpm 140
   ```

## Step 4: the command-line render (M21, M26), with FL closed

Run this step last, after steps 5, 6 and 7.

1. Ask the user to save their work and close FL themselves. Warn them that FL's windows will pop up during the render and must not be closed. Then check, and stop if FL still runs:
   ```powershell
   if (Get-Process FL64 -ErrorAction SilentlyContinue) { throw 'FL is still running: ask the user to close it' }
   ```
2. Record what FL wrote for step 3's settings (32-bit float, no dither, "Leave remainder"): these are the values `tools\fl-render.ps1` will set (M21).
   ```powershell
   $s = '<repo>\build\fl-session\<date>'
   reg query "HKCU\Software\Image-Line\FL Studio 26\General\WAVRenderForm" > "$s\WAVRenderForm-after-gui.txt"
   ```
3. Render a copy of `probe_master.flp`, alone in its folder, from PowerShell, with a 10-minute cap:
   ```powershell
   New-Item -ItemType Directory "$s\cli" -Force | Out-Null
   Copy-Item <repo>\tests\fl\probe_master.flp "$s\cli\"
   $fl = 'C:\Program Files\Image-Line\FL Studio 2026\FL64.exe'   # check the path first
   $clock = [Diagnostics.Stopwatch]::StartNew()
   $p = Start-Process -FilePath $fl -ArgumentList '/R', '/Ewav', "/F$s\cli" -PassThru
   $exited = $p.WaitForExit(600000)
   "exited: $exited  after: $($clock.Elapsed)  exit code: $(if ($exited) { $p.ExitCode } else { 'none' })"
   Get-ChildItem "$s\cli"
   ```
   If it has not exited after 10 minutes, tell the user and let them decide; do not kill FL.
4. Restore the user's export settings, with their go-ahead (FL is closed, so it cannot overwrite them):
   ```
   reg import build\fl-session\<date>\WAVRenderForm-before.reg
   ```
5. Analyse the output with `probe-report.py wav --bpm 140`. The render ran in its own FL process: its probe logs carry that process id (M1, M26 for the command-line case).
6. Write `tools\fl-render.ps1` (DESIGN 13.5) with the values of point 2: it refuses while `FL64.exe` runs and never kills FL, copies the test project alone into a temporary folder, snapshots `WAVRenderForm` and sets 32-bit float, no dither and "Leave remainder", renders, restores the snapshot, and stops after a time-out. Test it once on `probe_master.flp` while FL is still closed (run it as every script here: `powershell -NoProfile -ExecutionPolicy Bypass -File tools\fl-render.ps1 ...`, because the execution policy is Restricted), and check afterwards that `WAVRenderForm` equals the snapshot of step 1d again.
7. While FL is closed, remove the probe (wrap-up point 2). Then tell the user they may reopen FL.

## Step 5: latencies of 1, 5, 12 and 30 s on the Master (M5)

In `probe_master.flp`, for each latency of slot 9's probe (Tag C), after asking:

1. Set Latency to 1 s. Watch FL for 5 s (messages, the PDC display, the CPU meter). Play 10 s: listen for when the clip is heard, and for anything odd. Stop.
2. Export to `latency-1s.wav` (step 3's settings, "Trim PDC silence" on).
3. Repeat for 5, 12 and 30 s. For 5 s, export a second time with "Trim PDC silence" off, to `latency-5s-untrimmed.wav`.
4. Latency back to 0.
5. `probe-report.py wav --bpm 140` on each file: is the head silence equal to the latency, or trimmed? Is the end extended?

## Step 6: replacing a channel's generator (M12)

In a throwaway project from the empty template (never one of the user's), after asking:

1. Add a VST3 generator the user picks (Serum 2, for instance). Pick one of its parameters between the 6th and the 100th in the wrapper menu's "Browse parameters" list, and note its name and position. The probe's parameters 0 to 4 are its test controls and 5 to 132 are inert slots, so a link FL keeps by position lands on a slot.
2. A pattern with a few notes, and an automation clip on that parameter with a clear ramp. Play once and stop.
3. Channel rack: right-click the channel, Replace, "Spool Probe Instrument (dev)". Note what FL's automation clip now shows as its target.
4. Play once and stop. Section "M12" shows which probe parameter (index, ID, VST3 ParamID) the clip drives, if any; section "M11" shows whether the notes still arrive.
5. Close the project without saving.

## Step 7: window title, drops and drags (M28, M16)

1. **Window title (M28).** With `probe_gen.flp` saved and open, wait 10 s: the probes record FL's window titles every 5 s. Section "M28" shows whether the main window's title carries the project name.
2. **Drops (M16).** Open the master detector's window (Tag D). Drag a WAV from Explorer onto its drop zone; then one from FL's Browser. If FL runs elevated, drops from Explorer cannot work; note it.
3. **Drag out (M16).** Drag the probe's tile ("Drag me to FL's Playlist") onto the Playlist. Note whether a clip appears, where, and at what length (the file is 2 bars at 140 BPM, with no tempo information).

## Wrap-up

1. **Restore every setting changed** and tick each off in `notes.md`:

   | Setting | Restored to |
   |---|---|
   | "Reset plugins on transport" (step 2g) | its value from step 1c |
   | Main pitch (step 2k) | 0 |
   | The clip channel's time-stretch mode (step 2k) | its mode before |
   | FL's export settings, `WAVRenderForm` (steps 2k, 3 and 5) | the snapshot of step 1d, imported with FL closed (step 4, point 4, after the last GUI export) |
   | Anything else changed on the user's request | as noted |

   Wrapper options set on the probes stay inside the test projects and change nothing global.
2. **Remove the probe** (done at the end of step 4, while FL is closed; otherwise the test projects must be closed first, because the script refuses while FL has the probe loaded):
   ```
   powershell -NoProfile -ExecutionPolicy Bypass -File tools\install.ps1 -Identity dev -Remove -Plugin Probe
   ```
   Check that `C:\VST\VST3\Spool Dev` no longer holds the probe. At the next "Find installed plugins" FL drops the probes from its list.
3. **Collect the evidence** in `build\fl-session\<date>\`: the session's `*.jsonl` logs and capture WAVs from `%LOCALAPPDATA%\Spool\probe`, the exports, the registry snapshots, the PowerShell transcript of step 4 and `notes.md`.
4. **Run the report:**
   ```
   python tools\probe-report.py summary %LOCALAPPDATA%\Spool\probe --since <session start> --out build\fl-session\<date>\summary.md
   python tools\probe-report.py splice <capture of step 2c>.wav --log <the Tag D effect's log>.jsonl
   ```
   If the correlation stays well under 0.9, FL places the passes further apart than DESIGN 6.6.4's +/-2 samples: run it again with `--search 256` to find by how much.
5. **Write the answers** into `fl-26.2.md`: each M's **Answer** (or "could not be measured because ..."), its **Evidence** (file names in the session folder) and, where the answer changes a default or a text, what DESIGN now does. Paste the summary tables under "Report tables".
6. **Commit**: `tests\fl\probe_gen.flp`, `tests\fl\probe_master.flp`, `tests\fl\probe_loop_140.wav`, `docs\measurements\fl-26.2.md` and `tools\fl-render.ps1`, then the T1.13 line in `docs\PROGRESS.md`.
