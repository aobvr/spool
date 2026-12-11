# Spool Deck: visual style (from aobvr.com)

The user asked on 2026-12-11 for the Deck's window to look "more like my website aobvr.com". This file turns the site's design into rules for the JUCE editor. It is read by PLAN T3.07 (the Deck editor v2) and by any later editor work. DESIGN 8.7 still decides what the window shows and where; this file decides how it looks.

The site's own summary of its look: **the ground is the night, the type the light, the full stop silver.** Behind everything, an out-of-focus night photograph; over everything, a film grain. Monochrome, typographic, calm.

## Colour

| Token | Hex | Use |
|---|---|---|
| night | `#161B1E` | The window's ground. Text on light fills (selected buttons). |
| light | `#ECECEA` | Main text and values; the fill of a selected button. |
| silver | `#C0C2BD` | The accent: the "full stop" square, the read head, the speed thumb, armed states. Use it sparingly. |
| steel | `#9D9F9B` | Secondary text: labels, units, axis labels, unselected button text. |
| slate | `#5D6060` | Quiet text: section headings, disabled text, placeholders. |
| line | light at 28 % alpha | Hairlines: axis lines, minor ticks, outlines of unselected buttons and fields. |
| line strong | light at 60 % alpha | Major ticks, hovered outlines. |
| wash | light at 6 % alpha | Field fills, the panel behind a group, the banked part of the ring. |

- There is no orange any more. What MS1 drew in orange (the selected mode, active buttons, the BEHIND line, the read head) becomes light or silver.
- Warnings keep one functional colour, a muted red (`#D9705E`), used only for real problems: the standing export warning, PRINT INCOMPLETE, a failed file. Everything else is monochrome.
- Contrast: body text and values are light or steel on night. Slate is for headings and disabled text only, never for a value the user needs to read.

## Type

Two families, both under the SIL Open Font License, so they may be bundled with the plugin (keep each font's `OFL.txt` beside it):

- **Instrument Sans**, weight 700, for display: the wordmark, the big status line (TRUE VARISPEED, LOCKED, HOLDING, STARVED, STOPPED) and the main readouts (RESULT, BEHIND). Tight tracking: about -0.03 em at heading sizes and -0.05 em for the wordmark.
- **Inter**, weights 400, 500 and 600, for everything else: values 500, labels and buttons 600, notes 400. Normal tracking.
- **Section headings** (FL IS AT, BPM, TOTAL, KEY, SPEED, PRINT): Inter 600, 11 to 12 px, upper case, tracking +0.12 em, slate.
- **Axis labels and units**: Inter 500, 11 to 12 px, tracking +0.02 em, steel.
- Numbers that change while playing (BEHIND, peaks, the lag) must not jitter: lay digits out in fixed-width cells if the font's figures are proportional.

Font files: `plugins\deck\fonts\` (TTF, embedded as binary data). If they are not there when the editor is built, fall back to the system's Segoe UI with the same weights and sizes, and say so in the build output; never fail the build over a font.

## Shapes

- **Buttons are pills** (corner radius = height / 2).
  - Selected: light fill, night text, Inter 600; a soft shadow under it (the site's: 0 4 px 14 px, black at 30 %).
  - Unselected: no fill, a 1 px line outline, steel text.
  - Hover: the outline goes to line strong and the text to light. Pressed: the fill dims a little.
  - The armed or "special" state (for example PRINT when armed) uses a silver fill with night text, as the site's Contact pill does.
- **Fields** (typed values): a wash fill, a 1 px line outline, the same pill or a 10 px radius, light text; the caret and the focused outline in silver.
- **Groups**: no boxes with heavy borders. Separate groups with space, a section heading and at most a wash panel with a 12 px radius.

## The axis motif

The site's signature is a frequency ruler (20 Hz to 20 kHz) under the wordmark: a 1 px line, minor ticks 6 px long at the line colour, major ticks 11 px at line strong, and small steel labels 19 px below. The Deck has two natural places for it:

- **The SPEED fader** is drawn as such a ruler: the range's ends and its major steps labelled (for example -10, -5, 0, +5, +10 %), minor ticks between, and the thumb a **silver square**, like the site's full stop.
- **The ring and read head** (TAPE): the same ruler from "newest input" to the ring's length; the banked part as a wash fill; the read head a silver square with its lag written beside it.

## Ground and grain

- The ground is night with one or two very large, very soft radial lights in it (light at 4 to 8 % alpha, out of focus), like the site's blurred photograph. Never a hard gradient.
- Over the whole window, a static film grain: a 256 px tile of fine specks generated once at start (not a file), drawn at low opacity (about 6 to 10 %) so text stays crisp. The site animates its grain; the plugin keeps it still, so it costs no repaints.

## The wordmark

The window's title is a small wordmark in the site's manner: **spool.** in Instrument Sans 700, lower case, tracking about -0.05 em, light, with the full stop drawn as a silver square sitting on the baseline. "deck" follows as a section heading (Inter 600, upper case, slate). The plugin's name everywhere else (FL's lists, the window title bar) stays "Spool Deck".

## Motion

Calm and short, or none: a state change may fade over 150 to 200 ms with an ease-out curve (the site uses cubic-bezier(0.22, 1, 0.36, 1)). Nothing moves while it is idle except the meters and the readouts that must.

## Checks

- The offscreen snapshots of every state that DESIGN 8.7 names are re-made in this style and compared by eye with the site (aobvr.com) and with the MS1 snapshots, at 100 % and 150 % scale.
- Every MS1 view-model and editor test still passes: the style changes how things look, not what they say or do.
