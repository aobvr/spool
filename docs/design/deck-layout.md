# Spool Deck: a calmer window (tabs)

Decided on 2026-12-12, after the MS3 window was seen in FL. `deck-style.md` still decides how things look (colours, type, pills, the ruler). This file decides what is on screen and where. It replaces the layout of DESIGN 8.7.

## Why

The user's words: the window "is visually too cluttered"; it should be "simply organized or organized more intuitively". The reference is their site's minimalism, not a copy of the site ("i dont want it to be like my site 100%, its just that my site prioritizes minimalism").

The cause: in TAPE the MS3 window shows about 60 controls and readouts at once, all at the same weight, in a fixed 1280 x 1036 window. Most of them are set once or touched rarely. The user's own use is "mostly just tape mode and the speed".

## Goals

- Day to day, the window shows the mode, the speed and what the tape is doing, and little else.
- Every control has one obvious home, found by what it is for.
- The window is much smaller: 720 x 430 at 100 %, fixed.

## Not goals

- No new feature, and none removed: every control and readout of the MS3 window keeps working and stays reachable.
- No change to parameters, saved state, the audio path or the print path.
- No change to what the texts say, beyond the shortenings listed below.

## What would make this a failure

- A warning or sticky note that can no longer be seen, or is cut short.
- The daily path (switch to TAPE, set the speed) taking more clicks than it does today.
- A window that changes size or jumps while it is being used.

## Approaches considered

Three layouts were drawn (`deck-layout\layout-A-compact.png`, `layout-B-tabs.png`, `layout-C-one-page.png`):

- **A. One small window that opens when needed.** Closed, it shows the mode, the speed, the status and PRINT ON EXPORT; Live, Gestures and Print a file open underneath one at a time. The calmest, but the window changes height when a section opens.
- **B. Tabs in a fixed window.** Speed is the first tab; Live, Print and Settings are pages of their own. The window never changes size and each page has room. The speed and the tape view are never on screen together, and printing a file is a tab away.
- **C. One page, thinned out.** Speed, tape and print stay visible in three groups; only the set-once options move to Settings. The smallest change, and still the busiest: about 20 controls on screen.

**The user picked B.** The four pages are drawn in `deck-layout\layout-B-all-tabs.png`.

## The layout

### On every tab

- **Top bar:** the wordmark; the four tabs (Speed, Live, Print, Settings) as plain text, the selected one light with a silver underline; THRU and TAPE at the right.
- **Status line** at the bottom, in the same place on every tab: the state in display type (TRUE VARISPEED, "1.00x (STARVED)", "1.00x (PRIMING)", PRE-ROLL, "STOPPED: 1.00x", HOLDING, LOCKED; nothing in THRU) and, beside it, the state's own line (for example "Loop of 4 bars - audio 4.0 s old - hearing bar 33.8").
  - While stopped, the line carries the one instruction that matters ("Leave FL at 140. You hear 150 after one loop or a lookahead.").
  - In THRU it carries THRU's line.
- **Warnings and sticky notes** (the standing export warning, PRINT INCOMPLETE, "Speed automation was not rendered", the EFFECT-render notes) get a second line under the status line, in the warning red, with "dismiss" where the note is sticky.
  - They are never cut short: the text may wrap to two lines.
  - They show on every tab.
- The window opens on the Speed tab. The selected tab is remembered while the plugin instance lives. It is not saved in the project.
- **One left edge and one right edge** (added 2026-12-13, after the tab window was seen as built).
  - What a tab writes, heads or outlines starts on the window's left margin, where the wordmark and the status line start. What reaches the right ends on the right margin, where THRU / TAPE and the status line's rule end.
  - A ruler's line is inset by half its thumb and no more, so the thumb stops on the margins; its heading and its end labels stand on the margins.
  - The controls after the row headings of Live and Settings are a column of their own.
- When warnings make the status area grow over a tab, a row it cannot leave whole is not shown at all: nothing is drawn cut in half.

### Speed (the default tab)

- The speed as one large number: `140.000 -> 150.000 BPM`, the result typeable, the source a quiet reading.
- Under it, the same speed as `%`, `st` and `c`, each typeable.
- At the right of that row, the key: a typed key and what it becomes ("A min -> Bb min +19 c").
- STEP, on the line between the readings and the ruler: the step grid and two step buttons (Stepping, below; added 2026-12-16).
- The SPEED ruler with its silver square. The part that cannot be reached in TAPE is still shaded.
- PRINT ON EXPORT, with one sentence beside it saying what an export will produce.

### Live

Everything that only matters while the tape plays:

- The tape ruler (the ring): newest input on the left, the banked part, the read head, the loop span when one is known.
- One line under it: the audio's age, the bar being heard against FL's bar, the time to the next splice or to empty or full.
- LOOP: auto, off, typed, and the typed length in bars.
- LOOKAHEAD in seconds, with what it buys at the current speed.
- Re-prime, hold: hear live, Return.
- The gestures: STOP, DIP, BEND - / +, RETURN.
- In THRU these controls are shown disabled, with one line saying they work in TAPE. The tab keeps its shape.

### Print

