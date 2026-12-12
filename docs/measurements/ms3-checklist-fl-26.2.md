# MS3 manual checklist and T3.09 renders: FL Studio 26.2 (2026-12-12)

The T3.09 FL session for MS3, run by desktop control on 2026-12-12 between 14:31 and 16:57 (Live 12.1 from 16:44), after the user handed the machine over ("fl isn't open the system is yours to do whatever with"). It covers the T3.09 test projects and renders, T3.07's screenshot in FL, and the MS3 checklist of PLAN section 5.

- **Build:** Spool Deck (dev) at `3470167` (MS3's last code commit), installed in `C:\VST\VST3\Spool Dev` by the MS3 gate. The fl-checks report confirms the installed module is the `build\dev` one.
- **Host:** FL Studio 26.2.0.5858, FL Studio ASIO at 48000 Hz in the GUI (the stored command-line rate is 96000; `fl-render.ps1 -SampleRate 48000` sets and restores it per render).
- **Test projects (in git):**
  - `tests\fl\print_neutral.flp`, `print_nonotify.flp`, `print_fade.flp` and `print_nodeck.flp`, with `tests\fl\print_clip_140.wav` (commit `eb24e99`).
  - All four come from FL's Empty template and are saved in **Song mode**. In Pattern mode a command-line render is the empty Pattern 1: one bar, no print, and detector 3 never fires. That was the first run.
- **Checklist project (not in git):** `build\fl-session\2026-12-12\ms3_checklist.flp`: the clip on bars 2 to 41, the Deck as in print_neutral.
- **Record:**
  - Minute-by-minute notes: `build\fl-session\2026-12-12\notes.md`.
  - The prints: `build\fl-session\2026-12-12\prints\`, moved there from Documents\Spool\Prints after the session.
  - The screenshots: `ms3-fl-26.2\`.
- **Sound:** the user heard the test clip in their headphones during item 4 ("really loud", "a high pitch": 48 random partials at -16.5 dBFS rms, played 119 cents up). From then on the Master fader stayed at 0 for anything that played. The Deck sits before the fader, so the checks were unaffected. Exports had the fader at its default.

## T3.09: the FL render checks

`powershell -NoProfile -ExecutionPolicy Bypass -File tools\fl-checks.ps1 -Set ms3`, FL closed, run `build\fl-checks\ms3-20261212-152319` (15:23): **PASS, 10 of 10 required checks.**

| Check | Result |
|---|---|
| neutral.reopened, fade.reopened, nonotify.reopened | The Deck reopened in TAPE at +119.44 c (restoreTape on): mode and print arming as saved |
| neutral.deck_removed | FL's file is identical to the Deck-free render over the 1,069,929 frames both have. It is 214 frames longer: one tick at 140 BPM (PPQ 96, 48 kHz), not the 66 frames of PDC expect.json assumed (corrected) |
| neutral.sidecar | The sidecar equals FL's file resampled at 140 -> 150 by the Deck's own print code, **every sample**, head lag 0 (999,200 frames) |
| neutral.detector | Detector 1, the host's offline flag |
| fade.sidecar | Before the fade the residual is -326.13 dBr rms and -306.96 dBr peak, head lag 0. In the fade it is +10.97 dBr: it differs, as it should |
| fade.file_print | The built Deck's file print of FL's faded file equals the resample, every sample (998,601 frames) |
| nonotify.detector | Detector 3, "calls faster than real time for 2 s", at w = 96,214 |
| nonotify.fl_file | FL's file equals the Deck-free render from the first frame |
| nonotify.sidecar (information) | No sidecar. The Deck logged "skipped: no print: the export was recognised only from its speed, 2 s in (tick Notify about rendering mode in the wrapper), or drop FL's file on Print" and the note "up to 2 s of TAPE output may be at the start of FL's file" |

The prints carry the detected key: `print_neutral 2026-12-12 1523 [140-150bpm +119c Cm 5A].wav`. `tests\fl\expect.json` records the measured values. Its limits stay where they were: a 24-bit print must pass them too, and its rounding alone is about -133 dBr rms. The fl-checks self-test still passes (flchecks 2/2).

## The MS3 checklist (PLAN section 5)

| # | Item | Result | Evidence |
|---|---|---|---|
| 1 | A faster loop | **Pass** on everything the window and log can show:<br>- **First play** of a bars 33-36 selection: PRIMING, then LOOP after one loop (6.86 s).<br>- **Stop and play again from the loop start:** PRE-ROLL for **0.510 s** (15:37:51.714 to 15:37:52.224, 24,341 samples), then "BANK 0.48 s = 6.8 s left" with TRUE VARISPEED from the first note, then LOOP at the first wrap.<br>- **Display:** the age and "hearing bar 33.8, FL at 36.1" are shown.<br>- **Splices:** every 96 s, the first about 104 s after the start ("next splice in 0:56" at 47 s; the age reset after it).<br>- **Not checked:** the first play's "loop not yet known" text (the Playlist covered the window then), and whether a splice clicks, which needs ears (T3.02 measured -112 dB or better). | `deck-T3.07-tape-loop-in-fl.png`, `deck-item1-bank-after-preroll.png` |
| 2 | An edit, and hold "hear live" | **Partly.** The "hold: hear live" button lights while held and lets go. The window shows no other change, and the live signal is for the ear. The insert-effect edit was not done | `deck-item2-hear-live-held.png` |
| 3 | Pattern mode: PRIMING with "pattern changed" | **Pass** (17:06-17:12, a new Empty-template project, not saved). The cause comes from a change of the host's loop points (`LoopCause::HostLoopChanged`), so the two patterns need different lengths. Two empty 1-bar patterns change nothing (first try).<br>- **Setup:** Pattern 2 made 2 bars long with a Sampler step in bar 2, the Deck in TAPE at RESULT 150 with FL at 140, pattern mode.<br>- **Playing Pattern 2:** "1.00x (PRIMING 2 bars - 0.0 s left)", "one loop = 3.43 s".<br>- **Switching to a new 1-bar pattern while playing (F4):** **"1.00x (PRIMING 1 bar - 0.0 s left) - pattern changed"**, "one loop = 1.71 s".<br>- **Seen as well:** a silent loop (an empty pattern or one with no sample) is never confirmed, so it stays at "0.0 s left". | `deck-item3-priming-2-bars.png`, `deck-item3-pattern-changed.png` |
| 4 | Lookahead 2 s, no loop | **Pass.**<br>- PRE-ROLL 15:42:26.074 to BANK 15:42:28.044: **1.97 s of silence**.<br>- BANK to STARVED at 15:42:56.082: **28.0 s at 150**, as "2.00 s buys 0:28" said.<br>- Then "1.00x (STARVED) - nothing banked", "read head at the newest input".<br>- Note: with no selection the Deck took FL's whole-song wrap as a 41-bar loop ("one loop = 70.29 s"). | `deck-item4-starved.png` |
| 5 | A bus with placement "track"; Stop and Start, Dip and Return on the Master | **The Master part passes; the bus part was not done.** FL at 150, RESULT 140 (BEHIND):<br>- **STOP 500 ms:** GESTURE and "TAPE STOPPED - silent until STOP is let go", then GESTURE to BEHIND when let go.<br>- **DIP x0.5 1 bar:** a 2.38 s gesture.<br>- **RETURN bar:** RETURNING for 0.34 s, then BEHIND from about 0.<br>- **Display inconsistency:** with a 2.00 s lookahead still set, "BEHIND 2.12 s" sat next to "hearing bar 37.7, FL at 40.3" (4.1 s apart). The constant 2 s gap is the lookahead, which the BEHIND figure leaves out. | `deck-item5-tape-stopped.png`, `deck-item5-behind-after-return.png` |
| 6 | The export print | **Pass.**<br>- **GUI export** (32-bit float, Cut remainder): the print `ms3_checklist 2026-12-12 1551 [140-150bpm +119c Cm 5A].wav` landed in the project's print folder, 3,149,201 frames from 3,374,143 (x 140/150), in the chosen 32-bit float. It equals FL's file resampled, every sample, so FL's file is the original.<br>- **Short bounce:** the one-bar render logged "export print (render 1): skipped: short render skipped". | Session notes |
| 7 | A fader fade | **Pass.**<br>- **GUI export of print_fade.flp:** the Print panel lists the export print with the standing pre-fader line "The export print is taken before the Master's fader, EQ and pan: keep them neutral, or print FL's exported file."<br>- **FL's faded file loaded with Browse and printed:** the result equals FL's file resampled, every sample. | `deck-item7-prefader-line.png` |
| 8 | Speed automation in MASTER role | **Pass.**<br>- **Setup:** an automation clip on Speed, ramping down to bar 20 and back.<br>- **The note:** the log says "the speed moved during it", the print says "(speed moved during the export at bar 1; this print is at +119.32 c)", and the sticky **"NOTE: Speed automation was not rendered (MASTER role)"** appears.<br>- **FL's file:** identical, frame for frame, to item 6's export without automation. | `deck-item8-not-rendered.png` |
| 9 | Key | **Pass.** A loaded file shows "key B min (10A), margin 0.063 over E min (9A), A4 = 440 (assumed)", with LOCK and tempo candidates. The print names carry the key: Cm 5A is B minor +119 c | `deck-item9-key.png` |
| 10 | EFFECT role, Leave remainder | **Fail.** EFFECT role, FL at 150, RESULT 140 (-119.44 c), GUI export with "Leave remainder":<br>- **Log:** "EFFECT role: FL's file gets TAPE", BEHIND from w = 0, then **BEHIND -> STOPPED at w = 3,170,800**, render ended at w = 3,172,000.<br>- **FL's file:** 3,171,600 frames (66.075 s), only 0.475 s past the song's end (41 bars, 65.6 s). The audio is at full level (-16.5 dBFS rms) up to the last frame, so about **4.4 s of the slowed backlog is cut** (65.6 s x (1 - 140/150) = 4.37 s).<br>- **No note:** "N s of slowed audio were cut at the end" (DESIGN, sticky notes) did not appear.<br>- **Reading:** the Deck stops with FL's transport, and FL's remainder ends as soon as the output goes silent. | `deck-item10-effect-role.png` |
| Live | Live 12.1 smoke: TAPE with a typed 4-bar loop in Session view; a wrong typed length | **Pass, with one finding.** Live 12.1, the dev Deck on Main (the release Deck removed from yesterday's set, which was not saved), Main fader at -inf, Live at 150, RESULT 160, placement Master, LOOP typed 4 bars:<br>- **The loop:** scene 1 launched: PRE-ROLL 0.44 s, BANK, then LOOP after 6.04 s. "LOOP 4 bars - audio 5.9 s old (max 6.4 s) - next splice in 1:28", TRUE VARISPEED, "one loop = 6.40 s".<br>- **Wrong length:** typed 3 bars gives "1.00x (STARVED) - LOOP NOT REPEATING".<br>- **Finding:** typing 4 again restarts PRIMING but stays at "PRIMING 4 bars - 0.0 s left - loop not repeating" for over a minute while the clip loops. Only **Re-prime** brought LOOP back, one loop later. | `live-12.1-typed-loop.png`, `live-12.1-loop-not-repeating.png` |

### T3.07's screenshot in FL

`deck-T3.07-tape-loop-in-fl.png`: the restyled window in FL 26.2 on the Master, TAPE with a 4-bar loop running. The user's own look at it next to aobvr.com is still to come.

### Found on the way (FL, not the Deck)

- **The FL Empty template starts in Pattern mode.** A project saved that way renders only Pattern 1 from the command line.
- **Deleting an automation clip in FL 26.2 does not remove its automation channel, nor the parameter's stored initial value.** At every export the Deck's Speed snapped back to the automated value. The fix was to delete the automation channel and use Tools > Last tweaked > Delete initial value.
- **Ctrl+Shift+S with the Mixer focused saves a mixer state** (`.fst`), not the project.
