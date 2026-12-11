# MS1 manual checklist in FL Studio 26.2 (2026-12-11)

The MS1 checklist of PLAN 3 (T1.14 step 5), walked by desktop control on 2026-12-11 between 14:42 and 15:03. The T1.10 screenshot is here too.

- **Build:** Spool Deck (dev) 0.1.0 from commit 71176fd, installed in `C:\VST\VST3\Spool Dev` on 2026-12-10 at 22:07. The release identity was not installed: that waits for the user's go (T1.14 step 3). Both identities are built from the same tree.
- **Host:** FL Studio 26.2.0.5858, FL Studio ASIO at **96000 Hz** (after a restart; earlier the same day the device ran at 48000 Hz), buffer 1024 samples.
- **Test project:** `build\fl-session\2026-12-11\deck_ms1.flp` (not in git), made from FL's Empty template: `tests\fl\probe_loop_140.wav` painted 16 times on Track 1 (bars 1 to 65). The Deck is on Master slot 10.
- **Record:** minute-by-minute notes are in `build\fl-session\2026-12-11\notes.md`. The screenshots are in `ms1-fl-26.2\`.

## Results

| # | Item | Result | Evidence |
|---|---|---|---|
| 1 | It appears; passes audio unchanged; latency "66 smp" with the right ms | **Pass.** After the rescan, "Spool Deck (dev)" is listed as a VST3 effect, vendor Spool, status ok. The latency reads "66 smp 0.69 ms" (66 / 96000 = 0.6875 ms). Exports with the Deck in THRU and with its Bypass on are **bit-identical** (9,875,200 frames, 96 kHz, 32-bit float, maximum difference 0.0). The live A/B was not judged by ear | `deck-T1.10-thru-1442.png`; `deck-thru.wav`, `deck-bypass.wav` (session folder) |
| 2 | Readouts | **Pass.** At 140, RESULT 150 gives +7.143 %, +119.44 c, +1.194 st (x 1.071429, 440 -> 471.43 Hz). Key "A min" gives "Bb min (3A) +19.4 c", A4 = 445.0. The Hz pair 440 -> 432 gives -31.77 c. Range buttons 6, 8, 10 and 16 set +/-6 to +/-16 %; WIDE sets -75 to +100 %; custom uses its % field; the speed value stays. Flipping "FL is at" asks "Is FL already at the new tempo?" with Yes, "No, I am about to change it" and Cancel | `deck-item2-ranges.png`, `deck-item2-flip-question.png` |
| 3 | Slower: BEHIND 4.0 s per minute (song mode); HOLDING; Return | **Pass.** FL at 150, RESULT 140, TAPE, playing straight through 64 bars. BEHIND read 0.07, 2.07, 4.06 and 6.07 s at 30 s intervals: 6.00 s in 90.02 s = **4.00 s per minute** ("TRUE VARISPEED", 60 s ring). Speed to 0 gives **"HOLDING 1.3 s at 1.00x"**, with the lag held. Return gives **"LOCKED"**, read head at rest. "No click" was not checked by ear | `deck-item3-behind-4s-per-min.png`, `deck-item3-holding-return-stopped.png` |
| 4 | Faster: "1.00x (STARVED)", shading, MS3's routes | **Pass.** RESULT 160 at 150 shows "1.00x (STARVED) - nothing banked", with the fader's upper half hatched. The instruction line reads "To hear 160.000 live, loop a section or set a lookahead (MS3)…" | `deck-item4-starved.png` |
| 5 | Stopped: "STOPPED: 1.00x"; play starts from rest | **Pass** | `deck-item3-holding-return-stopped.png` |
| 6 | Exports: standing warning; the export is the original and nulls against THRU; the warning clears | **Pass.** Before the first export, TAPE with a speed showed the red warning "FL has not yet told Spool when it exports…". FL 26.2 ticks "Notify about rendering mode" by default for a VST3, so no preset was needed: the first export cleared the warning. The TAPE export at -119.44 c is **bit-identical** to the THRU export | `deck-tape-119c.wav`, `deck-thru.wav` |
| 7 | Print: one format question; file name and length; tile; drag to the Playlist | **Pass.** Browse loaded FL's export ("deck-thru.wav 1:42.867 96 kHz stereo true peak -2.5 dBFS"). The first PRINT asked once ("Prints are for: rekordbox / XDJ-AZ: 24-bit / mixing: 32-bit float"); a second PRINT did not ask. It wrote `Documents\Spool\Prints\untitled\untitled 2026-12-11 1458 [150-140bpm -119c Abm 1A].wav`: **1:50.214** (= 102.867 s x 150/140), 96 kHz 32-bit float. The tile shows "peak -2.5 dBFS (source -2.5)" with "drag me", Show and "Copy path"; dragging it to the Playlist made an audio clip at the drop point, at the print's own length. The project field was left empty, so `<project>` is "untitled", as designed for MS1: prefilling it from FL's window title is T3.05's (M28 shows the title can be read) | `prints\` (session folder) |
| 8 | Reopening with TAPE engaged | **Pass.** It reopens in THRU with the button **"TAPE -119.44 c: resume"**; the Deck's log reads "state restored: TAPE (reopened in THRU, resume offered)" | `deck-item8-reopened-thru-resume.png` |
| 9 | Automation on Speed: +/-8 % about half the clip's height | **Pass**, measured on the parameter: Speed's normalised value is 0.728 at +8 % (+133.24 c) and 0.2645 at -8 % (-144.35 c), so +/-8 % spans 0.46 of an automation clip's height | Session notes |
| 10 | FL 2025 smoke | **Not run:** FL Studio 2025 is not installed on this PC | |
| Live | Live 12.1 smoke | **Not run yet:** Live 12.1 opened with a crash-recovery question about one of the user's own sets, which is the user's to answer | |

## Findings

1. **The Deck's log repeats "track name 'Master'"** for every one of FL's repeated name callbacks: about 20 lines in 50 ms at load, and again on each state change. FL repeats unchanged track-name calls in bursts of up to 28 (M28), so the Deck should log, and act, only when the name or colour changes (`fl-26.2-followups.md`, O3).
2. Not checked by desktop control: the absence of a click on Return, and the live (not exported) bypass A/B.
3. The release identity (`Spool Deck`, 0.1.0) is built and checked but not installed: on 2026-12-11 `tools\build.cmd release` built it, `tools\test.cmd release core` passed 247/247, Steinberg's validator 537 passed / 0 failed and pluginval (strictness 10, headless) 25/25. This walk used the dev build, which comes from the same tree.