- PRINT ON EXPORT with its sentence (the same control as on the Speed tab) and the project name.
- The drop zone with Browse and PRINT.
  - Once a file is loaded it shows the file's line (name, length, rate, true peak), the detected key with LOCK, and the tempo candidates. The key's and the tempos' lines take room only while they have something to say.
  - The "PRINT at ... and further speeds" row appears here too.
- The prints, newest first, as tiles: name, length, peak (and source peak), drag me, Show, Copy path. Incomplete prints are marked.
  - A tile shows whole or not at all: the list's window is as high as the tiles that fit, and scrolls a tile at a time.
- One quiet line: the folder, its size, and "export prints are taken before the Master fader".

### Settings

The set-once options, as labelled rows in two columns:

| Left column | Right column |
|---|---|
| FL is at: the original tempo / the new tempo | Tuning: the Hz pair, with A4 and the ratio as readings |
| Source BPM: = host / manual (with the typed value) | Ring length in seconds |
| Placement: auto / Master / track | On reopen: reopen in TAPE |
| Range: 6, 8, 10, 16, WIDE, custom % | Lookahead: report to host |
| Snap: moved to Speed, as STEP (2026-12-16) | Trim: 0, -1, -3, -6 dB, with the output peak |
| Glide in ms | Export role: MASTER / EFFECT |
| Key names: A min / 8A | Prints for: the format |

A last quiet line shows the latency ("66 smp 1.38 ms") and the version.

The snap left this tab on 2026-12-16 for the Speed tab's STEP row (Stepping, below). Glide keeps its row, headed GLIDE.

### Where today's texts go

- The **state line** and the **badge** move from the top to the status line.
- The **two instruction lines** become one: the status line while stopped (the "FL: ..." sentence) and the sentence beside PRINT ON EXPORT (the "Export: ..." sentence, shortened to what the export will write).
- The **pre-fader line** stays, as part of the Print tab's last line.
- The questions that are asked once (the flip to "the new tempo", the print format) stay as they are, over the window.

## Stepping (added 2026-12-16)

The user's words: "can you bring back the stepping system in the thing where you can change the speed, like by key semitone etc etc". The one-page window had the snap pills under the speed fader. This layout moved them to Settings, so the Speed tab, where the speed is changed, had no stepping. They come back to Speed, with two buttons that move the speed one step.

- **Where.** One row between the readings and the ruler, headed STEP: the pills `1 %`, `semitone` and `key` (the stored snap), then `-` and `+`. The key's advice ("exact +1 st at RESULT 148.325") moves onto the same row, at the right margin.
  - At 100 %, the readings move up 8 px and the gap over the ruler loses 2 px, so the ruler, the line under it and PRINT ON EXPORT do not move. The tallest everyday footer (TAPE stopped with the standing export warning) still leaves every row whole.
  - Not in the free band under PRINT ON EXPORT: that is the footer's room. A row there would go under the footer after the first step in a stopped TAPE, when the standing export warning joins the guide.
  - STEP is headed at KEY's size (12 px), as the heading on the line over it. `-` and `+` are drawn as bars 10 by 2 px, as heavy as the pills' words; a typed minus is a short thin dash. The pills are 24 px high, as the Live tab's. The advice stands 2 px over the row's middle, clear of the value over the ruler's thumb when the speed is near the ruler's right end.
- **Settings** loses the pills; Glide keeps the row. Each control still has one home.
- **What a step does** is DESIGN 8.5 ("Steps"): the next whole percent, the next whole semitone, or the next exact key landing.
  - Never past 2x in TAPE, nor past -2400 .. +2400 c; nothing with FL at the new tempo, where the advice beside the buttons names FL's tempo instead.
  - The wheel over the ruler steps too. With Shift it moves the fine step, off the grid.
- **Calm.** Nothing new is shown: the readings, RESULT and the ruler move. Each button's tooltip says where it goes ("Up to +2 st: RESULT 157.145") or why it cannot ("TAPE plays up to 2x").
- **Checks.** The tests DESIGN 8.5 and 8.7 call for, the everyday-footer test passing unchanged, and snapshots of the Speed tab at 100 % and 150 %: semitone, key with a tuning, TAPE at 2x, FL at the new tempo, key with no source key (`tabs-46` to `tabs-49` and `tabs-52`).

## Constraints

- The style rules of `deck-style.md` hold unchanged.
- The view model keeps producing the texts; the editor only places them. Texts that are shortened are shortened in the view model, with their tests.
- Each gesture button stays a host parameter; nothing about automation changes.
- No audio-thread code is touched.

## Checks

- The view-model tests pass unchanged, except for the texts shortened above.
- The editor tests find every control of the MS3 window on its tab (a list of all of them, so none is lost).
- Offscreen snapshots are re-made for every state DESIGN 8.7 names, on the tab where that state shows, at 100 % and 150 %.
- The open/close loop and pluginval with the GUI pass.
- DESIGN 8.7 is rewritten to this layout.

## Left to the builder

- The exact spacing inside each tab, and how the prints list scrolls when there are many.
- Whether the tabs are built on JUCE's own tab component or on the Deck's buttons (they must look like the drawing).
- Keyboard focus order.
