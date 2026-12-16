# Spool - design v2

A host-tempo-synced varispeed toolset for FL Studio 2026 and Ableton Live 12, built as VST3 plugins.

Date: 2026-12-09. Status: final design for the build phase. Nothing has been built. This version replaces design v1 (2026-12-08; not published). It folds in three adversarial reviews (not published) (DSP and timing, host engineering, product and user). Every finding and what was done with it is listed in Appendix D. The build plan is `docs/PLAN.md`. MS1 has since been built; Appendix E lists the corrections made after it (2026-12-10). MS1 was released as Spool Deck 0.1.0 on 2026-12-11. The same day the user answered the open questions (section 15) and on the milestones (12.5): Spool Host (MS2) and the Clock experiment (E1) are parked, Live is checked on the installed 12.1, MS3 comes next, and whether MS4 is still wanted is open. Parked material is kept for the record and marked as parked, with the date 2026-12-11.

"Spool" is a working name. The product is two VST3 plugins over one shared engine, plus one optional experiment that is not a plugin:

| Piece | What it is | One line |
|---|---|---|
| **Spool Host** | VST3 instrument | Hosts your synth and makes it generate in "tape time". FL's render-then-Resample trick with the render removed. Parked (2026-12-11): with MS2 (section 15) |
| **Spool Deck** | VST3 effect | The tape machine for audio that already exists: the master, a bus, a track. Readouts in every unit, true varispeed within stated limits, tape moves, and the exact varispeeded master file |
| Spool Clock | ASIO shim driver, experiment only | Runs the whole DAW in tape time. Built only if the user agrees and its spike passes. Parked (2026-12-11): see section 15 |

What changed from v1, in one list (details in Appendix D):

- **Latency and kernel.** One 64-tap kernel live and offline in both plugins, 128 taps for prints. The Host's reported latency now follows from its lowest allowed speed and the hosted plugin's own latency, `L_H = ceil((H + 35) / rho_floor)`: 70 samples at the defaults. v1's fixed 66 samples broke offline renders below half speed. The Deck keeps 66.
- **Timing details.** The hosted chain's latency is mapped through the time map. Block-rate controls are interpolated between knots, so FL's irregular blocks no longer zipper. A closed audio gate keeps the accounting. The hosted plugin's sample time is continuous.
- **Hosting layer.** It is specified against JUCE 9.0.7 as it ships: JUCE's own restart handling is routed through our state machine by a small patch; the gate never works on an instance the audio thread is inside; bulk parameter notices go through the normal edit path; hosted modules are pinned; crash markers cover one call each; offline mode is forwarded per block.
- **Exports.** The held speed is never written into FL's file in the default role. A standing warning shows until FL has said it is rendering. Prints stream during the render and are renamed only when complete. They carry the project name and never overwrite. Their format is chosen once for rekordbox or mixing. The export print is taken before the Master fader, and the window says so.
- **The Deck.** Walls are checked per sample, and the near wall sits at the reported latency. Loop splices are checked by correlation. A short automatic pre-roll replaces the wrong-speed first pass of a faster loop. New states: HOLDING and STOPPED. A Deck saved in TAPE reopens in THRU with a resume button.
- **Controls.** The speed parameter has a taper that gives the CDJ ranges about half of an automation lane. There is an 8 % range. The Host's LOCK switch can no longer change the ratio by being clicked. A hosted sampler's own-speed audio is flagged when it can drift.
- **Scope.** The SHIFT pitch shifter, the Direct engine, the DJ-deck skin, the REC print and most of the Deck's policy options are no longer planned. Route R5 ("FL's tempo is the tape speed") has an ordered recipe, an `.flp` audit tool, and is recommended for audio-only projects. The master modes are renamed R1 to R7 so they cannot be confused with the measurements M1 to M29 or the milestones MS1 to MS5.
- **Build order.** The first drop is Spool Deck 0.1 (calculator, slow tape, exact print), a few days in. Spool Host 0.1 follows as the second milestone.

## How to read this

Evidence marks:

| Mark | Meaning |
|---|---|
| [R-host n], [R-dsp n], [R-ux n] | Section n of `docs/research/host-and-sdk.md`, `dsp-and-analysis.md`, `prior-art-and-ux.md` |
| [P1] .. [P4] | Four earlier design proposals (not published) |
| [J-user], [J-tech] | Two judgments of those proposals (not published) |
| [rev-dsp Fn], [rev-host Hn / mn], [rev-pu PUn] | Finding n of the three design reviews: DSP and timing, host engineering, product and user (not published) |
| [check] | Recomputed or simulated with throwaway Python outside the project (Appendix C) |
| [web] | Read in the named source |
| [local] | A fact about this PC or this user from the user's own notes, read-only |
| [measure Mn] | Not known. Item n of the measurement list (Appendix B). The design states what it does in either outcome |
| [FL 26.2 Mn] | Answered: item n of the measurement list, measured in FL 26.2 on this PC on 2026-12-11. The answer and its evidence are in `docs/measurements/fl-26.2.md` |
| MSn, Tn.mm | Milestone n and task n.mm of `docs/PLAN.md` |

A number after a mark is the section in that document, and a second number is the item in that section: [J-user 9.6] is item 6 of section 9 of the user-value judgment; [J-user S1] is its session 1.

Notation:

| Symbol | Meaning |
|---|---|
| `r` | Speed ratio. Above 1 is faster and higher. Pitch moves by `1200 * log2(r)` cents |
| `Bh` | Host (project) tempo, quarter notes per minute |
| `Bs` | Source tempo declared in Spool Host: the tempo the part is "performed at" |
| `Bo` | Original tempo declared in Spool Deck: the tempo the material was made at |
| `fs`, `fs_p` | Host sample rate; sample rate declared to a hosted plugin (equal to `fs` in v2) |
| `rho` | Source samples per host sample: `r * fs_p / fs` |
| `rho_floor` | The Host's lowest allowed `rho` (setting "Lowest speed", default 0.5). The ratio is clamped to `[rho_floor, 4]` |
| `q` | Spool Host's time map: the source position that corresponds to "host now" |
| `H` | Latency of the hosted chain (synth, plus FX slots if any), in source samples |
| `L_H` | Spool Host's reported latency, `ceil((H + 35) / rho_floor)` host samples: 70 at the defaults (6.4.3) |
| `L_D` | Spool Deck's reported latency, 66 samples |
| `Z`, `W` | Kernel zero crossings per side (32 live, 64 in prints); the kernel's reach in source samples, `W = Z * max(1, rho) / s` with `s` the slow-down cutoff scale of 7.1 |
| `D` | Delay of the control-knot interpolator: the host's maximum block size (7.3) |
| `d`, `C`, `LA` | Spool Deck: how far the read head is behind the newest input; ring capacity; lookahead setting |
| `Lambda` | Length of the host's loop |

Running examples: **140 -> 150 BPM** is r = 15/14 = 1.071429 (+7.143 %, +119.44 cents). **150 -> 140 BPM** is r = 14/15 = 0.933333 (-6.667 %, -119.44 cents). **125 -> 140 BPM** is r = 1.12 (+12 %, +196.20 cents, two semitones less 3.8 cents); it is used where the user's own tempo range matters, because 47 of their 53 recent projects sit between 115 and 135 BPM [J-user 1].

Contents: 1 Intent. 2 The asks. 3 Goals, non-goals, anti-goals. 4 Constraints and physics. 5 Approaches considered. 6 Architecture. 7 DSP. 8 Units and UI. 9 Key and tempo detection. 10 Host specifics. 11 Persistence. 12 Framework, licences, build. 13 Testing. 14 Risks. 15 Questions for the user. Appendix A: the judges' must-fix items. B: measurements. C: checks run. D: review resolution. E: corrections after MS1.

## At a glance

1. **Synth parts (what the user re-renders today).** Put the synth inside Spool Host. Spool Host asks it for `r` times as much audio per block, tells it the source tempo with the project's own beat positions, and resamples the result by `r`. Notes live in musical time, so this needs nothing from the future. It works faster and slower, for any length of time, with about 1.5 ms of latency at the defaults, no capture and no drift. Every edit is heard at once, and the result is exactly the render-then-Resample sound. One caveat is shown in the window: audio that a hosted *sampler* plays at its own speed (a loop or an acapella started by one note) stays on the grid only at offset 0 in TEMPO lock (6.5.13). [P4 3, J-tech 2, rev-dsp, check] Parked (2026-12-11): with MS2. The user slows down full-mix exports, which the print of item 2 covers (section 15).
2. **The full master (the stated goal).** A plugin on the master gets audio FL has already made, at one second per second. Physics allows three true answers, and the design ships all three, labelled. Which one to use depends on the project (2.2):
   - **The exact varispeeded file** (R1). Spool Deck writes it from FL's normal export or from any dropped WAV, in both directions.
   - **A true live audition with FL left at the original tempo** (R2 to R4). Slower works at once, with a visible lag. Faster works on a loop after a short silent pre-roll (half a second to two seconds), or from a banked head start.
   - **FL's tempo as the tape-speed control** (R5). Synths go in Spool Hosts, audio clips in FL's own Resample mode, and Sampler channels get their own pitch; then the project tempo varispeeds every one of those sources exactly, in step with the playhead. In audio-only projects this needs no Spool Host at all. Mixer effects are not time-scaled in R5, and the window says so. Hosts are parked with MS2, and whether MS4, which builds R5's tools, is still wanted is open (2026-12-11, 12.5).
   
   A playhead-locked, sped-up, everything-included live master is only possible by pacing FL itself, which no plugin can do. That is the Clock experiment (R7), and it runs only with the user's consent. The user parked it on 2026-12-11 (section 15).
3. **One number.** Each plugin stores one speed value in cents. Percent, semitones, ratio, the BPM pair and three kinds of Hz are views of it. Typing in any unit never rewrites a declared BPM. The automatable parameter has a taper, so a CDJ range fills about half of an automation lane and a 7-bit controller moves in 2-cent steps near the centre.
4. **Nothing silent.** No mode can drift, play stale audio, or export the wrong file without the window saying so. Every mode is badged TRUE VARISPEED or APPROXIMATION. In the default export role the held speed never reaches FL's file. Until FL has told the Deck that it is rendering, a TAPE speed carries a standing warning.
5. **Order of delivery** (PLAN.md):
   - MS1, Spool Deck 0.1, comes first and within days: the calculator, true slow-down on the live master, and the exact print from a file. Done: released as 0.1.0 on 2026-12-11.
   - MS2, Spool Host 0.1: synth parts in tape time, with Serum 2 in FL 26.2 as the acceptance test. Parked (2026-12-11): not built for now (12.5).
   - MS3: the faster live master, gestures and the export print. Next, after MS1 (2026-12-11).
   - MS4: the whole-project route R5, migration of existing channels, and the key tools. It is built on the parked Host, so whether it is still wanted is open (2026-12-11, 12.5).
   - MS5: Live, on the installed 12.1 (section 15), and refinements.
   - E1, the Clock experiment: only with consent. Parked (2026-12-11): see section 15.

---

## 1. Intent and why

### 1.1 What the user does today

The user makes records in FL Studio and DJs on an XDJ-AZ. They like the "Master Tempo off" sound: speed and pitch moving together, with envelopes, tails, transients and formants all scaled. FL can already do that to an audio clip (Resample stretch mode, clip locked to the project tempo) [R-ux 1.1]. It cannot do it to a part that FL is still generating. So the user does this:

1. Set the project to another tempo (say 125 in a project that will live at 140).
2. Render the synth part to audio.
3. Set the tempo back.
4. Drop the render on the Playlist, switch it to Resample mode, declare its tempo.

The part now plays in time at 140, pitched up 196 cents, with tape character. Any change to a note or a knob means doing all four steps again. The same wish exists for the whole beat: hear and export the finished master sped up or slowed down like tape, without bouncing it and re-importing it each time something changes.

### 1.2 What was asked

In the user's words: "a VST3 plugin that basically does varispeeding based on input", following "the BPM data sent by the DAW" or a typed BPM, with a capture buffer "so that the varispeed can happen as it's going", in "percentage ... cent and semitone ... as well as Hz", "with key detection as well", and "if this can be executed better architecturally then by all means". After learning that FL's Resample mode already covers clips: **"yeah i want fl resampling but as a plugin to avoid having to re render"**. Asked what they re-render and where the plugin should sit: "Synth parts" and "full master is the idea".

### 1.3 What Spool is, in the user's terms

- **Spool Host** goes in the Channel rack where the synth would go, with the synth inside it. It behaves like a Resample-mode clip that is still a live instrument: declare the tempo the part is performed at, and the project tempo does the rest. Or dial a pitch fader in percent, cents or semitones. Nothing is rendered, ever.
- **Spool Deck** goes on the Master (or a bus, or a track). It is a tape deck fed by FL's output: it shows what any speed change will do to pitch and key, plays the mix slowed or sped up as true varispeed inside the limits that a live stream has, does tape stops and returns, and writes the exact varispeeded master file from an export or a dropped file.
- Both show the same strip: BPM pair, percent, semitones, cents, ratio, Hz, and the resulting key with its cents offset and Camelot code.

### 1.4 Why it is two plugins and not one

The capture buffer in the original request resamples audio that already exists. That works for slowing down and for moves that end, and it cannot keep up with a sustained speed-up, because the audio it would need has not been produced yet (section 4.1). The re-render trick works for a different reason: the part is *generated* at another tempo. Only something that controls the generation can do that live. In a DAW the thing that controls a synth's generation is whatever calls its process function, so the plugin has to host the synth. In FL an instrument and an effect are also different slot types, and one binary cannot be both [R-host 6.3]. So: a hosting instrument for parts, an effect for the master, one engine underneath.

### 1.5 What "done" looks like

1. A Serum 2 part in Spool Host, in FL Studio 26.2, sounds like the render-then-Resample result at 125 -> 140, follows edits instantly, automates from FL's last-tweaked menu, survives save and reload, and exports correctly. Parked (2026-12-11): with MS2 (section 15).
2. One normal export, with the print armed, produces the exact 140 BPM (or 110 BPM) tape version of the master as a second file named after the project, with no arithmetic and no second render. If the Master's fader, EQ or pan is not neutral, dropping FL's own file on the Deck gives the exact print instead, and the window says which to use.
3. With FL left at the original tempo, the Deck plays the master slower immediately and faster on a loop after a short pre-roll, as true varispeed, and always shows how old the audio is and which bar is being heard.
4. With synths in Hosts, clips in Resample mode and Sampler channels pitched, typing a new project tempo varispeeds the beat in step with the playhead. For an audio-only project this works with no Spool Host at all, and the Deck lists what to set. Since 2026-12-11 the synth half waits on the parked Host, and whether MS4 is still wanted is open (12.5).
5. Every number the user could want is on the strip, and the key readout is right for any ratio.

---

## 2. The asks, and exactly how the design answers each

### 2.1 A1 to A7

The last column names the PLAN.md tasks that build and verify each answer. PLAN.md section 9 has the full matrix.

| Ask | Answer | Status | Design | Plan |
|---|---|---|---|---|
| **A1** Follow the DAW's BPM | Both plugins read the host tempo every block. **Host, TEMPO lock:** `r = (Bh / Bs) * 2^(offset/1200)`. Pitch follows the project tempo and its automation, as Resample mode does. Sync is structural: there is no control loop that could drift. Tempo steps arrive per block and are interpolated between knots (7.3). **Deck:** one switch says which side of the change the host tempo is on. With FL at the original tempo (TAPE), the host tempo is the source and the result BPM `SOURCE * r` is shown live. With FL at the new tempo (THRU as Inspector), `r = Bh / Bo` | Met | 6.2, 6.4, 7.3, 8.1 | T1.06, T1.10, T2.01, T2.05 |
| **A2** Manual BPM | Two different numbers, kept apart. (a) When the host sends no tempo, a MANUAL host-BPM field takes over in both plugins and the display says MANUAL. (b) "The audio's tempo differs from the project's": the Host has SOURCE BPM (three decimals, halve, double, "= host"). The Deck has a SOURCE field in TAPE (defaults to the host tempo; type the material's own tempo, for example an unsynced 128 BPM track in a 140 project), and ORIGINAL BPM when FL is at the new tempo. For a recorded clip on the Playlist, the exact answer is FL's own Resample mode with TIME locked; the Deck supplies the numbers (ratio, cents, key) that FL does not show | Met | 6.2, 8.1, 10.3 | T1.10, T2.08 |
| **A3** A capture buffer so it happens "as it's going" | Kept where a buffer is the right physics: the Deck's TAPE mode is a 60 s ring (10 to 300 s) read by a resampler. It holds a slow-down with a growing, displayed lag. It holds a speed-up for as long as banked audio lasts, and indefinitely on a loop (with a short automatic pre-roll). It does tape stops, starts and returns. For synth parts the buffer is replaced by generation in tape time, which needs no buffer at all | Met, and improved on | 4.1, 4.2, 6.6, 6.7 | T1.07, T3.01 to T3.04 |
| **A4** Speed-up as well as slow-down | The user's suspicion is right for one case only: a sustained, immediate speed-up of non-repeating audio on a live insert is impossible (4.1). Everything else is possible and built: unlimited in both directions for hosted synths; unlimited in both directions in the printed file; on a looping master after a pre-roll of about `Lambda * (1 - 1/r)`; for `LA / (r - 1)` seconds from a head start `LA`; and for the whole project with FL's tempo (R5) or, if it passes, the Clock experiment. Where a speed-up cannot be honoured the Deck plays at 1.00x, shows STARVED, and shades the part of the fader it cannot reach. Not in v2: riding a finished track up and down like a CDJ *inside* the project. That needs audio the plugin owns and plays; Print writes the file, and FL's Resample clip plays it | Met, with the one physical exception stated and shown | 2.3, 4.1 to 4.5, 6.6.3 | T1.07, T1.08, T2.05, T3.02, T3.03 |
| **A5** Percent, cents, semitones, Hz | One stored, automatable value in cents per plugin, mapped through a taper so it can be ridden from automation and controllers (6.14). Percent, semitones, ratio, BPM pair, length and three Hz readings are typeable views: what A4 = 440 becomes; a from/to pair with presets for 440/432, 44.1k/48k and 33/45 rpm; the equivalent tuning reference. CDJ fader ranges 6 / 8 / 10 / 16 / WIDE / custom. Typing any unit solves for the offset and never rewrites a declared BPM (8.1) | Met | 6.14, 8 | T1.04, T1.10, T2.08 |
| **A6** Key detection, "etc." | The resulting key, cents remainder, Camelot code and equivalent A4 are exact arithmetic from the source key, in the first drop of both plugins, from a typed key (the user's rekordbox key is as good as any detector [R-dsp 4.5]). Detection is layered on as a suggestion: whole-file analysis of dropped files and export captures (MS3), key from the MIDI notes in the Host (MS4), streaming analysis of the Deck input (MS5). Each gives a tuning offset, the top two candidates and a confidence. Snap to semitone or to key, with the BPM that implies (section 9) | Met in stages; typed key first | 9 | T1.04, T1.10, T3.06, T4.04, T5.02 |
| **A7** A better architecture if there is one | Yes. Varispeed the generator's clock for anything that is generated. Keep the buffer for audio that already exists. Write the master's varispeed to a file instead of fighting the host's output stream. Use FL's own tempo as the tape speed where every source can follow it (section 5) | Met | 5, 6.1 | all |

Parked (2026-12-11): where an answer above relies on Spool Host (hosted synths, TEMPO lock, key from the notes) or on the Clock experiment, that part is parked with MS2 or E1 (section 15). The Deck's parts stand.

### 2.2 A8, by use case

A8: FL's Resample behaviour as a plugin, live and non-destructive, with no render and no re-render.

Parked (2026-12-11): Spool Host is parked with MS2, and the Clock experiment (R7) with E1 (section 15). The answers below that rely on them are kept for the record. The user's own workflow, slowing down full-mix exports with their effects, is R1, the Deck's print.

**Instrument parts (today's re-render). Answer: Spool Host. True varispeed, live, both directions, edits heard at once.**

What the user does in FL Studio 2026:

1. Channel rack: add Spool Host where the synth would go (later: from a saved FL preset such as "Spool Serum 2"). For an existing Serum channel, the empty Host shows a short migration recipe (6.5.11); from MS4 an FL channel preset dropped on the Host brings the patch across in one step.
2. Pick `Serum2.vst3` from the Host's searchable plugin list, or drop it on the window. Serum's editor opens. Build the patch as usual.
3. Type 125 into SOURCE in a 140 project. Typing a source tempo switches LOCK to TEMPO (+12 %, +196.2 cents). Or stay in FIXED and dial the offset: "+2 st" is exactly two semitones.
4. Play, edit, automate. To automate a Serum knob, move it with the mouse and use FL's last-tweaked menu.

What is exact: everything the hosted plugin produces, including its internal effects. What is not included in MS2: effects on the channel's mixer insert, which run in project time. FX slots inside the Host come later, and question 2 of section 15 decides when (answered 2026-12-11: they are moot while there is no Host). FL-native effects cannot be hosted at all. What cannot be wrapped: FL-native generators (Sytrus, Harmor, FLEX, FPC). In the user's last 55 projects those are 14 of 199 generator instances; 185 are VST3 plugins, 127 of them Serum 2 [J-user 1]. For a native generator, the honest options are a pitch transposition (not varispeed), the old render for that one part, or a whole-master route below.

Hosted samplers: a synth's own notes, envelopes, LFOs and tempo-synced effects stay in time at any ratio, because timing comes from the notes and the virtual transport. Audio that a sampler plays at its own speed does not: a loop, an acapella or a long one-shot started by one note, or Serum 2's sample oscillator held long. That audio is in time only while the virtual tempo `Bh / r` equals the audio's own tempo, which means TEMPO lock, offset 0, and SOURCE equal to the audio's tempo. With any offset, including a semitone or key snap, it drifts. For example, a 140 loop in a 150 project snapped to +1 st plays at 148.33 BPM and is a 16th late after 9 s [rev-pu PU5, check]. The Host flags this (6.5.13).

**Buses and the whole beat.**

| Situation | Answer | True varispeed? |
|---|---|---|
| A bus of wrapped synths, mixed against other tracks | Hosts, linked to one original tempo (6.9). The bus's own effects are not scaled | Yes for the sources |
| A bus or track that must stay on the grid, unwrapped material | Only moves that return (tape stop, dip, bend) on the Deck, or FL's Resample mode if the material is clips. A held speed on a bus drifts against the mix, and the Deck says so when it is placed on a bus (6.6.6) | Yes for the moves |
| A bus that carries the whole beat | Same as the master, below | - |

**The full master.** Every route, with nothing hidden. "Original" is the tempo the project was made at. (v1 called these M1 to M7; they are R1 to R7 now.)

| # | Route | FL's tempo | True varispeed? | In step with the playhead? | Edits stay live? | Speed-up | Export |
|---|---|---|---|---|---|---|---|
| R1 | **Print**: the Deck writes the varispeeded file from FL's export (armed sidecar), or from a dropped WAV | original | **Yes**, everything. The sidecar is taken before the Master fader, EQ and pan; the dropped-file print is exact for whatever FL exported | not applicable | it is the export | any | exact length, both directions |
| R2 | **Deck TAPE, slower** | original | **Yes**, everything including mixer effects | No: sound falls behind by `(1 - r)` s per second (4 s per minute at 150 -> 140), shown as BEHIND with the bar being heard | Yes, heard late by the lag | - | via R1 |
| R3 | **Deck TAPE, faster, on a loop** | original | **Yes**, everything | No: you hear audio between 0 and one loop old, with its age shown | Yes, within one loop length | Unlimited while the loop runs. Each play starts with a silent pre-roll of 0.5 to 1.7 s for a known loop; an unknown loop plays one pass at 1x first | via R1 |
| R4 | **Deck TAPE, faster, from a head start** | original | **Yes**, everything | Starts `LA` late, then closes | Yes | `LA / (r - 1)` seconds: 2 s buys 28 s at 140 -> 150, 16.7 s at 125 -> 140 | via R1 |
| R5 | **FL's tempo is the tape speed**: Hosts on synths, Resample mode with TIME locked on audio clips, channel pitch on Sampler one-shots, then the new project tempo | new | **Yes for every wrapped synth, Resample clip and pitched Sampler hit.** Mixer effects and FL-native synths are **not** scaled | Yes | Yes | unlimited | normal export |
| R6 | **FL at the new tempo plus a pitch shifter on the master**: the user's own shifter (SoundShifter is on 28 of the last 55 master templates [J-user 1]), set to the cents the Deck shows | new | **No. Approximation** | Yes (the shifter's latency) | Yes | unlimited | normal export of the approximation |
| R7 | **Clock** (experiment): a driver paces FL | original | **Yes**, everything, FL-native devices included | Yes | Yes | unlimited | via R1 |

How close R6 is to true varispeed. This comes from [P3 12.3]'s measurement of a textbook phase vocoder and [P1 3.8]'s judgment; no listening test has been run.

- **About +/-2 %.** A perfect shifter would be nearly indistinguishable in tone, but a real one pays most of its transient smear at any non-zero amount, so it is the wrong trade.
- **About +/-7 %.** A usable preview with softened drums. Time constants are 7 % long: a 300 ms decay should be 280 ms.
- **About +/-15 %.** Audibly a pitch shifter.

FL's own Main pitch does the transposition at note level with no shifter artefacts, and it is real resampling for Sampler one-shots. But it moves no envelope, LFO rate or filter inside a synth [P1 3.8, P3 12.3]. It reaches VST generators as pitch bend, so it depends on each synth's bend range. It also moves audio clips, which in R5 would shift Resample clips twice [rev-pu PU9]. Spool therefore builds no shifter of its own (5.5). The Deck shows the exact cents for the user's shifter, and the Main pitch value only where measurement M11 shows it is safe.

The combination this design recommends depends on the project type [rev-pu PU10]:

| Project | Live while editing | The file |
|---|---|---|
| **Synth project** (the usual case: 127 Serum 2 instances in the last 55 projects) | Build with synths in Spool Hosts. Then R5 makes the project tempo the tape speed for the whole beat: Resample clips and pitched Samplers follow, mixer effects do not. Use TAPE (R2, R3) when the mixer effects must be part of what you hear | R1 |
| **Audio-only project** (24 of the last 55 have no synth [J-user 1]) | R5 with FL's own features and no Spool Host: clip channels in Resample mode with TIME locked at the original tempo, Sampler one-shots on their own channel pitch, then the new tempo. The Deck in THRU is the calculator and the checklist (6.9). TAPE is the check that includes mixer effects | R1 |
| Either, when an approximation at the new tempo is acceptable | R6 with the user's shifter, at the cents the Deck shows | R1 for the true version |
| Either, if the user consents to the driver and the spike passes | R7 | R1 |

The two everyday master jobs, step by step, for a project made at 125 that should be heard and delivered at 140:

- **The file.** Put the Deck in the last slot of the Master. Leave FL at 125. Type RESULT 140 and arm PRINT ON EXPORT. Export as usual. Two files appear: FL's own (the 125 BPM original) and Spool's `<project> <date> [125-140bpm +196c Bm 10A].wav`, 2:40.714 long for a 3:00 song, in the project's print folder.
  - Until MS3 there is no export sidecar: export, then drop FL's file on the Deck's Print panel and press PRINT. The same route is the exact one whenever the Master fader is automated (a fade-out, for example).
- **Hearing it while still editing.** Same Deck, mode TAPE (MS3 for faster).
  - Loop a section and press play. The Deck waits silently for a moment (PRE-ROLL 0.89 s for 4 bars), then plays at 140, true varispeed, from the first note, for as long as the loop runs.
  - An edit arrives within one loop length.
  - To hear it from an arbitrary point without a loop, set a lookahead: 2 s buys 16.7 s.
  - A slower target (110) needs none of this: it plays at once and shows how far behind FL's playhead it is.

**Recorded samples, loops, acapellas.**

| Material | Answer |
|---|---|
| A clip on the Playlist | FL's own Resample mode, with TIME locked to the project tempo. It is exact, live and follows tempo automation [R-ux 1.1]. Spool does not compete with it. A Deck in THRU on that track, set to "FL is at the new tempo", is the readout FL lacks: ratio, cents, resulting key, Camelot |
| Audio coming out of a sampler plugin (Serato Sample, Kontakt, any VST3 sampler) | Host the sampler in Spool Host. Its notes and transport follow exactly. Audio it plays at its own speed stays in time only at offset 0 with SOURCE equal to that audio's tempo, and the Host says when it may drift (6.5.13). Samplers that sync their audio to the host tempo follow the virtual tempo and stay in time |
| Sampler-channel one-shots | The channel's pitch is resampling: set the cents the strip shows. Timing comes from the grid |
| A finished stereo file that should become a slowed or sped-up version | Drop it on the Deck's Print panel and press PRINT |

**Performance moves.**

| Move | Where | Notes |
|---|---|---|
| Tape stop, tape start, dip (slower for a bar, then caught up), bend, return on the bar | Deck, any insert | Natural buffer moves, and they render into the export as heard. A tape start that lands exactly on the grid needs a lookahead of `r * T / 2` on that track (268 ms for a 0.5 s start at 140 -> 150) |
| A pitch dive or rise on one synth that stays in time | Host: automate the offset | Timing belongs to the piano roll, so the notes never leave the grid (hosted-sampler audio excepted, above) |
| A tape-style speed change of the whole project | Automate FL's tempo with Hosts in TEMPO lock, clips in Resample mode and Samplers pitched | True for everything that follows it, and back in sync by construction |
| A held speed that should be in the exported song | Not on the master in the default role: the held speed is for listening and printing, and the window says so when it is automated (6.8.4). Use gestures, Hosts, or R5 | - |

### 2.3 What is impossible, and the chosen workaround

| Impossible | Why | Workaround built |
|---|---|---|
| Sustained, immediate speed-up of non-repeating audio passing through an insert | The read head would need audio the host has not produced (4.1) | Generate faster instead (Host); loop slip with pre-roll; head start; print; FL's tempo (R5); Clock experiment |
| An insert that reproduces render-then-Resample on a synth part | The part reaches the insert already generated at the project tempo and on the grid | Spool Host |
| A held varispeed on a track that also stays on the project grid | A held `r != 1` leaves the grid at `(1 - r)` seconds per second | Hosts (in time at any ratio for note-timed material); moves that return; held ratios belong on the master |
| A plugin that makes FL play the timeline faster | No VST3 or CLAP interface does this, and there is no ARA in FL 26.2 or Live 12 [R-host 2.5, 3] | Set FL's tempo yourself (R5); Clock experiment |
| Time-scaling FL-native effects or generators from a plugin | They cannot be hosted | Deck TAPE and Print scale everything, because they resample the finished signal |
| Conforming a timeline source at X BPM to the project for a whole song on an insert | Fails at every seek and at any start that is not the anchor [P1 3.6] | FL's Resample mode on the clip |
| A held speed on the master written into FL's own export | A slow-down outlasts the song and a speed-up starves (4.4) | Print (R1) writes the varispeeded file beside FL's |
| Keeping a hosted sampler's own-speed audio on the grid under an offset | The sampler plays it at its own speed in source time (6.5.13) | TEMPO lock with offset 0 and SOURCE equal to its tempo; or FL's Resample clip |

Parked (2026-12-11): the workarounds that name the Host or the Clock experiment, with MS2 and E1 (section 15).

---

## 3. Goals, non-goals, anti-goals

### 3.1 Goals

| # | Goal |
|---|---|
| G1 | Remove the synth-part re-render: a hosted synth sounds like render-then-Resample, live, in both directions, with every edit heard immediately. Parked (2026-12-11): with MS2 (section 15) |
| G2 | The exact varispeeded master file from one ordinary export (armed) or one dropped file, in both directions, with no arithmetic by the user |
| G3 | A true-varispeed live audition of the whole master that needs no project changes, honest about lag, age and bounds |
| G4 | FL's tempo usable as a tape-speed control, for projects built with Hosts and for audio-only projects. 2026-12-11: the half for projects built with Hosts is parked with MS2, and whether MS4 is still wanted is open (12.5) |
| G5 | One stored speed value per plugin; every unit a view; key and Camelot readout correct at any ratio |
| G6 | Every state visible: locked, behind, holding, banked, starved, pre-roll, priming, looping, stopped, loading, missing. Every mode labelled true varispeed or approximation |
| G7 | Works in FL Studio 2026 (26.2) first; FL Studio 2025 smoke-tested; Live 12.4 or later as instrument and effect once Live is updated. 2026-12-11: Live is checked on the installed 12.1 (question 3 of section 15), and as an effect only while the Host is parked FL 2025 is not installed here: its smoke test was dropped with the user's acceptance on 2026-12-11 ("yeah if fl 2026 works then fl 2025 is assumed to be working"). |
| G8 | Buildable and verifiable mostly without clicking in a DAW: a framework-free engine library with unit tests, a scripted headless host, validators, FL's command-line render |
| G9 | Something the user can load in FL within days (MS1), and the synth re-render removed in the second milestone. MS1 was released as 0.1.0 on 2026-12-11. Parked (2026-12-11): the second milestone (section 15) |

### 3.2 Non-goals

- Time-stretching or key lock ("Master Tempo on"). That is a different product.
- Competing with FL's Resample mode or Live's Re-Pitch on timeline clips. No file deck with beat grids or warp markers, and no playback of a print inside the plugin.
- A pitch-shifting mode of our own (v1's SHIFT). The user already owns a shifter; Spool shows the exact amount for it (R6).
- The Direct engine (declaring `fs / r` to the hosted plugin). It saves about 0.12x of a synth's CPU at +12 % and cuts notes whenever the ratio moves. It stays on the "later, if CPU becomes a problem" list.
- A BPM detector for arbitrary audio as a core feature. Both tempos are known in the A8 cases; helpers only (9.6).
- ARA (nothing in FL, nothing in Live 12), a Mac build, VST2 or CLAP hosting, multi-output hosted instruments, sidechain inputs. None is blocked by the design; none is in v2.
- Gross Beat-style envelopes, scratching, pattern slots, a DJ-deck skin.
- A capture of the song on disk. No audio is ever stored in plugin state or in side files, except the Print files the user asks for.
- Selling it. Licence choices keep that door open but nothing is built for it.

### 3.3 Anti-goals: these make it a failure even if it technically works

| # | Never |
|---|---|
| X1 | Drift out of sync without saying so. Where sync is promised it is structural (Host, for note-timed material) or absent and displayed (Deck lag, hosted-sampler drift) |
| X2 | Play audio that is not the current project without showing its age. Nothing replaces the live input without a visible state |
| X3 | Let an export produce the wrong file quietly: a "sped-up" file at normal speed, a truncated slow-down, a print shorter than the render, a bounce with a silent part because a hosted synth had not loaded |
| X4 | Lose a hosted synth's patch because the plugin was missing, slow to load, or crashed |
| X5 | Call a pitch shift varispeed |
| X6 | Rewrite a number the user declared (a source BPM, a key) because they typed into another field |
| X7 | Change reported latency while playing, or require FL's fixed-size-buffer option |
| X8 | Limit, clip or normalise a print. Prints are unity gain unless the user has chosen a stated trim for 24-bit prints that would otherwise clip, and that trim is in the file name |
| X9 | Leave a speed change alive outside the project (a driver ratio that outlives the session) |
| X10 | Crash-loop a project on open because of a hosted plugin |
| X11 | Come back engaged where the user cannot see it: a Deck reopened from a project or template is never silently in TAPE with a speed [rev-pu PU14] |

---

## 4. Constraints and the physics

### 4.1 Audio that already exists: one rule

An insert receives one second of audio per second. Let `d` be how far the read head sits behind the newest input sample. Playing at ratio `r` changes it at

```
dd/dt = 1 - r          seconds per second
L_D <= d <= C          L_D = the Deck's reported latency (66 samples), C = ring capacity
```

Every Deck feature is a path for `d` inside that corridor [P1 3.1]. The near wall sits at the reported latency, not at the kernel's reach, so the output is never earlier than the latency the host compensates for [rev-dsp F10]. The kernel itself needs `W + 1` samples: 33 to 35 for a slow-down, 65 at double speed, so 66 covers the Deck's whole range of 0 to 2x. A lookahead `LA` (extra delay the plugin runs with) does not widen the corridor; it moves the resting point to `d = L_D + LA`, which gives `LA` of room to play faster and costs `LA` of output delay. Reporting that delay to the host as latency changes who hides it, not the arithmetic [R-host 2.4]. No VST3 or CLAP interface in FL 26.2 or Live 12 exposes audio ahead of the playhead, and neither host has ARA [R-host 2.5, 3].

**Faster, 140 -> 150 BPM** (`r - 1 = 0.0714`). A bank of `LA` seconds lasts `LA / (r - 1)`; a whole passage of length `T` needs a head start of `T * (1 - 1/r)`. [check]

| Head start `LA` | Lasts at 140 -> 150 | Lasts at 125 -> 140 | Cost |
|---|---|---|---|
| 0 | 0 | 0 | none |
| 0.5 s | 7.0 s | 4.2 s | 0.5 s of delay at every start |
| 1.5 s | 21.0 s | 12.5 s | 1.5 s; the largest latency hosts meet routinely [R-host 2.2] |
| 2 s | 28.0 s (17.5 bars at 150) | 16.7 s | 2 s |
| 5 s | 70.0 s | 41.7 s | 5 s; FL's manual latency control stops here [R-host 2.2] |
| 12 s | 168 s | 100 s | 12 s |
| whole 3:00 song | needs 12.0 s | needs 19.3 s | - |

FL 26.2 took a reported Master latency of 1, 5, 12 and 30 s without re-activating the plugin. Up to 5 s it gave the next slot a PPQ exactly the latency behind, and "Trim PDC silence" removed exactly the latency from the export's head. At 12 and 30 s, longer than the loop, later slots got a wrong PPQ live [FL 26.2 M5]. On the master the answer matters little, because the delay can stay inside the plugin, unreported (6.6.2).

**Slower, 150 -> 140 BPM** (`1 - r = 0.0667`). The sound falls behind FL's playhead at 4.0 s per minute. After a 3:00 song it is 12.0 s behind, holding 4.39 MiB of unplayed audio (48 kHz stereo float), and needs 12.86 s more to finish: the output lasts 192.86 s. Memory is never the limit; the ring size is. The default 60 s ring fills after 15 minutes at this ratio and after 2:00 at half speed (half speed for 3 minutes needs a 90 s ring, 33 MiB). What is lost is agreement with the playhead. [check, rev-dsp F21]

So on a live stream: **slow-down is sustainable and the price is a lag; speed-up is bounded by what is banked.** That is the precise form of the user's hunch in A4.

### 4.2 Audio that repeats: loop slip

If the input repeats with period `Lambda` (FL looping a pattern or a Playlist selection), audio one loop back is the same music as audio now, and the corridor's walls can be stepped through:

- when the read head is about to touch the near wall, it jumps back by `Lambda`;
- when it is a whole loop behind, it jumps forward by `Lambda`.

Both are jumps between equivalent positions of the loop, hidden by a short crossfade [P1 3.5].

- A slow-down starts at once. A speed-up needs one full loop of history before its first jump. For a known loop the Deck waits silently at each play for `(Lambda + 1 beat) * (1 - 1/r) + 20 ms` and then plays at the target speed from the first note: 0.51 s for 4 bars at 140 -> 150, 0.96 s for 8 bars, 0.89 s for 4 bars at 125 -> 140, 1.72 s for 8 bars [rev-pu PU4, check]. For a loop of unknown length the first pass plays at 1x (PRIMING).
- A jump happens every `Lambda / |r - 1|`: every 96 s for a 4-bar loop at either running example, every 64 s for 4 bars at 125 -> 140. [check]
- You hear audio between 0 and `Lambda` old. An edit is heard no later than one loop length after it is made. If it was made within one loop before a jump, the previous pass comes back once, for at most `Lambda / r`.
- `Lambda` is rarely a whole number of samples: 4 bars at 140 BPM and 48 kHz is 329,142.857. The nominal jump uses the exact fractional length.
- But the host places notes and clip starts on whole samples, so consecutive passes are not exact fractional shifts of each other: an event lands +0.143 or -0.857 samples off the nominal jump [rev-dsp F7]. So every splice is checked against the audio already in the ring:
  - the jump is fine-tuned within +/-2 samples to the best correlation;
  - the crossfade gains follow the measured correlation;
  - a splice whose correlation is below 0.9 is refused ("LOOP NOT REPEATING").
  
  The splice error is then limited by the host's sample placement and by how identical the passes are. In FL 26.2 a looping clip's passes sat on whole samples, and at the whole-sample jump seven of eight 50 ms windows matched at a correlation of 1.000000 (-130.9 dB); the eighth held a sound only live playback carried, one frame earlier in the next pass (0.959) [FL 26.2 M4]. For an ideal periodic signal it stays at the reader's floor, -106 dB or better, at r = 15/14, 14/15, 1.12, 2 and 0.5 [check, J-tech 5].
- Passes that differ (free-running LFOs, random phase) meet at the crossfade once per jump, at a level set by their correlation.
- It does not help an export, which plays the song once.

### 4.3 Audio that is being generated: pace the generator

The limit in 4.1 belongs to audio someone else generates. A hosted synth is generated by us. During a host block that spans beats `[P, P + dP)`, the output needs exactly the source audio for beats `[P, P + dP)`. That audio depends only on notes and controller data inside the same beat range, and the host delivers those with this block. How many source samples the range is worth (`rho` times the block length) is only a question of how much the hosted synth is asked to compute. So for any `r > 0` nothing from the future is needed [P4 3.1].

The accounting, with `q` advancing by `rho` per host sample and one invariant, `rendered = ceil(q)` at every block boundary, gated or not (6.5.2):

1. Source samples to generate in a block: `need = ceil(q') - ceil(q)`. Never negative, always within 1 of `rho * N`. The load is even, with no bursts.
2. The newest sample generated has index `ceil(q') - 1 < q'`, so it belongs to a host instant inside the current block. The notes that can affect it have already arrived. True for any `rho > 0`.
3. An event at host sample `m` goes to source sample `ceil(q(m))`: never earlier than what is already rendered, never later than sample 0 of the next chunk.
4. The sound the hosted chain makes for musical time `tau` sits at source index `q(tau) + H`, where `H` is the chain's own latency. The reader therefore reads at `q(t - L_H) + H` and is heard exactly `L_H` host samples after the note, at any ratio. It needs `W + 1` source samples beyond that point, so `L_H` must satisfy `(L_H + 1) * rho_floor >= H + W + 1` at the slowest allowed speed. `L_H = ceil((H + 35) / rho_floor)` does, with one sample of margin: 70 samples for `H = 0` at the default floor of 0.5, 140 at a floor of 0.25 [rev-dsp F1, F2, check]. v1's fixed 66 held only down to `rho = 0.49` for the 64-tap kernel. The clamp that would hold the read point back is now a debug assertion that tests require never to fire.

[J-tech 2] re-derived the causality by hand and re-simulated it independently: zero late events over thousands of irregular FL-like blocks for r from 0.25 to 4, totals equal to the exact rational count over three minutes, and beat positions handed to the hosted synth landing on host beats plus the fixed delay. The DSP review confirmed it again on a literal 64.64 model: 8 ratios, FL-like blocks, `need >= 0`, `rendered = ceil(total * r)` exactly, every event at `ceil(m * r)` in exact rationals, and 3 h at 48 kHz within 1.6e-8 samples of exact [rev-dsp "What survived"].

**The running examples for a hosted synth, 3:00 of source material at 48 kHz:**

| | 140 -> 150 | 150 -> 140 |
|---|---|---|
| Source audio the synth generates | 8,640,000 samples in 168.00 s: 1.0714x real time | 8,640,000 samples in 192.86 s: 0.9333x real time |
| Added latency | `L_H` = 70 samples = 1.46 ms at the defaults, constant, reported | same |
| Drift against the grid | None for note-timed material: a note the host places at time `t` is heard at `t + L_H` by construction | None |
| Audio held in memory | Kernel history and the `q` history only (under 300 KiB) | same |
| Synth CPU | 1.07x normal | 0.93x |
| The same job on a master insert | 12.0 s of head start, or a loop | 12.0 s behind at the end |

Costs: the synth uses `r` times its normal CPU (1.12x at 125 -> 140, 2x an octave up). A slow-down rolls the top off at `r * fs / 2` (22.4 kHz at 150 -> 140, 12 kHz at half speed), which is what tape and the render trick do too.

**The constant-ratio variant** ("Direct": tell the hosted plugin the sample rate is `fs / r` and pass its samples through with no resampler) is exact against the same plugin run natively at that rate and costs 1x CPU. It cannot follow a moving ratio, and for ordinary speed-ups it declares rates below 44.1 kHz (42,857 Hz for 125 -> 140 at 48 kHz), which no synth on this PC has been tested at [J-user S1, J-tech 5]. It is not built (3.2).

### 4.4 The master file: resample the export

An export plays the song once, in order, usually faster than real time. Two true routes to the varispeeded file exist, and neither needs a second render:

- Resample the finished file by `r`. Output length is `ceil(N / rho)` frames, `T / r` in time: a 3:00 master at 48 kHz becomes 2:48.000 at 140 -> 150 (8,064,000 frames, 64.5 MB as 32-bit float stereo), 3:12.857 at 150 -> 140 (9,257,143 frames, 74.1 MB), 2:40.714 at 125 -> 140 (7,714,286 frames). [check, rev-dsp F14]
- Capture the master as it is rendered and write the resampled copy beside FL's own file, streaming, during the render.

The Deck does both (6.8). The capture is taken at the Deck, which in FL sits before the Master's fader, track EQ and pan [rev-host H4]. With those neutral (FL's default), the two routes agree within the kernel's floor; with a fade-out on the Master fader, only the dropped-file print matches FL's file, and the Print panel says so.

A third route makes FL's own file the varispeeded one: report a 12 to 20 s latency for speed-ups and add a time marker for slow-downs [P1 3.7]. It is arithmetically right but rests on unmeasured host behaviour and has two quiet ways to produce a wrong file [J-user S6]. It is not built.

Resampling turns inter-sample peaks into sample peaks:

- **Theoretical worst case.** The sample peak can grow by up to +7.4 / +8.8 / +9.9 dB for 32 / 64 / 128 taps [rev-dsp F13].
- **Typical case.** A few tenths of a dB on bass-heavy material. +1.4 to +3.0 dB on a master that ends in a clipper and has bright hats, which is how this user's master template ends [rev-pu PU13, J-user 1].

So:

- Prints never clip and are never limited. Float prints keep overs as they are. A 24-bit print that would clip gets the trim the user chose once (stated in the name), or is written as float (6.8.5).
- TAPE's live output shows its peak and has a monitor trim, which never applies to prints.

### 4.5 What is possible, in one table

| Situation | Slower | Faster | Why |
|---|---|---|---|
| Live insert, no lookahead | Yes; lag grows `(1 - r)` s/s | No (STARVED) | 4.1 |
| Live insert, lookahead `LA` | Same | For `LA / (r - 1)` seconds | 4.1 |
| Live insert, looping input | Yes, lag bounded by one loop | Yes after a short pre-roll (known loop) or one pass (unknown) | 4.2 |
| Hosted instrument | Yes, unlimited | Yes, unlimited | 4.3 |
| Printed file | Yes | Yes | 4.4 |
| FL's tempo with every source following it (R5) | Yes | Yes | 2.2; mixer effects not scaled |
| Whole DAW on a turned clock | Yes | Yes | A driver sets how fast buffers are requested; experiment E1 |

### 4.6 Host facts that bind the design

| Fact | Consequence |
|---|---|
| VST3 gives one tempo per block, no ramp [R-host 1.1]. FL's blocks follow its tick grid and buffer edges, so their lengths vary from block to block [R-host 1.3] | Tempo and automated values are knots at block starts. The ratio pipeline interpolates linearly between knots, a fixed delay `D` (the maximum block size) behind, then glides (7.3). A per-block ramp that assumes equal blocks is no better than holding the value on FL's blocks [rev-dsp F5] |
| FL feeds variable blocks down to 1 sample; the fixed-size mode adds delay [R-host 1.3] | Everything is decided per sample, including the Deck's walls [rev-dsp F9]. No block-size assumptions. Tests replay FL-like block patterns |
| Neither host has a dependable sample clock: FL's continuous time reads 0; Live's sample position jumps at tempo changes [R-host 0.16] | Only PPQ, tempo, the playing flag and our own sample counters are used |
| In FL's pattern mode PPQ wraps at the pattern length [R-host 1.3]. A switch to a shorter pattern, inside its length, kept the position and changed only the loop points [FL 26.2 M4: one switch, by script] | The Host passes it through (a synth is used to it). The Deck treats a backward jump as a provisional loop and confirms it from the audio |
| FL asks for state on a fresh instance before restoring it, and autosaves during playback; on this PC autosave is set to "Frequently" [rev-host 5]; Live reads parameter values back after a restore [R-host 5.1, 1.4] | `getState` is valid at any moment and never blocks; slot values are synced before a restore returns |
| A latency change can interrupt playback, and Live may not apply it until the transport restarts [R-host 2.1, 2.3] | Each plugin reports one number that changes only while stopped (the Host's when its floor or `H` changes; the Deck's when the reported lookahead changes) |
| An automated parameter must not move another automated parameter (Steinberg), and Live overwrites such parameters [R-host 6.3] | One automatable speed value per plugin. Units are editor views |
| FL's Smart disable can stop a plugin it thinks is idle; it is on globally on this PC and off during rendering [R-host 4.3, rev-host 7] | The Host is note-driven (the case FL handles). The Deck reports an infinite tail in TAPE. "Untick Allow smart disable" is the documented fallback. In FL 26.2 Smart disable never stopped a probe (a generator ringing out after a stop, an effect sounding over silent input, three probes stopped and silent for 3 minutes), and FL never called `getTailSamples`; the probes' own "Smart disable" switch was not recorded [FL 26.2 M6] |
| JUCE 9.0.7's VST3 hosting requires the message thread for a hosted plugin's prepare and state calls, takes a spin lock in its process call, and runs its own reset and re-prepare when the hosted plugin asks for a restart [web, rev-host H2] | The hosted instance has an explicit lifecycle state machine, a gate that never works on an instance the audio thread is inside, and owns the restart path through a patch (6.5.2, 6.5.3) |
| FL's export renders the Master after its fader, track EQ and pan; insert slots come before them [rev-host H4] | The export sidecar says it is pre-fader; the dropped-file print is the exact route (6.8) |
| FL unloads a VST3 module when its last instance goes, and on this PC a plugin thread that outlived its unload crashed FL three times on 2026-12-08 [rev-host H5, local] | Every thread is owned and joined; prints stream and finish inside the render; hosted modules are pinned (6.11) |

### 4.7 Where drift can and cannot occur

| Component | Drift |
|---|---|
| Host | Impossible by construction for everything timed by notes or by the virtual transport, at every ratio at or above the floor. Writer and reader share one time map; notes are heard at host time plus `L_H`; the hosted transport is re-seeded with the host's PPQ every chunk; the hosted chain's latency is mapped through the map. The map is integer arithmetic (64.64 fixed point): after 3 hours at 48 kHz it is 1.6e-8 samples from the exact rational value [check]. No position loop, no relocation logic, no crossfades on seeks. Audio a hosted sampler plays at its own speed drifts under any offset, and the window says so (6.5.13) |
| Deck TAPE | Sync is not promised. The lag is the displayed state. Unity playback at rest is a bit-exact delay; after a move, HOLDING shows any lag that remains |
| Deck THRU | Sample-for-sample with the input; nothing to drift |
| Print | `int64` index plus fraction; exact length |

---

## 5. Approaches considered

### 5.1 The four proposals

| | P1 Real-time insert with a capture buffer | P2 Own the audio (tape per instance, file source) | P3 Capstan: Rack + Master + Clock | P4 Varispeed Host |
|---|---|---|---|---|
| Core idea | Resampling delay line on the insert; lookahead; loop slip; pitch-only fallback | Record the input indexed by PPQ, or load a file; play it back slaved to the host | Turn the generator's clock: host the synth (sample-rate lie first), print the master to a second file, ASIO shim for the whole DAW | Host the synth, generate `r * N` samples per block on a virtual transport, resample back |
| True varispeed of a synth part, live | No (physically out of reach for an insert) | Only after a real-time pass at the source tempo, per edit | Yes | Yes, best specified |
| The master | Good and honest: slower live, loops, bounded speed-up, one-pass export with caveats | True, but one pass behind edits and able to play or export stale audio silently | File exact (Print). Live exact only with the driver | Nothing of its own |
| Biggest strength | Rigour; no files; smallest build; best tape moves; loop slip | Sound follower and reader; file source; whole-file analysis; print hygiene | Answers both halves of A8; Print; the driver idea; measured evidence against pitch shifting | Verified causality; the most complete hosting design; structural sync |
| Biggest weakness | Cannot do today's re-render at all | "A render in disguise"; silent staleness; largest persistence surface | First drop is the sample-rate lie only; hosting under-specified; live master rests on an unproven driver | No master tool |
| [J-user] score | 5 | 4 | **8** (winner) | 7 |
| [J-tech] score | 7.0 | 5.9 | 6.2 | **7.6** (winner) |

### 5.2 The decision

**P4's hosted-instrument engine is the core, for the instrument. P1's corridor engine is the effect, for the master. P3's Print is how the master file is made. P3's driver is an experiment that nothing else depends on. P2 contributes its file source for printing, its analysis and its file hygiene, and its capture workflow is not built.**

Why this, in the order the user's own answers rank things:

1. "Synth parts" is the re-render that exists today. Only hosting removes it, and both judges agree that the hosting must be built to P4's specification: the resampling engine first, parameter slots in the first drop, state and crash safety. P4's engine is also the one that was verified twice.
2. "Full master is the idea." P4 has no master tool and P3's only true live one is a driver. The smallest thing that varispeeds the complete master inside a VST3, mixer effects and FL-native devices included, is P1's corridor engine, and it is almost entirely testable without a DAW. Adding P3's Print gives the exact file with no dependence on how FL treats latency or tails.
3. The staleness that sank P2 is designed out: Spool keeps no position-indexed capture. The one mode that plays audio from an earlier pass (loop slip) bounds its age to one loop and displays it.

### 5.3 Where the judges disagreed, and the call

| Question | [J-user] | [J-tech] | Decision | Why |
|---|---|---|---|---|
| Which proposal "wins" | P3, rebuilt to P4's Rack specification | P4, with P1's engine as companion | Same product either way. This document calls it P4 core + P1 effect + P3 Print, because that is where the code comes from | The two verdicts converge once [J-user]'s three conditions are applied |
| When to spike the driver | Week one, on the real Voicemeeter chain, and do not freeze the master design before it | After the plugins work, on a spare project and the plain interface driver, never first on the Voicemeeter chain | The master design is frozen now in a form that does not need the driver. The spike runs early and in parallel **if the user agrees to a driver at all** (section 15), in [J-tech]'s order: console test host, then FL on an empty project through the Focusrite driver, then the real chain only with the user's go-ahead and a settings backup | The driver needs an elevated install and a device switch on a machine where changing FL's audio device resets mixer output routing. That is the user's decision, not a build step. Clock only adds a mode to the Deck (6.10), so an early or late answer changes nothing else. [J-user]'s real concern, being left without a true sped-up audition, is met by loop slip with pre-roll, lookahead, and R5 |
| Hosted editor | Embedded, pop-out as fallback | Floating window first, embed later | Both are built. Floating is implemented and verified first, tied to the Host's own window. Embedded becomes the default only after it passes with Serum 2, Nexus and Spire on this display; the choice is remembered per hosted plugin | [J-tech] is right about build order and risk; [J-user] is right about what feels like a normal channel |
| Pitch-only mode (SHIFT) | A labelled optional fallback, never the headline; the user already owns a pitch shifter | Keep or drop after an ABX against a true print | **Not built.** The Deck shows the exact cents for the shifter the user already has (R6) | The product review found the ABX would cost the user half an hour to confirm what both judges concluded, and anti-goal X5 makes the mode a liability [rev-pu PU33] |
| Position-indexed capture | Never as a main workflow | A RAM-only tape as a later upgrade of loop slip | Not in v2. Listed under "later" with [J-user]'s conditions attached (RAM only, age always shown, never replaces live input silently) | Loop slip with pre-roll covers the common case with bounded staleness |
| First form of Print | Dropped file feeding Print, plus auto-arm on export | Drop target first; sidecar as a convenience | Drop target in the first drop (MS1; no host dependence, fully headless-testable). The export sidecar comes in MS3, armed explicitly | Agreement. Explicit arming answers the product review's "prints pile up" [rev-pu PU12] |

### 5.4 What was grafted, and from where

| From | Taken |
|---|---|
| P4 | The time map with fractional carry, event placement, fixed reported latency, no position loop, no jump crossfades; TEMPO-lock / FIXED control model with one automatable offset; 128 pass-through slots; missing-plugin state kept byte for byte; crash marker; load state machine with offline wait; real-synth matrix and test fixtures; Link; "keep key" |
| P1 | The corridor model as the Deck's engine; loop slip; lookahead sized to the job with a report on/off switch; the state vocabulary (LOCKED, BEHIND, BANK, STARVED, PRIMING, LOOP) and the corridor meter; the per-mode host instruction line; the closed-form gesture planner with exact landings; "what 440 becomes" as the number for FL's Master Pitch |
| P3 | Print as a second file; the Inspector role for the Deck on native Resample clips; key from the MIDI the Host receives; the probe-fixture idea and the automated FL command-line equivalence render; the day-0 native recipes (10.3); refusal to build a stale-capture workflow; the Clock experiment and its measurements |
| P2 | File source feeding Print; whole-source key and tuning analysis with top two and confidence; BPM helpers (file-name token, exact-loop rule, half/double, three decimals); print hygiene (stable folder, names carrying BPM, cents and key, no tempo metadata by default); the capture-alignment measurement |
| [J-tech] | Snapped `ceil` and integer time map; bit-stable tempo to the hosted plugin; hosted lifecycle as a message-thread state machine; cached state for off-thread `getState`; dirty flag for unslotted edits; commensurate-grid golden tests; fractional loop length for slip |
| [J-user] | The project scan (what this user's projects contain) as the acceptance yardstick; Serum 2 in FL 26.2 as the acceptance test; "export cannot produce the wrong file quietly"; Clock hygiene rules; typed key in every first drop |
| Reviews | Latency from the ratio floor and `H`; knot-interpolated controls; per-sample Deck walls; correlation-checked splices; pre-roll; JUCE restart routing, pinned modules, per-call crash markers, raw-VST3 threading tests; the speed taper; explicit print arming, names and formats; per-project-type recommendation; the `.flp` audit tool (Appendix D) |

### 5.5 Not built, and why

| Not built | Why |
|---|---|
| A sample-rate-lie engine (Direct) as any engine | It cannot ride a fader or follow tempo, it cuts notes on every change, and it declares sub-44.1 kHz rates for ordinary ratios [J-user 9.1, J-tech 8.6]. Its one gain, about 0.12x of a synth's CPU at +12 %, is not worth a probe, a fixture and a measurement [rev-pu PU33]. Later, only if CPU becomes a problem |
| A pitch-shifting mode (SHIFT) | The user owns and uses a shifter; X5 makes a built-in one a liability; it could only ever be labelled APPROXIMATION [rev-pu PU33] |
| A tape (capture) of the song on disk, per instance | A render in disguise that goes stale silently; 69 MB per three minutes per instance; pattern mode overwrites it [J-user 5, J-tech 5] |
| Lookahead export (FL's own file is the varispeeded one) | Two quiet ways to produce a wrong file; depends on FL accepting and trimming 12 to 20 s of reported latency [J-user S6] |
| A background re-render driven by FL's command line | Still a render, and fragile: a second FL process (which on this PC forwards to the running FL and once replaced the user's open project [local]), plugin licences, the audio device [P3 11.2] |
| A position loop, relocation detector or seek crossfade in the Host | Not needed when writer and reader share one map (4.7); they would add pitch deviation for nothing [P4 3.5, J-tech 5] |
| Hosting FL itself as a plugin inside the Host | VST2 only, a DAW nested in a DAW in one process; a curiosity, not a plan [P4 12.5] |
| REC (a real-time capture pass for printing) | Needed only if FL gave no render notification at all [rev-pu PU33]. FL 26.2 gives one, on by default [FL 26.2 M7], so it is not built |
| A DJ-deck skin | On a live insert the Deck cannot be a CDJ going up; a deck skin makes that mismatch louder [rev-pu PU33] |
| Most Deck policy options (QUEUE, PLAY OUT, BRAKE on stop, REFILL, quantise offset, return style, dip return, exponential stop curve, three declick modes) | The defaults cover every walked session; each option doubles a test case [rev-pu PU33]. Each can return on request without redesign |

Every must-fix item from both judgments is resolved or answered in Appendix A. Every review finding is in Appendix D.

---

## 6. Architecture

### 6.1 Shape, and where each piece goes

| Piece | Plugin type | FL Studio 2026 | Ableton Live 12 | Where its audio comes from |
|---|---|---|---|---|
| **Spool Host** | VST3 instrument (sub-categories Instrument, Synth), no audio input, stereo out, MIDI in | A generator in the Channel rack, played from the Piano roll, the keyboard or MIDI; output to its mixer track | An instrument on a MIDI track | A third-party VST3 instrument hosted inside it (later, if wanted: up to four hosted VST3 effects after it, 6.5.10) |
| **Spool Deck** | VST3 effect (sub-categories Fx, Pitch Shift), stereo in and out (mono accepted), no sidechain, no MIDI | Any mixer insert slot. For the master: the last slot of the Master insert | An audio effect on a track, a group or Main | The insert's input stream, as the host plays it. For Print: also a dropped audio file |
| Spool Clock (experiment E1) | Not a plugin: an in-process ASIO driver that wraps the real driver | Options > Audio > Device | Preferences > Audio | The DAW's own output buffers |

One CMake project builds the two plugins from one framework-free engine library (`spool_core`). They are separate `.vst3` bundles because JUCE builds one plugin type per target, and FL treats generators and effects as different slot types [R-host 6.3]. Each exists in two identities: a release identity that the user's projects use, and a development identity with its own plugin codes and name ("Spool Host (dev)") that lives in its own folder (12.4).

Parked (2026-12-11): Spool Host, with MS2, and Spool Clock, with E1 (section 15). Until the Host returns, the Deck is the only plugin built for use. Their design here and below is kept for the record (6.4, 6.5, 6.10).

### 6.2 Modes

**Spool Host**

| Setting | Values | Meaning |
|---|---|---|
| LOCK | `FIXED` (default for a new instance) | `r = 2^(offset / 1200)`. Tempo plays no part in the ratio. A new instance at offset 0 is transparent: the synth sounds exactly as it does unwrapped, `L_H` samples later |
| | `TEMPO` | `r = (Bh / Bs) * 2^(offset / 1200)`. The part behaves like a Resample-mode clip: pitch follows the project tempo |
| Lowest speed (`rho_floor`) | x0.25, **x0.5**, x0.75 | The ratio is clamped to `[rho_floor, 4]`, and the reported latency follows from it (6.4.3): 140, 70 or 47 samples when `H = 0`. A change applies at the next transport stop |

LOCK rules: no click can change what the user hears, and typing a tempo always means what it says [rev-pu PU6].

- **Typing a BPM into SOURCE** always declares the source tempo and switches LOCK to TEMPO. Coming from FIXED, the offset becomes 0, so `r = Bh / Bs_typed`. Already in TEMPO, the offset is kept.
- **Pressing TEMPO** (from FIXED) sets `Bs := Bh / r` and the offset to 0. `r` does not change. A fresh instance therefore starts at `Bs = Bh`.
- **Pressing FIXED** (from TEMPO) sets the offset to `1200 * log2(r)`. `r` does not change.
- **In FIXED**, the SOURCE field is replaced by a sentence: "sounds as if made at 129.630 BPM, plays at 140.000". Clicking it opens the field for a declared tempo [rev-pu PU29].
- When a mode switch changes the automatable offset, it does so as one edit gesture the host sees, because it is the direct result of a click (8.1).

**Spool Deck**

| Mode | FL's tempo should be | What it does | Badge |
|---|---|---|---|
| `THRU` (default) | either | Passes audio, bit-exact, `L_D` samples late. The strip is a calculator and an Inspector (ratio, cents, key), and Print lives here | - |
| `TAPE` | the original | Resamples the stream by `r = 2^(speed / 1200)` through the ring (6.6). Rate range 0 to 2 (speeds above +1200 c show CLAMPED in TAPE; prints take the full range) | TRUE VARISPEED while varispeed is heard; "1.00x (STARVED)", "1.00x (PRIMING)", "PRE-ROLL" or "STOPPED: 1.00x" otherwise |
| `CLOCK` (only if E1 ships) | the original | Sends the ratio to the driver; audio passes through | TRUE VARISPEED |

One switch, **"FL is at: (the original tempo) (the new tempo)"**, tells the Deck how to read the host tempo:

| FL is at | Ratio | The BPM row shows | Used by |
|---|---|---|---|
| the original tempo (default) | `r = 2^(speed / 1200)` | `SOURCE [125.000 (= host)] -> RESULT [140.000]`; typing the result solves for the speed | TAPE (forced), Print, THRU as a calculator ("what would 140 do to the key") |
| the new tempo | `r = (Bh / Bo) * 2^(speed / 1200)` | `ORIGINAL [125.000] -> HOST 140.000` | THRU as the Inspector for native Resample clips and for route R5, where the varispeed has already happened upstream; the cents for the user's shifter (R6) |

Flipping the switch never guesses which way the user is going [rev-pu PU17]:

- **Original -> new** asks "Is FL already at the new tempo?"
  - **Yes:** ORIGINAL takes the last declared value or waits to be typed. The speed is kept as an extra offset.
  - **No, I am about to change it:** `Bo := Bh` and speed := 0. The line says "now set FL's tempo to <Bh * r>", so the total is the same once FL's tempo has changed.
- **New -> original** (including pressing TAPE in that state) sets speed := `1200 * log2(Bh / Bo) + speed`, so the total is unchanged. The line says "set FL back to <Bo>".

In TAPE the left BPM field is **SOURCE** and defaults to the host tempo [rev-pu PU18].

- **SOURCE.** Typing it declares the material's own tempo, for an unsynced 128 BPM track in a 140 project for example. It affects only the RESULT readout and what typing RESULT solves for; the ratio is always the speed.
- **RESULT.** It follows SOURCE. With SOURCE on "= host", RESULT moves when FL's tempo moves while the speed is held, and the line says so ("RESULT follows FL's tempo; speed held at +119.44 c").
- **A host tempo step while TAPE has a speed** shows a hint: changing FL's tempo and the Deck's speed at the same time applies both.

Print is a function, not a mode (6.8). Gestures (6.7) work in TAPE.

### 6.3 Signal flow

Spool Host:

```
 Piano roll / keyboard --notes, CCs, bend--+
 Host transport: PPQ, tempo Bh, playing ---+--> [ Spool Host ]
                                             control knots -> ratio pipeline (7.3) -> rho per host sample -> time map q (64.64)
                                               |- q history (L_H + maxBlock + 1 entries)
                                               |- events placed at ceilSnap(q(event time))
                                               |- virtual transport: host PPQ, tempo vbpm, continuous sample time
                                               |- hosted synth (-> FX slots, if built) renders ceilSnap(q) - rendered samples (gated: silence)
                                               |- source ring (kernel history only)
                                               '- sinc reader at q(n - L_H) + H --> stereo out --> FL mixer track
 128 slot parameters <--> hosted plugin parameters (both directions, message-thread side via the SlotMap)
```

Spool Deck:

```
 insert input --+--> delay L_D ------------------------------------------> out   (THRU, CLOCK, bypass, offline MASTER role)
                |
                +--> ring (60 s) --> reader voice A --+--> crossfade --> monitor trim --> out   (TAPE, real time and offline EFFECT role)
                |    + tag table      reader voice B --+
                |    rate = 2^(speed/1200) * gesture plan; corridor state machine; loop slip with checked splices
                |    (offline MASTER role: rest at d0 = L_D, or L_D + LA with the lookahead reported (6.6.1);
                |     held speed ignored, gestures applied)
                |
                +--> capture FIFO --> print writer thread: streaming 128-tap resample --> <name>.partial.wav --> rename   (armed export sidecar)
 dropped file ---------> decoder (worker) --> print writer: streaming resample --> <name>.partial.wav --> rename        (file print)
                +--> analysis FIFO --> worker: tuning, chroma, key (files and export captures: MS3; the live stream: MS5)
```

### 6.4 Spool Host: the engine

Parked (2026-12-11): with MS2, like the rest of the Host (6.5). `Fix` (6.4.1) is shared with the Deck and was built in MS1.

#### 6.4.1 Arithmetic types

The time map is integer arithmetic, so results do not depend on rounding history or on how the host cuts blocks.

```
struct Fix { int64 i; uint64 f; };          // value = i + f / 2^64
Fix   fromDouble(double x);                 // i = floor(x); f = min((x - i) * 2^64, 2^64 - 1), truncated
                                            //   (the clamp matters: for a tiny negative x the product rounds to 2^64,
                                            //    whose conversion to uint64 is undefined [rev-dsp F21])
Fix   add(Fix a, Fix b);                    // 128-bit add with carry
int64 ceilSnap(Fix a);                      // a.i + (a.f > EPS ? 1 : 0),  EPS = 2^44  (2^-20 of a sample)
```

`ceilSnap` treats a value within one millionth of a sample above an integer as that integer. Without it, a map that lands exactly on an integer (every 16th note at 150 -> 140 and 48 kHz does) falls on either side by rounding luck, which is inaudible but breaks deep-null tests [J-tech 2.3]. With it, event placement equalled an exact rational reference in every run [check, rev-dsp B1].

#### 6.4.2 State

- `q` (Fix): the source position that corresponds to the start of the current host sample.
- `rendered` (int64): source samples generated so far, real or (while gated) silent.
- `qHist`: a ring of the last `L_H + maxBlock + 1` values of `q`, one per host sample. The reader takes its position and rate from it, so the reader can never drift from the map. It is 16 bytes an entry: 130 KiB at an 8192-sample maximum block [rev-dsp F17].
- `knots`: the last few block-start control values with their sample times (7.3), and the glide state.
- `vtime`: the hosted plugin's sample time.
- A stereo float source ring. A fixed-capacity carry list for events (1024).

Initial values: `q = 0`, `rendered = 0`, `qHist` pre-filled with `t * rho_initial` for negative `t` (the reader reads zeros before the start), ring zeroed.

#### 6.4.3 One block

```
process(N samples, host context, events):
  if N == 0: take parameter values, return.                         // empty flush calls [R-host 1.2]

  t0 = our host-sample counter at this block's start
  Bh = host tempo if valid, else the last valid tempo, else the MANUAL value
  if the host PPQ is discontinuous (6.4.4): knots.reset(t0); re-anchor vtime
  knots.add(t0, tempoCents = (LOCK == TEMPO) ? 1200 * log2(Bh / Bs) : 0, offsetCents = amount)

  for j in 0 .. N-1:                                                // 1. ratio and time map, per sample
      x      = knots.valueAt(t0 + j - D)                              // linear between knots, D = max block (7.3)
      c      = glide.next(x)                                          // two-pole smoother, Glide >= 5 ms
      rho[j] = clamp(2^(c / 1200), rho_floor, 4) * fs_p / fs          // + the unity micro-glide (below)
      qHist.push(q)
      q      = add(q, fromDouble(rho[j]))

  need = ceilSnap(q) - rendered                                     // 2. source samples to make now (>= 0)

  if gate != OPEN:                                                  // closed or closing (6.5.2): keep the invariant
      ring.writeSilence(need);  rendered += need
      drop chunk events; remember note-offs of sounding notes; clear the carry list
      flag: send all-notes-off and sustain-off at the first open chunk
  else:
      carried events -> chunk offset 0 (they stay carried if need == 0)   // 3. events
      for each event at host offset m:
          s = max(ceilSnap(qHist[t0 + m]), rendered)
          if s < rendered + need: chunk offset s - rendered   else: carry
      vbpm = (LOCK == TEMPO and offset == 0 and settled) ? Bs              // 4. virtual transport
             : settled ? cached Bh / r_total
             : Bh * N * (fs_p / fs) / (q - qHist[t0])                       // Bh / (mean r of this block)
      vppq = host PPQ + (rendered - qHist[t0]) * vbpm / (60 * fs_p)       // (rendered - qHist[t0]) is in [0, 1)
      for each sub-chunk of at most maxHostedBlock samples:               // 5. generate (6.5.2)
          push changed slot values; hosted.setNonRealtime(host is offline)
          hosted.processBlock(sub-chunk, its events, transport = {vppq, vbpm, vtime, flags and loop points passed through})
          ring.write(sub-chunk);  vppq += length * vbpm / (60 * fs_p);  vtime += length
      rendered += need

  for n in 0 .. N-1:                                                // 6. read, L_H host samples behind the map
      p    = qHist[t0 + n - L_H] + H                                  // H: the hosted chain's latency, source samples
      rhoR = qHist[t0 + n - L_H + 1] - qHist[t0 + n - L_H]
      debug-assert(p + W(rhoR) <= rendered - 1)                       // never fires (4.3); counted in tests
      out[n] = (rhoR == 1 and p is whole) ? ring[p] : sinc(ring, p, rhoR)
      out[n] *= gate fade (5 ms out before a close; 2 ms in once the reader reaches the first sample rendered after a reopen)
```

Properties, each a unit test (13.3):

| Property | Why it holds |
|---|---|
| `rendered == ceilSnap(q)` after every block, gated or not; `need >= 0` and within 1 of `sum(rho)` | By construction. No rounded per-block amounts are accumulated, and a closed gate writes silence instead of skipping [rev-dsp F3] |
| No event is ever late; a carried event is exactly sample 0 of the next chunk | `qHist[t0 + m] >= q` at block start, and `q` is non-decreasing |
| A note the host places at time `t` is heard at `t + L_H` samples, to within one source sample, at any ratio at or above the floor and during glides | The reader's delay is fixed in host samples and reads through the same map, offset by the chain's own latency `H` [rev-dsp F2] |
| The reader never needs a sample that does not exist, for every ratio trajectory in `[rho_floor, 4]` with Glide >= 5 ms | `(L_H + 1) * rho_floor >= H + W + 1`, and the minimum Glide bounds how fast the rate can fall: a +2400 to -1200 c step at Glide 2 ms clamps reads, and at 5 ms it does not [check] |
| Identical output for different block partitions of the same passage when the host tempo and the offset are constant; on tempo or offset automation, a pitch trajectory that does not depend on the block lengths, only on the knot values | The map is integer arithmetic, the glide runs per sample, and knots sit at their true times [rev-dsp F5] |
| At `r = 1` exactly the output is the hosted plugin's output, bit for bit, `L_H` samples later, also after a move away from 1 and back | The micro-glide removes a leftover fraction (below); at integer positions and rate 1 the reader copies the sample [rev-dsp F15] |
| Blocks that need zero source samples (N = 1 with `rho < 1`) are handled | Nothing is rendered; events carry |

#### 6.4.4 Other rules

- **Transport.** The map never stops. It advances whether or not the host is playing, so a key pressed while FL is stopped sounds after `L_H` samples at the tape pitch, and tails ring out. The virtual transport mirrors the host's play state and position. If the host reports no tempo while stopped, the last valid tempo is held. FL 26.2 sends tempo and PPQ in every stopped block. Its stopped tempo is FL's current tempo, which after a stop inside a tempo ramp stayed at the last played value for 24.9 s [FL 26.2 M2].
- **Discontinuities.** A host PPQ that differs from the previous block's PPQ advanced at the previous block's tempo by more than the larger of 1/192 beat and 1 ms is a discontinuity, as is a transport start. It resets the control knots, so a tempo step at a loop wrap stays a step, as it is for a Resample clip, and it re-anchors `vtime`. Nothing is relocated or crossfaded: the next chunk is seeded with the host's new PPQ, so the hosted plugin sees the jump it would see natively.
- **What the hosted plugin is told.**
  - PPQ: the host's, at the chunk's first sample.
  - Tempo: `vbpm` as in step 4. In TEMPO lock with offset 0 and a settled ratio it is `Bs` bit for bit. While the host's tempo ramps, it follows the real relation of beats to source time, which deviates from `Bs` by about 0.06 to 0.2 % during the ramp, because the pitch lags the host by `D` plus a third of the glide [rev-dsp F6].
  - Sample time: `vtime`, which advances by exactly the samples the hosted plugin processes. It is re-anchored to `round(PPQ * 60 / Bref * fs_p)`, with `Bref = Bs` in TEMPO lock and `vbpm` otherwise, only at host discontinuities and after the gate reopens. v1's `PPQ * 60 / vbpm` jumped by up to 20 s when the ratio moved [rev-dsp F6].
  - Playing, recording and looping flags, loop points, time signature and bar start: passed through, since they are in beats.
  - Sample rate: `fs_p`. Offline mode: per block (6.5.5).
- **Bit-stable tempo.** In steady state the hosted plugin gets the same `double` every block. Deriving it from the map each block gave over 400 distinct values in 20 s, which a plugin that compares tempo for equality would read as constant tempo changes [J-tech 2.3].
- **Latency.** Reported as `L_H = ceil((H + 35) / rho_floor)`. The 35 is `W + 1` for the slowest cutoff scale of 7.1 (`32 / 0.95 + 1 = 34.7`), rounded up. It never changes with the ratio. When the hosted chain's `H` or the floor changes, the new value is reported at the next transport stop; until then the floor stays as it was and the window shows PENDING. With a large `H` (a lookahead plugin in an FX slot), the window shows the latency in milliseconds and suggests raising the floor.
- **Unity micro-glide.** When the total ratio is exactly 1 and settled, but `q` has a fraction left over from an earlier move, `rho` is set to `1 + 2^-14` (+0.1 cent) until the fraction wraps to zero. That takes at most 16,384 samples (0.34 s at 48 kHz). The reader then takes the copy path again [rev-dsp F15].
- **Tail.** Four times the hosted plugin's tail plus `L_H` samples; infinite if the hosted tail is infinite. Fixed at activation.
- **No host tempo.** MANUAL replaces `Bh`. In FIXED the ratio does not depend on tempo at all; the manual value only sets the tempo shown to the hosted plugin. With no PPQ either, the virtual transport free-runs from the playing flag.
- **Speed range.** The total ratio is clamped to `[rho_floor, 4]`, and the window says CLAMPED at the limit. A full stop is not a Host gesture: the ratio changes pitch and tape character, never musical time.

Memory: the source ring holds `(L_H + maxBlock) * 4 + 2 * 128` stereo float frames: about 20 KiB at a 512-sample maximum block, 270 KiB at 8192. `qHist` adds 16 bytes per entry. No audio is stored anywhere else.

### 6.5 Spool Host: the hosting layer

Parked (2026-12-11): Spool Host is parked with MS2 by the user's decision (section 15), so it is not built for now. Its design is kept for the record: 6.4, this section, 8.6, 9.5, 11.1, and the Host's rows and scenarios elsewhere. The FX slots (6.5.10) and the structured-exception guard (6.5.6) are parked with it, and route R5 needs it for synths (6.9).

JUCE's hosting classes do the VST3 work (`AudioPluginFormatManager`, `VST3PluginFormat`, `AudioPluginInstance`). JUCE's `HostPluginDemo` is the blueprint for loading, editor and state; by its own comments it passes no audio and does not make instance replacement safe against the audio thread [web, P4 9.1]. The audio path, virtual transport, slots and thread safety are ours. JUCE 9.0.7 also does lifecycle work of its own on a hosted instance, which 6.5.3 takes over [rev-host H2].

#### 6.5.1 Choosing and loading a plugin

- **The plugin list.** No library scan that loads anything. The list is built by walking `C:\VST\VST3` (and any folders added in settings) for `*.vst3` names, without loading a module. On this PC that is 254 single-file modules and 11 bundle folders, Serum 2 being a bundle [rev-host m8]. The list has search, recents and favourites. A `.vst3` can also be dropped on the window, and a file browser covers other folders.
- **Loading.** A module is loaded only when the user picks it. Class enumeration is bracketed by a crash marker (6.5.6). A bundle with several instrument classes shows a short list.
- **Remembering where plugins are.** A UID-to-path map in the settings file is kept from successful loads. Relocating a missing plugin consults it first, then a file-name match. It never mass-loads modules.
- **Creation.** The hosted plugin is created at the host's sample rate and maximum block size, with a stereo main output and every other bus disabled. A mono-only instrument is copied to both channels.
- **Scratch buffers.** They are preallocated for 64 channels. Every call passes buffers sized from the hosted instance's current channel totals, re-read after every lifecycle event, JUCE-initiated ones included. Only the main bus is read [rev-host H2].
- **Block size.** `maxHostedBlock` is the block size the hosted plugin was last prepared with: the host's maximum block at that time, since a later change of the maximum block alone does not re-prepare it (6.5.2). A larger need (a full-size block at `rho > 1`, or a host block above `maxHostedBlock`) is split into several calls, each with its own PPQ.
- **Pinning.** After the first successful load of a module, its DLL is pinned for the life of the process (`GetModuleHandleExW` with `GET_MODULE_HANDLE_EX_FLAG_PIN`). JUCE 9.0.7 reference-counts hosted modules and unloads them when the last hosted instance goes. A synth that leaks a thread, as Splice Bridge did on this PC, would then crash FL at that moment [rev-host H5, local].

#### 6.5.2 Lifecycle state machine and the audio gate

Every call into the hosted plugin other than `processBlock` runs **on the message thread only**, under the state machine: create, destroy, prepare, release, the light `setProcessing`, state, preset and editor calls. JUCE's hosted VST3 asserts the message thread and takes a `MessageManagerLock` in prepare and in both state calls, and its `processBlock` takes a spin lock that prepare holds for its whole duration [web]. Called from another thread while the host's main thread waits, the first deadlocks; left to JUCE's own locking, the second makes the audio thread spin for as long as a sampler takes to prepare.

| State | Meaning | Audio | Leaves when |
|---|---|---|---|
| `EMPTY` | No plugin chosen | Silence | A load is requested |
| `LOADING` | Instance being created and its state applied | Silence; in an offline render the audio thread may wait (6.5.5) | Success: `STANDBY` or `PREPARING`. Not found: `MISSING`. Error or quarantined: `FAILED` |
| `STANDBY` | Instance exists, outer plugin not prepared | Not called | Outer prepare arrives |
| `PREPARING` | Hosted prepare pending or running on the message thread | Silence; in an offline render the audio thread may wait (6.5.5) | Done: `READY` |
| `READY` | Gate open | Normal | Any lifecycle request: the gate closes first |
| `MISSING` | Identity known, module not found. State blob kept | Silence, banner with Locate | Located: `LOADING` |
| `FAILED` | Load error, or this plugin's call was blamed by a crash marker. State blob kept | Silence, banner with Retry once / Load anyway | Retry: `LOADING` |

The gate is two atomics, `gate` (OPEN, CLOSING, CLOSED) and `inAudio`, both used with sequentially consistent ordering (`std::memory_order_seq_cst`, the default, stated in the code). It is a Dekker-style handshake: each side stores its own flag and then loads the other's, which is correct only with sequential consistency; acquire and release are not enough on x86 [rev-host H1, rev-dsp F19].

```
audio thread, per block:   inAudio = true                     // seq_cst store
                           if gate == OPEN: run section 6.4.3 step 5          // seq_cst load
                           else: the gated branch of 6.4.3
                           inAudio = false
message thread, to close:  request a 5 ms output fade; when the audio thread reports it done (an atomic flag): gate = CLOSING
                           if inAudio == false: gate = CLOSED; do the lifecycle work; gate = OPEN when done
                           else: do NOTHING; retry from a timer (every 5 ms); the window says "waiting for the audio thread" after 200 ms
                           (if the host is not calling process at all, the fade is skipped and the gate closes at once)
in the destructor only:    after the host's setActive(false) / release, wait without a bound (VST3 guarantees no process after that)
```

Lifecycle work never runs while `inAudio` is set. v1's version proceeded after a 200 ms cap, which was a use-after-free by specification. The audio thread never waits in real-time mode. A request that arrives while another lifecycle operation is running is queued and runs after it, never inside it; this covers a restart requested from inside the hosted plugin's own `setState` (6.5.3).

Outer callbacks, by the thread they arrive on:

| Outer callback | On the message thread | On any other thread |
|---|---|---|
| `prepareToPlay(fs, maxBlock)` | If the rate and offline mode are unchanged: the hosted plugin is not re-prepared, whatever the maximum block. A larger maximum block only resizes our own rings and is met by splitting the hosted calls (6.5.1). Live re-activates on every latency change [rev-host m16]. FL activates twice at each end of an export (4096 real time, then 4096 offline; after it, 4096 real time, then 1024 real time), so keying on the maximum block would re-prepare the hosted plugin four times per export, where this rule leaves two [FL 26.2 M26]. With Notify off, FL sends no offline setup at all [FL 26.2 M7]. Otherwise close the gate, release and re-prepare the hosted plugin with the host's offline mode, allocate rings, open the gate | Allocate our own rings; post the hosted re-prepare to the message thread; the gate stays closed until it is done |
| `releaseResources` | Close the gate; forward | Close the gate; post the forward |
| `reset` (JUCE's mapping of VST3 `setProcessing(false)`, which may arrive on the processing thread and must be light) | Forward as the hosted plugin's raw `IAudioProcessor::setProcessing(false)` then `(true)`, on the same thread; clear our source ring behind a 5 ms fade. Never JUCE's hosted `reset()`, which is a full deactivate and reactivate [rev-host m2]. FL 26.2 sent every reset on the message thread (23,658 of 23,658). With "Reset plugins on transport" off it sent none at starts, stops, seeks or wraps; with it on, one 3.5 to 27.5 ms before each start or position change. It also resets while stopped when the export window opens, around exports and when MIDI settings change. It can send thousands in seconds (7,733 in 6.176 s, with process calls between them) [FL 26.2 M25]. So the forward never allocates, waits or restarts work per call: resets that arrive with no `process` call between them are merged into one forward (one hosted pair, one ring clear) | Same, on that thread |
| `getStateInformation` | Write our chunks with the cached hosted blob, refreshing it first only if the hosted plugin has reported a change since (below) | Write our chunks with the **cached** hosted blob. Never touches the hosted plugin |
| `setStateInformation` | Parse; apply our settings; create or reuse the instance **synchronously**, apply its state, prepare it if we are prepared, bind slots, sync slot values; return. Our own latency notice is posted to run after the call returns, so the host cannot re-enter us mid-restore [rev-host H2] | Parse; apply our settings; keep the hosted blob as pending (it is what `getState` returns meanwhile); post the load to the message thread |

**The cached hosted blob** is the hosted plugin's `.vstpreset` (component and controller state) from JUCE's `getPreset`, applied with `setPreset` [rev-host m4]. It is refreshed on events only:

- a hosted gesture ends;
- the hosted plugin calls `setDirty` or a parameter changes without a slot;
- the hosted editor closes;
- the transport stops;
- our own message-thread `getState`, if a change was reported.

It is never refreshed while a call into the hosted plugin is on the stack, which also keeps us out of a hosted plugin's own modal dialogs. Until the hosted plugin reports a change, `getState` returns the restored blob byte for byte, so an unchanged patch round-trips exactly. v1 polled every 2 s, which hitched the UI with large states and changed the bytes for unchanged patches. FL 26.2 makes every lifecycle and state call on its main thread, which is JUCE's message thread, in the GUI and in a command-line render. It did not use the other column in any of the 18 logs [FL 26.2 M1], and `getState` came only there (65 of 65 calls) [FL 26.2 M17]. The other column stays for Live (MS5) and for FL paths not tried. The deadlock case of the first paragraph did not arise in FL.

Replacing or removing the hosted plugin: fade out 5 ms, close the gate, do the work, clear the ring, open the gate, fade in 2 ms. **Destruction** of a hosted instance always happens on the message thread, asynchronously when our own destructor runs elsewhere, editor first. JUCE's hosted destructor calls `MessageManager::callSync` and asserts that the editor is already gone [rev-host m16].

#### 6.5.3 Restarts the hosted plugin asks for

When a hosted plugin calls `IComponentHandler::restartComponent`, JUCE 9.0.7 acts by itself on the message thread [rev-host H2, web: `juce_VST3PluginFormatImpl.h` `restartComponentOnMessageThread`]:

- `kReloadComponent`: a full deactivate and reactivate.
- `kIoChanged`: release and re-prepare, which can change the hosted channel layout.
- `kLatencyChanged`: re-reads the latency.
- `kMidiCCAssignmentChanged`: re-reads the MIDI mappings.
- `kParamValuesChanged` and `kParamTitlesChanged`: refresh the parameters.

The heavy ones take the same spin lock as the hosted `processBlock`, so with the gate open the audio thread spins for the whole cycle. When the restart is requested on the message thread, the call is synchronous, so it can arrive re-entrantly inside one of our own calls into the hosted plugin.

Spool owns this path through **a small patch to that one JUCE file**, applied when the pinned JUCE is fetched (12.1). Modifying JUCE is permitted under both the AGPLv3 and the JUCE 9 licence. The patch adds an optional callback on the hosted VST3 instance. When it is set, JUCE hands the restart flags to `HostedSlot` instead of acting on them. `HostedSlot` then:

1. queues the request if a lifecycle operation is already running;
2. otherwise closes the gate (6.5.2) and performs the reset or the release and re-prepare itself;
3. re-reads the channel counts and the latency (a changed `H` is reported at the next stop);
4. rebinds the slots and reopens the gate.

The light flags (titles, values, MIDI mappings) are handled with the gate open. Every restart is logged with its flags and thread, and the real-synth matrix records which synths send which flags [measure M22].

Without the patch the design still holds, more crudely: 64-channel scratch buffers mean a layout change cannot overrun a buffer, and a listener logs the restarts. The cost is that the audio thread spins through a hosted re-prepare, which is a dropout during those (rare) preset loads. That is the fallback if the patch ever fails to apply to a later JUCE.

#### 6.5.4 State order, slots after a restore, and what the host is told

- FL calls `getState` on a fresh instance before `setState` [R-host 5.1]. A fresh instance returns a valid `EMPTY` state, built without touching the disk.
- Slots bind only after the hosted plugin is live. While a load or restore is in flight, slot values arriving from the host are **not** pushed into the hosted plugin. When the restore completes, each mapped slot takes the hosted parameter's value. After that, a slot pushes to the hosted plugin only when its value changes.
- A **synchronous** restore needs no notice to the host. JUCE suppresses edits during `setState` and resynchronises its controller from the processor in `setComponentState` [rev-host 5]. So a host that reads parameter values back after a restore (Live) reads values that already match the hosted plugin, and a stale slot value can never overwrite a restored patch.
- **Asynchronous bulk changes** go through JUCE's normal edit path, one `performEdit` per changed mapped slot, from the message thread, rate-limited to at most 8 per 30 ms. These are a restore that finished after `setState` returned, or a preset change inside the hosted plugin. The limit answers Ableton's warning that bursts lag Live [R-host 6.3]. v1 planned to update the slot values silently and send one `restartComponent(kParamValuesChanged)`. That cannot work through JUCE 9.0.7's wrapper: the wrapper keeps its own controller-side copy of each value, so Live would re-read stale values and could write them back into the synth [rev-host H3].
- What FL and Live do with these edits (undo history, Live's write-back) is measurement M23. If they turn out to flood FL's undo history or misbehave in Live, the fix is an extension of the JUCE patch: resynchronise the wrapper's controller copy from the processor, then send one `kParamValuesChanged`.
- The fake host models Live: after any values-changed notice it reads every slot back and compares (13.4 i).

#### 6.5.5 Offline renders: no silent bounce

**Forwarding offline mode** [rev-host H9]:

- JUCE sets the outer processor's offline flag on every block from the host's process mode. The Host forwards it on every block with `hosted->setNonRealtime(...)`, and JUCE then sets the process mode on each hosted call, so synths that read it per block switch quality.
- Synths that read the mode only at activation get a re-prepare, but only when our outer setup or prepare arrives on the message thread, where it runs synchronously. JUCE 9.0.7's hosted prepare returns early when the rate and block size are unchanged, so the re-prepare releases first.
- When the outer setup arrives on another thread, the mode is forwarded per block only, and the log says "offline mode not forwarded at setup". FL 26.2 did not take this branch in any of the 30 render runs [FL 26.2 M26]; it stays for other hosts.

The reason for this split: in FL, JUCE holds a per-instance lock across `process`, `setActive` and the bus calls. Waiting on the audio thread for a message-thread re-prepare could therefore stall for its whole time-out if FL's main thread touched the same instance meanwhile.

**If a render starts while the hosted plugin is still `LOADING`, or while a required re-prepare (a changed rate or offline mode, 6.5.2) is still pending:**

1. If the rendering thread is the message thread, the pending load is run right there, synchronously.
2. Otherwise the audio thread waits for `READY` on an event, up to 20 s in total. This is the only wait, and it applies only in an offline render to a plugin that is not yet ready. An unchanged setup never re-prepares (6.5.2), so in practice it covers a slow load. If FL's main thread were to block on JUCE's FL lock during the wait, the cap ends it as RENDER INCOMPLETE rather than a hang. In FL 26.2's 30 render runs FL's main thread made no call into the plugin during a render, so the stall did not arise [FL 26.2 M26]. The renders were short (16.9 to 248.1 ms) with light probes, so the cap stays.
3. If that fails, the instance raises a sticky error, "RENDER INCOMPLETE: <plugin> was not loaded". It is shown in red in the window until dismissed, written to the log, and raised as a Windows notification (8.8). It is never a quiet silent part.

A restore that arrives on the message thread loads synchronously. FL 26.2 restores state on its main thread [FL 26.2 M1]: in command-line renders `setState` came 185.7 to 210.5 ms before the first render block. So the wait never triggers for a restore. The proof is a test either way: FL's command-line render of a saved project from a cold start, with a slow-loading fixture (13.5).

#### 6.5.6 Crash safety

| Measure | Protects | Milestone |
|---|---|---|
| **Crash markers, one per risky call.** Before each risky call into a hosted module, a marker naming the plugin identity and the call is written to `%APPDATA%\Spool\markers`; it is deleted when the call returns. The risky calls are module load and factory enumeration, create, `setState` / `setPreset`, prepare and editor attach. A "first seconds" marker is deleted once the audio thread has reported about 2 s of hosted processing without fault. Each marker records the process id and the process creation time, because Windows reuses process ids. A marker left by a dead process blames only the identity and call it names. The decision is made once per plugin identity for every instance in the session, with "Retry once", "Load anyway" and "Retry all in this project". At most one call marker per process is live at a time, so an unrelated crash during a project load no longer quarantines every Host [rev-host H8, rev-pu PU23] | Projects that would otherwise crash on every open, including crashes in the first process calls and when FL reopens an editor that was open at save | MS2 |
| **Missing plugin keeps its data.** If the module is not found or fails to load, the stored blob is kept byte for byte and written back on every save | The patch | MS2 |
| **Pinned modules and owned threads** (6.5.1, 6.11) | FL surviving an unload | MS2 |
| FL's "Make bridged" on Spool Host: wrapper and hosted plugin in a separate process, about 1 to 2 % CPU per plugin [web: FL wrapper manual page]. FL's manual warns that bridged plugins can take the audio interface's focus and stop playback with some drivers, steal keyboard focus, and "can also decrease stability" [rev-host H8] | FL itself, if it works on this PC's ASIO chain. Recommended only after measurement M13 passes. Link does not cross the process boundary | documented option |
| Structured-exception guard around hosted calls. On an access violation the hosted plugin is abandoned, the output fades, and the window says CRASHED and asks the user to save and restart | FL surviving long enough to save | MS5. Parked (2026-12-11): with MS2, because it guards hosted calls only |

Baseline for comparison: when FL hosts Serum directly and unbridged, a Serum crash takes FL down too.

#### 6.5.7 Parameter slots

A wrapped synth that cannot be automated from FL will not replace the normal channel. So the Host exposes 128 generic automatable parameters with stable IDs and a table that maps each to a hosted parameter. The count never changes, which every host handles; a parameter list that changes at run time is not supported by JUCE and is handled badly by hosts [P4 9.6].

| Behaviour | Rule |
|---|---|
| **What counts as a touch** | A begin-gesture from the hosted plugin that arrives while the left mouse button is down over the hosted editor's window, or within 300 ms of a mouse-down there. The check uses `GetAsyncKeyState` and the window under the cursor. More than 8 gestures within 50 ms is a bulk change (a preset load, a chatty plugin), not a touch [rev-host m3]. A **Learn** button makes the next hosted gesture of any kind a touch, for keyboard or wheel edits |
| **Assign on touch** | A touched control with no slot gets the next free slot, and the move is forwarded as a normal begin / perform / end edit on that slot. In FL this makes "Last tweaked" work unchanged. It relies on the wrapper's "Notify about parameter changes", which is normally on [web] |
| **Driven slots** | A slot whose value the host has changed (automation playback or a controller link) is marked "driven" in the state. The Host sees this as a value change it did not originate |
| **A full table** | When all 128 slots are taken, a new touch recycles the least recently touched slot that was never driven, and renames it. If every slot is driven, the window and the slot line show SLOTS FULL and no slot is assigned, so FL's Last tweaked can never point at the wrong parameter [rev-pu PU7] |
| **Clear and Map all** | They never re-target a driven slot without a confirmation that lists the driven slots. "Map all" fills the free slots with the first hosted parameters in order |
| **Host to hosted** | Changed slot values are pushed at the start of each source sub-chunk. FL delivers automation at block starts only, so this is as fine as FL itself |
| **Hosted to host** | Gestures are forwarded per slot, **from the message thread only**. Callbacks arriving elsewhere go through a lock-free queue to a timer. A hosted preset change reaches the host as rate-limited edits (6.5.4). An echo guard stops values bouncing |
| **Unslotted edits** | When a hosted parameter with no slot changes, or the hosted state changes without a parameter, the project is marked dirty and the state cache is flagged for refresh. In JUCE this is `updateHostDisplay` with `nonParameterStateChanged`, which its VST3 wrapper turns into `setDirty(true)` on the host's component handler [web] |
| **Names and values** | A slot's title becomes "Serum 2: Filter Cutoff" on assignment and the host is told. Nothing depends on the host refreshing it: the strip always shows the slot number beside the hosted name [measure M8]. A slot's value text is fetched from the hosted parameter on the message thread only, because JUCE's hosted `getText` takes a `MessageManagerLock`; other threads get the cached text [rev-host m6] |
| **Unmapped slots** | They keep and restore their values, so a state round trip is exact for every parameter, as pluginval's state tests require [rev-host m5] |
| **Tape scaling** | Automation is drawn in host time and applied at the mapped source time. A cutoff automated to 1 kHz sounds at 1.07 kHz at +7 %, like everything else |

#### 6.5.8 MIDI

| Feature | Passed to the hosted plugin |
|---|---|
| Notes, velocity, release velocity; pitch bend, CCs, channel pressure, poly aftertouch | Yes, with offsets remapped through the time map. JUCE's VST3 wrapper turns the host's MIDI-mapping parameters back into MIDI (`JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS`, left on). That adds JUCE's usual block of "MIDI CC" helper parameters (16 channels x 130 controllers, not automatable) after ours, as in every JUCE-built synth; how FL lists them is checked once [measure M8] |
| MPE | Channels pass through untouched (Live sends MPE as channel-per-note MIDI; FL has no native MPE) [P4 9.7] |
| VST3 note expression; FL slide notes and per-note pan/cutoff | No. FL does not provide them to VST instruments either |
| MIDI out of the hosted plugin | Dropped |
| **Keep key** (setting, off by default) | Incoming notes are transposed by `-n` semitones, where `n = floor(total / 100 + 0.5)` is the nearest semitone of the total ratio, so the part sounds in the written key with only the tape character and the cents remainder left. Each note-off is transposed like its own note-on, even if `n` has changed in between. It is a note-number offset, built in MS2 because writing against the beat with a transposed piano roll is daily friction [rev-pu PU25] |

A steady non-zero pitch bend held for more than two seconds while the instance is in TEMPO lock raises a hint: "Constant pitch bend on this channel. If FL's Main pitch is on, untick Enable main pitch for this channel, or the part is shifted twice". "Held" is judged from the last bend received: the hint fires 2 s after a non-zero bend that no centre bend has followed, because FL sends Main pitch as one pitch-bend message per change and nothing while the value holds [FL 26.2 M11]. The hint can add that FL scales Main pitch for a +/-2-semitone bend range (100 c = 4096, no range message), so a hosted synth with another bend range is shifted by a different amount than the clips.

#### 6.5.9 The hosted editor

There are two presentations of the same holder component, both taken from JUCE's demo, and the scale factor is forwarded to both:

- **Floating:** a separate window owned by the host's window.
- **Embedded:** a child of our editor below the strip. Our window follows the hosted editor's size requests.

How each is introduced:

- Floating is implemented and verified first, because it removes child-window, resize and focus problems from the first in-host session [J-tech 7].
- The floating editor's life and visibility are tied to the Host's own window. It opens when the Host's window opens and hides when it closes or hides, so one click on the channel button shows Serum [rev-pu PU24]. Windows hides an owned window when its owner is minimised, but not when the owner is merely hidden, so this tie has to be made explicitly [rev-host m16].
- Its position is remembered per monitor layout, because this PC switches between 5120 x 1440 and other layouts [rev-host m16]. Whether FL destroys or hides a closed plugin window is measurement M24.
- Embedded becomes the default once it passes with Serum 2, Nexus and Spire on this PC's 5120 x 1440 display [measure M9]. The choice is remembered per hosted plugin in the settings file, and an "Edit" button toggles pop-out at any time. A one-line strip option keeps the embedded Serum within the display's 1440-pixel height.
- FL creates the editor before it restores state [R-host 5.1]. The editor therefore has three faces (no plugin, loading, loaded) and rebuilds its child when the hosted plugin arrives.
- FL's own right-click items on a hosted knob (create an automation clip, link to a controller) are missing in the Host, because JUCE's host context offers no context menu [rev-host m7]. MS4 extends the JUCE patch to map the knob to a slot and return FL's menu for that slot. Until then, "Last tweaked" is the route.

#### 6.5.10 FX slots (when the user's answer to question 2 of section 15 calls for them)

Parked (2026-12-11): question 2 is answered. The user slows down full-mix exports with their effects, which the Deck's print covers, and FX slots are moot while there is no Host (section 15).

- **What they are.** Up to four hosted VST3 effects in series after the instrument, inside tape time. They process the source-domain audio before the reader, see the virtual transport, and are scaled like the synth: a 2.0 s reverb becomes 1.867 s at 140 -> 150.
- **What they share.** The instrument's lifecycle machine and gate, and the same 128 slots for their parameters.
- **Their latency.** It adds to `H`, which is mapped through the time map (6.4.3).
- **The cost of a lookahead effect.** Because `L_H = ceil((H + 35) / rho_floor)`, a lookahead or linear-phase plugin makes the Host's latency large: `H = 2048` costs 87 ms at the default floor. The window shows that cost and suggests a higher floor (x0.75: 58 ms).
- **Who they are for.** The user who renders a part *with* its insert effects today.
- **Limit.** FL-native effects cannot be hosted.

#### 6.5.11 Bringing an existing channel into a Host

The re-render pain is on parts that already exist (127 Serum 2 instances in the last 55 projects), so an empty Host is not enough [rev-pu PU8].

- **MS2, the recipe.** The empty Host window shows the steps. FL's Replace keeps the notes and drops the automation links [FL 26.2 M12: Hive, one clip on one parameter]:
  1. In the old channel, save the patch with the synth's own browser.
  2. Save the project. Replace crashed FL once, with the fault in Serum 2 2.1.5.0 [FL 26.2 M12].
  3. Right-click the channel, Replace, Spool Host.
  4. Pick the synth in the Host.
  5. Load the patch.
  6. Re-point automation through Last tweaked. Each clip keeps its old name (for example "Hive - Volume"), which says which hosted parameter to move.
- **MS2, `.vstpreset` in and out.** Drop a `.vstpreset` on the Host to load it into the hosted plugin. "Unwrap" saves the hosted patch as a `.vstpreset`, so a part can leave a Host as easily as it entered.
- **MS4, Adopt.** Drop the old channel's FL preset (`.fst`, from "Save preset as") on an empty Host. The Host reads the VST3 identity and the component and controller state inside it, loads that plugin, and applies the state. FL's wrapper state layout is already decoded in the user's own FL tools [local], which removes the "risky" label P4 gave this. FL's Replace re-targets no automation [FL 26.2 M12], so Adopt keeps its own slot order.

#### 6.5.12 Bypass

Each plugin supplies its own bypass parameter through JUCE's `getBypassParameter()`. JUCE then never calls `processBlockBypassed`, whose default asserts a latency of 0, only clears the output, and would leave notes hanging [rev-host m1]. In the Host, bypass keeps the engine running and the MIDI flowing to the hosted synth, so note-offs arrive and the map keeps time, and fades the output to silence (10 ms) with the latency unchanged. In the Deck, bypass is the THRU path with the same latency, behind a 10 ms crossfade; the ring keeps being written.

#### 6.5.13 Hosted samplers

Material timed by notes or by the virtual transport stays in time at any ratio; audio a sampler plays at its own speed does not, unless the virtual tempo equals that audio's tempo (2.2). The Host therefore:

- treats a hosted plugin whose VST3 sub-categories include "Sampler", or that the user ticks as "plays audio at its own speed", as a sampler;
- shows, for a sampler, the line "audio inside a sampler stays in time only at offset 0 with SOURCE = its tempo";
- replaces STEADY with "OFFSET: sampler audio drifts 0.67 s/min" whenever the offset is not 0, with the drift computed from the offset;
- exempts samplers whose audio follows the host tempo (Serato Sample with Pitch 'n Time on, host-synced Kontakt loops), which the user can tick.

### 6.6 Spool Deck: the engine

#### 6.6.1 Ring, positions, lag

- **Ring.** Stereo float, `C` seconds: default 60, range 10 to 300; 22 MiB at 60 s and 48 kHz. It is one allocation with mirrored guard zones, so the reader has no wrap test. It is allocated and page-touched on a worker thread the first time TAPE is selected, so a Deck that stays in THRU as an Inspector costs no memory. Until the ring is ready the Deck behaves as THRU. Once it exists it is written in every mode, so TAPE can start with history already banked.
- **Positions.** `w` (int64) counts input samples written since prepare. For output sample `n` of a block whose first input sample is `w0`, the newest input that output may use is `w0 + n`, never a later sample of the same block. This makes every decision independent of how the host cuts blocks [rev-dsp F9]. `p` (Fix) is the read position in the same coordinates, and the lag is `d(n) = (w0 + n) - p(n)`.
- **The near wall is the reported latency.** `d >= L_D = 66`, so the bank is `d - L_D` exactly, and the output is never earlier than the latency the host compensates [rev-dsp F10]. The kernel's own need, `W + 1`, is at most 65 in the Deck's rate range of 0 to 2.
- **Resting lag.**
  - `d0 = L_D + LA * fs` while the transport plays in real time.
  - In an offline render, `d0 = L_D` while the lookahead is not reported [rev-pu PU3], and `d0 = L_D + LA * fs` while it is. FL removes exactly the reported latency from the export's head ("Trim PDC silence", on by default here), so with `d0 = L_D` a reported lookahead would cut the first `LA` of the song [FL 26.2 M5].
  - `d0 = L_D` while the transport is stopped, unless the lookahead is reported to the host. In that case the reader stays at `L_D + LA` even while stopped, so a bus stays aligned with the compensation the host applies [rev-dsp F18].
  
  At rest and at ratio 1 the output is the input delayed by `d0`, bit for bit.
- **Rate.** Per sample, `2^(c / 1200) * gesture factor`, where `c` is the knot-interpolated, smoothed speed in cents (7.3) and the gesture factor comes from the planner (6.7). It is clamped to 0 .. 2.
- **Tag table.** It stores entries by write position, not per block. There is one entry every 256 written samples, plus one at every discontinuity (start, stop, seek, wrap) and every tempo step larger than 0.01 BPM. Each entry is `{w, PPQ, tempo, playing}`, and PPQ inside a stride is interpolated from the tempo. It is sized from the ring: `C * fs / 256` entries plus 4,096 for discontinuities, which is 2.8 MB at 300 s and 96 kHz. v1's 8,192 per-block entries covered only 3.9 to 37 s of a 60 to 300 s ring on FL's small blocks [rev-host H6, rev-dsp F8]. Looking up `p` gives the musical position of the audio under the read head. It drives "hearing bar 37.2 / FL at 39.7", the age display, the loop position and "as heard" quantising.
  
  The PPQ is tagged as the host sends it. Behind latent plugins FL already gives the Deck the PPQ of its input, so nothing is subtracted [FL 26.2 M20]. With `L` the latency of the plugins before the Deck, three rules follow from the same measurement:
  - the host's sample position is never used: in a delayed slot it runs 214 to 429 samples ahead of the PPQ until the first wrap, and it wraps at another block than the PPQ;
  - a backward jump followed by a negative PPQ is a wrap seen `L` early; the audio wraps `L` later;
  - the PPQ keeps running for about `L` after a stop, while the delayed audio plays out.
- **`wD`.** The write index of the last discontinuity (transport start, seek, flush). The reader never reads audio older than `wD - d0`. Audio before `wD` belongs to another place in the song, except the `d0` samples just before a transport start: those are the delayed input that THRU would play too, so TAPE at unity equals THRU at every start [rev-dsp F18].

#### 6.6.2 Lookahead

`LA` is one explicit setting, 0 by default. A change is applied only while the transport is stopped; otherwise the window shows it as PENDING. After a start or a seek in real time, the output is silent for `LA` while the bank fills, then plays; the bank then lasts `LA / (r - 1)`. In an offline render an unreported lookahead is ignored (6.6.1), so an export is never shifted by a lookahead left set for auditioning. A reported lookahead stays as real delay, because FL trims exactly the reported latency from the export's head [FL 26.2 M5].

`Report lookahead to host` is **off by default**:

- **Off.** The Deck reports 66 samples and simply runs `LA` late. On the master that is plain output delay, and FL's manual says a delaying plugin on the Master needs no compensation [P1 3.7, J-tech 5].
- **On.** The Deck reports `66 + LA`, so the host aligns the other tracks. A Deck on a bus needs this for exact tape starts; keep it at 0.5 s or less there.

It stays off by default for now. FL 26.2 handled a reported Master latency cleanly up to 5 s: no re-activation, the next slot's PPQ shifted by exactly the latency, and the export trimmed by exactly the latency [FL 26.2 M5]. But on the Master nothing after the Deck needs aligning, a bus was not measured, and Live is measured in MS5. A reportable lookahead stays far below any loop length, because at 12 s and 30 s, longer than the loop, FL gave later slots a wrong PPQ live [FL 26.2 M5].

#### 6.6.3 The corridor state machine (TAPE)

| State | Entered when | What is heard | Window |
|---|---|---|---|
| `IDLE` | Mode THRU, bypass, or the ring is not allocated yet | Delayed input, bit-exact (a plain 66-sample delay) | THRU, or PREPARING while the ring is being allocated |
| `STOPPED` | Transport stopped | Delayed input at 1.00x | `STOPPED: 1.00x`. A hosted synth played through the Deck while FL is stopped is not varispeeded by the Deck [rev-pu PU20] |
| `LOCKED` | Ratio 1, `d = d0` | Delayed input, bit-exact | LOCKED |
| `BEHIND` | Ratio below 1, no loop slip | True varispeed; lag grows `(1 - r)` s/s | `BEHIND 4.00 s - hearing bar 37.2, FL at 39.7 - ring full in 14:00` |
| `HOLDING` | Ratio back at exactly 1 with a lag left over from a slow-down | The input at 1.00x, `n` s late | `HOLDING 3.2 s at 1.00x - (Return)` [rev-dsp F15] |
| `BANK` | Ratio above 1 with audio banked (lookahead, pre-roll or an earlier slow-down) | True varispeed; bank shrinks `(r - 1)` s/s | `BANK 0.62 s = 8.7 s left` |
| `STARVED` | Ratio above 1 requested and the bank is empty | The input at 1.00x. The ratio glides to 1 as the bank runs out | `1.00x (STARVED) - nothing banked`, in the warning colour; the badge is not TRUE VARISPEED [rev-pu PU16] |
| `PRE-ROLL` | Transport start with ratio above 1, at the start of a remembered loop (6.6.4) | Silence, for a stated time | `PRE-ROLL 0.51 s` |
| `PRIMING` | Ratio above 1, loop of unknown length, less than one loop recorded | The input at 1.00x | `1.00x (PRIMING 4 bars - 3.2 s left)`, with the cause when it is a restart ("pattern changed") |
| `LOOP` | Loop slip running | True varispeed | `LOOP 4 bars - audio 2.3 s old (max 7.7 s) - next splice in 0:19` |
| `GESTURE`, `RETURNING` | A stop, dip or bend is in progress, or on its way back | Per gesture | `STOP`, `DIP`, `RETURN in 0.4 bar` |
| `RING FULL` | `d` reached `C` | Resync to rest behind a crossfade, once | flash, then `LOCKED` or `BEHIND` |
| `EXPORT` | An offline render (6.8.4) | MASTER role: delayed input with gestures; EFFECT role: as in real time | `EXPORT (MASTER): held speed not in FL's file` |

The fader shades the part of its range that cannot be honoured now, computed from the bank and the loop state, with the bank's lifetime at the current speed beside it [rev-pu PU16].

Walls are handled predictively, at exact sample indices from closed-form trajectories, with a margin in samples (never "plus one block") [rev-dsp F9]. Samples until the near wall at the current rate is `(d - L_D) / (rate - 1)`. When that falls to the length of the pending action (a slip crossfade, or the sag ramp) plus a 64-sample margin, the action starts. Decelerating linearly from `r` to 1 over `T` uses `(r - 1) * T / 2` of bank, so the sag starts when exactly that much is left (`T` = 50 ms).

Relocations (a second reader voice starts at the new position and the two crossfade, 7.4):

| Relocation | What it does | Used for |
|---|---|---|
| Resync | Jump to `d0` | Seek, RETURN, ring full, a refused splice at the far wall |
| Catch-up | No jump: run at 2x until `d = d0` | Dip's return |
| Loop slip | Jump by `Lambda`, fine-tuned within +/-2 samples by correlation (6.6.4) | Loops (4.2) |

#### 6.6.4 Loop slip

- **Loop length in beats** comes from, in order:
  1. the host's loop points. FL 26.2 sends them in every block from the first, also with no loop (they then span the whole song), and its cycle flag is just the play flag [FL 26.2 M4]. So they can seed the loop length, and the MS1 Deck already takes a jump onto them for the loop wrap rather than a seek (6.6.5), but they do not prove looping: a wrap or the audio must confirm them;
  2. an observed wrap, where `expected PPQ - reported PPQ` at a backward jump is the loop length whether or not the host split the block at the wrap;
  3. a typed length in bars, which Live's Session view needs because clip loops are invisible to plugins there [R-host 1.4].
  
  A value within 0.001 beat of a 16th-note multiple is snapped to it. Behind latent plugins the PPQ wraps `L` samples before the audio does [FL 26.2 M20], so the splice place is taken from the audio and `Lambda`, never from the wrap block.
- **A backward jump is a provisional loop.** It does not resync [rev-dsp F7]. It is confirmed when the audio after the jump matches the audio one span earlier (normalised correlation of at least 0.9 over 50 ms), and dropped (resync) if it does not or if the next wrap shows a different span. This also checks a typed Session-view length: a wrong one shows LOOP NOT REPEATING instead of splicing unrelated audio under a TRUE VARISPEED badge.
- **`Lambda` in samples** is `beats * 60 * fs / Bh`, kept as a `Fix`. It is never a wrap-to-wrap sample count, which alternates between two integers [J-tech 8.8]. Slip needs a constant tempo across the pass; if the tempo moved inside the last pass, slip is off and the window says so.
- **Permission to slip:** `Lambda` known, and at least `Lambda` plus one crossfade of contiguous audio recorded since `wD`. If that history already exists when a speed-up is engaged (the loop has been playing at unity), slip can start at once. `Lambda` must also fit in the ring with a second to spare. A 32-bar loop at 125 BPM is 61.4 s, so the window then says "loop longer than the ring" and offers to enlarge it at the next stop.
- **Pre-roll.** The Deck remembers the last confirmed loop as `{start PPQ, length, song or pattern mode}`. When the transport starts at that loop's start (within one tick) with a ratio above 1, the Deck plays silence for `(Lambda + 1 beat) * (1 - 1/r) + 20 ms`, then plays at the target speed from the first note. By the time the bank runs out, a full loop has been recorded, so the first slip is legal. The one-beat margin leaves room to place the splice; without it the head reaches the wall exactly as the loop completes [rev-pu PU4, check]. A typed loop length pre-rolls every start. Starts elsewhere fall back to PRIMING, or to STARVED if no loop follows.
- **Where the splice goes and how.** The splice is placed in the quietest 20 ms window of the last beat before the wall, found from the audio already in the ring. Before it is made [rev-dsp F7]:
  - the two candidate segments (now, and one loop away) are compared over the crossfade window;
  - the jump is moved within +/-2 samples, with a sub-sample parabolic peak, to the best normalised correlation `c`;
  - the crossfade gains are set from `c` so that `ga^2 + gb^2 + 2 c ga gb = 1` along the fade;
  - with `c` below 0.9 the splice is refused and the window says LOOP NOT REPEATING. At the near wall that means STARVED; at the far wall it means a resync.
  
  The search reads both segments with the same sinc reader, about 0.6 M multiply-adds once per splice. FL 26.2 bears out the observed-wrap rule, the 0.9 threshold and the +/-2-sample tuning: its wraps are jumps of the loop length at block boundaries, its passes and notes sit on whole samples (329,142 or 329,143 samples apart around the 329,142.857 period), and at the whole jump seven of eight 50 ms windows of a looping clip matched at 1.000000 [FL 26.2 M4].
- **If the next wrap contradicts `Lambda`** (a different span, a pattern switch, a seek), loop mode drops, the reader resyncs, and detection starts again. The PRIMING line then gives the cause.
- The window always shows the age of the audio being heard and the bar it comes from. A "Re-prime" button flushes and starts over (anti-goal X2).

#### 6.6.5 Events

| Event | TAPE behaviour |
|---|---|
| Transport start | `wD = w`; the reader sits at `d0` and may read the `d0` samples before `wD`. Then one of three things: a pre-roll (6.6.4), silence for `LA`, or straight audio |
| Transport stop | 10 ms fade, flush, STOPPED. One exception: in an EFFECT-role render, slowed audio still behind the read head plays out first, at the speed it played (a gesture under way finishes as it would play), until the head has passed the last input sample above -90 dBFS; then the fade, the flush and STOPPED. FL ends a song's render with this stop and renders "Leave remainder" only while the output has sound, so a flush there cut the backlog from FL's file (measured 2026-12-12, MS3 checklist item 10) [FL 26.2 M2, M27]. A start during the play-out is a normal start; a host reset, or the host leaving offline mode, ends it with the flush. Only a render found by the offline flag plays out: one found by the message thread or by fast calls (6.8.4) ends at the stop itself, so the stop flushes and the note reports the backlog. (v1's Play out and Brake options for real time are not built [rev-pu PU33]) |
| While stopped | The PPQ is the restart position. It moves only when the song position or the song/pattern mode changes, and at a stop it jumps there in the same block in which the playing flag clears [FL 26.2 M2]. So STOPPED is keyed on the playing flag, and a PPQ change while stopped is never counted as a seek. The stopped tempo is not taken as the tempo at the restart position: after a stop inside a tempo ramp FL kept the last played tempo for 24.9 s, and a readout with SOURCE on "= host" that took it would show that stale value [FL 26.2 M2]. A Deck after a latent plugin sees starts and stops late by exactly that latency (FL's delay compensation), so it enters STOPPED that much later [FL 26.2 M2] |
| Seek while playing | A PPQ jump that is not the known loop wrap counts as a seek. The jump must exceed the larger of 10 ms and 2.5 host ticks, and the mismatch must persist into the next block. The 2.5-tick term keeps tick-quantised PPQ in slow projects from faking seeks in hosts that quantise: one 96-PPQ tick is 10.4 ms at 60 BPM [rev-dsp F18], and 13.4 scenario 9 is the guard. FL 26.2's PPQ is not tick-quantised (exact at 60 BPM): outside wraps and seeks it stayed within 0.0199 sample of the running count, a clamped wrap left the next block up to 0.43 sample low, and the largest other step was +14.0 samples (0.29 ms, in the block after a wrap where the tempo fell from 150 to 140.013) [FL 26.2 M15]. So 10 ms leaves a wide margin. A seek means resync: the lag returns to rest and the bank refills |
| Host tempo change | No effect on the ratio: the tempo change is inside the audio and is scaled with it. With SOURCE on "= host", the RESULT readout follows and the window says so (6.2) |
| A `reset` from the host, or a gap in `process` calls | Treated as a seek |
| Mode or lookahead change while playing | THRU <-> TAPE: at once, behind a 10 ms crossfade (same latency, and at rest the two outputs are identical). A lookahead change: PENDING until the transport stops |
| Empty and one-sample blocks | Return early on empty calls; everything is per sample |

One invariant is designed in and tested: for the same input and the same events, the output does not depend on how the host cuts the blocks.

#### 6.6.6 Placement, output level, and hearing the live signal

- **Placement.** The Deck learns whether it is on the Master or on a bus or track. It reads the track name the host passes through VST3's `IInfoListener`, which JUCE exposes as track properties, when FL sends it; otherwise a visible switch says where it is. FL 26.2 sends it from construction on and again at every change, on the message thread ("Master" on the Master, an insert by its own name). It repeats identical calls in bursts of up to 28, so the Deck logs, and acts, only when the name or colour changes [FL 26.2 M28]. On a bus, TAPE's instruction line says "a held speed drifts this track 4.29 s/min against the others: use gestures, or Hosts" [rev-pu PU19]. Hosts apply only if the Host is built, and it is parked with MS2 (2026-12-11).
- **Output peak and monitor trim.** TAPE's real-time output shows its peak beside the corridor meter, because resampling a limited master can push sample peaks above 0 dBFS (4.4). A monitor trim (0, -1, -3, -6 dB) applies to TAPE's live output only, never to prints, so X8 holds [rev-dsp F13].
- **Hold to hear live.** While held, a button crossfades to THRU (10 ms). The ring and the read head carry on underneath, so letting go returns to exactly where TAPE would be. This is A/B while tweaking, without leaving TAPE [rev-pu PU32].

### 6.7 Spool Deck: gestures

Gestures are closed moves planned in closed form. They are piecewise-linear rate segments with breakpoints at exact samples, independent of block edges, integrated in `Fix`. The last sub-sample of error is glided away, and the position is snapped to an integer when the move locks, so unity afterwards is bit-exact again [P1 5.2].

| Gesture | Parameter | Behaviour |
|---|---|---|
| **Stop / start** | `stop` on, off | **On:** the rate ramps to 0 over the stop time (linear; pitch falls as `1200 * log2(1 - t/T)`). Below 5 % speed the gain follows the rate, so the stop does not end on a DC step. While stopped the output is silent and the head is parked. **Off:** the head is placed and the rate ramps from 0 to the held speed `r` over the start time `T`. A spin-up covers `r * T / 2` less ground than steady playback would, so to land in sync the head must start `r * T / 2` ahead: 268 ms for `T` = 0.5 s at 140 -> 150, 250 ms at unity. With less bank than that, the start ends late by the difference and Return takes over [rev-dsp F21] |
| **Dip** | `dip` on, off | Rate `x` (default 0.5) for a set length (default one bar), then back by catch-up at 2x. The catch-up lasts `(1 - x)` of the dip length (half a bar at x = 0.5, 0.75 bar at x = 0.25) and lands exactly on the input, with nothing dropped and no bank needed [rev-dsp F21] |
| **Bend** | `bend`, -1 .. +1 | A momentary offset of up to the bend range (default 4 %), like a jog nudge. Faster needs a bank. The lag or lead it leaves is the point of the gesture; Return clears it |
| **Return** | `return` trigger | Back to rest by a splice on the next beat or bar *as heard* (found through the tag table), behind the normalised seek crossfade |

- **Triggers are latched.** A rising edge of `stop`, `dip` or `return` is remembered until the planner consumes it, so a pulse shorter than a block is never lost. JUCE applies only the last automation point of a block, so an edge can arrive up to one block late (10.7 ms at 512 samples and 48 kHz). Gestures quantise musically anyway [rev-host m12].
- **Exact landings on a track inside a mix** need the lookahead reported to the host (6.6.2), so the track stays aligned: 268 ms for a 0.5 s start at 140 -> 150. On the master nothing needs to align.
- **Gestures render into an export as heard**, in both export roles. Offline they are planned from the offline resting lag of 6.6.1: from `d0 = L_D` while the lookahead is not reported, so a tape start lands `r * T / 2` late and Return splices back at the next bar [rev-pu PU3]; from `d0 = L_D + LA * fs` while it is reported, which FL trims from the export's head [FL 26.2 M5]. No gesture was measured in FL. A held speed does not render into FL's file in the default role (6.8.4).

### 6.8 Print

Print makes the varispeeded file. It is the answer to "full master" that is exact in both directions and cannot be wrong quietly.

#### 6.8.1 One code path

- **The job.** A print job resamples a stream of source frames by one constant ratio with the 128-tap kernel and writes a WAV at the source's sample rate.
- **It streams.** A constant ratio needs only `W` frames of lookahead, so frames are resampled and written as they arrive, whether from a decoded file or from the export capture. There is no temporary capture file and no post-pass that could outlive the render or the plugin [rev-host H5].
- **Length.** The output is `ceil(N / rho)` frames, reading zeros past the end of the source: 9,257,143 frames for 3:00 at 14/15 [rev-dsp F14].
- **Atomic naming.** The writer writes `<name>.partial.wav`. It patches the header and renames the file to its final name only when the stream is complete, so a crash never leaves a complete-looking print. A `.partial.wav` left by a crash is listed in the Print panel at the next load, with its length and "incomplete".
- **The writer thread** is owned by the Deck instance and joined in its destructor. Finishing takes milliseconds, because only the kernel tail and the header remain.
- **Never overwrite.** Names that exist get a counter (6.8.5).

#### 6.8.2 File print (MS1)

1. Drop a WAV, AIFF, FLAC or MP3 on the Print panel, or press Browse. The file is decoded on a worker and **loaded into the panel**. The panel shows its length, sample rate, true peak, and the BPM suggestions of 9.6 for naming; from MS3 also its detected key.
2. Press **PRINT**. The ratio is the strip's current total. A list of further speeds can be added ("140 and 110").
3. A speed of exactly 0 is refused with "nothing to print at 1.00x" [rev-pu PU24].
4. Prints go to the print folder (6.8.5). "Beside the source" is an option, so a print never lands in a music library by surprise.

This route is exact whatever the Master strip does, because it resamples the file FL actually exported. Browse starts in the last folder used. A "Print FL's last export" button is not offered for now: no record of FL's last export folder was found where a plugin could read it [FL 26.2 M27]. FL's Browser delivers full paths to a plugin window, so files picked there should drop on the Print panel too; that was not tried on the Deck [FL 26.2 M16]. Drops from Explorer are not measured, and Browse covers them.

#### 6.8.3 Export sidecar (MS3)

1. **Arming.** `PRINT ON EXPORT` is a visible toggle with the target shown ("PRINT ON EXPORT 140.000 [armed]"). The calculator never arms it. When TAPE is engaged with a speed, the sentence beside PRINT ON EXPORT offers to arm it. A render shorter than 10 s (a bounce of a clip or a pattern) is skipped with the note "short render skipped" [rev-pu PU12].
2. **Conditions.** An offline render is detected (6.8.4), the role is MASTER, the toggle is armed, and the speed is not 0 at the render's start.
3. **Capture.** The audio thread writes the frames of the Deck's main input to a lock-free FIFO (2 s). In an offline render the audio thread waits when the FIFO is full; blocking is acceptable in a render, and dropped audio is not [J-tech 5]. The print writer streams the resample (6.8.1).
4. **What it captures.** The Deck sits in an insert slot, so the capture is **before FL's Master fader, Master track EQ, pan and stereo separation**. FL's export includes them [rev-host H4]. With them at their defaults the print is the resample of FL's file. With a fade-out on the Master fader it is not. The Print panel therefore always says: "The export print is taken before the Master's fader, EQ and pan: keep them neutral, or print FL's exported file." The command-line test of 13.5 proves this warning on a project with Master fader automation.
5. **Head trim.** Frames before the render's musical start are dropped, so the print lines up with the resample of FL's file. The number of frames comes from the first available of:
   1. the presentation latency (VST3 `IAudioPresentationLatency`, reached through JUCE's `VST3ClientExtensions::queryIAudioProcessor` [web]): the input value, the last one received before the first offline block. In a render it equals, to the sample, the frames before the musical start at the plugin's input (0, 48,000, 240,000, 576,000 and 1,440,000 in the measurements). The output value is the device's latency (3291 at 48 kHz, 6377 at 96 kHz) and is ignored. The input value reads the same with "Trim PDC silence" on and off, so the print matches FL's file only with the trim on, as 10.1 advises [FL 26.2 M7];
   2. the first offline block that is playing and whose PPQ reaches the render's start within a small tolerance, from the tag table. Behind a latent plugin FL first sends `L - 429` samples of stopped offline blocks at PPQ 0, and sets the playing flag 2 ticks (429 samples) early, at PPQ -0.0209. At the true start the block PPQ read -8.6e-15 and -9.3e-13, so a strict PPQ >= 0 test would pick the next block, 214 samples late [FL 26.2 M20, M7];
   3. otherwise no trim, with "head not trimmed: N samples" on the tile.
   
   It is never decided by sample values, because a song can start in silence [rev-host H4].
6. **When the capture ends.**
   - In an offline render, only when the host leaves offline mode, re-prepares or resets the plugin, or destroys it. A pause in `process` calls does not end it, because an offline render runs at the pace of its slowest plugin [rev-dsp F16].
   - After 2 s without calls, the writer finalises the file provisionally, so it can be found at once, and reopens and extends it if the render resumes.
   - At the end, the length is checked against the PPQ span the tag table saw. On a mismatch the tile says **PRINT INCOMPLETE** in red and a Windows notification is raised (8.8).
7. **The speed used** is the value at the render's start. If the speed moves during the render, the print still uses the start value, and the tile says "speed moved during the export at bar X; this print is at +119.44 c" (6.8.4).

#### 6.8.4 What FL's own file contains

**Export role** (one setting, on the Settings tab: the PRINT row):

| Role | In an offline render the Deck's output is | Print |
|---|---|---|
| `MASTER` (default) | The input with gestures applied, from the offline rest of 6.6.1 (`d0 = L_D`, or `L_D + LA * fs` while the lookahead is reported). The held speed and its automation are **ignored**, so FL's own file is always the complete song at its original tempo | The armed sidecar (6.8.3) |
| `EFFECT` | What TAPE would play, speed and speed automation included. For a Deck used as an effect on a bus | None |

Why MASTER is the default: with FL at the original tempo, FL's own file cannot be made right by a live-stream engine. A speed-up would starve and play at normal speed; a slow-down would be cut short by the lag. So in MASTER role the Deck never lets either into FL's file, and the tape version is a second file that is complete by construction.

Nothing about this is silent:

- **While TAPE has a speed, the sentence beside PRINT ON EXPORT says** what an export will write. Not armed: "FL's export stays at 125.000 BPM. Arm this to also get 140.000." Armed: "Your export also writes the 140.000 BPM print." In EFFECT role: "EFFECT role: FL's own file gets what TAPE plays."
- **When the speed is automated** (the Deck sees it change during playback without a gesture in its window), in MASTER role the line says: "Automated speed is heard live but is not rendered into FL's file in MASTER role. For moves that should be in the song use Stop, Dip and Bend, or switch to EFFECT role" [rev-pu PU2].
- **After a MASTER render in which the speed moved:** "Speed automation was not rendered (MASTER role)", sticky.
- **After an EFFECT render:**
  - if a backlog was left at the end: "N s of slowed audio were cut at the end". N is the input the read head had not reached when the render ended, over the ratio;
  - if a speed-up starved: "speed-up played at 1.00x from bar X".
  
  In EFFECT role the Deck reports a tail equal to the ring capacity at activation. FL 26.2 never called `getTailSamples` [FL 26.2 M6], so that tail is not what keeps a backlog in FL's file. "Leave remainder" kept a generator's release until it had fallen to about -86 dBFS, and "Cut remainder" cut it at the song end [FL 26.2 M27]. The EFFECT-role export test confirmed this on 2026-12-12 (MS3 checklist item 10): at the song's end FL cleared the playing flag and kept calling `process`, the Deck faded and flushed at that stop, and FL ended the remainder 0.475 s after the song's end. About 4.4 s of slowed audio were cut, and no note appeared. So in an EFFECT-role render the stop plays the backlog out first (6.6.5), and "Leave remainder" keeps it in FL's file: with the play-out built, the same export ran 4.72 s past the stop and matched the slowed original to -113 dBr below 16 kHz (2026-12-12, MS3 checklist item 10, second run). FL judges the remainder after the Master fader: with that fader at 0 it ended the render 600 samples after the stop while the Deck still played. With "Cut remainder", or when the render ends during the play-out, the note says what was cut.

v1 offered to "decide per render" instead [rev-pu PU2]. That is not built. The Deck cannot know at a render's start whether the speed will move later. Switching mid-render cannot reproduce "as heard" when the speed at the start was not 0. Gestures are the moves designed to render.

**Knowing that an export is happening** [rev-pu PU1]. The MASTER role needs the Deck to know it is rendering. Three detectors are used, and each logs when it fires:

1. **The offline flag.** FL's wrapper delivers it when "Notify about rendering mode" is on. Its default is on in FL 26.2: every render block carried the flag, and `setupProcessing(offline)` arrived on the main thread 0.6 to 4.4 ms before the first block [FL 26.2 M7]. This is the primary detector.
2. **`process` running on the message thread.** FL 26.2 did not render on its main thread (0 of 97,566 render blocks) [FL 26.2 M1]. It stays only as a cheap check for other hosts; in FL the Deck relies on detectors 1 and 3.
3. **Calls arriving at least 1.5 times faster than wall-clock time, sustained for 2 s.** This one is late by design: it can leave up to 2 s of TAPE output at the head of FL's file. If it is the detector that fired, a sticky note says so. It stays for a user who unticks Notify: FL 26.2's renders ran 27.2 to 545 times real time, so its 2 s of audio pass in at most 74 ms, and the 2 s head remains [FL 26.2 M7].

Until a render notification (detector 1) has been seen in this FL session, TAPE with a non-zero speed shows a standing line in the warning colour: "FL has not yet told Spool when it exports. Switch to THRU before exporting, or check that Notify about rendering mode is still ticked in the wrapper (FL's default)." The line clears for the session after the first notified render. An FL command-line render with the option off is part of 13.5.

#### 6.8.5 File rules

- **Format, asked once.** At the first print the Deck asks "Prints are for: (rekordbox / XDJ-AZ: 24-bit) (mixing: 32-bit float)" and remembers the answer in the settings file. The XDJ-AZ did not play this user's 32-bit float exports; they had to be converted to 24-bit [local, rev-pu PU13].
- **Overs, also asked once.** For 24-bit, the same question asks what to do when a print would clip: "(trim by the overshoot, stated in the file name) (write 32-bit float instead)". With a trim, the file name carries it, for example `[24b -2.3dB]`. Prints are otherwise unity gain, never limited or normalised (X8).
- **Peaks.** The tile shows the print's peak beside the source's own true peak, so overs that were already in the master are visible as such.
- **Names.** `<project> <yyyy-mm-dd hhmm> [125-140bpm +196c Bm 10A].wav`: the BPM pair, cents, and the resulting key when known. FL's unshifted file can therefore never be mistaken for the print.
  - `<project>` is a field in the Deck's state. While it is empty, it is prefilled from FL's main window title, read on the message thread at a file print as well as at render start. It is never read during a project load (construction, `setState`, the first prepare), when the title can still name the previous project. The name is the text before " - FL Studio", without ".flp"; "FL Studio 2026" and "Rendering: ..." mean no name, and "untitled" is used [FL 26.2 M28]. The prefill is T3.05's: the MS1 Deck does not read the title yet, which is why MS1 checklist item 7 printed to "untitled".
  - An existing name gets " (2)", " (3)" and so on: nothing is ever overwritten [rev-host m14].
- **Folder.** `<printFolder>\<project>\`, with `printFolder` defaulting to `%USERPROFILE%\Documents\Spool\Prints`. The panel shows the folder's size.
- **Tempo metadata.** None is embedded by default. FL's "Read sample tempo information" is on on this PC [rev-host 7], so a print carrying tempo metadata would be auto-stretched when dropped on the Playlist.
- **After a print.** The panel shows a tile that can be dragged to the Playlist, with "Show in Explorer" and "Copy path" as the fallbacks. FL 26.2 accepted the drag from a plugin window both times it was tried, and placed the file at the drop point at its own length [FL 26.2 M16].

### 6.9 Link and the route R5 checklist

Parked in part (2026-12-11): route R5 needs Spool Host so that synths follow FL's tempo as tape, and Link is there to join the Deck to Hosts. Both wait on the Host, which is parked with MS2 (section 15). Whether MS4, which builds this section, is still wanted is open with the user (12.5). For audio-only projects R5 needs no Host, and neither does the `spool-audit` tool.

Link lets many instances share one "original tempo" and one project key, which is what turns route R5 into a single tempo change (MS4).

- **The shared block.** A named shared-memory block per host process (`Local\Spool.Link.<pid>`), read and written through a sequence lock. It holds the original BPM, the project key and tuning, a stamp, and a roster of live instances (kind, track name, hosted plugin name, lock state, heartbeat). FL gives a generator only an empty track name [FL 26.2 M28], so in FL a Host cannot show its channel's name: the roster shows the hosted plugin's name for Hosts.
- **Linked instances.** An instance with LINK on reads its source BPM (Host) or original BPM (Deck) from the block, and writes it there when the user edits it. Each linked instance also saves the value and the stamp in its own state. On project load the newest stamp wins, so the block is rebuilt from the project and nothing lives outside it.
- **Unlinked instances.** An instance with LINK off keeps its own number. A part with a deliberate sound-design ratio stays unlinked.
- **Bridged instances.** Instances in FL's bridged mode live in another process and do not see the block. They fall back to their own number and say "LINK unavailable (bridged)".

**The route R5 checklist** is shown in the Deck's THRU panel with "FL is at the new tempo", together with the roster ("Linked: 6 Hosts at 125.000: Serum 2 x4, Nexus, Spire"). It is in order, and it states what a plugin cannot see [rev-pu PU9]:

1. **At the original tempo,** set every audio clip's channel to Time stretching > Mode > Resample, with TIME set to Project tempo (or Beat/Bar #). Do this before the tempo changes: a clip locked afterwards locks to the new tempo and does nothing. Clips dropped on the Playlist default to TIME (none) [R-ux 1.1].
2. Give each Sampler one-shot channel the shift on its own channel pitch: the cents the strip shows. There are 0.9 Sampler channels per project on average [J-user 1].
3. Put synths in Hosts, in TEMPO lock, linked to the original tempo.
4. Change FL's tempo.

FL's Main pitch is **not** part of the recipe: it resamples Resample-mode clips by the full amount (speed with pitch), so they would be shifted twice, and it reaches VST generators as pitch bend, one message per change, so Hosts would be bent [FL 26.2 M11]. Mixer effects are not time-scaled, and FL-native generators are not varispeeded; the checklist says both.

The plugin cannot see clip modes, TIME locks or Main pitch opt-ins. The **`spool-audit` tool** (MS4) can: it reads a saved `.flp` and lists audio-clip channels not in Resample mode or not TIME-locked, Main pitch opt-ins, unwrapped generators, and each Host's lock state [rev-pu PU9].

### 6.10 Clock (experiment E1): the interface only

Parked (2026-12-11): the user parked experiment E1 (question 1 of section 15). It is not started, and it may come back later.

If the experiment ships, the driver creates a second shared block (`Local\Spool.Clock`). A Deck that finds it offers CLOCK mode: the Deck writes the target ratio and a heartbeat, and the driver glides to it. The Deck's audio path is THRU. Nothing else in this design changes, which is why the experiment can run early or late.

Requirements on the driver, all from [J-user 9.6] and [J-tech 8.9]:

- opt-in: it does nothing unless selected as the audio device;
- bit-transparent at ratio 1.0;
- the ratio is never stored in the driver and starts at 1.0 every time;
- it returns to 1.0 within a second when no Deck heartbeat is alive;
- a permanent "you are hearing 150.000 BPM, +119 c" indicator in every Deck while the ratio is not 1;
- one click back to normal;
- a channel list identical to the wrapped driver;
- an uninstall script.

The spike's steps, measurements and go/no-go rule are in 13.8.

### 6.11 Threads

| Thread | Does | Never does |
|---|---|---|
| Audio (the host's; with FL's multithreaded processing on, as on this PC, successive calls can come from different threads [rev-host 7]) | Section 6.4.3 and the hosted `processBlock` (Host); ring write, reader voices, corridor decisions, gesture plan, FIFO writes (Deck) | Allocate, lock, do file I/O, wait (except the two stated offline waits), call any hosted lifecycle function, key anything on thread identity |
| Message (the host's UI thread) | All hosted lifecycle and state calls; editors; slot gestures to the host; Link roster; one 30 Hz timer (meters, gate retries, state-cache events, capture idle check, notifications) | Wait on the audio thread |
| Workers (ours, normal priority) | Ring allocation and page-touching; the print writer; file decoding; analysis | Touch the hosted plugin |

Ownership, so nothing outlives its plugin [rev-host H5]:

- **Workers.** Every worker thread is owned by one plugin instance and joined in its destructor (with a bound for the print writer, which has milliseconds of work left), or owned by a module-level object joined when the module unloads.
- **Forbidden constructs.** No detached threads. No `std::async`. No `callAsync` that captures a raw `this`. Posted work uses `AsyncUpdater` members, `WeakReference` or `SafePointer`.
- **Hosted modules.** They are pinned (6.5.1).

The audio thread never posts messages. It sets atomics and writes FIFOs that the message-thread timer drains.

Hand-offs:

- **Scalars** are atomics, read once per block.
- **Grouped values** (source BPM with lock mode, loop length with its validity) go through a sequence lock.
- **Large objects** (a ring, an analysis result) are built off-thread, published by pointer through a single-producer single-consumer queue, and freed off the audio thread [R-dsp 6.2].

**Files.**

- **Settings.** `settings.json` is written to a temporary file and moved over the original (`MoveFileEx`). The write happens under a named mutex (`Local\Spool.Settings`), re-reading and merging first, because FL instances, FL's bridge process, both hosts' scanners and Live can write at once [rev-host m14].
- **No file writes in constructors.** Scanners instantiate plugins, and JUCE's manifest step loads the freshly built module.

### 6.12 Data structures

| Name | Lives in | Content |
|---|---|---|
| `Fix` | core | 64.64 fixed-point position, clamped `fromDouble` |
| `SincTable`, `SincReader` | core | Kaiser prototypes for 64 and 128 taps: 512 points per zero crossing for the 64-tap kernel, and a table of its own at 4000 points per zero crossing for the 128-tap print kernel (about 1 MB, built by the first print, on the print worker; 7.1); `read(buffer, Fix position, double rate)` for stereo, with the slow-down cutoff scale |
| `ControlKnots`, `RatioPipeline` | core | Block-start knots, delayed linear interpolation, discontinuity reset, two-pole glide (minimum 5 ms), clamp; reports "settled" |
| `TimeMap` | core | `q`, `rendered`, `qHist`, `ceilSnap`, gated accounting, unity micro-glide; `advance(N)`, `need()` |
| `EventMapper` | core | Maps host-offset events to chunk offsets; carry list (1024); note-off tracking for gate closes and keep-key |
| `VirtualTransport` | core | `vppq`, `vbpm` rules, `vtime` with re-anchoring, discontinuity detection |
| `SourceRing` | core | Stereo float ring with guard zones, absolute-index addressing |
| `CorridorEngine` | core | `w`, `p`, `wD`, voices A and B, state, per-sample walls, relocations, HOLDING, STOPPED |
| `GesturePlan` | core | Up to 8 rate segments `{start sample, length, rate0, rate1}`; latched triggers |
| `TagTable` | core | Stride-256 and discontinuity entries `{w, PPQ, bpm, playing}`; lookup by position |
| `LoopTracker` | core | Loop length in beats and as `Fix` samples; provisional and confirmed loops; loop memory for pre-roll; splice correlation |
| `Units`, `KeyMath` | core | Conversions; the taper; key transposition, residual, Camelot, equivalent A4, hysteresis |
| `Analysis` | core | Tuning estimate, chroma, key profiles, MIDI pitch-class histogram; tempo helpers |
| `PrintWriter` | core | Streaming constant-ratio resampler, WAV writer, `.partial` naming, header fix-up |
| `HostedSlot` | Host | The hosted instance, lifecycle state, gate, request queue, restart hook, cached `.vstpreset` blob, identity, crash markers |
| `SlotMap` | Host | 128 entries `{slot, hosted parameter ID, name, value, driven, last touched}`, touch detection, echo guard, rate limiter |
| `VirtualPlayHead` | Host | The `AudioPlayHead` handed to the hosted plugin, fed by `VirtualTransport` |
| `PrintService` | Deck | Capture FIFO, writer thread, render detection, naming, notes |
| `LinkBlock` | both | The shared-memory view and roster |

### 6.13 What each plugin tells the host

| | Spool Host | Spool Deck |
|---|---|---|
| Latency | `L_H = ceil((H + 35) / rho_floor)`: 70 samples at the defaults. Re-reported only at a transport stop, after `H` or the floor changed | 66; plus `LA` if "report" is on. Changes only while stopped |
| Tail | 4 x hosted tail + `L_H` samples, or infinite. Fixed at activation. FL 26.2 did not ask for a tail in any test [FL 26.2 M6] | Fixed at activation from the mode and role, because VST3 has no "tail changed" notice [rev-host m10]: infinite in TAPE in real time (keeps the plugin processed while it plays out a backlog); 0 in THRU and in a MASTER-role render; the ring capacity in an EFFECT-role render. These values are for other hosts: FL 26.2 did not ask in any test [FL 26.2 M6]. In FL, play-out after a stop relies on FL calling `process` continuously, which it did, and a render's end relies on "Leave remainder" [FL 26.2 M27] |
| Bypass | Its own parameter: latency-preserving; MIDI keeps flowing (6.5.12) | Its own parameter: latency-preserving, 10 ms crossfade |
| Buses | No input; stereo out; one MIDI in | Stereo in and out; mono in and out accepted |
| Precision | 32-bit float only | 32-bit float only |
| Offline mode | Forwarded to the hosted plugin per block; re-prepared only when the setup arrives on the message thread (6.5.5) | Drives the export role and the render detectors (6.8.4) |
| Program list | None | None |

### 6.14 Parameters and stored settings

Only values that must be automatable are host parameters. Everything else is plugin state, so FL's parameter list stays short and no automatable parameter can move another [R-host 6.3]. Two-state parameters are declared as two-step choice parameters, which avoids a known validator false alarm with JUCE booleans [R-host 7.3].

**The speed taper** [rev-pu PU11]. `amount` keeps plain values in cents and a fixed range of -2400 .. +2400 c, which hosts need. Its normalised value `x` maps through `cents = 2400 * sinh(k * (2x - 1)) / sinh(k)` with `k = 5.3`. With the taper:

- +/-6 % fills 41 % of an automation lane, +/-8 % 46 %, +/-10 % 51 % and +/-16 % 59 %;
- a 7-bit controller step near the centre is 2.0 c;
- the ends still reach +/-2400 c.

The linear v1 parameter gave 5.8 % of the lane for +/-8 % and 37.8 c per 7-bit step [check]. The window's own fader stays linear in percent within the chosen range.

**Spool Host: host parameters**

| ID | Name | Range | Unit | Default | Automatable |
|---|---|---|---|---|---|
| `amount` | Offset | -2400 .. +2400, tapered | cents | 0 | Yes. The only speed parameter |
| `slot001` .. `slot128` | S001 .. S128 (renamed on assignment) | 0 .. 1 | normalised; value text comes from the hosted parameter | 0 | Yes |
| `bypass` | Bypass | off, on | - | off | Yes |

**Spool Host: stored settings (not parameters)**

| Key | Values | Default |
|---|---|---|
| `lock` | FIXED, TEMPO | FIXED |
| `sourceBpm` | 20.000 .. 999.000, full double precision kept | unset (6.2 rules) |
| `rhoFloor` | 0.25, 0.5, 0.75 | 0.5 |
| `link` | off, on | off |
| `manualBpm`, `manualForce` | 20 .. 999; force off/on | 120; off (used automatically when the host sends no tempo) |
| `glideMs` | 5 .. 2000 | 20 |
| `faderRange` | 6, 8, 10, 16, WIDE, custom (+/-1 .. +/-100 %) | 10 |
| `snap` | OFF, SEMITONE, KEY (quantises user input only, 8.5) | OFF |
| `key`, `tuningCents`, `keySource` | pitch class + mode or none; -50 .. +50; TYPED, MIDI, LINK | none; 0; TYPED |
| `keepKey` | off, on | off |
| `samplerMode` | AUTO (from the sub-category), YES, NO, HOST-SYNCED | AUTO |
| Hosted identity, hosted `.vstpreset` blob, FX slots, slot map with values and driven flags | see 11.1 | - |

**Spool Deck: host parameters**

| ID | Name | Range | Unit | Default | Automatable |
|---|---|---|---|---|---|
| `amount` | Speed | -2400 .. +2400, tapered | cents | 0 | Yes. The only speed parameter |
| `stop` | Tape stop | off, on | - | off | Yes (MS3) |
| `dip` | Dip | off, on | - | off | Yes (MS3) |
| `bend` | Bend | -1 .. +1 | fraction of the bend range | 0 | Yes (MS3) |
| `return` | Return | off, on (acts on the latched rising edge) | - | off | Yes (MS3) |
| `bypass` | Bypass | off, on | - | off | Yes |

The gesture parameters are extra automatable parameters. None of them changes another parameter's value, so the rule against linked parameters holds. They are declared from MS1, so parameter IDs never change after the first project uses the plugin.

**Spool Deck: stored settings (not parameters)**

| Key | Values | Default |
|---|---|---|
| `mode` | THRU, TAPE | THRU |
| `restoreTape` | off, on. Off: a Deck saved in TAPE reopens in THRU with a "TAPE +119.44 c: resume" button [rev-pu PU14] | off |
| `tempoRef` ("FL is at") | ORIGINAL, NEW. Forced to ORIGINAL by TAPE | ORIGINAL |
| `sourceBpm` (TAPE) | "= host" or 20 .. 999 | "= host" |
| `originalBpm`, `link` | 20 .. 999; off, on | unset; off |
| `manualBpm`, `manualForce` | as the Host | 120; off |
| `placement` | AUTO (from the track name), MASTER, TRACK | AUTO |
| `lookaheadSec`, `reportLookahead` | 0 .. 60; off, on | 0; off |
| `ringSec` | 10 .. 300 | 60 |
| `loopSlip`, `loopBars` | AUTO, OFF, TYPED; 1 .. 64 bars | AUTO; - |
| `glideMs` | 5 .. 2000 | 80 |
| `stopMs`, `startMs` | 20 .. 4000 | 500; 500 |
| `dipRatio`, `dipBeats` | 0.25 .. 0.9; 1 .. 16 | 0.5; 4 |
| `bendRangePct` | 1 .. 16 | 4 |
| `returnQuant` | OFF, BEAT, BAR | BAR |
| `monitorTrimDb` | 0, -1, -3, -6 (TAPE live output only) | 0 |
| `faderRange`, `snap`, key fields | as the Host | as the Host |
| `exportRole`, `printArmed` | MASTER, EFFECT; off, on | MASTER; off |
| `projectName`, `printFolder`, `printBeside` | text; path; off, on | empty; `Documents\Spool\Prints`; off |
| `printSpeeds` | list of ratios | empty |

The print format and the overs rule are per user, not per project, and live in the settings file (6.8.5).

---

## 7. DSP details

### 7.1 The reader

One position-addressed, variable-cutoff, Kaiser-windowed sinc reader serves the Host (over the source ring), the Deck (over the capture ring) and Print (over a stream). It is the reader measured in [R-dsp 1.3, 1.4], with one kernel live and offline, and a cutoff scale for deep slow-downs.

```
g(u)  = sinc(u) * kaiser(u / Z)                 prototype, Z zero crossings per side
s     = 1 for rate >= 0.9; linear from 1 down to 0.95 between rate 0.9 and 0.8; 0.95 below 0.8
fc    = min(1, 1 / rate) * s                    rate = source samples advanced per output sample
h(t)  = fc * g(fc * t)                          t = tap index - read position,  |t| <= Z / fc  (= W)
y     = sum_k x[k] * h(k - p)  /  sum_k h(k - p)
kaiser(v) = I0(beta * sqrt(1 - v^2)) / I0(beta),   beta = 0.1102 * (A_dB - 8.7)
```

| Setting | Live and offline, both plugins | Print |
|---|---|---|
| Taps at rate <= 1 (`2Z`) | 64 | 128 |
| Window | Kaiser, 100 dB (beta 10.06) | Kaiser, 120 dB (beta 12.27) |
| Measured at 48 kHz, r = 150/140 [R-dsp 1.3] | About -110 dB or better for tones up to 20 kHz | About -136 dB or better. Measured through its 4000-point table: -135.5 dB at 15 kHz, 0.5 dB short (other ratios below the table) |
| Taps actually used | `2Z * max(1, rate) / s`: 64 at unity, 67 below 0.8, 69 at +7 %, 72 at +12 %, 128 at 2x, 256 at 4x | twice that |

The print kernel as measured on 2026-12-10 through its 4000-point table (residual after a tone fit, 48 kHz): -139.3 / -150.1 / -141.0 / -135.5 / -144.5 dB for tones of 1 / 5 / 10 / 15 / 20 kHz at 150/140. The ratios and tones that fall short of -136 dB:

- 150/140, 15 kHz: -135.5 dB, 0.5 dB short;
- 15/14 as the Deck makes it from cents, 15 kHz: -135.2 dB, 0.8 dB short;
- 140/150 and 14/15, 20 kHz: -129.0 dB, 7.0 dB short. The tone's image lands just past the kernel's transition band;
- 1/2, 20 kHz: -130.9 dB, 5.1 dB short.

Each shortfall is the exact kernel's own: computed with no table and float output, the kernel misses -136 dB at the same ratios and tones, by the same amount within 0.6 dB.

- **One kernel, live and offline.** v1 used 32 taps live and switched to 64 offline. The switch made exports differ from what was heard, and it broke v1's latency budget [rev-dsp F1]. 64 taps cost about 6 M multiply-adds per second per stereo voice at 48 kHz (7.6). With no switch, a Host's export is bit-identical to its live output whenever the hosted synth renders the same thing.
- **The slow-down cutoff scale.** It keeps images of content near the source Nyquist out of the audible band. A component at `f` has its first image at `fs - f`, which lands at `r * (fs - f)` in the output. That is audible when `r` is below about 0.74 to 0.80 for 21 to 23 kHz content at 48 kHz, and below 0.83 to 0.89 for 20 to 21.5 kHz content at 44.1 kHz.
  - With `s = 0.95` and 64 taps, images of 20 / 21 / 22 / 23 kHz content at 48 kHz are rejected by 130 / 104 / 102 / 74 dB, with the passband flat to 20 kHz.
  - Without the scale they were 106 / 112 / 56 / 21 dB (and 68 / 38 / 22 / 12 dB with v1's 32 taps).
  - At 44.1 kHz the scale costs 0.66 dB at 20 kHz of source content, which lands at 16 kHz or below once `r <= 0.8`.
  
  [rev-dsp F12, check]
- **The coefficient tables.** `g` is stored in float, with linear interpolation between entries; the interpolation error falls with the square of the points per zero crossing. With linear interpolation, 128 points already reach a 32-tap kernel's floor; without it, even 4096 do not [R-dsp 1.4].
  - The 64-tap kernel's table has 512 points per zero crossing: 16,384 floats.
  - The 128-tap print kernel has a table of its own, at 4000 points per zero crossing: 256,000 floats, about 1 MB. It is built on the print worker when the first print starts, in about 9 ms, and kept for the life of the module. Through 512 points its interpolation error held it to about -120 dB at 15 to 20 kHz; through 4000 it reads within about 1 dB of the exact kernel down to about -140 dB. Below that the float table's own rounding adds up to 2 dB.
  - 4000 rather than 4096: with a power-of-two row (16 KiB), every tap of a polyphase read falls into the same few cache sets. A 4096-point table made the print kernel 1.6 times slower at 14/15 and 1.5 times slower at 2x; at 4000 it runs as fast as at 512.
- **Two inner loops.** At rates at or below 1 with `s = 1`, the table stride is a whole number of entries per tap, which is the classic polyphase form (two adjacent phase rows, one interpolation weight). Otherwise the kernel is stretched, each tap does its own interpolated lookup, and the sum is normalised.
- **Unity.** At rate exactly 1 and an integer position the kernel is a unit impulse; a fast path copies the sample, so unity is bit-exact.
- **The cutoff can change every sample.** The taps enter and leave at zero crossings of the kernel. Measured error with the cutoff moving per sample stays at the static floor through tempo ramps, tape stops and wow [R-dsp 1.4].
- **What is not used.** JUCE's built-in interpolators do not scale their cutoff above 1x, so they alias at full level beyond about +9 % at 44.1 kHz or +17 % at 48 kHz. They are also stateful streams with no position addressing [R-dsp 1.6]. libsamplerate (BSD-2-Clause) is the golden reference in tests and is not shipped.
- **Quality bar.** FL's own Resample mode uses 24-point sinc live, and up to 512-point in the export dialog [J-tech 6]. 64 taps with a scaled cutoff is well past its live quality, and the 128-tap print is past audibility.

### 7.2 Anti-aliasing for r > 1, bandwidth for r < 1

- **Speed-up folds.** A source component at `f` leaves at `f * r`. Above the output Nyquist it folds back. The scaled cutoff `fc = 1 / rate` removes everything that would fold, at the cost of more taps. It is always on. The transition-band aliases it leaves land at 21 to 24 kHz: with 64 taps, -112 dB for 21 kHz content and -56 dB for 22 kHz content [rev-dsp D2].
- **The safe zone is not relied on.** Aliasing only becomes audible above about +9.3 % at 44.1 kHz and +16.7 % at 48 kHz, for material with content right up to Nyquist [R-dsp 1.2]. Synth output often has exactly that (bright saws, noise, the synth's own aliasing), so the cutoff stays on.
- **Speed-up loses nothing a native-rate render would have kept.** Content above `fs / (2r)` would land above Nyquist anyway.
- **Slow-down limits the output bandwidth** to about `r * s * fs / 2`: 22.4 kHz at 150 -> 140 on a 48 kHz project, 19.6 kHz at -16 % (`s` = 0.97 there), 11.4 kHz at half speed. That is what tape and the render trick do too.

### 7.3 Ratio smoothing

Position is the integral of rate, so position never jumps when the rate changes. What is audible is the shape of the rate. Hosts deliver tempo and automation once per block, and a value held for a whole block turns a glide into a staircase that frequency-modulates every partial at the block rate [R-dsp 1.8]. v1 ramped the tempo part linearly from the previous block's value to this block's across this block. That reconstructs the host's ramp only when consecutive blocks are equal. FL's blocks follow tick edges and buffer edges, so on FL it was no better than holding the value. Automated offsets had no ramp at all [rev-dsp F5]. The v2 pipeline treats every block-rate control value as a **knot** at its true time:

```
knot k      = (t_k, v_k): t_k = the block's first sample, v_k = the control value in cents
              (Host: 1200 * log2(Bh / Bs) in TEMPO lock, plus the offset; Deck: the speed)
x(t)        = v_k + (v_k+1 - v_k) * (t - t_k) / (t_k+1 - t_k),  evaluated at t = now - D
              D = the prepared maximum block size, so the knot after t is always known
v_k, x      clamped to the rate range in cents, as each knot arrives and again as x is read:
              Host [1200 * log2(rho_floor), +2400], Deck [-2400, +1200]
discontinuity: earlier knots are dropped; the new value is a step (x takes it at once; the glide smooths it)
              Host: a host PPQ jump, a transport start
              Deck: a transport start, a seek (in the block that confirms it, 6.6.5), a host reset or a
              gap in process calls. Not a stop, and not the host's known loop wrap
y1 += a * (x - y1);  y2 += a * (y1 - y2);  a = 1 - exp(-6 / (Glide * fs))     two one-pole filters
c   = y2, snapped to x when both are within 1e-9 cents                       "settled": bit-stable
      or when an update would move neither stage (double precision has run out)
rate = clamp(2^(c / 1200), rho_floor, 4) * fs_p / fs                          Host
rate = clamp(2^(c / 1200), 0.25, 2) * gesture factor, clamped to [0, 2]       Deck
```

Sidebands on a 1 kHz / 5 kHz partial (strongest line per side, dBc) [rev-dsp F5]:

| Host tempo ramp 140 -> 150 in 1 s | Value held per block | v1: block ramp + 20 ms glide | v2: knots + 20 ms glide |
|---|---|---|---|
| Fixed 214-sample blocks | -74 / -60 | -188 / -174 | -188 / -174 |
| Fixed 512 | -58 / -44 | -150 / -136 | -150 / -136 |
| FL-like: tick edges and 512-sample buffer edges | -75 / -61 | -80 / -66 | -165 / -151 |
| FL-like with 25 % random extra splits | -70 / -56 | -66 / -52 | -153 / -139 |

FL 26.2 on this PC is the "FL-like" case: its buffer edges were 1024 samples, and it stepped an automated tempo once per tick (+0.012 or +0.013 BPM on a 0.001 BPM grid, 0.14 to 0.16 cent, every 200 to 215 samples) [FL 26.2 M15].

| Offset automated -1200 c in 1 s (an octave dive), 20 ms glide | v1 | v2 |
|---|---|---|
| FL-like blocks | -66 / -52 | -129 / -115 |
| FL-like with random splits | -54 / -40 | -129 / -115 |
| Fixed 512 | -55 / -41 | -129 / -115 |
| Fixed 2048 | -19 / -5 (a stepped pitch, not a glide) | -128 / -114 |

- **Pitch lag.** Pitch lags a moving control by `D` plus about a third of the Glide: 17 ms at 512-sample blocks and 48 kHz with the default 20 ms. On the 1 s ramp that is about 2 cents. It is a pitch lag only; timing is exact (6.4.3).
- **Settle time.** The smoother reaches 99 % of a step in about 1.1 times the Glide setting [check].
- **Where double precision stalls a slow glide.** With slow Glides at large values, the update `a * (x - y)` falls below half a unit in the last place of `y` before both stages are within 1e-9 c. The stages then stop a few nanocents short of `x` and never settle: 3.6e-9 and 7.3e-9 c short at 2000 ms, 48 kHz and +2400 c. This happens from Glides of about 275 ms at 48 kHz, and about 80 ms at 192 kHz.
  - So the glide also snaps to `x` when an update would move neither stage. That point lies within 3e-8 c of `x` for `|x|` up to 2400 c, Glides up to 2000 ms and sample rates up to 192 kHz; the worst case measured is 2.91e-8 c.
  - The snap comes about when the 1e-9 c test would have passed: at least 4.5 Glides after a step.
  - Wherever the 1e-9 c test can pass first, it does, and nothing changes. That includes the Host's 20 ms and the Deck's 80 ms defaults at 48 kHz.
- **Knot values are clamped to the range.** Each knot's value, and `x` as it is read, is clamped to the rate range in cents before the glide: the Host's `[1200 * log2(rho_floor), +2400]`, the Deck's `[-2400, +1200]`. The Deck's gesture factor applies after.
  - Inside the range this changes nothing. Beyond it, a request reads as the limit, so it leaves no dead zone on the way back: a glide held at the limit by a far larger request starts back at once.
  - The glide never leaves the range, so the rate falls no faster than with the clamp after the glide alone. The Host's reach check (13.3 "Reader reach") relies on this.
  - The rate is still clamped after the glide, as above. When the range narrows (a new `rho_floor`), the glide moves onto the new end at once.
- **Discontinuities.** A value that arrives with a discontinuity acts from that block's first sample, smoothed only by the glide. Through the knots' line it would wait until the knot before it is read: a change starts to act `D - L + 1` samples after it arrives, where `L` is the length of the block before it, and is reached in full `D` samples after it.
  - On the Deck the discontinuities are a transport start, a seek, and a host reset or a gap in calls. A seek is known only once the next block confirms it (6.6.5), so the speed steps in that block, the one the resync starts in; the jump block still plays the old rate.
  - A stop is not one: the head plays 1.00x while stopped, and the next start is a discontinuity. Nor is the host's known loop wrap.
  - Measured in the core tests (48 kHz, `D` = 2048, 80 ms Glide, a change from 0 to -1200 c arriving with the event): the requested rate leaves 1.0 on the start's and the reset's own sample, and on the first sample of the confirming block for a seek. Before the Deck stepped at these events (MS1, fixed in the follow-up), it left 1.0 1,985 samples (41 ms) after the event's own sample, as a change without a discontinuity still does.
  - A constant speed steps to its own value, so constant-speed output and block-partition independence are unchanged.
- **Glide range.** 5 to 2000 ms (a platter feel at the top end). Host default 20 ms; Deck default 80 ms. The minimum is not a matter of taste: it bounds how fast the Host's rate can fall, which keeps the reader inside the samples that exist (6.4.3, [check]).
- **Typed values** arrive as knots like automation, so a typed jump spreads over one block interval and then glides.
- **Gestures bypass the smoother.** Their rate segments are exact (6.7).

### 7.4 Crossfades and declicking

| Where | Case | Law | Lengths |
|---|---|---|---|
| Host | Transport start, stop, seek, loop, pattern wrap | none: there is nothing to fade | - |
| Host | Load, replace or remove the hosted plugin; host reset; missing or failed; gate close and reopen | Raised cosine | 5 ms out, 2 ms in |
| Deck | Seek, resync, ring full, Return (unrelated audio either side) | Fast attack, normalised: both gains divided by `sqrt(g_in^2 + g_out^2)`, so the power stays flat for uncorrelated audio | 1.5 ms in, 12 ms out |
| Deck | Loop slip (the same music one loop apart) | Gains from the measured correlation `c`: `ga^2 + gb^2 + 2 c ga gb = 1` (linear when `c = 1`, equal power when `c = 0`) | 20 ms, in the quietest window of the last beat before the wall |
| Deck | THRU <-> TAPE, bypass, hold-to-hear-live | Linear (the two paths are identical at rest) | 10 ms |
| Deck | Stop (cut), flush | Raised cosine out | 10 ms |
| Deck | End of a tape stop | Gain follows the rate below 5 % speed | - |

- **Short fade-ins on purpose.** A loop usually starts on a kick, and a 10 ms raised-cosine fade-in takes 32 dB off its first millisecond [R-dsp 2.4].
- **Why the fast-attack fade is normalised.** v1 called its 1.5 / 12 ms pair "equal power", but laws of different lengths are not equal power. The power sum peaked at +2.9 dB and the amplitude sum at +5.9 dB on correlated material. Normalising the overlap fixes it [rev-dsp F11].
- **One default.** It replaces v1's three selectable declick modes [rev-pu PU33].

### 7.5 Position maths and numeric precision

| Quantity | Representation | Why |
|---|---|---|
| Host time map `q` and its history `qHist`; Deck read position `p`; loop length `Lambda`; print position | `Fix` (int64 + 64-bit fraction) | A `float` accumulator is 8 samples wrong after one second; a plain `double` accumulator drifts 1.7 samples per hour and 804 per day at 96 kHz; Q32.32 wraps after 12.4 h at 96 kHz [R-dsp 1.9]. 64.64 has none of these and makes results independent of block cuts |
| Sample counts `rendered`, `w`, `wD`, `vtime` | int64 | Exact |
| Speed, offset, tempo ratio, control knots | cents in `double` | Pitch-linear; round trips between units are exact to 1e-15 [R-dsp 3.1] |
| Per-sample rate | `double`, converted to `Fix` by truncation (with the clamp of 6.4.1) | After 3 hours at 48 kHz the accumulated map is 1.6e-8 samples from the exact rational value; after 24 h at 96 kHz, at most 3.7e-7, inside the `ceilSnap` tolerance [check, rev-dsp] |
| Audio | 32-bit float | Coefficients in float are sufficient [R-dsp 1.4] |
| Musical position | The host's PPQ `double`, used only to seed the hosted transport, to tag the Deck's ring, to detect discontinuities and to measure loop length | It is never integrated |

Other rules:

- The engine never reads a displayed (rounded) value. What the user typed is stored in the unit they typed it in and converted once [R-dsp 3.6].
- Flush-to-zero and denormals-are-zero are set for the processing scope.
- A sample-rate difference between the hosted plugin and the host would be one more factor in `rho`, converted in the same pass; v2 always declares the host's rate.

### 7.6 CPU budget

Multiply-adds per second for one stereo reader voice are `taps * 2 * fs`, times `max(1, rate) / s`. [check]

| | 64 taps, 44.1 kHz | 64 taps, 48 kHz | 64 taps, 96 kHz |
|---|---|---|---|
| Rate at or below 1 (x1.05 below 0.8) | 5.64 M | 6.14 M | 12.3 M |
| 140 -> 150 | 6.05 M | 6.58 M | 13.2 M |
| 125 -> 140 | 6.32 M | 6.88 M | 13.8 M |
| 2x | 11.3 M | 12.3 M | 24.6 M |

| Component | Budget | Basis |
|---|---|---|
| Host engine, excluding the hosted plugin | Under 1 % of one core per instance at 48 kHz | Operation count; a desktop core runs on the order of 10^9 scalar multiply-adds per second, several times that with SIMD. Benchmarked in MS1 (T1.05) as a pass/fail line |
| The hosted plugin | `rho` times its native cost: 1.07x at 140 -> 150, 1.12x at 125 -> 140, 2x an octave up, 0.93x at 150 -> 140. Shown on the strip as "cpu x1.12" | By construction; to be confirmed against native hosting with Serum 2, Nexus and Spire [measure M14] |
| Deck, THRU | A delay line | - |
| Deck, TAPE | Under 1 % of one core; two voices only during a crossfade; one correlation search per splice (about 0.6 M multiply-adds) | Operation count |
| Print | A 3:00 print at 128 taps is 2.21 G multiply-adds at 15/14 and 2.37 G at 14/15 [rev-dsp F21]: a few seconds of one worker, spread over the render because it streams | Operation count |
| Analysis | Off the audio thread; about one FFT per 43 ms of audio | [R-dsp 4.6] |

### 7.7 The pitch-only route (R6): what Spool does and does not do

Spool builds no pitch shifter (5.5). With "FL is at the new tempo", the Deck shows:

- the exact cents for the user's own shifter;
- the honest comparison of R6 with true varispeed (2.2);
- the line "time constants are not scaled: decays, LFO rates and reverb tails were generated at their normal lengths". No pitch shifter can change that.

The APPROXIMATION badge belongs to that route. The Deck itself never processes audio in it.

### 7.8 Real-time safety

Nothing Spool owns on the audio thread allocates, frees, locks a mutex another thread can hold, does file I/O, logs, or touches freshly allocated pages [R-dsp 6.1]. Rings and tables are built and page-touched on a worker and handed over by pointer. The two exceptions are the stated offline waits (a hosted plugin still loading, 6.5.5; the print FIFO full, 6.8.3); both are bounded and happen only when the host says it is not rendering in real time.

The scope of the guarantee, and of its test [rev-host m13]:

- **The hosted call is counted separately.** JUCE's hosted path takes the processor's spin lock and a critical section on every MIDI event list, and the hosted plugin allocates as it likes. The test build's counting allocator is therefore paused around the call into the hosted plugin, which is counted separately for information only.
- **Pre-sizing.** JUCE's event lists and our `MidiBuffer`s are pre-sized at prepare with a dense dummy block, so their first dense block does not grow them.
- **The listener.** One listener is registered on the hosted instance at load, with the gate closed. Listeners are never added or removed while the gate is open.
- **Assertion lines in dev builds.** A JUCE assertion raised on the audio thread of a development build (`JUCE_LOG_ASSERTIONS`) is put in a fixed-size queue there, which the message thread's timer writes to the log file; nothing waits for a lock or touches the file on the audio thread. The line still goes to `OutputDebugStringA` on that thread, as JUCE's own path did, because the fake host counts assertions there. While a debug-output listener such as DebugView runs, that system call waits on the system's DBWin mutex, so DebugView is not run while FL plays. Release builds log no assertions.

---

## 8. Units, conversions and the user interface

### 8.1 One source of truth

```
Spool Host    r = r_tempo * 2^(offset / 1200)       r_tempo = Bh / Bs in TEMPO lock, 1 in FIXED
Spool Deck    FL at the original tempo:   r = 2^(speed / 1200)                result BPM = SOURCE * r  (SOURCE = host tempo by default)
              FL at the new tempo:        r = (Bh / Bo) * 2^(speed / 1200)
```

Stored, per plugin:

- one cents value (the automatable parameter);
- the declared BPM (`Bs`, `Bo`, or the Deck's TAPE SOURCE) as plain state;
- the manual host BPM;
- the lock (Host) or the "FL is at" switch (Deck, 6.2).

Everything else on screen is computed from those. The plugin never moves its own parameter by itself. It changes only as the direct result of a user action in the window (typing, the fader, a snap, a LOCK click, flipping the Deck's switch), and then as a normal edit gesture that the host sees.

**What typing does.** Typing into a "total" field solves for the offset. It never changes a declared BPM (anti-goal X6). Typing a BPM into a SOURCE field declares it (6.2).

| Field | Shows | Typing into it |
|---|---|---|
| SOURCE BPM (Host) | In TEMPO, the declared tempo. In FIXED, a sentence: "sounds as if made at 129.630 BPM, plays at 140.000" | Declares the source tempo and switches LOCK to TEMPO, with the offset set to 0 when coming from FIXED (6.2). Buttons: `/2`, `x2`, `= host`, `link` |
| SOURCE BPM (Deck, FL at the original tempo) | The host tempo with the tag HOST, or the material's typed tempo with the tag TYPED | Declares the material's tempo. Changes only RESULT, never the speed |
| ORIGINAL BPM (Deck, FL at the new tempo) | The declared original tempo | Sets it. Buttons: `/2`, `x2`, `= host`, `link` |
| HOST BPM | The host's tempo with the tag HOST, or the manual value with the tag MANUAL | Sets the manual value. Used when the host sends no tempo, or when "force manual" is on |
| RESULT BPM (Deck, FL at the original tempo) | `SOURCE * r` | Solves for the speed: `1200 * log2(typed / SOURCE)` |
| Percent, semitones, cents, ratio (the TOTAL row) | `r` | Solves for the offset so the total equals what was typed: `offset = 1200 * log2(r_typed / r_tempo)` |
| Hz fields | See 8.2 | Any completed pair sets `r_typed`, then as above |
| The fader | The offset, linear in percent inside the chosen range | Sets the offset; snapped if snap is on (8.5) |

Example: a 150 BPM project, Host in TEMPO lock with SOURCE 140 (+119.44 cents from tempo). Typing "+1 st" in the TOTAL row sets the offset to -19.44 cents. SOURCE still reads 140.000. A hint line adds: "offset 0 would give +1 st at SOURCE 141.581".

### 8.2 Conversions

| Unit | From ratio | To ratio |
|---|---|---|
| Percent | `(r - 1) * 100` | `1 + p / 100` |
| Cents | `1200 * log2(r)` | `2^(c / 1200)` |
| Semitones | `12 * log2(r)` | `2^(s / 12)` |
| BPM pair | `B_out = B_in * r` | `B_out / B_in` |
| Length | `len / r` | `len_in / len_out` |
| Hz, what A4 becomes | `440 * r` (the number FL's Master Pitch accepts as "tuning of A") | `f / 440` |
| Hz, from -> to | `f_to = f_from * r`; covers a tuning reference (440 -> 432), a note pair, and sample-rate style (44,100 -> 48,000) | `f_to / f_from` |
| Hz, equivalent tuning | `440 * 2^(residual / 1200)`, where the residual is what is left after the nearest semitone (9.1) | display only |
| Turntable | - | `rpm_play / rpm_cut` |

"Hz" has three varispeed meanings and one from/to pair with presets (440 -> 432, 432 -> 440, 44.1k -> 48k, 48k -> 44.1k, 33 1/3 -> 45, 45 -> 33 1/3) covers them [R-dsp 3.2]. A fixed offset in Hz is frequency shifting, not varispeed, and is not offered.

Percent is asymmetric in pitch: +10 % then -10 % is -1 %; the inverse of +10 % is -9.0909 %. Cents and semitones add and invert exactly. That is why the stored, automated value is in cents and percent is a view [R-dsp 3.5].

### 8.3 Worked examples

All [check]. "Reads as" is the nearest semitone plus the remainder, with A minor (8A) at A4 = 440 as the source.

| Case | Ratio | Percent | Cents | Semitones | Length x | 440 Hz becomes | Reads as |
|---|---|---|---|---|---|---|---|
| 140 -> 150 BPM | 1.071429 | +7.1429 | +119.44 | +1.1944 | 0.93333 | 471.43 | Bb min (3A) +19.4 c, A4 = 445.0 |
| 150 -> 140 BPM | 0.933333 | -6.6667 | -119.44 | -1.1944 | 1.07143 | 410.67 | Ab min (1A) -19.4 c, A4 = 435.1 |
| 125 -> 140 BPM | 1.120000 | +12.0000 | +196.20 | +1.9620 | 0.89286 | 492.80 | B min (10A) -3.8 c, A4 = 439.0 |
| 140 -> 130 BPM | 0.928571 | -7.1429 | -128.30 | -1.2830 | 1.07692 | 408.57 | Ab min (1A) -28.3 c, A4 = 432.9 |
| 128 -> 124 BPM | 0.968750 | -3.1250 | -54.96 | -0.5496 | 1.03226 | 426.25 | between keys: Ab min (1A) +45.0 c, or A min (8A) -55.0 c |
| 174 -> 170 BPM | 0.977011 | -2.2989 | -40.26 | -0.4026 | 1.02353 | 429.89 | A min (8A) -40.3 c: show both neighbours |
| +1 semitone | 1.059463 | +5.9463 | +100.00 | +1.0000 | 0.94387 | 466.16 | Bb min (3A) exactly; 140 BPM becomes 148.325 |
| 440 -> 432 Hz | 0.981818 | -1.8182 | -31.77 | -0.3177 | 1.01852 | 432.00 | A min (8A) -31.8 c; 140 BPM becomes 137.45 |
| 44.1k -> 48k | 1.088435 | +8.8435 | +146.71 | +1.4671 | 0.91875 | 478.91 | Bb min (3A) +46.7 c: show both neighbours |
| 33 1/3 -> 45 rpm | 1.350000 | +35.0000 | +519.55 | +5.1955 | 0.74074 | 594.00 | D min (7A) +19.6 c |
| CDJ +6 % / -6 % | 1.06 / 0.94 | +6 / -6 | +100.88 / -107.12 | +1.009 / -1.071 | - | 466.40 / 413.60 | Bb min +0.9 c / Ab min -7.1 c |
| CDJ +10 % / -10 % | 1.10 / 0.90 | +10 / -10 | +165.00 / -182.40 | +1.650 / -1.824 | - | 484.00 / 396.00 | B min -35.0 c / G min +17.6 c |
| CDJ +16 % / -16 % | 1.16 / 0.84 | +16 / -16 | +256.95 / -301.85 | +2.569 / -3.018 | - | 510.40 / 369.60 | C min -43.1 c / F# min -1.8 c |

Useful constants: 1 % near unity is 17.2 cents; +1 semitone is +5.9463 %; -1 semitone is -5.6126 %. The semitone ladder for a 140 BPM project in the Host (the SOURCE that gives an exact interval): +1 st 132.142, +2 st 124.726, -1 st 148.325, -2 st 157.145, +12 st 70.000.

### 8.4 Display precision

| Value | Shown | Accepted on entry |
|---|---|---|
| Ratio | 6 decimals | any |
| Percent | 3 decimals | 4 |
| Cents | 2 decimals | 2 |
| Semitones | 3 decimals, or "+1 st +19.4 c" | 3 |
| BPM | 3 decimals | 3, full precision kept |
| Hz | 2 decimals | 2 |
| Latency | samples and milliseconds, computed from the current sample rate (70 samples is 1.46 ms at 48 kHz, 1.59 ms at 44.1 kHz, 0.73 ms at 96 kHz) | - |

- **Rounding is never hidden.** A bare "+1 st" is never shown for +1.194 st.
- **Why three BPM decimals.** For a file or clip, 0.01 BPM of error is 4.3 ms of slide per minute [R-dsp 2.7]. In Spool it costs pitch accuracy only (0.01 BPM at 140 is 0.12 cents), because no position map depends on it.
- **The engine uses the stored double**, never the display.

### 8.5 Fader ranges and snapping

| Range button | Fader span | In cents | Fine step (Shift-drag), as on Pioneer decks [R-dsp 3.3] |
|---|---|---|---|
| 6 | +/-6 % | +100.9 / -107.1 | 0.02 % = 0.35 c |
| 8 | +/-8 % (the Technics range) | +133.2 / -144.4 | 0.05 % = 0.87 c |
| 10 (default) | +/-10 % | +165.0 / -182.4 | 0.05 % |
| 16 | +/-16 % | +256.9 / -301.8 | 0.05 % |
| WIDE | Host: -50 % .. +100 % at the default floor (-75 % at a floor of x0.25). Deck: -75 % .. +100 % | -1200 or -2400 / +1200 | 0.5 % = 8.6 c |
| custom | +/-1 % to +/-100 %, typed | - | 0.05 % |

- **The window's fader is linear in percent**, because that is how a pitch fader reads. The stored value stays in cents, and the host parameter carries the taper of 6.14.
- **Typed values** reach the full -2400 .. +2400 cents, clamped by the plugin's range (the Host's floor; the Deck's 2x in TAPE).
- **Double-click resets to 0.** A full stop is the Deck's Stop gesture, not a fader position.
- **In TAPE**, the part of the fader that cannot be honoured now is shaded (6.6.3).
- **Shift leaves the grid** (2026-12-16). With Shift, a drag, a notch of the wheel, and Up or Down move in the range's fine step and are not snapped: under a grid, a snapped fine move would not move at all.

**Snap quantises what the user enters with the ruler, when they enter it** [rev-pu PU27], and it is the grid that steps move on (below). Typed values stay exact. It is not a mode the plugin enforces later, because the plugin never moves its own parameter. If a later host tempo change in TEMPO lock moves the total off the grid, the line says so: "snapped at 140.000, now +1.97 st".

| Snap | Does | Notes |
|---|---|---|
| OFF | nothing | default. A step moves 1 %, and the Deck's pill reads `1 %` |
| SEMITONE | Sets the offset so the **total** is a whole number of semitones at the moment of input | In the Host this costs nothing for note-timed material (a hosted sampler's own-speed audio will drift, 6.5.13). In the Deck with FL at the original tempo (TAPE on the master, Print) it is also free. With FL at the new tempo the ratio is fixed by two tempos, so the Deck shows "set FL to 148.325 for exactly +1 st" instead of applying it |
| KEY | The nearest ratio that lands exactly on a key, given the source's tuning offset: `r = 2^((100 n - d0) / 1200)` | Shows the BPM it implies |

**Steps** (the Deck's STEP row, 8.7; added 2026-12-16, `deck-layout.md` "Stepping"). The buttons `-` and `+` move the total one step on the snap's grid. A step is a direct user action (8.1): one edit gesture the host sees, as a typed value is.

| Snap | One step goes to | From RESULT 150.000 at SOURCE 140 (+119.44 c): down, up |
|---|---|---|
| OFF | The next whole percent of the total | +7 % (+117.13 c, RESULT 149.800); +8 % (+133.24 c, 151.200) |
| SEMITONE | The next whole semitone of the total | +100 c (148.325); +200 c (157.145) |
| KEY | The next exact landing on a key, `100 n - d0` | With d0 = +7.85 c (A4 = 442): +92.15 c (147.654, Bb min exactly); +192.15 c (156.434, B min exactly). With d0 = 0, as SEMITONE |

- **The next point, never the same one.** A total on the grid (within 1e-6 c, as 9.1 counts exact) moves a whole step. A total off it lands on the grid with the first step in that direction, however near: with d0 = -20 c, up from +119.44 c is +120.00 c.
- **The new speed** is the step's total less the tempo part (8.1). With FL at the original tempo the Deck's total is its speed.
- **KEY needs only d0** (0 when it is not known). The source key only names the landing ("B min (10A) exactly"); without one the landing reads "+2 st exactly", so the `key` pill works before a key is typed.
- **Limits.** Steps go past the ruler's span as typed values do: the thumb pins at the end, and the value over it says the speed. They never go past the speed's own limits: -2400 .. +2400 c, and +1200 c (2.00x) while TAPE is in effect. A step whose landing is past a limit is not taken, and its button is disabled. Each limit is on the OFF and SEMITONE grids (+100 % is +1200 c, +300 % is +2400 c, -75 % is -2400 c), so those steps reach it exactly; KEY stops at its last landing inside. A speed already past TAPE's 2x (typed in THRU) steps down one point at a time. Steps into TAPE's shaded part are taken, as ruler positions are (8.8).
- **FL at the new tempo: no steps.** The ratio is fixed by two tempos (SEMITONE, above), so the buttons are disabled, and the advice beside them names the FL tempo that lands.
- **THRU and TAPE** step alike. In THRU a step is a calculator move: the readings, RESULT and the print's speed follow, and nothing heard changes. In TAPE it is heard, followed over the Glide (7.3).
- **The wheel and the keys.** A notch of the wheel over the ruler is one step, and so is Up or Down while a step button has the keyboard (after a click on it). A button that greys out at a limit while it has the keyboard hands it to the other one, so the keys go on stepping back; the keyboard leaves the window only when neither can step. The ruler does not take the keyboard, so FL keeps Space and its other keys. With Shift each is one fine step, off the grid (above), from the speed's place on the range's fine grid; like a step it may go past the ruler's span and stops at the speed's limits. With FL at the new tempo the wheel moves the fine step, as before. A wheel that sends its notch in pieces makes one step for each notch's worth: a trackpad's smooth scroll, and on Windows a high-resolution wheel spinning free or a precision touchpad, which send many small messages. A trackpad's momentum after the fingers lift makes none, and a fast spin that arrives as one message of several notches makes one, so a swipe does not run through the grid. On a Mac, Shift turns a notched wheel sideways (macOS sends the turn as a sideways scroll of the same sign); the ruler reads it as the wheel it was, so Shift and up is one fine step up there too.
- **Nothing new is saved.** The grid is the stored `snap` (6.14), and the 1 % is a constant.

### 8.6 The Spool Host window

Parked (2026-12-11): with MS2 (6.5).

```
+-----------------------------------------------------------------------------------------------------------------+
| SPOOL HOST  [ Serum 2          (search) v] (Edit)(Learn)    STEADY   TRUE VARISPEED   cpu x1.12   70 smp 1.46 ms  |
+-----------------------------------------------------------------------------------------------------------------+
| LOCK (FIXED)[TEMPO]   SOURCE [125.000] BPM (/2)(x2)(= host)(link)  ->  HOST 140.000 BPM    lowest (x0.25)[x0.5](x0.75) |
| TOTAL   % [+12.000]   st [+1.962]   cents [+196.20]   x [1.120000]   Hz [440.00] -> [492.80] (pair v)            |
| OFFSET  -10 ....................... [ 0.00 c ] ....................... +10       (6)(8)(10)(16)(WIDE)(custom)    |
| snap (off)(semitone)(key)    glide [ 20 ms]    keep key (off)                                                  |
| KEY  written [A min  8A] (typed)   ->   sounds  B min 10A  -3.8 c     A4 = 439.0 Hz                            |
| FL's tempo is the tape speed for this channel: 125.000 -> 140.000.  Serum is told 125.000 BPM.                 |
+-----------------------------------------------------------------------------------------------------------------+
| slots 23/128    last touched: S023 "Filter Cutoff"    (Map all)(Clear)   (Import .vstpreset)(Unwrap)           |
+-----------------------------------------------------------------------------------------------------------------+
|                 hosted plugin's own editor (embedded here, or in its own window via Edit)                      |
+-----------------------------------------------------------------------------------------------------------------+
```

In FIXED the SOURCE field reads "sounds as if made at 125.000 BPM, plays at 140.000 (declare a source tempo)".

| Control | What it does |
|---|---|
| Plugin box, search, drop zone | Choose the hosted VST3 from the folder list (6.5.1), recents and favourites, or drop a `.vst3`; drop a `.vstpreset` (MS2) or an FL channel preset (MS4) to bring a patch in |
| Edit, Learn | Show, hide or pop out the hosted editor; make the next hosted gesture of any kind assign a slot (6.5.7) |
| LOCK, SOURCE, `/2`, `x2`, `= host`, `link` | 6.2 and 8.1. `link` ties SOURCE to the project's original tempo (6.9, MS4) |
| HOST | Read-only tempo with the tag HOST, or an editable field with the tag MANUAL |
| lowest speed | `rho_floor` and with it the latency (6.4.4). PENDING until the next stop |
| TOTAL row | The linked views of the total ratio; typing solves for the offset |
| Hz pair with a drop-down | "A4" (440 -> what it becomes), "from -> to" with presets, "sample rate" |
| OFFSET fader, range buttons | The automatable offset, 8.5 |
| snap, glide, keep key | 8.5, 7.3, 6.5.8 |
| KEY line | Source key (typed, from the notes, or linked) and the sounding key, 9.1 |
| Instruction line | One sentence that says what FL's tempo means for this instance right now |
| Slot line | Slot usage, the last touched hosted parameter and its slot number, SLOTS FULL when it applies |
| Status words (top right) | `STEADY` (ratio constant; note-timed material in sync by construction), `GLIDING`, `CLAMPED`, `OFFSET: sampler audio drifts 0.67 s/min` (samplers only, 6.5.13), `LOADING`, `MISSING PLUGIN` with Locate, `FAILED` with Retry once / Load anyway, `CPU HIGH`, `RENDER INCOMPLETE`, `PENDING` (a latency change waiting for the next stop), `waiting for the audio thread` |

There is no lag meter and no starved state, because neither can occur in the Host.

### 8.7 The Spool Deck window

A fixed window of 720 x 430 at 100 %, laid out in tabs (`docs/design/deck-layout.md`, decided 2026-12-12 after the one-page MS3 window was seen in FL; `docs/design/deck-style.md` decides how things look). A top bar and a status footer are the same on every tab; between them is one of four tabs: Speed, Live, Print, Settings. Every control lives on exactly one tab. The window opens on Speed; the tab chosen stays with the instance while it lives and is not saved in the project. Every tab keeps to one left edge and one right edge: what it writes, heads or outlines starts on the left margin, where the wordmark and the footer start, and what reaches the right ends on the right margin, where the mode buttons and the footer's line end. A ruler's line is inset by half its thumb, so the thumb stops on the margins, and its heading and end labels stand on them.

The drawings show TAPE on the Master, project at 125, result 140, looping four bars, the print armed.

The top bar and the footer, around whichever tab is chosen:

```
+------------------------------------------------------------------------------------------------------+
|  spool.     Speed    Live    Print    Settings                                    (THRU) [TAPE]      |
|             -----                                                                                    |
|                                                                                                      |
|                                         the tab chosen                                               |
|                                                                                                      |
|  --------------------------------------------------------------------------------------------------  |
|  TRUE VARISPEED   LOOP 4 bars - audio 2.3 s old (max 7.7 s) - next splice in 0:19                    |
+------------------------------------------------------------------------------------------------------+
```

Speed, the tab the window opens on:

```
|  SOURCE  HOST       RESULT                                                                           |
|  125.000     ->     140.000 BPM                          (the tempo note, over the hint: three rows) |
|  +12.000 %   +1.962 st   +196.20 c   1.120000 x    KEY [A min (8A)] -> B min (10A) -3.8 c            |
|  STEP  (1 %) [semitone] (key)   (-) (+)                 exact +2 st at RESULT 140.308                |
|                                                                                         +12.000 %    |
|  |......................|......................|......................|.....................[]       |
|  -10                    -5                     0                      +5                    +10      |
|  loop slip: up to 2x for as long as the loop runs                                                    |
|  [PRINT ON EXPORT 140.000  armed]   Your export also writes the 140.000 BPM print.                   |
```

With the semitone grid, as drawn, `-` and `+` go to +1 st and +2 st (RESULT 132.433 and 140.308); the advice at the right names the nearer. The STEP row stands over the ruler, so the ruler and PRINT ON EXPORT keep their places and a taller footer never covers them in everyday states.

Live, everything that only matters while the tape plays:

```
|  NEWEST INPUT                                                                                        |
|            one loop = 7.68 s                                                                         |
|  |==[]==========|...............|...............|...............|...............|...............|    |
|  0 s            10 s            20 s            30 s            40 s            50 s            60 s |
|     ^ audio 2.30 s old   hearing bar 37.2, FL at 38.4                                                |
|  LOOKAHEAD   [ 0.00 ] s   2.00 s would buy 0:16                                                      |
|  LOOP        [auto] (off) (typed) [ 4 ] bars                                                         |
|  TAPE        (Re-prime)   (hold: hear live)   (Return)                                               |
|  GESTURES    (STOP 500 ms)   (DIP x0.5 1 bar)   (BEND -  |  + 4 %)   (RETURN bar)                    |
```

Print:

```
|  [PRINT ON EXPORT 140.000  armed]   Your export also writes the 140.000 BPM print.   PROJECT [beat]  |
|  + - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -+  |
|  :  drop a WAV, AIFF, FLAC or MP3 here, or (Browse)                                      (PRINT)  :  |
|  + - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -+  |
|  PRINT AT  140.000 BPM (+196.20 c)   and   [ further speeds: 110, -1 st ]                            |
|  +------------------------------------------------------------------------------------------------+  |
|  | beat 2026-12-09 1412 [125-140bpm +196c Bm 10A].wav                                             |  |
|  | 2:40.714   peak -0.3 dBFS (source -0.1)                                                        |  |
|  | (drag me) (Show) (Copy path)                                                                   |  |
|  +------------------------------------------------------------------------------------------------+  |
|  The export print is taken before the Master's fader, EQ and pan: keep them neutral, or print ...    |
|  folder Documents\Spool\Prints\beat   1.2 GB                                                         |
```

Settings, what is set once and left, as labelled rows in two columns with two full-width rows under them:

```
|  FL IS AT     [the original tempo] (the new tempo)        TUNING HZ     [440.00] -> 492.80 Hz (pairs) |
|  SOURCE BPM   [= host] (manual)                           KEY TUNING    [ 0.00 c ]   A4 = 439.0       |
|  PLACEMENT    [auto] (Master) (track)   Master (auto)     RING          [ 60 ] s                      |
|  GLIDE        [ 80 ] ms                                   ON REOPEN     (reopen in TAPE)              |
|  KEY NAMES    [A min] (8A)                                LOOKAHEAD     (report to host)              |
|  TRIM         [0] (-1) (-3) (-6) dB                       OUTPUT PEAK   -0.4 dBFS                     |
|  RANGE        (6) (8) [10] (16) (WIDE) (custom) [ 10 ] %                      latency 66 smp 1.38 ms  |
|  PRINT        [MASTER] (EFFECT)   PRINTS FOR [rekordbox / XDJ-AZ: 24-bit, overs trimmed]     version  |
```

| Where | Control | What it does |
|---|---|---|
| Top bar | Wordmark, tabs | The four tabs as plain text, the chosen one light with a silver underline. A development build says so after the wordmark |
| Top bar | Mode buttons | 6.2: THRU and TAPE |
| Footer | Badge | TRUE VARISPEED while varispeed is being heard; "1.00x (STARVED)", "1.00x (PRIMING)", PRE-ROLL or "STOPPED: 1.00x" when that is what plays; nothing in THRU |
| Footer | Status, beside the badge | While the tape plays: the corridor state of 6.6.3 with its numbers, without the badge's own words. In THRU and while TAPE rests (stopped, starved, idle): what FL's tempo must be for this mode and how to hear the result; it changes with the mode and with the placement (6.6.6), because TAPE needs FL at the original tempo and the plugin cannot set it. A status too long for the row goes under the badge. While the guidance has the status, what the state says after its badge ("nothing banked", `LOOP NOT REPEATING`, "CLAMPED at 2.00x") stands beside the badge |
| Footer | resume | After reopening a TAPE save without "reopen in TAPE": "TAPE +196.20 c: resume" (6.14), at the right of the status row |
| Footer | Hint | The hint after an edit made on a tab that has no hint line of its own |
| Footer | Warnings and sticky notes | The standing export warning, the automated-speed line, PRINT INCOMPLETE (or a print that failed), then the sticky notes with their dismiss buttons (8.8). Each shows whole, on every tab. The footer is as tall as they need and grows over the tab; the tab's controls never move. A row of the tab that the footer's top edge would cut through is covered whole, so a row shows whole or not at all |
| Speed | BPM row | FL at the original tempo: SOURCE (= host, or typed) and the typeable RESULT, the result large. FL at the new tempo: `ORIGINAL [125.000] -> HOST 140.000`. The tag after the left label says HOST, or MANUAL in the warning colour (8.8) |
| Speed | Tempo note and hint | At the right of the BPM row: "the host sends no tempo" (8.8), over the hint that follows an edit or a tempo step (6.2) |
| Speed | Readings | The total as %, st, c and x, each typeable; typing solves for the speed |
| Speed | KEY | The typed key and the sounding key (9.1); under it, at the right of the STEP row, the nearest speed that lands exactly on a key |
| Speed | STEP | 8.5's steps: the grid (`1 %`, `semitone`, `key`: the stored snap, which also holds the ruler to its grid), then `-` and `+`, each one step and one edit. A button is disabled at a limit and with FL at the new tempo; its tooltip says where it goes ("Up to +2 st: RESULT 140.308") or why it cannot ("TAPE plays up to 2x") |
| Speed | SPEED ruler | The automatable speed, 8.5, with its value over the thumb; the unreachable part is shaded in TAPE. A notch of the wheel over it is one step (with Shift, one fine step). Under it one line: TAPE's bank or loop reach, or, with FL at the new tempo, how to keep the project's tempo |
| Speed, Print | PRINT ON EXPORT | Arms the export print with its target (6.8.3); one switch, shown on both tabs. The sentence beside it says what an export will write |
| Live | Corridor meter | The ring from the newest input back to its capacity, the banked part, the read head, the lag or age in seconds, the bar being heard against FL's bar, the loop span when one is known |
| Live | LOOKAHEAD | 6.6.2. After the field: what it buys at the current ratio ("2.00 s buys 0:16"), and `PENDING - stop the transport to apply` |
| Live | LOOP | 6.6.4: auto, off, or a typed length in bars |
| Live | Re-prime, hold: hear live, Return | Re-prime starts the loop's priming again (6.6.4); hold: hear live is momentary THRU while held (6.6.6), and lets go when the tab is left; Return brings the tape back to rest (6.6.3) |
| Live | Gesture buttons | 6.7: STOP (a switch), DIP, BEND (held, - or +), RETURN. Each is also a host parameter |
| Print | PROJECT, drop zone, Browse, PRINT | 6.8: the project name; a dropped or browsed file shows its name, length, rate and true peak, then its detected key with LOCK and its tempo candidates, each on a line that takes room only while it has something to say |
| Print | PRINT AT | The speed a file print is made at, and a field for further speeds; a running print shows its progress and Cancel here |
| Print | Tiles | The prints, newest first, in a list that scrolls: name, length, peak and source peak, the drag tile, Show, Copy path. The export print's tile is first. Incomplete prints are marked in red. A tile shows whole or not at all: the list's window is as high as the tiles that fit its room, a notch of the wheel moves it by one tile, and it is not there while the footer leaves no room for one |
| Print | Last lines | The pre-fader sentence (6.8.3); the folder, its size, and incomplete files left in it |
| Settings | FL IS AT | Says which side the host tempo is on (6.2); asks when flipped to "the new tempo" |
| Settings | SOURCE BPM | = host, or manual (the value itself is typed on Speed); `/2` and `x2` with FL at the new tempo |
| Settings | PLACEMENT | Master or bus/track (6.6.6), with what is in effect |
| Settings | GLIDE, RANGE | 7.3, 8.5; the range sets the ruler's span. The snap is on Speed, as STEP |
| Settings | KEY NAMES | A min or 8A first (9.1) |
| Settings | TRIM, OUTPUT PEAK | TAPE's monitor trim and live output peak (6.6.6) |
| Settings | TUNING HZ, KEY TUNING | The Hz pair with its presets; the key's tuning offset, with A4 as a reading |
| Settings | RING | The ring's length in seconds (6.6.1) |
| Settings | ON REOPEN | "reopen in TAPE" (6.14) |
| Settings | LOOKAHEAD | Whether the lookahead is reported to the host as latency (6.6.2) |
| Settings | PRINT, PRINTS FOR | The export role, MASTER or EFFECT (6.8.4); the print format, asked once (6.8.5) |
| Settings | latency, version | Readings at the right of the last two rows |

The two questions that are asked once (the flip to "the new tempo", the print format) stand over the window, whichever tab is chosen.

In THRU the Live tab keeps its shape: its controls stay where they are, disabled, the corridor reads "THRU: the input passes through, 66 samples late." and one line says that the Live controls work in TAPE. Settings stays live in THRU: RING and the lookahead's report can be set before TAPE is engaged. The footer has no badge, and its status depends on the "FL is at" switch:

- **FL at the new tempo.** The status reads, for example: "FL is at 140.000, original 125.000. Resample clips are already varispeeded; this plugin passes audio through. Sampler one-shot channels: set their pitch to +196 c. For a pitch shifter on the master (an approximation): +196.20 c." The Link roster and the ordered route R5 checklist (6.9) belong to this state; where they stand in the tab layout is not drawn yet (`deck-layout.md` places the MS3 window's controls). The Hosts and the Link roster apply only if the Host is built, and it is parked with MS2 (2026-12-11).
- **FL at the original tempo.** THRU is a calculator and the home of Print: "FL is at 125.000. Nothing is processed. A print of this project at 140.000 would be +196.20 c: B min (10A) -3.8 c."

### 8.8 How the limits look

**Cannot keep up** (a speed-up asked of a live stream with nothing banked), on the Live tab with the footer under it:

```
|  NEWEST INPUT                                                                                        |
|  [].............|...............|...............|...............|...............|...............|    |
|  0 s            10 s            20 s            30 s            40 s            50 s            60 s |
|  ^ read head at the newest input: no audio ahead of it exists yet                                    |
|                                                                                                      |
|  --------------------------------------------------------------------------------------------------  |
|  1.00x (STARVED)   nothing banked                                                                    |
|  To hear 140.000 now: loop a section (a 4-bar loop pre-rolls 0.89 s), or set a lookahead (2.00 s     |
|  buys 0:16). For the faster file, arm PRINT ON EXPORT or drop FL's export on Print.                  |
+------------------------------------------------------------------------------------------------------+
```

The requested value stays on the SPEED ruler, the unreachable part of the ruler is shaded, and the badge, the words beside it and the meter turn to the warning colour. The footer says it on every tab. While a bank is being used, the status reads `BANK 0.62 s = 5.2 s left` and counts down; then the pitch glides to normal and STARVED appears. A slow-down (150 -> 140) shows `BEHIND 4.00 s - hearing bar 37.2, FL at 39.7 - ring full in 14:00`. Returning the speed to 0 after a slow-down shows `HOLDING 4.0 s` beside the badge `1.00x`, and Return on the Live tab is live.

**No host tempo**, on the Speed tab:

```
|  HOST  MANUAL       RESULT                               the host sends no tempo                     |
|  [120.000]   ->     134.400 BPM                          (the hint after an edit or a tempo step)    |
```

The field becomes editable and carries the tag MANUAL in the warning colour. The note "the host sends no tempo" stands at the right of the BPM row, over the hint that follows an edit or a tempo step (6.2), so the note and the hint show whole at once. Ratios that do not depend on tempo (Host FIXED, Deck TAPE) work unchanged; TEMPO lock and "FL is at the new tempo" use the manual value. Gestures quantise in milliseconds from transport start when there is no PPQ.

**Other states that must be impossible to miss:**

| State | Where |
|---|---|
| `MISSING PLUGIN: Serum 2 - (Locate)`, `FAILED: <call> crashed during the last session - (Retry once)(Load anyway)` | Replaces the hosted editor area |
| `RENDER INCOMPLETE`, `PRINT INCOMPLETE` | Red and sticky in the window, and a Windows notification (below). In the Deck, PRINT INCOMPLETE is red on the print's tile (Print tab) and stands in the footer on every tab until the next export |
| `PENDING - stop the transport to apply` | Beside a lookahead, floor or latency change made while playing |
| "FL has not yet told Spool when it exports..." | Standing line in the Deck's footer, on every tab, in TAPE with a speed, until a notified render (6.8.4) |
| "Speed automation was not rendered (MASTER role)", "speed-up played at 1.00x from bar X", "N s of slowed audio were cut at the end" | Sticky in the Deck's footer, on every tab, each with its dismiss button, after the render they describe |
| `LOOP NOT REPEATING`, `SLOTS FULL`, `LINK unavailable (bridged)` | State line. In the Deck: beside the badge in the footer, on every tab |
| `24-bit would clip by 2.3 dB` | Print tile, with the remembered rule applied and named |

**Notifications** [rev-pu PU22]. In FL a plugin's window is usually closed, so the two states that matter most outside the window also raise a Windows notification:

- one per project load listing Hosts that are MISSING or FAILED (only if the Host is built: it is parked with MS2, 2026-12-11);
- one after any render that ended RENDER INCOMPLETE or PRINT INCOMPLETE.

They are shown with `Shell_NotifyIcon` from a hidden message-only window that the module owns, and the icon is removed after display. Nothing is modal, and no focus is taken.

---

## 9. Key and tempo detection

### 9.1 The resulting key is arithmetic

The source is analysed (or typed) once, at its own speed. For any ratio:

```
total  = d0 + 1200 * log2(r)          d0 = source tuning offset in cents (0 if unknown)
n      = floor(total / 100 + 0.5)     semitone transposition (std::round would give +50 at -150 c [rev-dsp F21])
resid  = total - 100 * n              in [-50, +50)
key    = source key moved by n semitones, same mode
A4_eq  = 440 * 2^(resid / 1200)
Camelot: number + 7 * n (mod 12, with 0 written as 12); letter unchanged
```

No analysis of the output is needed, the display updates while a control moves, and it is exact given the source key and `d0` [R-dsp 4.4].

| Camelot | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| A (minor) | Ab m | Eb m | Bb m | F m | C m | G m | D m | A m | E m | B m | F# m | Db m |
| B (major) | B | F# | Db | Ab | Eb | Bb | F | C | G | D | A | E |

Display rules:

- Always key plus cents: "Bb min (3A) +19 c", with the equivalent A4 beside it.
- When the remainder is beyond 37 cents, show both neighbours: 128 -> 124 from G minor reads "between F# min (11A) +45 c and G min (6A) -55 c". Go back to one key below 33 cents. The hysteresis stops the readout flickering while the fader rides [rev-pu PU28].
- Beside it, the nearest exact landing and what it needs, phrased for the current setting [rev-pu PU21]:
  - Host: "exact +2 st at SOURCE 124.726".
  - Deck, FL at the original tempo: "exact -1 st at RESULT 120.816".
  - Deck, FL at the new tempo: "F# min exactly with the project at 120.816; G min at 128.000". When the project tempo is to be kept, it adds the honest options: "keep 124: shift the vocal -45.04 c (no longer pure varispeed), or retune the beat +45.04 c (the Hosts' offset)".
- Key display format switchable between note names and Camelot-first, as in rekordbox.

### 9.2 Where the source key comes from

| Source | Component | Milestone | Notes |
|---|---|---|---|
| **Typed** (note name or Camelot code), plus tuning in cents or as A4 in Hz | Both | MS1 (Deck), MS2 (Host) | First-class and always available. The user's rekordbox analysis scored above any from-paper detector in the one published comparison [R-dsp 4.5] |
| **From a dropped file or an export capture** (whole-file analysis) | Deck | MS3 | 9.3. Runs when a file is loaded for Print and on every export capture, so the detected key can go into the print's name [rev-pu PU26] |
| **Link**: the project key typed once in any instance | Both | MS4 | 6.9 |
| **From the notes** the Host forwards | Host | MS4 | 9.5. Exact pitch classes, no tuning problem |
| **From the stream** | Deck | MS5 | 9.3 in streaming form. Greyed as provisional until about 30 s have been heard |

A typed key always overrides a detected one. Detected values are suggestions with a confidence; a `LOCK` button freezes one into the state.

### 9.3 Audio key detection (Deck: files and export captures in MS3, the live stream in MS5)

Written from the papers, as prototyped in the research (`key.py`, about 80 lines of NumPy) [R-dsp 4.1 to 4.3]. No GPL or AGPL library is linked.

1. Mix to mono.
2. Short-time spectrum: 8192-point Hann window, hop 2048 at 44.1 or 48 kHz (16384 / 4096 at 88.2 or 96 kHz).
3. Spectral peaks between 55 and 2000 Hz, within 60 dB of the frame's maximum, frequency refined by parabolic interpolation.
4. Tuning estimate from the same peaks (9.4).
5. Chroma: each peak's energy goes to its pitch class relative to the estimated reference, with a cosine-squared weight on its distance from the bin centre. One 12-bin vector: the mean over the file, or an exponentially decaying sum with a 20 s half-life when streaming.
6. Pearson correlation against the 24 rotations of a key profile. Default profile: Faraldo's EDM profiles (the values listed in [R-dsp 4.2]); Krumhansl-Kessler as the "general" choice.
7. Report the best two keys and the margin between them as the confidence.

What the Deck analyses is a dropped file, an export capture (MS3), or its live input (MS5). With "FL is at the original tempo" the input is the source. With "FL is at the new tempo" in THRU, the material has already been varispeeded upstream, so the input is the result; the source key is then back-computed by removing `1200 * log2(Bh / Bo)`.

### 9.4 Tuning offset

Circular statistics over the spectral peaks (Dressler and Streich 2007, [R-dsp 4.3]):

```
c_i   = 1200 * log2(f_i / 440)
z     = sum(a_i * exp(j * 2*pi * c_i / 100)) / sum(a_i)
d0    = 100 / (2*pi) * arg(z), mapped into [-50, +50)      arg is in (-pi, pi], so +50 becomes -50 [rev-dsp F20]
|z|   = confidence, 0 .. 1
streaming, per analysis frame (alpha from a 2 s half-life, per unit of time, not per peak):
      Z <- (1 - alpha) * Z + alpha * sum_i a_i * exp(j * 2*pi * c_i / 100)
      S <- (1 - alpha) * S + alpha * sum_i a_i
      z  = Z / S                                             normalised, so |z| does not depend on loudness
```

v1's streaming form was not normalised: the same tuning gave a confidence of 0.55 at full level and 0.055 at -20 dB, so the confidence gate switched with loudness [rev-dsp F20].

It recovered the offset within 1.1 cents on synthetic audio, including after varispeed, and it is unreliable when a singing voice dominates. Club tracks are nearly all at A = 440. So the estimate is applied to the chroma and shown only when the confidence is at least 0.5 and the offset is beyond 10 cents. Otherwise `d0 = 0` and the field shows "440 (assumed)". For a hosted synth `d0` is 0 unless typed.

### 9.5 Key from MIDI (Host, MS4)

Parked (2026-12-11): with MS2, because it is a Host feature (6.5).

- **The histogram.** The Host sees every note it forwards. A duration-weighted pitch-class histogram, with a "Reset" button and a 60 s half-life so it follows a part that changes, is correlated against the same 24 profile rotations. It reports the top two keys with their margin.
- **Its weakness is context, not accuracy.** One bass line or a two-note stab does not define a key. So the typed or linked key overrides it.
- **The KEY line shows where the key came from:** "(typed)", "(from notes, 91 %)", "(link)".

### 9.6 Tempo: what needs detecting, and what does not

| Situation | Source of the tempo | Detection |
|---|---|---|
| A hosted part | A MIDI part has no tempo of its own. SOURCE is declared, or derived as `Bh / r` | None |
| The master in TAPE | SOURCE: the host tempo by default, known exactly; or the material's own tempo, typed | None |
| THRU with FL at the new tempo | ORIGINAL is the tempo the project was made at; the user knows it; `= host` latches it before the tempo is changed | None |
| A dropped file for Print | The ratio comes from the Deck's speed, not from the file. A BPM is needed only for the file name | Helpers below |

Helpers for a dropped file, in this order; every value is a suggestion the user confirms:

1. The Deck's own BPM pair (the file is normally this project's export).
2. Tempo metadata (the WAV `acid` chunk, an ID3 `TBPM` tag) and a token in the file name such as "140bpm".
3. The exact-loop rule: `BPM = beats * 60 * fs / length_in_samples`, enumerated over whole bar counts inside a range (default 88 to 176). One sample of trim moves a 4-bar 140 BPM loop by 0.0005 BPM [R-dsp 5.4].
4. `/2` and `x2` buttons, three decimals.

A detection algorithm is an optional MS5 item, specified so it can be added without design work: onset strength from half-wave-rectified log-spectral flux (hop 128 at 44.1 kHz, a 344.5 Hz envelope); autocorrelation; candidates scored by summing the autocorrelation at 1, 2, 3 and 4 times each lag; a **hard range selector** (60-120, 75-150, 88-176, 100-200); refinement by a least-squares grid fit to the onsets; an integer offered when the estimate is within 0.05 BPM of one [R-dsp 5.1 to 5.3]. The range selector and the half/double buttons matter more than the algorithm, because the real failure is the octave: on clean synthetic drums plain autocorrelation returned half or a third of the tempo, and a hard range fixed every case [R-dsp 5.2].

### 9.7 When analysis runs

| Analysis | Thread | Trigger | Milestone |
|---|---|---|---|
| Result key arithmetic | UI | Every repaint; it is a few multiplications | MS1 |
| File analysis | Worker | When a file is loaded into the Print panel | MS3 |
| Export-capture analysis | Worker, fed a copy of the captured frames; it never slows the print writer | During an armed export; the result goes into the print's name if it finishes in time, and onto the tile otherwise | MS3 |
| Tempo helpers | Worker | When a file is loaded | MS3 (metadata, file name, exact-loop rule); detector MS5 |
| MIDI pitch-class histogram | The audio thread writes note on/off to a FIFO; a UI timer evaluates | Continuous; evaluated twice a second | MS4 |
| Streaming analysis | The audio thread writes mono-summed blocks to a FIFO; a worker computes; the UI shows | While playing; re-evaluated once a second with hysteresis (a new key must lead for 5 s to replace the displayed one) | MS5 |

### 9.8 Accuracy to expect

| Estimator | Expectation | Basis |
|---|---|---|
| Result key from a known source key | Exact | Arithmetic; Camelot rule checked for all 24 keys [R-dsp 4.4] |
| Audio key, from-paper templates, on club music | 56 to 64 % exact, 65 to 70 on the MIREX weighted score; most misses are the fifth, relative or parallel key, which are still mixable neighbours. Neural and the best commercial analysers are about ten points better; rekordbox 3.2.2 scored 71.9 % exact in 2015 | [R-dsp 4.5] |
| Streaming key | Worse on short excerpts; provisional until tens of seconds have been heard | [R-dsp 4.6] |
| Tuning offset | Within about 1 cent on stable-pitched material; unreliable under a dominant voice | [R-dsp 4.3], synthetic audio only |
| Key from MIDI | Pitch classes exact; the key is ambiguous for sparse parts | By construction |
| Tempo detection, if built | Dominated by octave and ratio errors: published systems reach 51 to 77 % within 4 % depending on the range they are given, 86 to 90 % when factors of 2 and 3 are forgiven | [R-dsp 5.2] |

Before any detector's readout is trusted it is checked against the keys in the user's own rekordbox library (13.6). Until then, and after, typed values win.

---

## 10. Host specifics

### 10.1 FL Studio 2026 (26.2), with FL Studio 2025 (25.2.5) as a smoke-test host

| FL behaviour | Source | How Spool copes |
|---|---|---|
| Plugins get variable blocks, down to 1 sample, that follow the tick grid and the buffer edges (about 214 samples at 96 PPQ, 140 BPM, 48 kHz). The fixed-size option adds delay | [R-host 1.3] | Everything is decided per sample; controls are knots at true times (7.3); the Deck's walls are per sample (6.6.1). The user never needs "Use fixed size buffers" |
| Automation reaches a plugin at block starts only | [R-host 1.3] | Slot values are pushed at the start of each source chunk; control values become knots |
| On load FL calls `getState` on the fresh instance, then creates the editor, then calls `setState` | [R-host 5.1] | A fresh instance returns a valid empty state built without touching the disk. The editor has three faces and rebuilds when the hosted plugin arrives |
| Autosave calls `getState` on a timer and, on this PC ("Frequently"), during playback and before every plugin add, and before exports; every call came on the message thread (65 of 65), and the timer gaps were 300.10 to 504.74 s | [R-host 5.1, rev-host 7, FL 26.2 M17] | State never blocks and never touches the hosted plugin off the message thread (6.5.2). The Deck's state is a few kilobytes |
| Multithreaded generator and mixer processing is on here, so successive `process` calls can come from different threads | [rev-host 7] | Nothing keys on thread identity |
| Pattern mode: PPQ wraps at the pattern length while playback continues; a switch to a shorter pattern, inside its length, kept the position and changed only the loop points (measured once) | [R-host 1.3, FL 26.2 M4] | Host: passed through. Deck: a backward jump is a provisional loop, confirmed from the audio (6.6.4) |
| Loop points come in every block from the first ("Send loop position" is on by default); with no selection they span the whole song, and the cycle flag equals the play flag | [FL 26.2 M4] | The Deck measures the loop from the wrap itself and remembers it for the next play's pre-roll (6.6.4) |
| "Use time offset" shifts the time information a plugin sees for delay compensation | [R-host 1.3] | Off by default in FL 26.2, and it changed nothing for a latent generator. FL compensates the reported latency itself: everything after the plugin gets a PPQ exactly that many samples behind. Leave it at its default; nothing in Spool may depend on it [FL 26.2 M3] |
| Each mixer track has delay compensation, the "latency makeup" under the track's clock icon ("Delay audio output" is ticked on the Master). A plugin after a latent one gets a PPQ exactly that latency behind and sees starts and stops that much late, and in an export its PPQ reaches 0 exactly at sample `L` | [FL 26.2 M2, M3, M7, M20] | The Deck tags with FL's PPQ as received and subtracts nothing (6.6.1). Which of the track's settings makes the shift was not tested |
| PDC covers instruments and effects; on the Master a plugin's latency is plain output delay; "Trim PDC silence" removes Master PDC from the head of a WAV, and the file is still song + `L` long, with the silence at the end (just `L` when `L` is longer than the song); with the trim off the file has the same length, with `L` of silence at the head | [R-host 2.2, J-tech 5, FL 26.2 M5] | The Host reports `L_H`, the Deck 66. The Deck's lookahead is unreported by default |
| The Master's insert slots come before its fader, track EQ, pan and stereo separation, and the export renders the Master after all of them | [rev-host H4] | The export print says it is pre-fader; the file print of FL's export is the exact route (6.8) |
| Smart disable stops plugins FL thinks are idle; it is on globally on this PC and off during rendering | [R-host 4.3, rev-host 7] | The Host is driven by notes, the case FL handles. The Deck reports an infinite tail in TAPE. Fallback: untick "Allow smart disable" for the plugin. In FL 26.2 Smart disable never stopped a probe (a generator ringing out after a stop, an effect sounding over silent input, three probes stopped and silent for 3 minutes), and FL never called `getTailSamples`; the probes' own "Smart disable" switch was not recorded [FL 26.2 M6] |
| FL can call `process` before or during activation, and JUCE holds a per-instance lock across `process`, `setActive` and the bus calls in FL | [R-host 1.3, rev-host H9] | Our gate is closed until prepare has finished. The audio thread never waits for message-thread work, except for a hosted plugin still loading in an offline render (6.5.5) |
| `continousTimeSamples` reads 0, `systemTime` wraps; the wrapper never asks which context fields a plugin needs | [R-host 1.3] | Only tempo, PPQ, the playing flag and our own counters are used |
| The offline flag reaches a plugin through the wrapper option "Notify about rendering mode" | [web: FL wrapper page] | Needed for the export role. On by default in FL 26.2 [FL 26.2 M7]. Three detectors and a standing warning cover the case where a user unticks it (6.8.4) |
| "Reset plugins on transport" is off on this PC | [rev-host 7] | The outer reset is forwarded lightly either way (6.5.2). With the option off FL sent no reset at starts, stops, seeks or wraps; with it on, one before each start or position change; all on the message thread; bursts are merged [FL 26.2 M25] |
| "Read sample tempo information" is on on this PC; FL's own exports here carry tempo info, include master effects, use no dither and HQ for all plugins | [rev-host 7] | Prints carry no tempo metadata, so FL does not auto-stretch them on the Playlist |
| File drops need the wrapper option "Accept dropped files" (on by default since 25.2.2); drops from Explorer fail if FL runs elevated; drags from Edison's drag button fail for JUCE plugins | [R-host 6.4] | A full OLE drop target (JUCE's file drop target); drops from FL's Browser arrive with the full path, on the message thread [FL 26.2 M16]; drops from Explorer are not measured yet; Edison drags are not promised; Browse buttons always work |
| "Make bridged" runs wrapper and plugin in another process; the manual lists focus and stability caveats | [web, rev-host H8] | Crash isolation for the Host only after it is tested on this PC's ASIO chain [measure M13]; Link does not cross it |
| Main pitch transposes channels that opt in, and audio clips, and reaches VST generators as pitch bend | [P1 3.8, rev-pu PU9] | Not part of the route R5 recipe: it resamples Resample-mode clips [FL 26.2 M11]. A wrapped channel must opt out, or it is shifted twice; the Host hints when it sees a constant bend (6.5.8) |
| FL-native generators and effects cannot be hosted by a third-party plugin | - | Stated in the window and in 2.2. The Deck's TAPE and Print cover them, because they resample the finished signal |
| FL unloads a VST3 module when its last instance goes (project switch, channel delete, exit); a plugin thread that outlived its unload crashed FL three times on this PC on 2026-12-08 | [rev-host H5, local] | Owned and joined threads; streaming prints; pinned hosted modules (6.11) |
| Command-line render: `FL64.exe /R /Ewav /F<folder>` renders every `.flp` in the folder to `<name>.wav` with the export settings stored in the registry, and works only when no FL is running; with FL open the launcher forwards the file to it (it once replaced the user's open project); FL windows pop up during the render; FL exits by itself with code 0 (3.3 to 3.5 s for the 4-bar test project); it renders at the rate stored under Devices\Audio output, not the GUI's; WFBox=2, DitherBox=0 and LMBox=1 give 32-bit float, no dither and "Leave remainder"; the OTT VST2 hangs headless renders | [local, rev-host H11, rev-pu PU31, FL 26.2 M21] | The test runner refuses to start while FL64.exe runs, renders a copy of the project alone in a temporary folder, snapshots and restores the export settings, and test projects are built from scratch (13.5) |
| FL 2025 (25.2.5): undo of a third-party parameter after reopening a project jumps to the default (fixed in 26.1) | [R-host 5.1] | Known; FL 2026 is the acceptance host |

Recommended FL settings:

| Where | Setting |
|---|---|
| Spool Host, wrapper | "Use fixed size buffers" off. "Notify about rendering mode" on (FL's default) [FL 26.2 M7]. "Allow smart disable": leave as it is; untick if a tail is cut at a slow ratio. "Make bridged" off, unless a hosted plugin is crash-prone and M13 passed |
| Spool Host, channel settings | Untick "Enable main pitch" if FL's Main pitch is used in the project |
| Spool Host, workflow | Save one FL preset per synth ("Spool Serum 2") in FIXED at offset 0, so adding a wrapped synth is one step and a template never carries a stale source tempo |
| Spool Deck, wrapper | Leave "Notify about rendering mode" ticked (FL 26.2's default for a new VST3) [FL 26.2 M7] |
| Spool Deck on the Master | Last slot of the Master insert. Keep the Master fader, track EQ and pan neutral if the export print should match FL's file; otherwise print FL's exported file. "Report lookahead" off |
| Export | WAV. "Trim PDC silence" on. Tail "Leave remainder" when a Deck runs in EFFECT role (the Deck plays the backlog out at the song's end, 6.6.5, and FL renders on while the Master's output still sounds, judged after the Master fader; MS3 checklist item 10, 2026-12-12); otherwise either [FL 26.2 M27]. With "Wrap remainder" FL folds the tail onto the start of its own file; use the file print for that case |
| Spool Deck on a bus, for tape moves | Placement "track"; lookahead 0.25 to 0.5 s with "Report lookahead" on, if starts must land on the grid |
| Project tempo | The original tempo for TAPE and for printing. The new tempo for route R5 and for a pitch shifter (R6). The Deck's "FL is at" switch says which, and so does its footer status in THRU and while TAPE rests |

### 10.2 Ableton Live 12

Live on this PC is Ableton Live 12 Suite 12.1, from September 2024; current is 12.4.16. **Live checks run on the installed 12.1**, by the user's decision of 2026-12-11 (question 3 of section 15). That replaces the earlier rule (no Live acceptance check before an update; only smoke loads in 12.1). Plug-in fixes landed between 12.1 and 12.4 [R-host 9], so a later Live update may change results. The Host's rows below wait with the Host, which is parked with MS2.

| Live behaviour | Source | How Spool copes |
|---|---|---|
| Plugin instruments sit only on MIDI tracks | [R-host 4.2] | The Host is an instrument on a MIDI track. Session clips trigger it normally, since notes arrive as MIDI |
| Plugins see the Arrangement timeline even while Session clips play; clip loops are invisible | [R-host 1.4] | Host: irrelevant. Deck: automatic loop detection cannot work in Session view; a typed loop length in bars does, and it is checked against the audio (6.6.4) |
| Beat time is not compensated for latency before a device | [R-host 1.4] | Deck gestures can quantise early by the upstream latency. The audio path is unaffected. v1's quantise-offset setting is not built; it can return if MS5 shows a need |
| The sample position jumps at tempo changes; PPQ stays continuous | [R-host 1.4] | The sample position is never used |
| A latency change deactivates and reactivates the plugin, and may not apply until playback restarts; large reported latencies make Live sluggish; a switched-off device keeps its latency | [R-host 2.3] | Latency changes only while stopped; prepare is idempotent, so a re-activation with the same setup keeps the Deck's ring and the hosted instance (6.5.2) |
| After loading state Live reads parameter values back from the controller, and may write last-known values back at the next gesture | [R-host 1.4, 6.3] | Slots are synced before a synchronous restore returns; asynchronous bulk changes use the normal edit path so JUCE's controller copy stays coherent (6.5.4) [measure M23] |
| Bursts of `performEdit` calls lag Live | [R-host 6.3] | Bulk changes are rate-limited (8 per 30 ms) |
| Automation points can fall inside a block; JUCE applies only the last point per block | [rev-host m12] | Gesture triggers are latched (6.7) |
| Flush calls with samples but no buses have been reported | [R-host 1.4, rev-host m11] | Measured in M18; if seen, the JUCE patch passes a "flush" flag so the Host's map and the Deck's ring are not advanced |
| Live splits blocks at loop points; keeps the device buffer size | [R-host 1.4] | Nothing depends on either |
| Export and freeze render offline | [R-host 1.4] | The same latency is reported in both modes, which avoids the offline-latency case fixed in 12.3 |
| Main volume is after the device chain | [rev-host H4] | As in FL: the export print is pre-fader |
| Dragging files into and out of plugin windows is inconsistent | [R-ux 4.3] | Browse and "Show in Explorer" are always there |
| No CLAP; ARA only in Live 13 Arrangement clips | [R-host 3] | Neither is used |

### 10.3 What already works tonight, with no plugin

These are FL's own features, collected by [P3 11.3] and the research. They are listed because the honest answer to some cases is "FL already does it".

| Job | Recipe | True varispeed? |
|---|---|---|
| A clip in sync with tape pitch | Channel settings > Time stretching > Mode > Resample, TIME locked to the project tempo, set while FL is at the clip's own tempo [R-ux 1.1, rev-pu PU9] | Yes |
| A whole audio-only project at a new tempo (route R5 without Spool) | At the original tempo: every clip channel to Resample with TIME on Project tempo; Sampler one-shots get the cents on their own channel pitch; then type the new tempo. Mixer effects are not time-scaled | Yes for the clips and the one-shots |
| A one-off varispeeded file of a finished mix | Open the export in Edison, F2 (Sample properties), set Samplerate to `fs * Bt / Bo` with Resample **off** (51,429 Hz for 140 -> 150 at 48 kHz: 0.014 cents sharp), then set it back to 48,000 with Resample **on** [R-ux 1.1]. Print automates this exactly | Yes |
| Sampler one-shots | The channel pitch is resampling; set the cents the strip shows [P3 11.3, not re-checked] | Yes, per hit |
| Every opted-in channel at once | Master Pitch, right-click, type the tuning of A in Hz: `440 * r` (471.43 for 140 -> 150) [P1 3.8]. Caution: it also moves audio clips, and reaches VST generators as pitch bend [rev-pu PU9] | Sampler one-shots yes; synths are only transposed |

---

## 11. Persistence and files

### 11.1 Spool Host state

Parked (2026-12-11): with MS2 (6.5).

Everything lives in the plugin state inside the project. A small versioned container, little-endian:

```
"SPLH"  u32 formatVersion
repeated chunks:  4-char id, u64 length, bytes
  SETT   settings as UTF-8 JSON: lock, sourceBpm, rhoFloor, link, manual BPM, offset, glide, range, snap, key, tuning,
         key source, keepKey, samplerMode, editor style and size. Typed values are kept in the unit they were typed in
  HIDT   hosted identity: format, file path, class UID, name, vendor, version
  HSTA   hosted state: the .vstpreset bytes JUCE's getPreset returned (component and controller state), opaque,
         returned byte for byte until the hosted plugin reports a change
  FX01.. hosted effects (if built): identity + .vstpreset each
  SMAP   slot map: slot number, hosted parameter ID, hosted parameter name, value, driven flag, last-touched order
  LINK   linked value and stamp; the stamp changes when the user edits the value, never on save
unknown chunk ids are kept and written back unchanged
```

Sizes: under 8 KiB plus the hosted state, which is what the synth would have put in the project if FL hosted it directly. The raw `.vstpreset` avoids v1's base64-in-XML overhead of about a third [rev-host m4]. This is not audio in plugin state; FL's autosaves copy it exactly as they would for the bare synth.

### 11.2 Spool Deck state

- **Contents.** `"SPLD"`, a format version, one `SETT` chunk and `LINK`. `SETT` holds every setting of 6.14, the typed key and tuning, any locked analysis result, the project name, the export role and the print arming. Under 4 KiB. **No audio, ever.** The ring is volatile: after a reload it is empty, and loop slip primes again (with a pre-roll if the loop is known).
- **Reopening a Deck saved in TAPE** [rev-pu PU14]. It comes back in THRU with one button, "TAPE +119.44 c (print armed): resume", unless `restoreTape` is on. The button restores both the mode and the arming, so a template or an old project never pitches or prints anything the user cannot see.
- **Reopening a Deck saved in THRU** with a non-zero speed restores the speed as a calculator value, and its print arming as off.

### 11.3 Files on disk

| What | Where | Notes |
|---|---|---|
| File prints and export prints | `<printFolder>\<project>\`, default `%USERPROFILE%\Documents\Spool\Prints\<project>`; or beside the source if chosen | Named as in 6.8.5. `.partial.wav` until complete; never overwritten. A stable folder matters because FL stores absolute sample paths [R-ux 4.2] |
| Settings | `%APPDATA%\Spool\settings.json` | Recent and favourite plugins, the UID-to-path map, editor style per hosted plugin, print format and overs rule, default print folder. No project data. Written atomically under a named mutex (6.11) |
| Crash markers | `%APPDATA%\Spool\markers\<pid>-<process creation time>-<identity>-<call>.marker` | One per in-flight risky call (6.5.6) |
| Logs | `%LOCALAPPDATA%\Spool\logs`, five files of 1 MB | Written off the audio thread |
| Probe and fixture logs (development only) | `%LOCALAPPDATA%\Spool\probe`, `%LOCALAPPDATA%\Spool\fixtures` | - |

There are no temporary capture files: prints stream (6.8.1). Spool adds no audio and only kilobytes of its own to a project. That matters here, because FL's backup folder already holds 53 GB on this PC [R-host 5.1].

### 11.4 Rules

1. `getState` is valid at any moment: straight after construction, during playback, while a hosted plugin is loading (the pending blob is returned unchanged), and from any thread (6.5.2).
2. `getState` never waits for the disk, for a worker, or for the hosted plugin when called off the message thread.
3. A missing or failed hosted plugin never loses data: its identity and state are kept byte for byte and written back on every save.
4. Every state carries a format version, and unknown chunks survive a round trip, so an older build does not destroy a newer build's data.
5. A state read back without changes is byte-identical to the one written. Unmapped slot values are stored, Link stamps do not change on save, and the hosted blob is returned as restored. pluginval's level-8 state test needs this [rev-host m5].
6. No instance owns a file. Prints are always new files, never overwritten. Duplicating an instance, "Save new version" and autosaves therefore cannot make two projects share or overwrite anything. This is the failure [J-user] found in the tape design.
7. A ratio never lives outside the project (anti-goal X9). The Clock experiment's driver starts at 1.0 every time.
8. No file is written in a constructor, because scanners and JUCE's manifest step instantiate plugins.

### 11.5 Portability

- A project with a Host opens on another machine if the hosted plugin is installed there. The stored path is tried first, then the UID-to-path map in the settings file, then a file-name match in the standard VST3 folders, without loading modules to look inside them. On this PC `C:\Program Files\Common Files\VST3` is a junction to `C:\VST\VST3`. Otherwise the instance shows MISSING PLUGIN and keeps everything.
- An FL preset of a Host contains the wrapper and the hosted state together, so "Spool Serum 2" presets work as templates.
- A project with a Deck needs nothing else. Prints are ordinary WAV files.

---

## 12. Framework, licences, build and install

### 12.1 Choices

| Part | Choice | Licence | Why |
|---|---|---|---|
| Plugin framework | **JUCE 9.0.7** (released 2026-12-07), fetched at tag `9.0.7`. The release record names commit `ae9ad0d7bc5f7a96d11c69b23c1560132aadb99a`; the bootstrap task checks the tag resolves to it before anything is built. One patch file is applied at fetch time (6.5.3) | AGPLv3, or the JUCE 9 EULA whose free Starter tier covers up to 20,000 USD a year [R-host 6.1]. Both allow modifying JUCE | The Host needs a plugin host inside a plugin. JUCE is the only candidate with a complete VST3 hosting layer, and it also brings audio file decoding, file drag in and out, and FL and Live workarounds [R-host 6.2, P4 9.1] |
| VST3 SDK | 3.8.0 as bundled by JUCE, for the plugins. The full SDK 3.8.1 (tag pinned at bootstrap) for the fake host's hosting helpers and Steinberg's validator | MIT [R-host 6.1] | The fake host must make raw VST3 calls from any thread (13.1) |
| Engine | `spool_core`: our own C++20 static library with no framework types | ours | Shared by both plugins and the tests; testable without a plugin |
| C runtime | Static (`/MT`) for plugins, fixtures and test tools | - | Code built with MSVC 14.40 and later needs an `msvcp140.dll` at least that new; a host that loads an older copy can crash a DLL-runtime plugin. FL 2026 and Live 12 ship no app-local copy and System32 has 14.51 today, but the static runtime removes the question [rev-host m15] |
| Tests | Catch2 v3 (BSL-1.0); libsamplerate 0.2.2 (BSD-2-Clause) as the reference converter; pluginval 2.0 (beta 3 or newer; GPLv3 tool, not linked) and Steinberg's validator (MIT) as external tools | - | Nothing GPL is linked into a plugin |
| Analysis | Written from the papers (9.3 to 9.6) | ours | libKeyFinder, Essentia and aubio are GPL or AGPL [R-dsp 4.7] |
| Clock experiment | Plain C++ / Win32 COM DLL against the ASIO SDK, no JUCE | ASIO SDK: GPLv3 or Steinberg's proprietary agreement [J-tech 5] | A separate component, never linked into the plugins |

Licence position: this is a personal tool that is not distributed, so AGPLv3 asks nothing of it. Every shipped dependency is MIT, BSD or JUCE. If a binary is ever shared, either JUCE path stays open: AGPLv3 with source (including the patch), or the Starter tier closed-source. Hosted plugins are loaded at run time under their own licences.

A Mac build is out of scope. The plugins would port; the cost is a second toolchain, signing and a second round of host testing.

### 12.2 Repository layout

```
varispeed-vst3\
  CMakeLists.txt  CMakePresets.json  .gitignore
  cmake\              deps.cmake (pinned FetchContent: JUCE 9.0.7, VST3 SDK 3.8.1, Catch2, libsamplerate), patches\, SpoolPlugin.cmake
  libs\spool_core\    Fix, SincTable/SincReader, ControlKnots/RatioPipeline, TimeMap, EventMapper, VirtualTransport, SourceRing,
                      CorridorEngine, GesturePlan, TagTable, LoopTracker, Units, KeyMath, Analysis, PrintWriter
  libs\spool_testaudio\  WAV I/O, residuals, band-limited compare, sub-sample alignment, pitch and click measurement (tests and tools)
  plugins\common\     strip UI components, settings store, notifications, crash markers, logging
  plugins\host\       Spool Host: processor, HostedSlot, SlotMap, VirtualPlayHead, PluginList, editor
  plugins\deck\       Spool Deck: processor, PrintService, editor
  plugins\probe\      logging probe, built as an instrument and as an effect (development only)
  tests\core\         unit tests for spool_core, reference vectors
  tests\fixtures\     TestSynth, SlowLoadSynth, CrashSynth, LoopSampler (VST3 instruments, never installed for normal use)
  tests\fakehost\     raw-VST3 scripted host: library, scenario tests, CLI; built a second time as FLFakeHost.exe
  tests\fl\           hand-made FL test projects and their expected results
  tools\              env.cmd, build.cmd, test.cmd, install.ps1, pluginval.ps1, validator.ps1, fl-render.ps1, matrix.ps1, spool_audit\
  experiments\clock\  the ASIO shim, only if E1 runs
  docs\
```

Outside the source tree and ignored by git: `.deps\` (fetched dependencies), `.tools\` (pluginval and other downloaded tools), `build\<preset>\`, `releases\<version>\`.

### 12.3 Build on this machine

Toolchain as verified on 2026-12-09:

- Build Tools 2022 17.14, with the MSVC compiler 19.44.35226 and the Windows SDK 10.0.26100.
- CMake 3.31.6 and Ninja 1.12.1 inside Build Tools. They are on the PATH only after `vcvars64.bat`, which puts them there.
- git 2.53.
- Python 3.12.4 with NumPy 2.4 and SciPy 1.18, for analysis scripts only.

JUCE needs CMake 3.22 or newer and C++17 or newer [R-host 6.3].

```
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
cmake --preset dev                      (Ninja, RelWithDebInfo, development identity, JUCE assertions logged to a file)
cmake --build --preset dev
ctest --preset dev
```

`tools\build.cmd <preset>` and `tools\test.cmd <preset> [label]` wrap these lines. Run them from PowerShell (`cmd /c tools\build.cmd dev`). From Git Bash, MSYS path conversion rewrites `/c` and FL's `/R`-style switches, so the call is `MSYS2_ARG_CONV_EXCL='*' cmd.exe /c "<repo>\tools\build.cmd dev"` [rev-host m15].

Notes for whoever writes the CMake:

- **Identities.** `juce_add_plugin` once per plugin and per identity, through a helper in `cmake\SpoolPlugin.cmake`:
  - Host: `IS_SYNTH TRUE`, `NEEDS_MIDI_INPUT TRUE`, `VST3_CATEGORIES Instrument Synth`, compile definition `JUCE_PLUGINHOST_VST3=1`, stereo output only.
  - Deck: `VST3_CATEGORIES Fx "Pitch Shift"`, stereo in and out with mono accepted.
  - Both: `FORMATS VST3` only.
- **Codes and names.** `COMPANY_NAME "Spool"` and `PLUGIN_MANUFACTURER_CODE Spol`. Plugin codes have exactly one capital letter, the first: Host `Shst` (release) and `Shdv` (dev); Deck `Sdck` and `Sddv`; probe `Sprb` and `Sprf`; fixtures `Stsy`, `Ssls`, `Scrs`, `Slps`. Product names are "Spool Host", "Spool Host (dev)" and so on. Parameter IDs are the strings of 6.14 and are never renamed.
- **Installing.** `COPY_PLUGIN_AFTER_BUILD` stays FALSE, its default [rev-host H10]. `VST3_AUTO_MANIFEST` stays on: it loads the fresh module to write `moduleinfo.json`, which is one more reason for rule 11.4.8.
- **Dependencies** are fetched at configure time at pinned commits into `.deps\` and never vendored. The JUCE patch is applied once, when JUCE is populated.
- **Build types.** The dev preset is RelWithDebInfo, with PDBs kept beside the build, because this PC collects WER crash dumps [rev-host H10]. It also defines `JUCE_LOG_ASSERTIONS=1` with a file logger, so JUCE's own thread assertions inside FL become log lines [rev-host H7]. The release preset is Release, and it keeps its PDBs beside the build too: it compiles with `/Zi` and links each plugin module with `/DEBUG:FULL /OPT:REF /OPT:ICF /INCREMENTAL:NO` (`cmake\SpoolPlugin.cmake`), so the shipped module is as optimised as without a PDB and only gains a debug record naming its PDB, by its file name alone (`/PDBALTPATH:%_PDB%`), so no build path goes with it. PDBs are never installed; a release archive keeps them in `releases\<version>\symbols`. Warnings are errors in `spool_core`.

### 12.4 Install

- **Build output stays in `build\`.** Nothing is copied by the build [rev-host H10].
- **`tools\install.ps1 -Identity dev`** copies the development bundles to `C:\VST\VST3\Spool Dev\`, the target of the system VST3 junction, which is writable without elevation:
  - it first refuses if `FL64.exe` or Ableton Live has the module loaded, checked through the processes' loaded modules;
  - it copies to a temporary name and renames, so a scanner never meets a half-copied bundle.
- **`tools\install.ps1 -Identity release -Version x.y.z`** archives the build to `releases\x.y.z\` (outside the VST3 folder, so hosts do not see two copies), then installs to `C:\VST\VST3\Spool\` the same way. `-Rollback` reinstalls the previous archived release. Release plugin codes, class IDs and parameter IDs never change after the first release, so a project made with 0.1 opens with every later version.
- **FL Studio:** Options > Manage plugins > Find installed plugins. Then star Spool Host and Spool Deck (and the dev ones during test sessions) so they appear in the Channel rack's and the mixer slots' plugin menus. The Host appears among generators, the Deck among effects.
- **Live** (12.1 as installed: question 3 of section 15): Preferences > Plug-Ins, "Use VST3 Plug-in System Folder" on, Rescan.
- **The probe and the fixtures** go to `C:\VST\VST3\Spool Dev` only for a measurement or test session and are removed afterwards.
- **Uninstall:** delete `C:\VST\VST3\Spool`, `C:\VST\VST3\Spool Dev`, `%APPDATA%\Spool` and `%LOCALAPPDATA%\Spool`.

### 12.5 Build order: milestones and gates

Each milestone ends in something the user can use, and each has an exit gate. PLAN.md has the tasks, commands, dependencies and checklists.

| Milestone | Content | Gate |
|---|---|---|
| **MS1. Spool Deck 0.1: calculator, slow tape, exact print** (first drop, a few days in). Done: released as 0.1.0 on 2026-12-11 | Toolchain bootstrap; `spool_core` foundations (Fix, units and key maths, reader, ratio pipeline, corridor subset, print writer); the raw-VST3 fake host; Spool Deck with THRU and the full readout (BPM pair, %, cents, st, ratio, three Hz readings, typed key to resulting key and Camelot, CDJ fader with 6/8/10/16/WIDE/custom, taper), TAPE for slow-downs (BEHIND, HOLDING, STOPPED, STARVED at 1.00x for speed-ups), Return, file Print with the format question, safe exports (MASTER role, three detectors, standing warning, reopen in THRU); install tooling; in parallel, the probe and the stage-0 FL measurements | Core tests green; reader benchmark inside budget; Deck fake-host scenarios of MS1 green; pluginval strictness 10 and Steinberg's validator pass; the MS1 checklist in FL 26.2 passes with the user |
| **MS2. Spool Host 0.1: synth parts in tape time**. Parked (2026-12-11): not built for now. The user: "i think this is good where its at i dont think it needs to host individual items" (section 15). The content is kept for the record | Time map, event mapper, virtual transport; the JUCE restart patch; `HostedSlot` with the gate, lifecycle, offline rules, pinning and crash markers; slots with touch rules; state with `.vstpreset`, import and unwrap; plugin list; floating editor tied to the Host window (embedded after M9); LOCK rules; lowest-speed floor; keep key; sampler status; fixtures; real-synth matrix | Serum 2 acceptance list in FL 26.2 (13.6); equivalence and cold-start renders (13.5); Host fake-host scenarios including raw-VST3 threading and the FL-named copy; pluginval with and without GUI |
| **MS3. The live master**. The next milestone, after MS1. The user: "right" (2026-12-11) | Tag table; loop slip with checked splices, provisional loops and pre-roll; lookahead and BANK; gestures; the armed export sidecar with naming, head trim, end rules and length check; whole-file key analysis of files and captures; corridor meter, "hearing bar", hold-to-hear-live, output peak and trim; notifications | All Deck fake-host scenarios; FL print checks (neutral and automated Master fader, notification off); in-FL acceptance of loop slip, pre-roll, STARVED, lookahead and a real export producing both files |
| **MS4. The whole-project route**. 2026-12-11: the user said "yeah", but MS4 is built on the Host, which is parked. R5 needs Hosts so that synths follow FL's tempo as tape; Link (T4.01) is there to join the Deck to Hosts; Adopt (T4.03), key from notes (T4.04), the JUCE patch's part 2 (T4.05), the embedded editor (T4.06) and FX slots (T4.07) are Host features. Only `spool-audit` (T4.02) needs no Host. Whether MS4 is kept is open with the user | Link and the ordered R5 checklist; the `spool-audit` tool; Adopt from FL presets; key from MIDI and KEY snap; the context-menu passthrough; embedded editor by default where M9 passed; FX slots if question 2 says so | R5 end to end in FL on a synth project and on an audio-only project; audit tool tests on hand-made projects |
| **MS5. Live and refinements**. Kept; the user: "okay" (2026-12-11). It starts after MS3, and after MS4 if MS4 is kept | Live verification on the installed 12.1 (question 3 of section 15); streaming key detection; tempo helpers and detector; the structured-exception guard, which is parked (2026-12-11) with MS2 because it guards hosted calls only; anything deferred from MS4 | Live checklist; detectors checked against the user's rekordbox keys |
| **E1. Clock** (parallel, only with the user's consent). Parked (2026-12-11): see section 15 | 13.8 | Written go or no-go |

Later, only if asked for:

- an FX Host effect: hosted effects at a declared rate of `fs / r` on a mixer insert, so their time constants scale like tape;
- a RAM-only position-indexed tape as the non-looping form of loop slip, with its age always shown;
- the Direct engine, if CPU becomes a problem;
- an FL MIDI-script helper that writes the displayed cents into selected Sampler channels;
- a file deck;
- speed automation followed inside a print;
- an ARA source for Live 13.

Effort, in elapsed working days for three or four parallel workstreams plus a reviewer:

| Work | Days |
|---|---|
| MS1 | 4 to 6 |
| MS2 (parked, 2026-12-11) | 8 to 12 |
| MS3 | 6 to 9 |
| MS4 (open, 2026-12-11) | 5 to 8 |
| MS5 | 3 to 5; no Live update is needed (question 3 of section 15) |
| E1 spike (parked, 2026-12-11) | 2 to 3, and 7 to 10 more if it goes ahead |

The in-host fix loop is the long pole of MS2, because it is serial and needs the live DAW. [J-tech] judged the proposals' own hosting estimates optimistic by a factor of 1.5 to 2, and these ranges include that.

---

## 13. Testing and verification

### 13.1 Layers

| Layer | What it proves | Needs a DAW? |
|---|---|---|
| 1. Core unit tests | The arithmetic and DSP of `spool_core` | No |
| 2. Fake-host scenarios | The built `.vst3` files under a scripted transport: loops, seeks, tempo ramps, FL-like and random blocks, empty and one-sample calls, offline renders, and raw VST3 calls from any thread | No |
| 3. Validators | VST3 conformance, state round trips, parameter fuzzing | No |
| 4. Real-synth matrix | Each synth on this PC survives being hosted | No |
| 5. FL automated | True varispeed inside the real host, no silent bounce, the print and its warnings, via FL's command-line render and the FL MCP bridge's transport | FL closed for renders; FL open for the bridge |
| 6. Manual acceptance | Editors, automation feel, the Deck's states, listening | FL and Live, through desktop control and the user's ears |

**The fake host is a raw VST3 host** built on the Steinberg SDK 3.8.1 hosting helpers, not on JUCE [rev-host H7]. It loads the built bundles as FL does and gives full control over every call:

- the `ProcessContext` fields and their flags;
- block sizes, including 0 and 1;
- flush calls with and without buses;
- the calling thread of each lifecycle and state call, so worker threads can call `getState`, `setState`, `setupProcessing`, `setActive` and `setProcessing` while `process` runs on another thread, as FL might.

It is built twice. The second copy is named `FLFakeHost.exe`, so the plugin under test runs JUCE's FL-only code paths, which switch on when the host's executable name starts with "FL".

**Why layer 2 cannot be skipped:**

- **pluginval cannot exercise threading.** Its playhead is constant-tempo only [R-host 7.2]. It marshals every VST3 state, prepare and release call to the message thread, and its "background thread state" test needs a GUI [rev-host H7]. So it validates conformance, not threading.
- **A JUCE-based host cannot make off-thread calls the way FL would,** because JUCE's own hosting layer asserts the message thread in those calls.

### 13.2 Fixtures

| Fixture | What it is |
|---|---|
| `TestSynth` | A deterministic VST3 instrument, built with JUCE. It renders one sine per note, with a 2 ms raised-cosine attack and a fixed exponential decay, and a band-limited beat marker (a windowed-sinc pulse with nothing above 16 kHz) whenever its own PPQ crosses a beat. Full-band clicks and phase-0 starts made cross-converter nulls impossible [rev-dsp F4]. It also has: a beat-synced LFO and a free 5 Hz LFO; a few parameters; a reported-latency parameter; parameters that make it call `restartComponent` with each flag, from the message thread or from inside its own `setState`; a gesture-spam mode (begin/perform/end on every parameter, like some preset loads); and a large-state mode that changes its state without notifications. It logs every sample rate, tempo, PPQ, sample time, block size and process mode it sees, the source index of every note-on, and the thread of every lifecycle call, and it asserts that its lifecycle calls arrive on the message thread |
| `SlowLoadSynth` | Sleeps a set number of seconds in its constructor and in prepare |
| `CrashSynth` | Crashes on a chosen call: module load, create, `setState`, prepare, first process, editor attach |
| `LoopSampler` | Plays a stored 4-bar loop at its own speed on each note, for the hosted-sampler checks (6.5.13) |
| Probe | A logging plugin, built as an instrument and as an effect. From a non-audio thread it logs every block's size, flags, PPQ, tempo, process mode and wall-clock time; the thread of every lifecycle and state call; every `getTailSamples` and `setProcessing` call; the track name the host sends; and whether a reported latency (set by a test parameter) is compensated |

### 13.3 Core unit tests

| Test | Pass criterion |
|---|---|
| `Fix`, `ceilSnap`, `fromDouble` | Exact against big-integer references; partition-independent sums; the clamp for tiny negative inputs |
| Time map | `rendered == ceilSnap(q)` after every block, gated or not; `need >= 0` and within 1 of `sum(rho)`; totals equal the exact rational count over 3 minutes; `qHist` gives the reader exactly the map's past |
| Event mapper | No late events; placement equals `ceil(m * r)` in exact rationals for r = 6/5, 15/14, 14/15, 28/25, 2, 1/2, 1/4, 4; a carry delivers at offset 0; order preserved; a gate close drops chunk events and delivers the pending note-offs and all-notes-off on reopen; keep-key note-offs match their note-ons |
| Reader | 64 taps at or below -100 dB residual for tones up to 20 kHz at 150/140; alias rejection at 2x as in 7.2; images of 20 to 22 kHz content at 48 kHz at least 100 dB down and of 23 kHz at least 70 dB down below rate 0.8; within the floor while the cutoff moves per sample. Against libsamplerate only on band-limited content (tones up to 16 kHz with attacks of at least 2 ms, or both signals low-passed at 18 kHz), with thresholds set from a first measurement (expected about -90 dB rms, -75 dB peak). -120 dB nulls only against our own reader with the same kernel and the same start phase [rev-dsp F4] |
| Reader reach | Zero clamped reads for every ratio trajectory in `[rho_floor, 4]`: steps of +/-2400 c at the minimum Glide, ramps and wow, at 44.1, 48 and 96 kHz, on fixed, FL-like and random blocks, for `H` in {0, 64, 240, 2048} and every floor [rev-dsp F1] |
| Ratio pipeline | The sideband table of 7.3 within 3 dB on FL-like blocks; settle time; bit-stable when settled; a discontinuity makes a step |
| Corridor | Lag after 180 s at 14/15 is 12.000 s within one sample; bank lifetimes equal `LA / (r - 1)` minus the sag within one sample; output independent of the block partition, including the STARVED onset; a stop with the play-out flag set (6.6.5) plays a slowed backlog out to the last sound and then fades to exact silence, the same for blocks of 1, 21 and 512 samples, and without the flag it flushes |
| Loop slip | With ideal periodic input, equals the periodic reference below -90 dB across splices; with events on whole samples, the correlation-tuned jump keeps the splice residual below the fixed-jump residual by at least 10 dB; non-repeating input is refused; a provisional loop is confirmed or dropped from the audio |
| Pre-roll | No STARVED for 4, 8 and 16 bars at 15/14 and 1.12 with the formula of 6.6.4 |
| Gesture planner | Stop, hold and start with a bank of at least `r * T / 2` lands exactly; the dip returns with nothing dropped; latched triggers survive a pulse shorter than a block |
| Units, key maths | Round trips to 1e-12; the table of 8.3; Camelot shifts for all 24 keys; rounding at +/-150 c; the 37/33 c hysteresis; the taper's figures |
| Print | Lengths `ceil(N / rho)`; equals the real-time reader below 18 kHz; a complete header and the rename; no overwrite |
| Real-time safety | Zero allocations inside `process`, with the hosted call excluded and counted separately; no denormal slowdown on decaying input |
| Benchmark | The 64-tap reader under 1 % of one core per stereo voice at 48 kHz; print speed |

### 13.4 Fake-host scenarios

**Spool Host** (parked with MS2, 2026-12-11)

| # | Scenario | Pass criterion |
|---|---|---|
| a | **Golden, on a commensurate grid.** Host tempo 150, SOURCE 125, 48 kHz, notes on 96-PPQ ticks (200 and 240 samples per tick); PLAY starts at a multiple of 5 samples after prepare, so the map's fraction is zero [rev-dsp F4] | Equals `TestSynth` rendered alone at 125 BPM and resampled offline by 6/5 with our reader: null below -120 dB. Against libsamplerate: band-limited thresholds of 13.3 |
| b | Other ratios (15/14, 14/15, 28/25, 2, 1/2), PLAY at arbitrary offsets | No null. Measured instead, with sub-sample alignment from the logged note-on source indices: beat markers at host beats + `L_H` within one source sample; fundamental `440 * r` within 0.1 cent; decay time `T / r` within 0.5 %; free LFO at `r` times its rate; synced LFO on the grid |
| c | Partition invariance at constant tempo | Bit-identical output for five block partitions, including all one-sample blocks |
| d | Transport: seeks, song-loop wraps, pattern wraps, stop and start, a host with no tempo | The transport log inside `TestSynth` equals the host's with tempo divided by `r`; exactly one distinct tempo value in steady state; sample time continuous between discontinuities and re-anchored at them |
| e | Host tempo ramps and steps in both lock modes, FL-like and random blocks | No clamped read; the pitch trajectory does not depend on the block lengths; pitch lag within `D + Glide / 3` |
| f | Unity | With offset 0 in FIXED the output is `TestSynth`'s own output delayed `L_H` samples, bit for bit, also after 0 -> +100 c -> 0 |
| g | State | Byte-identical round trip; valid state from a fresh instance; `getState` during LOADING returns the pending blob; a missing plugin's blob survives save and load byte for byte; unmapped slot values restored |
| h | **Threading, through raw VST3 calls.** `getState`, `setState`, `setupProcessing`, `setActive` and `setProcessing` from worker threads while `process` runs; repeated under `FLFakeHost.exe`; plus a two-thread gate stress test of 10^8 open, close and process iterations against a canary object freed on close [rev-host H1, H7] | No deadlock and no canary hit; `TestSynth` sees every lifecycle call on the message thread; off-thread `getState` never touches the hosted plugin; `need` within 1 of `sum(rho)` in every block across a gate close and reopen |
| i | Slots | Automation reaches the hosted parameter at a chunk start. A hosted gesture under the simulated mouse condition becomes begin / perform / end on a slot, from the message thread; gesture spam assigns nothing; the 129th touch recycles the least recently touched never-driven slot; with every slot driven, SLOTS FULL. A restore syncs slots before it returns and pushes nothing stale. An asynchronous bulk change arrives as rate-limited edits (at most 8 per 30 ms). After every values-changed notice the fake host reads each slot back, as Live does, and finds the processor's values [rev-host H3]. An unslotted edit sets the dirty flag |
| j | **Offline.** A render that starts while `SlowLoadSynth` is still loading | The output contains the part from the first note; offline mode reaches the hosted plugin on every block. With the load forced to fail: the sticky error is raised |
| k | Latency | `L_H` constant across ratio changes; a change of `H` or of the floor is reported at the next stop only |
| l | Crash markers | A marker left by a dead process quarantines only the identity and the call it names; a marker whose pid is alive but whose creation time differs is ignored; `CrashSynth` at each risky call is caught on the next load |
| m | Blocks and rates | Empty calls, one-sample blocks, 8192-sample blocks, 44.1 to 96 kHz, re-prepare cycles (an unchanged setup keeps the hosted instance prepared), flush calls with samples but no buses (logged) |
| n | Restarts | `TestSynth` asks for each restart flag from the message thread and from inside its own `setState`: handled through the hook, queued when re-entrant, no audio-thread spin longer than one block, no buffer overrun on a channel-count change, `H` re-read |
| o | Lifetime | Destroy the Host with a hosted editor open; unload the Spool module and keep the process running for 10 s; the hosted module stays pinned |
| p | Sampler | `LoopSampler` in TEMPO lock at offset 0 stays on the grid; at +1 st the status reports the drift |

**Spool Deck**

| # | Scenario | Pass criterion |
|---|---|---|
| 1 | THRU, and TAPE at unity including a transport start, every block pattern | Output equals the input delayed 66 samples, bit for bit |
| 2 | Block invariance | Identical outputs for five partitions of the same run, including the STARVED onset and splices |
| 3 | 150 -> 140 for 180 s | Equals the offline resample of the input (band-limited compare); lag 12.000 s at the end |
| 4 | 140 -> 150 with 1.5 s lookahead | Runs `LA / (r - 1)` minus the sag, within one sample; BANK counts down; the rate glides continuously to 1; STARVED is raised; the output is never earlier than 66 samples |
| 5 | Loop slip: 4 bars at 140 BPM (329,142.857 samples), wraps split and unsplit, with and without loop points, events placed on whole samples, then a pattern switch | The first backward jump is a provisional loop (no resync); splices 96 s apart, each correlation-checked; audio never older than one loop; the switch re-primes with the cause shown |
| 6 | Pre-roll: a known loop, play from its start, 4 and 8 bars at 15/14 and 1.12 | PRE-ROLL of 0.51, 0.96, 0.89 and 1.72 s, then LOOP with no STARVED |
| 7 | Stop, hold, start | With a bank of at least `r * T / 2`: lands exactly. With none: ends `r * T / 2` late, then returns on the next bar as heard |
| 8 | Dip | Returns exactly; never reads unwritten input |
| 9 | Seek with and without a backlog; tick-quantised PPQ at 60 BPM | No audio older than `wD - d0` after the fade; quantised PPQ does not fake a seek |
| 10 | **Offline, MASTER role, armed, speed +119.44 c, flag present** | Main output equals the delayed input bit for bit; the sidecar equals the offline resample of the input (band-limited) with the exact length; no frame dropped at 50x real time (back-pressure). Variants: a 2 s lookahead left set and a Stop gesture (FL's output length and head unchanged apart from the gesture); speed automation during the render (FL's output unchanged; print at the start value, with the note); EFFECT role (TAPE output rendered; backlog and starve notes); a render shorter than 10 s (skipped, with the note) |
| 11 | Offline without the flag | `process` on the message thread: MASTER behaviour from the first block. Faster than real time only: MASTER after 2 s, with the sticky note. The standing line shows until a flagged render |
| 12 | Capture end and lifetime | A 3 s pause in offline calls does not end the capture; a forced length mismatch gives PRINT INCOMPLETE; the Deck destroyed 10 ms after a render and during a file print leaves complete prints and joined threads |
| 13 | File print | Lengths: 3:00 at 48 kHz gives 8,064,000 frames at 15/14 and 9,257,143 at 14/15; against the exact band-limited signal on band-limited content (the fake host links neither libsamplerate nor `spool_core`, so libsamplerate is compared in the core tests, T1.08; accepted after MS1); gain unchanged; names never overwrite; peak reported; speed 0 refused; the chosen 24-bit rule applied and named |
| 14 | State at any time; reopen; lookahead and mode changes while playing | Round trip; a Deck saved in TAPE reopens in THRU with the resume button unless `restoreTape`; a lookahead change is PENDING until stop; THRU <-> TAPE switches at once behind its crossfade |
| 15 | No tempo flag; stopped transport | The manual path is used; STOPPED at 1.00x; the reader at 66 while stopped, or at `d0` when the lookahead is reported |
| 16 | Gaps in `process` calls, host reset | Treated as a seek |
| 17 | Blocks and rates | As the Host's row m; zero allocations |
| 18 | HOLDING | After a slow-down returns to speed 0, HOLDING shows the lag; Return splices back on the next bar |
| 19 | EFFECT-role render at x0.933333, 41 bars at 150 BPM, ended as FL 26.2 ends a song: the playing flag clears and the PPQ goes to the restart position in the same block | "Leave remainder" (the host calls on with silence): the output is what playing on gives until the head passes the song's last sound, then the stop's fade and exact silence. The render ends at the song's end, after FL's one stopped block, during the play-out, or at a re-activation: the cut note, N within a block. MASTER role, same host: the input 66 samples late, ending with the song. MASTER role with a dip under way at the stop, and real time in EFFECT role before and after an EFFECT render: the stop's fade and flush, STOPPED from the stop's block, then exact silence; no play-out |

### 13.5 In FL Studio, automated

What is known about FL's command-line render on this PC [local]:

- `FL64.exe /R /Ewav /F<folder>` rendered every `.flp` in a folder to `<name>.wav`, at the export settings stored in the registry (96 kHz float here). It took about 15 s for a small project and 146 s for a full song. The 4-bar test project took 3.3 to 3.5 s, exit code 0 [FL 26.2 M21].
- It works only when no FL is running. With FL open, the launcher forwards the file to the running FL, and once replaced the user's open project.
- FL's windows show during the render (its main window reads "Rendering: 1/4") [FL 26.2 M21].
- The OTT VST2 hangs a headless render.

FL exits by itself with code 0 [FL 26.2 M21], which settles what [rev-host H11, rev-pu PU31] left open. It renders at the rate stored under Devices\Audio output, so a test that compares with a GUI export passes `-SampleRate` with the GUI's rate; in the one such test the samples were then bit-identical. The stored AcidBox=1 appears to add an "acid" tempo chunk, so tests may set AcidBox=0 too (untested).

The runner, `tools\fl-render.ps1`:

1. refuses to start while `FL64.exe` runs, and never kills FL;
2. copies the test project alone into a temporary folder;
3. snapshots `HKCU\Software\Image-Line\FL Studio 26\General\WAVRenderForm` and sets 32-bit float, no dither and "Leave remainder" (WFBox=2, DitherBox=0, LMBox=1 [FL 26.2 M21]);
4. renders from PowerShell;
5. restores the snapshot;
6. stops after a time-out.

Test projects are built from scratch by hand once, never from the user's master template, which contains OTT. The FL MCP bridge can start, stop, seek and switch song and pattern mode in a running FL; it cannot load plugins.

| Test | Method | Pass |
|---|---|---|
| **Equivalence with the render trick** | Project A plays `TestSynth` directly at 125 BPM. Project B is at 150 BPM with Spool Host (dev) hosting `TestSynth`, SOURCE 125. Both are rendered from the command line. A's file is resampled by 6/5 with our reader | After sub-sample alignment (cross-correlation with a parabolic peak) and an 18 kHz low-pass, B matches within the threshold measured for scenario b plus 6 dB (expected about -80 dB rms). A third project puts A's render on the Playlist in Resample mode at 150, to show that FL's native path gives the same result within its own interpolator's error |
| **Cold start** | Command-line render of a saved project whose Host contains `SlowLoadSynth` | The file contains the part from the first note |
| **Print, neutral Master** | A project of audio clips with the Deck last on the Master, MASTER role, armed, speed +119.44 c; and the same project with the Deck removed | FL's two files are identical over the song's length (dither off). FL trims the Deck's 66 samples of Master PDC from the head ("Trim PDC silence" on) and renders the rest at the end in whole ticks: with the Deck removed measured on 2026-12-12, the file with the Deck is 214 frames longer, one tick at 140 BPM (PPQ 96 at 48 kHz), not 66 [FL 26.2 M5; `fl-checks` neutral.deck_removed]. The sidecar equals the resample of FL's file below 18 kHz, head aligned [FL 26.2 M7] |
| **Print, Master fader automated** | The same project with a fade-out on the Master fader | The sidecar differs from the resample of FL's file in the fade, and the Print panel shows the pre-fader line; the file print of FL's own file matches it |
| **No render notification** | The print project with "Notify about rendering mode" off in the Deck's wrapper | The log names the detector that fired; FL's file follows the rules of 6.8.4 |
| **EFFECT role, Leave remainder** | A project of audio clips at 150 BPM with the Deck last on the Master, EFFECT role, TAPE at RESULT 140 (-119.44 c), the Master fader at its default; and the same project with the Deck in THRU. Both are rendered with "Leave remainder". The two projects are byte patches of the MS3 checklist's project | The log shows the play-out of 6.6.5: at the song's end "TAPE plays out 4.72 s of slowed audio", then STOPPED that long after the stop, before the render ends. FL's file runs past the end of the THRU render by the play-out; if it ends with the THRU render, the slowed backlog was cut. FL's file equals the THRU render slowed by 140/150 with the print code, below 16 kHz after sub-sample alignment, late by the 66 samples of latency slowed (4.71 samples). Measured: -113 dBr rms and -111 dBr peak over the whole file, the tail included [FL 26.2 M27; MS3 checklist item 10, 2026-12-12] |
| **Host behaviour log** | The probe on a generator slot and on the Master while the bridge drives the transport | Fills in Appendix B |

Parked (2026-12-11): the equivalence and cold-start rows, with MS2, because they test the Host. The print rows stand, for MS3 (T3.09), and with them the EFFECT-role row, added on 2026-12-12 from MS3 checklist item 10.

### 13.6 Manual acceptance

Per-milestone checklists for FL 2026 and Live 12 are in PLAN.md. The core of them:

**MS2, the acceptance test: Serum 2 inside Spool Host in FL Studio 26.2**, then Nexus and Spire. Those three are 170 of the 185 VST generator instances in the user's recent projects [J-user 1]. Parked (2026-12-11): with MS2.

| Check | Pass |
|---|---|
| Load, play from the Piano roll and the keyboard, transport stopped and running | Sound as the bare synth at offset 0; the tape sound at 125 -> 140 |
| Hosted editor, floating (tied to the Host window) and embedded, at this display's scaling; text entry; drag a wavetable in | Usable; no focus trap. Decides the default editor style [measure M9] |
| Move a knob, FL "Last tweaked", create an automation clip, play it | The knob follows; the slot is named or at least numbered [measure M8] |
| Browse Serum presets for a minute | No slots assigned by preset loads; FL's undo history not flooded [measure M23] |
| Save, close FL, reopen; autosave during playback; "Save new version" | Patch and slots intact |
| Export the song; command-line render | The part is in the file from the first note |
| Migrate an existing Serum channel by the recipe; then by `.vstpreset` | Time taken and what survives are recorded. FL's Replace kept the notes and dropped the automation link with Hive; with Serum 2 it crashed FL once, so Serum 2 is still to be seen [FL 26.2 M12] |
| The same `Serum2.vst3` also loaded natively on another channel; delete the Host channel | Both work; deleting does not crash FL [measure M10] |
| CPU at 1.07x and 1.12x against the bare synth | Inside `rho` times native plus the reader budget [measure M14] |
| Pattern mode, song mode, tempo automation in TEMPO lock | In time; pitch follows tempo |
| Smart disable on, long release at a slow ratio | Tail not cut, or the documented fallback works. In FL 26.2 Smart disable never stopped a probe, so neither a cut tail nor the fallback has been seen yet [FL 26.2 M6] |

**MS1 and MS3, the Deck in FL:**

- **Lag and Return.** The lag against a stopwatch (4.0 s behind after one minute at 150 -> 140); HOLDING and Return. In MS1, time the lag in song mode, playing straight through (PLAN.md's MS1 checklist, item 3). In pattern mode the MS1 Deck takes a jump onto FL's loop points for the loop wrap, not a seek, since FL 26.2 sends them from the first block [FL 26.2 M4]; behind plugins with more latency than the seek threshold the wrap comes early [FL 26.2 M20] and still resyncs the head, until MS3's loop tracker. Pattern mode was not walked.
- **Loop slip.** On a 4-bar loop: PRE-ROLL on each play, the first splice near 96 s, the age and the bar heard both shown.
- **The limits.** STARVED is reachable, worded as in 8.8, and shaded on the fader. The lookahead's silence equals the setting.
- **Moves.** A tape stop and start on a bus with 0.25 s of reported lookahead lands on the bar.
- **Text.** Every instruction line is correct for the Master and for a bus.
- **Exports.** A real export with the print armed produces both files, named after the project. The print can be dragged to the Playlist, as MS1's file print was [FL 26.2 M16]. A Deck saved in TAPE reopens in THRU.

**MS5, listening and detection (the user, about half an hour):**

- The keys the detectors find are compared with the keys in the user's rekordbox library before their readout is shown without the "provisional" mark.
- The prints at +/-2 %, +/-7 % and +/-15 % are compared by ear with the user's own shifter at the new tempo (R6), to settle the user's own preference between them. Nothing is gated on the result.

**Live 12.1, as installed** (question 3 of section 15, 2026-12-11; this list was written for 12.4 or later):

- The Host on a MIDI track (parked with MS2, 2026-12-11): notes, MPE pass-through, slot automation, state restore with Live's read-back, freeze and export.
- The Deck on Main: THRU, TAPE with a typed loop length in Session view, print.

### 13.7 Validators and the synth matrix

- **pluginval 2.0** (beta 3 of 2026-10-14 or newer; from strictness 5 it runs the copy of Steinberg's validator built into pluginval, version 3.7.14, and it has no `--vst3validator` option to run another) at strictness 10, headless with `--skip-gui-tests`, on: the Host empty; the Host with `TestSynth` loaded by `SPOOL_TEST_AUTOLOAD` (an environment switch compiled only into development builds, because pluginval cannot preload a state [rev-host m5]); and the Deck. Once per milestone, it also runs without `--skip-gui-tests` on the desktop, which is the only way its background-thread state test runs [rev-host H7].
- **Steinberg's validator** from the pinned 3.8.1 SDK therefore runs separately, through `tools\validator.ps1`, with `-e`.
- **A known false alarm.** State-restore tests at level 8 and above flag JUCE boolean parameters. Every two-state parameter is a two-step choice parameter (6.14) [R-host 7.3].
- **The real-synth matrix** (parked with MS2, 2026-12-11) runs each VST3 instrument on this PC **in a child process with a 60 s time-out**:
  - load it into the Host through the fake host, prepare, and play A4;
  - check that the fundamental is `440 * r` at r = 1 and 1.12 and that the note ends;
  - save and restore state;
  - record which restart flags the plugin sends, from which thread, and its gesture traffic on a preset change [measure M22].
  
  A stall is recorded as "inconclusive (dialog?)", not as incompatible [J-tech 5].

### 13.8 The Clock experiment (E1)

Parked (2026-12-11): the user parked it (question 1 of section 15), so it is not started.

Runs only if the user agrees to a driver (section 15). Time box: two to three days to a written go or no-go. Nothing else waits for it.

| Step | Where | Measures |
|---|---|---|
| 1 | Our own console ASIO test host, shim wrapping the Focusrite USB ASIO driver | Bit-transparent at ratio 1.0; FIFO statistics at fixed and moving ratios; one hour without a dropout |
| 2 | FL on an empty project, shim wrapping the Focusrite driver | Does FL tolerate two buffer requests inside one device period, with "Mix in buffer switch" on and off (the shim must ask FL for 274.3 samples per 256-sample device period at 140 -> 150: one extra request in every 14)? Does FL adopt a non-standard engine rate a driver announces (44,800 Hz)? MIDI timing against audio |
| 3 | The user's Voicemeeter chain, only with the user's go-ahead, after exporting Voicemeeter's settings and noting FL's mixer output routing; the device is selected before a project is opened | Is the channel list identical; does FL keep its output routing |

Go: transparent at 1.0; no dropouts for 30 minutes at r = 1.12 and 0.93 at the user's buffer size; at most two buffers of added latency; routing survives or is restored in one step; the uninstall script leaves nothing behind. Otherwise no-go, and the plugins lose nothing. The driver registers under `HKLM\SOFTWARE\ASIO`, which is one elevated step that the user performs. Driver-over-driver shims exist (Synchronous Audio Router, ASIO Link); none varies the clock, so this is new ground [J-tech 5].

---

## 14. Risks and mitigations

| # | Risk | Likelihood / impact | Mitigation |
|---|---|---|---|
| 1 | Parked (2026-12-11): with MS2. Hosting lifecycle: a host callback reaches hosted prepare or state code off the message thread and deadlocks; the gate works on an instance the audio thread is inside; the audio thread spins while JUCE re-prepares a hosted plugin | Medium / high (hang or crash on load, save, preset change or export) | The state machine and seq_cst gate of 6.5.2, which never works while `inAudio` is set; the restart patch of 6.5.3; raw-VST3 threading scenarios, also under `FLFakeHost.exe`; the gate stress test; JUCE assertions logged inside FL; thread measurements first. In FL 26.2 every lifecycle and state call came on the message thread, and FL's main thread made no call into a plugin during a render [FL 26.2 M1, M26]; the risk stays for Live (MS5) and for long renders with heavy plugins |
| 2 | Parked (2026-12-11): with MS2. An export starts before the hosted synth exists | Low after 6.5.5 / high (a silent part) | Synchronous load on the message thread; one bounded offline wait; sticky error and notification; the cold-start render test |
| 3 | Parked (2026-12-11): with MS2. A synth misbehaves inside a JUCE-based host (copy protection, host-name checks, editor) | Low to medium / high for that synth | Real-synth matrix; Serum 2, Nexus, Spire as the acceptance set; a synth that cannot be hosted is simply used unwrapped |
| 4 | Parked (2026-12-11): with MS2. Hosted editor inside FL's wrapper window: scaling, resizing, focus, OpenGL | Medium / medium | Floating window first, tied to the Host's window; embedded only after it passes; per-plugin memory of the choice |
| 5 | Parked (2026-12-11): with MS2. Automation feel in FL: slot names not refreshing, last-tweaked forwarding, preset loads filling slots, undo floods | Medium / medium | Nothing depends on names; slot numbers always shown; touch rules and Learn; driven slots protected; measured in the first in-host session [measure M8, M22, M23] |
| 6 | Parked (2026-12-11): with MS2. A hosted plugin crash takes FL down | As when hosted natively | Per-call crash markers; pinned modules; owned threads; FL's bridged mode once M13 passes; exception guard in MS5 |
| 7 | Parked (2026-12-11): with MS2. CPU: `r` times the synth | Certain / low to medium | The multiplier is on the strip |
| 8 | Scope against the stated goal: the Host does nothing for the master by itself, and R5 is never complete in a typical project (FL-native EQs cannot be scaled; this user's most-used effect is one) | Certain / medium | The Deck from MS1; TAPE and Print scale everything; R5 recommended per project type with an ordered checklist and the audit tool, which say what R5 leaves unscaled |
| 9 | The Deck's lag confuses: the sound and FL's playhead disagree | Likely at first / medium | The corridor meter with "hearing bar X, FL at Y" on the Live tab, and the state in the footer on every tab; HOLDING and Return; hold-to-hear-live; stop flushes; the footer's guidance while TAPE rests |
| 10 | Loop slip plays the previous pass after an edit | By design / low | Age always shown; bounded by one loop; Re-prime |
| 11 | Loop wraps not visible, pattern lengths that confuse detection, a wrong typed Session-view length | Possible / medium | Three sources for the loop length; provisional loops confirmed from the audio; correlation-checked splices; LOOP NOT REPEATING |
| 12 | FL does not call `process` while stopped, or Smart disable starves the Deck | Not seen in FL 26.2: FL called `process` while stopped about 271 times a second [FL 26.2 M2], and Smart disable never stopped a probe [FL 26.2 M6] / low | STOPPED state; infinite tail in TAPE; documented option |
| 13 | The offline flag does not reach the plugin, so TAPE could reach FL's file or no sidecar is written | Low in FL 26.2: Notify is on by default, and the flag is lost only if a user unticks it [FL 26.2 M7] / high (X3) | Three detectors; MASTER role by default; the standing warning until a notified render; tests with the flag suppressed (13.4 #11, 13.5) |
| 14 | The sidecar differs from FL's file: head offset by upstream latency, or the Master fader, EQ or pan not neutral | Medium / medium | Head trim from presentation latency or PPQ, never from sample values; the pre-fader line in the Print panel; the file print of FL's file is the exact reference; a test that proves the warning |
| 15 | Inter-sample overs in prints and in TAPE's live output | Certain on this user's clipped masters / low | Float, or the 24-bit rule the user chose (stated trim in the name); print and source peaks shown; TAPE output peak and monitor trim |
| 16 | Main pitch shifts wrapped channels or Resample clips twice in route R5 | Possible / medium | Main pitch is not in the R5 recipe (M11 did not clear it: it resamples Resample-mode clips [FL 26.2 M11]); the constant-bend hint; the audit tool lists Main pitch opt-ins |
| 17 | Parked (2026-12-11): with MS2. The same module loaded natively and nested | Low / medium | Tested with Serum 2 both ways in the acceptance list; modules pinned |
| 18 | Parked (2026-12-11): with MS2. The hosted plugin sees our host name, not FL's, and skips its FL-specific workarounds | Low / medium | We hand out blocks as irregular as FL's, so it is exercised early; matrix |
| 19 | Parked (2026-12-11): with MS2. The JUCE patch stops applying when JUCE is updated | Low (JUCE is pinned) / medium | The patch is small and in one file; any JUCE update is a deliberate task that re-applies it and reruns scenarios n and o; the unpatched fallback (64-channel buffers, a logging listener) is specified (6.5.3) |
| 20 | Parked (2026-12-11): with E1. Clock: FL cannot take the cadence, the device switch disturbs the Voicemeeter chain, a driver bug crashes FL | Unknown / high if it were on the critical path | It is not on the critical path. Consent-gated, staged, time-boxed, hygiene rules of 6.10 |
| 21 | Effort underestimated, mostly in the in-host fix loop | Likely / medium | Milestones that are each useful alone; MS1 is small; ranges already widened; measurements first |
| 22 | Live support is verified on a two-year-old build | Certain until updated / medium | Was: no Live acceptance before the update. Since 2026-12-11 Live is checked on the installed 12.1, by the user's decision (question 3 of section 15). Plug-in fixes landed between 12.1 and 12.4 [R-host 9], so a later Live update may change results (10.2) |
| 23 | Detector accuracy on real music | Certain / low | Typed key first; provisional marks; rekordbox comparison before trusting |
| 24 | JUCE or ASIO licence terms if this is ever distributed | Low today / medium | 12.1; no GPL code in the plugins; the driver is a separate component; the JUCE patch is ours to publish with the source under AGPLv3 |
| 25 | Prints pile up: at this user's 96 kHz float export settings a print is 123 to 149 MB | Likely / low | Explicit arming; renders under 10 s skipped; per-project folders; folder size shown; a 24-bit print is three quarters the size of a float one |
| 26 | Test hazards on this PC: the command-line render forwards to a running FL and once replaced the user's open project; OTT hangs headless renders; FL windows pop up during renders | Certain if ignored / high (user data) | The runner refuses while FL runs and never kills FL; the user is asked to save and close FL before render tests; test projects built from scratch (13.5) |
| 27 | A development build lands in the user's real projects | Possible without care / high | Separate dev identity, codes and folder; install script with lock checks; release promoted deliberately with rollback (12.4) |

---

## 15. Questions for the user

Only questions whose answers change what gets built, and that the design cannot settle by itself:

1. **Is an audio driver acceptable for hearing the sped-up master live?** It is the only exact, playhead-locked, everything-included route (R7).
   - It means one elevated install, and selecting "Spool Clock" as FL's audio device in front of the current Voicemeeter chain, on a machine where changing FL's device has reset mixer output routing before.
   - If yes: experiment E1 runs in parallel from MS1, on the plain Focusrite driver first, and touches the real chain only when you say so.
   - If no: nothing else changes. The master has Print, TAPE with loop slip, pre-roll and lookahead, and route R5.
   - **Answered on 2026-12-11 (D1):** "maybe not idk lets park this idea temporarilyt". E1 is parked: it is not started, and it may come back later. Nothing else depends on it (6.10).
2. **When you render a synth part today, is it the dry channel or the channel with its mixer-insert effects?**
   - If the effects are part of the sound you render, FX slots inside the Host (6.5.10) are built in MS4.
   - If you render dry, or your effects live inside the synth, they wait for a request.
   - **Answered on 2026-12-11 (D2):** "i tend to do full exports of everything to slow down temporarily, so practically everythign is post effects". The user's real workflow is full-mix exports, effects included, which they slow down. The Deck's print covers it (R1, 6.8). FX slots are moot while there is no Host (MS2 is parked, below).
3. **Live.** The installed Live is 12.1 from 2024, and verification needs 12.4.x, which only you can install. Do you want Live checked in MS5 as planned, earlier, or not at all for now?
   - **Answered on 2026-12-11 (D3):** "i dont think version number matters here". Live is checked in MS5, as planned, on the installed Live 12.1 (Ableton Live 12 Suite 12.1), and no update is needed. Plug-in fixes landed between 12.1 and 12.4 [R-host 9], so a later Live update may change results (10.2).

The same day the user answered on the milestones after MS1, and 12.5 records each answer in their words: MS2, the Host, is parked; MS3 is next; MS5 is kept, with Live on 12.1 and without the structured-exception guard, which is parked with MS2 (6.5.6).

**Still open: is MS4 still wanted?** The user said "yeah" to MS4, but it is built on the parked Host: only the `spool-audit` tool (T4.02) needs no Host (12.5). The user has been asked whether to drop MS4 too, and has not answered yet.

Everything else has a decided default that can be changed later without redesign:

- FIXED as the lock of a new Host, and a lowest speed of x0.5 (70 samples of latency);
- 66 samples for the Deck, and MASTER as its export role;
- prints armed explicitly, with the format asked at the first print;
- a Deck saved in TAPE reopening in THRU;
- typed keys first;
- the Deck as the first drop.

---

## Appendix A. The judges' must-fix items, resolved

This appendix is kept as written for v1, so the record of how each judge's item was met stays intact. Where v2 changed a resolution, Appendix D has the change:

- **The reader delay.** v1 fixed it at 66 samples. It is now `L_H` for the Host (F1, F2); the Deck keeps 66.
- **The Direct engine.** It is not built, so user items 1, 2 and 7 and technical item 6 are met by its absence.
- **SHIFT.** It is not built (PU33).
- **Stage numbers.** They are now milestones MS1 to MS5.

**From the user-value judgment**

| # | Must-fix | Resolution |
|---|---|---|
| 1 | No sample-rate-lie-only first drop | Stage 1's Host is the RESAMPLE engine with 128 slots. Direct is a stage 3 opt-in behind a probe (6.2, 6.5.6, 12.5) |
| 2 | Serum 2 in FL 26.2 as the acceptance test, then Nexus and Spire, including editor scaling, last-tweaked automation, state, export, CPU at 1.07x and 1.12x, and the odd rates Direct would declare | 13.6 is that list. The Direct probe covers 42,857 and 39,375 Hz (13.7) |
| 3 | Spike the driver in week one on the real chain; do not freeze the master design before it | Partly adopted, with reasons in 5.3: the master design is complete without the driver, so there is nothing to keep unfrozen; the spike is early and parallel but consent-gated, and reaches the Voicemeeter chain last (13.8) |
| 4 | Keep a plugin-only true-varispeed audition for the sped-up master; label every mode | Deck TAPE with loop slip and lookahead (6.6); TRUE VARISPEED / APPROXIMATION badges (6.2, 8.7) |
| 5 | An export must not produce the wrong file quietly | MASTER export role: FL's file is always the complete original, the tape version is an automatic second file with BPM, cents and key in its name; file print as the host-independent path; verified by command-line render (6.8, 13.5) |
| 6 | Clock hygiene | 6.10 lists all of it as requirements on the experiment |
| 7 | No silent ratio hold | Direct switches to RESAMPLE the moment the ratio moves (6.5.6) |
| 8 | Typing a unit never rewrites the declared source BPM | 8.1: typing solves for the offset |
| 9 | Typed-key readout in every component's first drop, both neighbours in the quarter-tone case, Inspector in the Deck's first drop | 9.1, 9.2; Deck v0.1 is THRU with the full readout (12.5) |
| 10 | Guard the distributed master route | Constant-bend hint for Main pitch (6.5.8); Link roster and a checklist that says what a plugin cannot see (6.9); the `.flp` audit tool is listed for later (12.5) |
| 11 | No position-indexed capture as a main workflow; stored audio shows its age; nothing replaces live input invisibly | No tape store exists (5.5). Loop slip bounds age to one loop and displays it (6.6.4). Anti-goal X2 |
| 12 | Measure before promising | Appendix B: M2, M3, M6, M7 |
| 13 | CPU multiple and latency on the strip; forward the offline flag; hold an offline render until the hosted plugin has loaded | 8.6; 6.13; 6.5.4 |
| - | Ask the user about the driver, and whether parts added during a varispeeded master should be varispeeded too | The first is question 1 of section 15. The second needs no answer: both behaviours exist. TAPE and Clock varispeed everything that plays; in route M5 a new part is varispeeded if it is wrapped and linked, and stays at concert pitch if it is not |

**From the technical judgment**

| # | Must-fix | Resolution |
|---|---|---|
| 1 | Hosted-instance lifecycle as an explicit state machine | 6.5.2: message-thread-only lifecycle, atomic gate, bounded waits, cached state for off-thread `getState`; scenario h; measurement M1 |
| 2 | No silent bounce | 6.5.4; cold-start render test (13.5) |
| 3 | Deterministic event placement; bit-stable tempo; block-independent smoother | 64.64 map and `ceilSnap` (6.4.1); cached steady-state tempo (6.4.3); two-stage ratio pipeline, with the one inherent block dependence (host tempo ramps) named and its test scoped (7.3, 13.4) |
| 4 | Honest golden tests | Null test only on the commensurate grid 125 -> 150; measurements elsewhere (13.4 a and b, 13.5) |
| 5 | Slots bind only after the hosted plugin is live; no pushes during restore; gestures from the message thread; dirty flag | 6.5.3, 6.5.7 |
| 6 | No sample-rate-lie-only version; probe before Direct | 6.5.6 |
| 7 | Decide the master companion now; latency reporting off by default; file-resample print | 5.2; 6.6.2; 6.8 |
| 8 | Loop slip by the fractional musical loop length; show the age | 6.6.4; checked at -106 dB or better (4.2) |
| 9 | Clock stays an experiment and never goes on the Voicemeeter chain first | 13.8 |
| 10 | Probe first; update Live; synth matrix in child processes with time-outs | Stage 0 (12.5); 10.2; 13.7 |

Corrections from the judgments that this document carries: the banked audio after a 3:00 slow-down at 150 -> 140 is 4.39 MiB, not 4.7; "identical to render-then-resample" is claimed only on a commensurate grid and only against the same kernel; the fixed reader delay is 66 samples, taken from the exact rule `(Z + 1) / rho` (exact timing down to r = 0.26 at 32 taps and 0.50 at 64 taps), not from the unverified claim that 64 covers every ratio from 0.25; Direct's exactness is defined against the plugin run natively at `fs / r`; FlexASIO is not a driver-over-driver precedent; FL's live interpolation default is 24-point sinc; any resampler placed last on the master time-scales the mixer effects, not only a tape design.

## Appendix B. Measurements

A logging probe (instrument and effect), FL's scripting transport through the FL MCP bridge, and FL's command-line render answer the MS1 items in an afternoon with FL. The others are taken when the plugin they need exists. They decide details and defaults, not the architecture: the design states what happens in either outcome. Results go to `docs/measurements/fl-26.2.md` (and `live-12.1.md`), written by the measuring task. The FL 26.2 session of 2026-12-11 answered M1 to M7, M11, M12, M15, M16 (WAV, except the drop from Explorer), M17, M20, M21 and M25 to M28; their rows say so, and the design's tags for them read [FL 26.2 Mn]. Their gaps, and what is left for a next FL session, are listed in the answers and in `docs/measurements/fl-26.2-followups.md`. Since 2026-12-11 the Live rows are measured on the installed Live 12.1 (question 3 of section 15). Parked (2026-12-11): with MS2, the Host's rows (M8 to M10, M13, M14, M22 to M24), M16's `.vst3` and `.vstpreset` drops, and M18's MPE pass-through.

| # | Milestone | Question | Decides |
|---|---|---|---|
| M1 | MS1, answered for FL 26.2 (Live: MS5) | Which threads call `setState`, `getState` (including autosave during playback), prepare, activation and the offline switch, in FL 26.2, in the GUI and in a command-line render? Does FL render on its main thread? | Which column of 6.5.2 is the common path; render detector 2 (6.8.4) |
| M2 | MS1, answered for FL 26.2 | With the transport stopped: is `process` called for a generator and for a Master effect; are tempo and PPQ valid? | Playing through the Host while stopped; the Deck's STOPPED state |
| M3 | MS1, answered for FL 26.2 | Is a generator that reports latency compensated? Which PPQ does a latent plugin see, with "Use time offset" on and off? | Timing of PPQ-synced features in the hosted plugin; gesture quantising |
| M4 | MS1, answered for FL 26.2 (Live loop brace: MS5) | Song-loop and pattern-mode wraps: block split or mid-block; loop points; the first pass. Are notes and clip starts in consecutive passes placed on whole samples, and how large is the resulting splice residual? | Automatic loop detection; the splice correlation threshold |
| M5 | MS1, answered for FL 26.2 | Reported latency of 1, 5, 12 and 30 s on the Master, live and in export; "Trim PDC silence" | Whether "report lookahead" may default to on for small values |
| M6 | MS1, answered for FL 26.2 | Smart disable: its default for a new third-party plugin; a generator with a long tail; an effect that outputs sound over silent input; is an infinite tail honoured; when does FL call `getTailSamples` (load, activation, render start)? | Tail reporting; documentation |
| M7 | MS1, answered for FL 26.2 | During export: is the offline flag set with default wrapper options (the default of "Notify about rendering mode"); first and last calls; block sizes; the presentation-latency values on the Master | Render detection; sidecar head trim |
| M8 | MS2 | Do parameter titles refresh after a title-change notice? Does "Last tweaked" work through slots? How does FL list JUCE's MIDI-CC helper parameters? | Slot workflow |
| M9 | MS2 | Hosted editors, floating and embedded, for Serum 2, Nexus, Spire, Vital and Omnisphere at this display's scaling | Default editor style |
| M10 | MS2 | The same VST3 module loaded natively by FL and nested in a Host; deleting a Host channel | Module sharing; pinning |
| M11 | MS1, answered for FL 26.2 | How does Main pitch reach VST instruments (the probe logs incoming pitch bend), and does it affect Resample-mode clips? | The route R5 recipe and the double-shift hint |
| M12 | MS1, answered for FL 26.2 | Does replacing a channel keep its notes and automation links, and are automation targets kept by parameter index or by ID? | Migration recipe; Adopt's slot layout |
| M13 | MS2 | FL's bridged mode with the Host on this PC's ASIO chain: stability, focus, playback | Crash-isolation advice |
| M14 | MS2 | Hosted CPU at r = 1.07, 1.12 and 2.0 for Serum 2, Nexus and Spire against native hosting | The CPU claim |
| M15 | MS1, answered for FL 26.2 | Tempo automation: step size seen per block; is the reported PPQ quantised to ticks? | Bounds in 7.3; the Deck's seek threshold |
| M16 | MS1 (WAV): answered for FL 26.2, except the drop from Explorer. MS2 (`.vst3`, `.vstpreset`) | Drops from Explorer and FL's Browser; dragging a print onto FL's Playlist (and Live's Arrangement at MS5) | The drag tile, or its fallbacks |
| M17 | MS1, answered for FL 26.2 | How often `getState` is called with autosave on | State-cache cost |
| M18 | MS5 | Live 12.1, as installed (question 3 of section 15; written for 12.4): read-back after restore, latency handling, MPE pass-through, the offline flag in export and freeze, flush calls with samples but no buses | Live defaults; whether the patch needs a flush flag |
| M19 | - | v1's Direct probe at odd rates. Dropped with the Direct engine | - |
| M20 | MS1, answered for FL 26.2 | Does the audio in a block belong to that block's reported PPQ on the Master behind latent plugins (a click on bar lines)? | The tag table's PPQ; head-trim source 2 |
| M21 | MS1, answered for FL 26.2 | `FL64.exe /R /Ewav /F<folder>`: does FL exit, with which exit code; which `WAVRenderForm` values give 32-bit float, no dither and "Leave remainder"; timing. Known already: it runs unattended and forwards to a running FL [local] | The test runner's settings (13.5) |
| M22 | MS2 | For Serum 2, Nexus, Spire, Vital and Omnisphere hosted in the matrix: which `restartComponent` flags, from which thread, on what action (preset load, editor actions); gesture traffic on a preset load; how long a restart-driven re-prepare takes | The restart hook's handling; the touch rules |
| M23 | MS2 (FL), MS5 (Live) | After rate-limited bulk edits and after `kParamValuesChanged`: which values do FL and Live re-read; does FL add undo entries; does Live write stale values back at the next gesture; how are output parameter changes treated? | Whether the JUCE patch extension of 6.5.4 is needed |
| M24 | MS2 | Does closing a plugin window in FL destroy the editor or hide it? | The floating editor's tie to the Host window |
| M25 | MS1, answered for FL 26.2 | `setProcessing` and `setActive` calls on transport start, stop and seek, with "Reset plugins on transport" off and on; their threads | Reset forwarding |
| M26 | MS1, answered for FL 26.2 | The threads of `setupProcessing` and `setActive` at render start and end, in a GUI export and a command-line render | Offline forwarding (6.5.5) |
| M27 | MS1, answered for FL 26.2 | Does FL's "Leave remainder" keep rendering while a plugin still outputs sound after the song's end, and does it use `getTailSamples`? Does FL record its last export folder where a plugin can read it? | The EFFECT-role tail; "Print FL's last export" |
| M28 | MS1, answered for FL 26.2 | Does FL send an effect its track name (VST3 `IInfoListener`)? Can FL's main window title be read to prefill the project name? | Deck placement; print names |

## Appendix C. Checks run for this document

Throwaway Python 3.12 with NumPy 2.4, in the session scratch directory, outside the project. A reboot may clear it.

| File | What it checks |
|---|---|
| `checks\design\units_check.py` (log `units_out.txt` beside it) | v1: every row of 8.3; key and Camelot readings; lookahead lifetimes, head starts, lag and backlog for 140 -> 150, 150 -> 140 and 125 -> 140; loop-slip intervals and stale windows; ring and print sizes; CPU counts; the Clock cadence; the commensurate test grid |
| `checks\design\host_engine_check.py` (log `host_engine_out.txt`) | v1: the Host's time map as specified in v1's 6.4: 64.64 fixed point, snapped ceil, per-sample smoother; `need >= 0`; no late events; event placement against exact rationals at eight ratios and two block patterns; three-hour accumulation error |
| `checks\design\smoother_slip_check.py` (logs `smoother_slip_out.txt`, `smoother_combo_out.txt`) | v1: smoother settle time and pitch lag; loop slip by a fractional loop length at five ratios |
| `checks\review-dsp\*.py` (logs `*_out.txt`) | The DSP review's models, re-read for v2: literal 64.64 model of v1's 6.4.3 (invariants, hold-back distortion, unity after a move, hosted sample time, gate backlog, map phase at PLAY); ratio-pipeline sidebands on fixed and FL-like blocks with and without knot interpolation; kernel passband, images and aliases near Nyquist; worst-case sample-peak gain; per-sample against block-end Deck walls; loop slip on whole-sample passes; TRANSIENT power |
| `checks\review-product-user\*.py` (logs `*_out.txt`) | The product review's numbers: the FIXED/TEMPO trap, hosted-sampler drift, PRIMING and pre-roll lengths and a pre-roll simulation, taper coverage, print sizes at 96 kHz, overs on a clipped master |
| `checks\final\checks_final.py` (log `checks_final_out.txt`) | v2: `L_H = ceil((H + 35) / rho_floor)` for floors 0.25 / 0.5 / 0.75 / 0.84 and `H` = 0 / 64 / 240 / 2048, with zero violations of `(L + 1) * rho >= H + W + 1` over `[floor, 4]`; image rejection and passband of the 64-tap kernel at 48 and 44.1 kHz for cutoff scales 1.0 to 0.90; the taper's lane coverage and 7-bit step; pre-roll lengths and a slip simulation with and without the one-beat margin; print lengths `ceil(N / rho)`; tag-table and `qHist` sizes; hosted-sampler drift; the Deck's reach against its 66-sample wall; key rounding at +/-50 and +/-150 c; 64-tap CPU counts |
| `checks\final\slew_check.py` (log `slew_check_out.txt`) | v2: the reader-reach condition through fast downward ratio steps for floors 0.5 and 0.25: clamped reads at Glide 0 to 2 ms, none at 5 ms or more |

Limits of this verification: the host is modelled, not measured; the signals are synthetic; no C++ was written and nothing was listened to; CPU figures are operation counts. The causality argument for hosted instruments was also re-derived and re-simulated independently in [J-tech 2] and in the DSP review, and the corridor, loop-slip and gesture arithmetic in [P1 Appendix B].

Read for this document, beyond the research notes, proposals, judgments and reviews: JUCE 9.0.7's `juce_VST3PluginFormatImpl.h` (the hosted `restartComponentOnMessageThread`: reset on `kReloadComponent`, release and prepare on `kIoChanged`; `getVST3Client()`, `getIComponentPtr()`, `getPreset()` and `setPreset()`; the reference-counted module handles) and `juce_audio_plugin_client_VST3.cpp` (`paramChanged`, which calls `performEdit` on the message thread; `setProcessing(false)` mapped to `reset()`; the per-block `setNonRealtime`; `processBlockBypassed` called only when the processor supplies no bypass parameter; the FL-only lock; the bus-less flush check, which applies to Wavelab only), in the copies the host-engineering review downloaded; the JUCE 9.0.7 release record (target commit `ae9ad0d7bc5f7a96d11c69b23c1560132aadb99a`); the FL manual's command-line section; and the user's own notes on FL's command-line render. Build Tools paths and versions were checked on this PC (`vcvars64.bat` puts CMake 3.31.6 and Ninja 1.12.1 on the PATH; the compiler is 19.44.35226).

## Appendix D. Review resolution

Every finding of the three reviews, and what v2 did with it. "Accepted" means the fix is in this document and in PLAN.md; "adapted" means the problem is fixed but by a different means than the reviewer proposed, with the reason given. Where the reviewer's evidence disagreed with v1, it was checked (noted as "checked").

**DSP, maths and timing** (`review-dsp-timing.md`)

| # | Sev. | Finding | Verdict | What was done | Where | Plan |
|---|---|---|---|---|---|---|
| F1 | major | 66-sample reader delay too small for the 0.25 floor and the 64-tap offline kernel; per-block position freeze in exports | Accepted, checked (`33 / 67 = 0.4925`; clamps reproduced for fast steps) | Latency from the floor: `L_H = ceil((H + 35) / rho_floor)`, 70 at the default floor 0.5; one 64-tap kernel live and offline; the clamp is a debug assertion; minimum Glide 5 ms; zero-clamp test over `[floor, 4]` | 4.3, 6.2, 6.4.3, 6.4.4, 7.1, 7.3, 13.3 | T2.01, T2.05 |
| F2 | major | The hosted chain's latency `H` not mapped through the time map | Accepted | Reader at `q(t - L_H) + H`; `H` in the latency formula; latency changes at the next stop; "exact at or above the floor" | 4.3, 4.7, 6.4.3, 6.4.4, 6.5.10 | T2.01, T2.05 |
| F3 | major | A closed gate stops `rendered` but not the map: backlog burst, lost note-offs | Accepted | Gated blocks write silence and advance `rendered`; note-offs and all-notes-off at reopen; scenario n and h | 6.4.3, 6.5.2, 13.4 h, n | T2.01, T2.04, T2.09 |
| F4 | major | Null tests and the FL equivalence gate cannot pass as written | Accepted | Band-limited `TestSynth` (16 kHz marker, 2 ms attacks); cross-converter checks band-limited with measured thresholds; -120 dB nulls only against our own reader; sub-sample alignment from logged note-on indices; golden test starts on a commensurate sample | 13.2, 13.3, 13.4 a and b, 13.5 | T1.05, T2.02, T2.09, T2.11 |
| F5 | major | Block ramp needs equal blocks; on FL's blocks no better than holding; automated offsets zipper | Accepted | Control knots at true block-start times, linear interpolation with a delay `D` of one maximum block, then the glide; discontinuities reset the knots; table restated on FL-like blocks | 4.6, 7.3, 13.3 | T1.06 |
| F6 | minor | Hosted sample time jumps when the ratio moves; tempo wobble in TEMPO lock | Accepted | `vtime` advances by rendered samples and is re-anchored only at discontinuities; `vbpm = Bs` bit for bit when settled at offset 0; the 0.06 to 0.2 % deviation during host ramps documented | 6.4.3, 6.4.4, 13.4 d | T2.01, T2.05 |
| F7 | minor | Loop-slip -106 dB claim assumes ideal passes; fixed splice law; Session lengths unverified; first wrap treated as a seek | Accepted | Correlation search within +/-2 samples, gains from the measured correlation, refusal below 0.9 (LOOP NOT REPEATING); provisional loops confirmed from the audio; 4.2 restated; M4 measures the residual in FL | 4.2, 6.6.4, 7.4, 13.3, 13.4 #5 | T3.02 |
| F8 | minor | Tag table far shorter than the ring on FL's blocks | Accepted (same as H6) | Stride-256 entries plus discontinuities, sized from the ring | 6.6.1 | T3.01 |
| F9 | minor | Deck walls checked against the block's last input; output depends on block size | Accepted | The newest input for output `n` is `w0 + n`; actions scheduled at exact sample indices with a margin in samples | 6.6.1, 6.6.3, 13.4 #2 | T1.07 |
| F10 | minor | With LA = 0 a speed-up spends the reported latency; output 1 ms early after STARVED | Accepted | The near wall is at `L_D` = 66; the bank is exactly `d - L_D` | 4.1, 6.6.1 | T1.07 |
| F11 | minor | TRANSIENT declick not equal power (+2.9 dB) | Accepted | Overlap normalised by `1 / sqrt(g_in^2 + g_out^2)`; one default law | 7.4 | T1.07 |
| F12 | minor | Imaging near Nyquist at deep slow-downs | Accepted, checked | 64 taps everywhere plus a cutoff scale to 0.95 below rate 0.9 to 0.8: images of 20 to 22 kHz content at least 101 dB down at 48 kHz | 7.1, 13.3 | T1.05 |
| F13 | minor | "3 dB worst case" for overs is not a bound; TAPE output can clip the master | Accepted | Bound and typical range stated; TAPE output peak and monitor trim; prints follow the user's 24-bit rule | 4.4, 6.6.6, 6.8.5 | T1.08, T3.07 |
| F14 | minor | Print-length formula disagreed with the stated numbers | Accepted, checked | `ceil(N / rho)` frames | 4.4, 6.8.1, 13.4 #13 | T1.08 |
| F15 | minor | Unity bit-exact only until the first move; no Deck state for "ratio 1 with a lag" | Accepted | Unity micro-glide (`1 + 2^-14` until the fraction wraps); HOLDING state | 6.4.4, 6.6.3, 13.4 f, #18 | T2.01, T1.07 |
| F16 | minor | Sidecar capture ends on a 1 s wall-clock gap even offline | Accepted | Offline, the capture ends only on leaving offline mode, re-prepare, reset or destruction; provisional finalise and extend; length check against the PPQ span, PRINT INCOMPLETE | 6.8.3 | T3.05 |
| F17 | minor | `rhoDelay` of 66 entries cannot serve step 6 | Accepted | `qHist` of `L_H + maxBlock + 1` entries; the reader's position and rate come from it | 6.4.2, 6.4.3 | T2.01 |
| F18 | minor | Deck transport edges: seek threshold vs tick-quantised PPQ; start reads; reported lookahead while stopped | Accepted (a, b, c) | Threshold `max(10 ms, 2.5 ticks)` persisting into the next block; reads back to `wD - d0` at a start; reader at `d0` while stopped when the lookahead is reported | 6.6.1, 6.6.5, 13.4 #1, #9, #15 | T1.07, T3.03 |
| F19 | minor | Bounded gate wait must not proceed while audio is inside the hosted plugin; needs seq_cst | Accepted (same as H1) | See H1 | 6.5.2 | T2.04 |
| F20 | minor | Streaming tuning estimate depends on level | Accepted | Normalised streaming form `Z / S`, alpha per unit of time; `d0` mapped into [-50, +50) | 9.4 | T5.02 |
| F21 | minor | Small numeric and wording errors | Accepted, all items | `n = floor(total / 100 + 0.5)`; mock-up splice timer 0:19; ring size for 3 minutes at half speed; tape-start head start `r * T / 2`; dip catch-up `(1 - x)` of the dip; `d_min` restated; print cost 2.21 / 2.37 G; `fromDouble` clamp; latency in ms computed; EFFECT-role backlog stated | 4.1, 6.4.1, 6.7, 6.8.4, 7.6, 8.4, 8.7, 9.1 | T1.04, T1.10 |

**Host integration and plugin engineering** (`review-host-engineering.md`)

| # | Sev. | Finding | Verdict | What was done | Where | Plan |
|---|---|---|---|---|---|---|
| H1 | major | Gate time-out proceeds into lifecycle work (use-after-free); Dekker handshake needs seq_cst | Accepted | No lifecycle work while `inAudio` is set; retry from a timer; unbounded wait only in the destructor after deactivation; seq_cst stated; 10^8-iteration stress test against a canary | 6.5.2, 13.4 h | T2.04, T2.09 |
| H2 | major | JUCE performs its own restart lifecycle outside the gate, synchronously and re-entrantly | Accepted, checked in the 9.0.7 source | A small JUCE patch routes hosted `restartComponent` to `HostedSlot`, which closes the gate and does the work; re-entrant requests queued; 64-channel scratch buffers with counts re-read; our latency notice posted after `setState`; unpatched fallback specified | 6.5.1, 6.5.2, 6.5.3, 12.1, 13.4 n | T2.03, T2.04 |
| H3 | major | Silent slot update plus one `kParamValuesChanged` leaves JUCE's controller cache stale | Accepted | Asynchronous bulk changes through rate-limited `performEdit`; synchronous restore unchanged; the fake host reads slots back like Live; M23; patch extension only if M23 shows a need | 6.5.4, 13.4 i | T2.06, T2.09, T2.12 |
| H4 | major | Export sidecar is pre-fader, pre-EQ, pre-pan, so not FL's file; zero-trim fallback eats silence | Accepted | Pre-fader line in the Print panel; file print of FL's export as the exact route; "Print FL's last export" if M27 finds the folder; test with Master fader automation; head trim from presentation latency or PPQ, never sample values | 4.4, 6.8.2, 6.8.3, 10.1, 13.5 | T3.05, T3.09 |
| H5 | major | Print job, timers, posts and hosted modules outlive the render, instance or DLL | Accepted | Prints stream during the render; `.partial.wav` renamed at completion; all threads owned and joined; no detached threads, `std::async` or raw-`this` posts; hosted modules pinned; destroy-after-render and module-unload scenarios | 6.5.1, 6.8.1, 6.11, 13.4 o, #12 | T1.08, T2.04, T3.05 |
| H6 | major | Tag table sized in blocks, not time | Accepted (same as F8) | Stride and discontinuity entries sized from the ring; tests with 1- and 21-sample blocks | 6.6.1 | T3.01 |
| H7 | major | No working automated test for risk 1: pluginval marshals to the message thread; a JUCE-based fake host cannot make off-thread calls; FL-only lock untested | Accepted | The fake host is a raw VST3 host on the SDK 3.8.1 hosting helpers; a copy named `FLFakeHost.exe`; pluginval once per milestone without `--skip-gui-tests`; `JUCE_LOG_ASSERTIONS` in dev builds | 12.3, 13.1, 13.4 h, 13.7 | T1.03, T2.09 |
| H8 | major | Crash marker too coarse and in the wrong place | Accepted (with PU23) | One marker per risky call plus a first-seconds marker; pid plus creation time; quarantine only the named identity and call; one decision per identity with Retry once, Load anyway, Retry all; Make bridged only after M13 | 6.5.6, 13.4 l | T2.04 |
| H9 | major | Offline forwarding by re-prepare makes the audio thread wait inside JUCE's FL lock | Accepted, checked (per-block `setNonRealtime` in the client) | Re-prepare only when the setup arrives on the message thread; otherwise per-block `setNonRealtime`; the audio-thread wait only for a plugin still loading; M26 | 6.5.5 | T2.04, T1.13 |
| H10 | major | Copy-after-build into the live VST3 folder fails while FL holds the DLL and replaces the release | Accepted | Build output stays in `build\`; `tools\install.ps1` with lock check, temporary name and rename; dev identity with its own codes, names and folder; releases archived for rollback; PDBs kept | 6.1, 12.3, 12.4 | T1.01, T1.11 |
| H11 | major | FL's command-line render load-bearing and unverified | Accepted; partly answered from the user's notes (unattended, forwards to a running FL, `/F` works) | M21 for the rest; runner refuses while FL runs, renders a copy alone, snapshots and restores `WAVRenderForm`, runs from PowerShell; desktop-driven export as the fallback | 10.1, 13.5, App. B | T1.13, T2.11 |
| m1 | minor | JUCE adds its own Bypass to the Host; default bypass drops note-offs | Accepted, checked | Each plugin supplies its own bypass through `getBypassParameter()`, so JUCE never calls `processBlockBypassed`; the Host keeps feeding MIDI | 6.5.12, 6.13 | T1.09, T2.05 |
| m2 | minor | Outer reset forwarded as JUCE's heavy hosted `reset()`, posted | Accepted | Forwarded as the hosted raw `setProcessing(false)` then `(true)` on the same thread; M25 | 6.5.2 | T2.04 |
| m3 | minor | Assign-on-touch triggered by programmatic gestures | Accepted | Touch = gesture with the mouse down over the hosted editor (or within 300 ms); bursts are bulk; Learn button; M22 | 6.5.7 | T2.06 |
| m4 | minor | Polling hosted state every 2 s | Accepted | Event-driven refresh, never re-entrant; the restored blob returned byte for byte until a change; state stored as `.vstpreset` | 6.5.2, 11.1 | T2.04, T2.07 |
| m5 | minor | pluginval state tests need deterministic slots and byte-identical state; cannot preload a hosted synth | Accepted | Unmapped slot values stored; stamps unchanged on save; `SPOOL_TEST_AUTOLOAD` in dev builds | 6.5.7, 11.4, 13.7 | T2.07, T2.09 |
| m6 | minor | Hosted parameter text takes a `MessageManagerLock` | Accepted | Text fetched on the message thread only, cached for other threads | 6.5.7 | T2.06 |
| m7 | minor | FL's right-click items vanish from hosted knobs | Accepted, MS4 | Patch extension returns FL's context menu for the mapped slot | 6.5.9 | T4.05 |
| m8 | minor | Plugin choosing and relocation on this PC's folder layout | Accepted | Folder walk without loading; search; JUCE file browser elsewhere; UID-to-path map; enumeration under a crash marker | 6.5.1, 11.5 | T2.07 |
| m9 | minor | Direct probe on a worker thread | Accepted, superseded | The Direct engine and its probe are not built | 3.2, 5.5 | - |
| m10 | minor | The Deck's tail cannot follow its mode while active | Accepted | Tail fixed at activation from mode and role; documented; M6 records when FL asks | 6.13 | T1.09 |
| m11 | minor | Flush calls with samples but no buses advance the map and the ring | Accepted, checked (JUCE's no-bus check applies to Wavelab only) | Measured in M18; if seen, the patch passes a flush flag | 10.2, App. B | T5.01 |
| m12 | minor | JUCE applies only the last automation point per block; short triggers lost | Accepted | Latched trigger edges; documented quantisation | 6.7 | T3.04 |
| m13 | minor | The "zero allocations in process" test would fail on code Spool does not own | Accepted | Hosted call excluded and counted separately; event lists pre-sized; one hosted listener registered with the gate closed | 7.8, 13.3 | T2.05, T2.09 |
| m14 | minor | Sidecar prints overwrite each other; concurrent `settings.json` writers | Accepted (with PU12) | Never overwrite; project name, date and counter; atomic settings writes under a named mutex; no file writes in constructors | 6.8.5, 6.11, 11.4 | T1.08, T2.07 |
| m15 | minor | Git Bash path mangling; C runtime unpinned; JUCE assertions invisible | Accepted | `MSYS2_ARG_CONV_EXCL` or PowerShell; static runtime; `JUCE_LOG_ASSERTIONS` in dev builds | 12.1, 12.3 | T1.01 |
| m16 | minor | Lifecycle edges: idempotent prepare, destructor thread, floating editor ownership | Accepted | Prepare skipped when the setup is unchanged; hosted destruction on the message thread, editor first; floating editor tied to the Host window, position per monitor layout; M24 | 6.5.2, 6.5.9 | T2.04, T2.08 |

**Product and user workflow** (`review-product-user.md`)

| # | Sev. | Finding | Verdict | What was done | Where | Plan |
|---|---|---|---|---|---|---|
| PU1 | blocker | Without FL's render notification, TAPE writes a wrong FL export silently | Accepted | Three render detectors (flag, message-thread `process`, faster than wall-clock, the last late by design and stated); MASTER role; standing warning until a notified render; "Spool Deck" FL preset with the option on; scenarios with the flag suppressed; FL render with the option off | 6.8.4, 10.1, 13.4 #11, 13.5 | T1.09, T1.12, T3.09 |
| PU2 | major | Speed automation ignored or truncated in exports, with no report | Adapted: the problem is fixed, the "decide per render" mechanism is rejected | The Deck cannot know at a render's start whether the speed will move, and switching mid-render cannot reproduce "as heard" when the start value is not 0. Instead: MASTER keeps FL's file original and says so live and after the render; the print uses the start value and says so; EFFECT role renders as heard with backlog and starve notes; gestures documented as the moves that render; scenario 10 variants | 2.2, 6.8.4, 13.4 #10 | T3.05 |
| PU3 | major | Offline MASTER specified two ways; an unreported lookahead may shift FL's file | Accepted | One rule: offline, the resting lag is `L_D` whatever the lookahead; gestures planned from there; scenario variant | 6.6.1, 6.6.2, 6.7 | T1.09, T3.03 |
| PU4 | major | A faster loop audition plays a wrong-speed pass after every play | Accepted, checked | Automatic silent pre-roll `(Lambda + 1 beat)(1 - 1/r) + 20 ms` for a remembered or typed loop; PRIMING only for unknown loops, with its cause | 4.2, 6.6.3, 6.6.4, 13.4 #6 | T3.02, T3.03 |
| PU5 | major | Hosted-sampler audio drifts under any offset while the window says STEADY | Accepted, checked | Text corrected; sampler detection from the sub-category or a tick; drift status; host-synced samplers exempt; `LoopSampler` fixture | 2.2, 4.7, 6.5.13, 8.6, 13.4 p | T2.05, T2.08 |
| PU6 | major | The FIXED/TEMPO switch depends on click order (+392 c) | Accepted, checked | Typing SOURCE declares and switches to TEMPO; a mode switch never changes `r`; FIXED shows a sentence | 6.2, 8.1 | T2.05, T2.08 |
| PU7 | major | No rule for a full slot table; Clear or Map all can re-target automation; preset loads fill slots | Accepted | Touch rules; driven flags; least-recently-touched recycling; SLOTS FULL; confirmations; tests | 6.5.7, 13.4 i | T2.06 |
| PU8 | major | No way to bring an existing Serum channel into a Host | Accepted | MS2: recipe in the empty Host plus `.vstpreset` import and Unwrap; MS4: Adopt from FL presets, with the slot layout following M12 | 6.5.11 | T2.07, T4.03 |
| PU9 | major | Route R5 recipe incomplete; Main pitch shifts clips twice | Accepted | Ordered checklist (TIME locked at the original tempo; channel pitch for Sampler one-shots; then the tempo); Main pitch only if M11 clears it; instruction line rewritten; `spool-audit` tool in MS4 | 6.9, 8.7, 10.3 | T4.01, T4.02 |
| PU10 | major | Audio-only projects sent to the weaker live route | Accepted | Recommendation per project type: R5 with FL's own features for audio-only projects | 2.2, 10.3 | T4.08 |
| PU11 | major | Speed parameter too coarse for automation and controllers | Accepted, checked | sinh taper with `k = 5.3`, plain values in cents unchanged | 6.14 | T1.04, T1.09 |
| PU12 | major | Prints anonymous and piling up | Accepted | Explicit arming; project-name field prefilled from FL's title; date, time and counter; per-project folders; renders under 10 s skipped; folder size shown | 6.8.3, 6.8.5 | T1.08, T3.05 |
| PU13 | major | Float default does not play on the XDJ-AZ; overs are normal on this master | Accepted, adapted | The format is asked once ("rekordbox 24-bit" or "mixing float"), and so is the overs rule (stated trim in the name, or float), rather than trimming without asking, in line with the user's standing preference to be asked before any gain change to their masters [local]; source and print peaks shown | 4.4, 6.8.5 | T1.08 |
| PU14 | major | A Deck saved in TAPE comes back engaged | Accepted | Reopens in THRU with a resume button that restores mode and arming, unless `restoreTape` is on; anti-goal X11 | 3.3, 6.14, 11.2 | T1.09 |
| PU15 | minor | No +/-8 % range | Accepted | 8 and custom ranges | 8.5 | T1.10 |
| PU16 | minor | The fader invites up moves it cannot honour; badge stays lit at 1.00x | Accepted | Reachable range shaded; "1.00x (STARVED)" and similar instead of the badge | 6.2, 6.6.3, 8.7 | T1.10, T3.07 |
| PU17 | minor | "FL is at" flip assumes the user is about to change the tempo; reverse flip undefined | Accepted | The flip asks; the reverse flip keeps the total and says "set FL back to Bo" | 6.2 | T1.10 |
| PU18 | minor | A2 inside TAPE hidden behind MANUAL; a typed RESULT does not hold | Accepted; the RESULT-lock option rejected | SOURCE field in TAPE; "RESULT follows FL's tempo" line and a hint on tempo steps. A RESULT lock would make the plugin move its own automatable parameter when the host tempo changes, which 8.1 and Steinberg's rule forbid | 6.2, 8.1 | T1.10 |
| PU19 | minor | TAPE's lines assume the master | Accepted | Placement from the track name or a switch; bus-specific line | 6.6.6 | T1.10 |
| PU20 | minor | Stopped, the Deck plays 1.00x while the Host plays at tape pitch | Accepted | STOPPED state | 6.6.3 | T1.07 |
| PU21 | minor | Key-landing advice names a missing field and omits options | Accepted | Advice phrased per setting, with the keep-the-tempo options | 9.1 | T1.10 |
| PU22 | minor | Must-see states live in a closed window | Accepted | Windows notifications for MISSING/FAILED at load and for incomplete renders and prints | 8.8 | T2.08, T3.07 |
| PU23 | minor | The crash marker blames every Host that was loading | Accepted (with H8) | Per-call markers; Retry all in this project | 6.5.6 | T2.04 |
| PU24 | minor | Print and editor safety details | Accepted | `.partial` rename; drops load into the panel; PRINT button; speed 0 refused; print folder default; floating editor tied to the Host window; one-line strip | 6.5.9, 6.8.1, 6.8.2 | T1.08, T2.08 |
| PU25 | minor | "Keep key" too late | Accepted | Built in MS2 | 6.5.8 | T2.05 |
| PU26 | minor | Key detection reaches the master only last | Accepted | Whole-file analysis of dropped files and export captures in MS3; key in print names | 9.2, 9.7 | T3.06 |
| PU27 | minor | Snap stored as a mode but the plugin never moves its parameter | Accepted | Snap quantises input only; drift after a tempo change is shown | 8.5 | T1.10 |
| PU28 | minor | Key readout flickers at the 35-cent line | Accepted | Hysteresis: two keys from 37 c, back to one at 33 c | 9.1 | T1.04 |
| PU29 | minor | Host BPM readout reads backwards for a DJ | Accepted | "sounds as if made at ... BPM, plays at ..." | 6.2, 8.6 | T2.08 |
| PU30 | minor | First usable Host after 8 to 12 days | Accepted, adapted | The first drop is Spool Deck 0.1 within days (with the TAPE slow-down the reviewer suggested); the Host's work is its own milestone, built in parallel lanes from day one, so nothing Deck-related sits on its critical path | 12.5 | MS1, MS2 |
| PU31 | minor | Test hazards on this PC | Accepted | Runner refuses while FL runs; scratch-built test projects; `/F` flag; user warned about popped-up windows | 10.1, 13.5 | T1.13, T2.11 |
| PU32 | minor | Show what is heard; offer the live signal | Accepted | "hearing bar X, FL at Y"; hold-to-hear-live | 6.6.6, 8.7 | T3.07 |
| PU33 | minor | Over-engineering | Accepted | SHIFT and its ABX dropped; Direct dropped; Deck policy options cut to defaults; DJ skin dropped; REC only if M7 requires it | 3.2, 5.5 | - |

Totals: 81 findings (21 DSP, 27 host engineering, 33 product).

- **80 accepted.** Two of them, PU13 and PU30, were adapted to a different remedy.
- **1 counted as rejected: PU2.** Its proposed mechanism was rejected, and its problem was fixed another way.
- **One option rejected inside an accepted finding:** PU18's RESULT lock.

## Appendix E. Corrections after MS1 (2026-12-10)

MS1 was built, verified and committed on 2026-12-10. Its checks raised open points, and a follow-up pass fixed them before the first FL session with the user: in the code, each with a test, and in the documents. These are the changes that pass made to this document, to PLAN.md and to the FL session runbook (`docs/measurements/fl-session-runbook.md`). Nothing was renumbered.

| Section | What changed | Why |
|---|---|---|
| 6.12, 7.1 | The 128-tap print kernel has a table of its own: 4000 points per zero crossing, 256,000 floats (about 1 MB), built on the print worker by the first print. 7.1 keeps the print figure of about -136 dB and lists beside it the ratios and tones measured short of it, each the exact kernel's own shortfall. The 64-tap kernel's figures are unchanged | Through the shared 512-point table the print kernel reached only about -120 dB at 15 to 20 kHz (T1.05, T1.08). 4000 rather than 4096, which ran 1.6 times slower through cache-set aliasing |
| 7.2 | The output bandwidth at -16 % reads 19.6 kHz (was 20.2 kHz) | `r * s * fs / 2` with 7.1's cutoff scale, which is 0.97 at r = 0.84; 20.2 kHz left the scale out |
| 7.3 | Three rules the code follows are written in: the glide also snaps when double precision stalls a slow glide; knot values are clamped to the rate range before the glide; on the Deck a transport start, a confirmed seek and a host reset or gap step the speed | T1.06 added the first two. T1.07's verifier found that the Deck did not step at those events, so a speed that arrived with one acted `D - L + 1` samples late (41 ms in the core test); the follow-up fixed it |
| 7.8 | A bullet on the assertion lines of dev builds: queued on the audio thread for the message thread's timer to write; `OutputDebugStringA` is still called there, so DebugView is not run while FL plays | T1.09's verifier found the dev build writing JUCE's audio-thread assertions to the log file on that thread. The follow-up queues them; its verifier noted the system call that remains |
| 8.3, 8.5 | The CDJ +/-16 % semitones read +2.569 / -3.018 (were +2.570 / -3.019); the 16 % fader span reads +256.9 / -301.8 c (was +257.0 / -301.9) | The old cells rounded the two-decimal cents a second time. The exact values, 12 log2(1.16) = +2.5694977 and 12 log2(0.84) = -3.0184652, round to +2.569 / -3.018. T1.04's tests already used them |
| 8.8 | The "no host tempo" mock: the note "the host sends no tempo" stands in the "FL is at" row, not on the BPM row | The follow-up moved it there, so the hint after a tempo step keeps the BPM row's width and is no longer cut off (T1.10's second check). Superseded 2026-12-12 by the tab layout: the note stands at the right of the BPM row, over the hint |
| 12.3 | The release preset keeps its PDBs beside the build too; PDBs are never installed. A release module names its PDB by file name alone (`/PDBALTPATH:%_PDB%`) | WER collects crash dumps of every program on this PC, and a dump of a release module could not be symbolised without its PDB. With the full path, every release module would carry the build folder and the Windows user name in it (the MS1 follow-up's gate) |
| 13.4 #13 | The fake-host file-print scenario compares the print with the exact band-limited signal; libsamplerate is compared in the core tests. Accepted | The fake host links neither libsamplerate nor `spool_core` (T1.08) |
| 13.7 | pluginval runs its own built-in copy of Steinberg's validator, version 3.7.14, and has no `--vst3validator` option; the pinned SDK 3.8.1 validator runs separately, through `tools\validator.ps1` | Found by T1.12 |
| PLAN.md 2.3 and every task block; `docs/measurements/fl-session-runbook.md` | Every PowerShell script runs as `powershell -NoProfile -ExecutionPolicy Bypass -File tools\...` | Windows PowerShell's execution policy here is Restricted, so `powershell -File` refuses to run scripts, and the policy must not be changed (T1.11, T1.12) |
| PLAN.md 3, the MS1 checklist's item 3; 13.6 ("Lag and Return"); `docs/measurements/fl-session-runbook.md` | "BEHIND grows 4.0 s per minute" is checked in song mode, playing straight through | FL sends loop points only after the first loop, and in MS1 the Deck takes a backward jump without them for a seek: in pattern mode the first loop wrap resyncs the head and the lag starts again. MS3's loop tracker (T3.01) removes this (T1.07's verifier). 2026-12-11: the premise was wrong for FL 26.2, which sends its loop points from the first block with the cycle flag on while playing [FL 26.2 M4], so the MS1 Deck takes the first wrap onto them for the loop wrap. The song-mode instruction stays: pattern mode was not walked, and behind more latency than the seek threshold the wrap comes early [FL 26.2 M20] (`docs/measurements/fl-26.2-followups.md`, P1) |
