# Prior art and UX research: host-tempo-synced varispeed plugin (VST3)

Planning-phase research notes. Written 2026-12-08. Nothing was built, installed or downloaded for this document. The only code run was a throwaway unit-conversion script in a scratch directory outside the project (results in Appendix A).

## How to read this

Confidence marks used on every claim:

- **[V] VERIFIED** - read today in a primary source (vendor manual, vendor page, or the forum thread itself).
- **[L] LIKELY** - secondary source, a search-engine summary of a primary document that would not open, or a strong inference from verified facts.
- **[U] UNCERTAIN** - one weak source, conflicting sources, or an inference that needs a hands-on check.
- **STALE?** - the source is older than 2024 and the behaviour may have changed.

Ask IDs (A1 to A7) are the ones in the project brief: A1 host BPM, A2 manual/source BPM, A3 capture buffer, A4 speed-up, A5 percent/cents/semitones/Hz, A6 key detection, A7 better architecture.

Method caveats:

- Web pages were read through a fetch tool that returns a model-made extraction, not the raw page. Everything below is paraphrased. Re-open the link before quoting wording in anything user-facing.
- Pages that would not open today (403/404/429/too large): Avid's current Elastic Audio guide, the Antares Track Pitch + Time help article, the Loopcloud sync article, the ShaperBox 3 manual PDF, the XDJ-AZ and CDJ-3000 manual PDFs, Elisabeth Homeland's own product page, Baby Audio's Warp page. Where these matter, the claim is marked [L] or [U] and names the substitute source.
- Reddit threads did not surface in any search today. Forum evidence is from Image-Line, KVR, Steinberg, JUCE, Sonic Charge and Serato forums.

---

## 0. One-page summary

1. **Both of the user's DAWs already do varispeed-to-project-tempo on clips.** FL Studio: Channel Settings > Time stretching > `Mode > Realtime > Resample` with `TIME` locked to project tempo. Ableton Live: the `Re-Pitch` warp mode. Both follow tempo changes in real time. [V] A plugin that only repeats this for timeline clips adds little. (A1, A7)
2. **What neither DAW does:** varispeed on a live input, an instrument output, a bus or the master; a control you can ride or automate that is separate from project tempo; one display that ties percent, semitones, cents, Hz, BPM and key together; any key readout at all. A 2026 vendor article and three forum threads (KVR 2023, Image-Line July 2026, Steinberg August 2026) describe exactly these gaps. [V] (A5, A6, A7)
3. **Tools get their audio in four ways:** (A) a live rolling buffer, (B) a capture pass, (C) a file the plugin loads itself, (D) the DAW's clip via ARA. Each has a different answer to "can it speed up?" See section 2.1. (A3, A4, A7)
4. **Speed-up on a live insert is possible only while a backlog exists.** Gross Beat, TimeShaper and friends all express time as an offset into the past that can shrink back to zero and never go positive. Sustained speed-up needs the plugin to own the audio in advance (capture pass or loaded file) or a large declared latency. The user's instinct in A4 is right about live streams and wrong about captured or loaded audio. [V for the offset model; maths in Appendix A] (A4)
5. **Slow-down on a live insert is easy but accumulates lag** at (1 - speed) seconds of audio per second. A 140 to 128 BPM pull-down on a 3:30 track ends about 19.7 s late with 18 s of audio buffered. Every live tool therefore forces a return to sync (loop boundary, spring-back, jump). [V for the tools; maths in Appendix A] (A3)
6. **No plugin found does the exact ask** (declare source BPM, follow host BPM, resample to match, show the resulting key). The closest commercial insert is SKRUU (Gazillion Industries, USD 29, 2026): a rideable varispeed insert with a host-tempo sync state display, but no source-BPM matching, no cents or Hz, no key detection. [V vendor page; absence = L] (A1, A2, A5, A6)
7. **ARA is not available today in either DAW.** FL Studio: a site admin said in May 2026 that it is on the roadmap, no date. Live 12: no. **New today: Live 13 was announced 2026-11-10 with ARA 2 support, public beta now, release early 2027.** [V press] Design the audio-source layer so an ARA provider could be added later; do not depend on it. (A7)
8. **Best UI precedents to borrow:** Logic's Varispeed display (four switchable units: percent, resulting BPM, semitone detune, tuning reference in Hz); Fender Studio Pro's Tape mode (Speedup, Transpose and Tune linked so editing one moves the others); Audacity's Change Speed dialog (all fields linked); Traktor's Resulting Key (nearest key plus cents offset with key lock off); CDJ range buttons; Gross Beat's Safety Line and Pro Tools' red out-of-range shading for "cannot keep up". [V/L, see section 3] (A5, A6)
9. **Getting audio in and out by drag and drop works in FL on Windows, with known traps.** FL Browser or Explorer onto a plugin window works when the plugin registers a full OLE drop target and the wrapper option `Accept dropped files` is on (default on since FL 25.2.2). Drags from Edison and drags out of a plugin into the Playlist each have a documented Win32 gotcha. Dragging a Playlist clip straight onto a third-party plugin is undocumented. [V/L/U, see section 4]
10. **Demand is real and current.** "Sped up" and "slowed" releases are a mainstream label practice (press cites 25 to 30 percent shifts); FL users still export and re-import to do it. [V]

---

## 1. What the DAWs already do natively

### 1.1 FL Studio 2026 (manual pages for FL Studio 26.x, read today)

**Where it lives.** Every Sampler channel and Audio Clip channel has a Time stretching section (Channel Settings, sample tab). The stretch engine is zplane Elastique Pro v3, with v2 kept for old projects. [V] ([Sampler channel settings](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/chansettings_sampler.htm))

**The three knobs.** [V]

| Control | What it does | Notes |
|---|---|---|
| `PITCH` | Shifts pitch, keeps length | Touching it while Mode is Resample silently switches Mode to Auto. So "pitch by cents while staying in Resample" is not available from this knob. |
| `MUL` | Multiplies length (for example double) without touching TIME | Useful for half/double-time mistakes. |
| `TIME` | Sample duration from start to end. Its effect depends on Mode. | Right-click menu: `(none)`, `Autodetect`, `Project tempo`, `Beat/Bar #`. No type-in BPM here. |

The manual states no numeric ranges for any of the three. [V] A 2024 Image-Line thread complains that the native Sampler's channel pitch stops at about plus or minus 24 semitones where TAL Sampler reaches 36. [L] ([thread](https://forum.image-line.com/viewtopic.php?p=1972887))

**Mode menu.** [V]

| Group | Mode | Behaviour |
|---|---|---|
| Realtime | `Resample` | Classic resampling: length moves with pitch. With TIME set to anything other than `(none)` (for example locked to project tempo) it behaves like tape or vinyl. Audio Clips change pitch when project tempo changes or when the clip is stretched in the Playlist. In the Piano roll each note plays at its own speed. |
| Realtime | `Stretch` | Keeps key and timing while tempo is automated. A Tools macro can switch every audio clip to it. |
| Realtime | `Stretch pro` | Stretch plus a formant shift control. |
| Elastique (offline) | `e3 Generic`, `e3 Mono` | Highest quality, but computed offline and not able to follow tempo changes. |
| Special | `Slice stretch`, `Slice map`, `Auto` | Slice-based for drum loops; Auto picks for you. |
| Legacy Elastique | `e2 ...` | For projects from before FL 12. |

**Does Resample follow tempo automation?** Yes. The manual says the Realtime group is computed on the fly and is the group meant for automated tempo, and separately says Resample clips change pitch as project tempo changes. [V by combining two statements on the same page; a 2-minute hands-on check in FL would remove the last doubt.] So FL already has host-tempo-synced varispeed for audio clips, including tempo ramps. (A1)

**How the sample's original BPM is declared.** [V]

- In the file: Edison > Sample Properties (F2) > `Tempo (BPM)` with helpers (`Round`, `Limit` for half/double errors, `Default` = project tempo, `Quick guess`, three `Autodetect` methods), plus the `Tempo-sync` switch. Only WAV carries this metadata. ([Edison sample properties](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/Edison_14.htm))
- Global switch: F10 > General > `Read sample tempo information`. With it on, a tagged WAV dropped from the Browser onto the Playlist is fitted to the current tempo automatically.
- Per channel: `TIME` right-click > `Autodetect` (reads the sample BPM and fits), `Beat/Bar #` (you say how many beats or bars the sample is), `Project tempo` (treat current length as correct at the current tempo, then lock to tempo).
- Waveform right-click > `Detect tempo` wizard (pick a tempo range). The manual itself warns that detection results vary and recommends embedding a known tempo instead.
- Audio Clip menu > `Fit to tempo` for finer control, including picking the tempo marked as the project's, or `no tempo` to unlock. The manual notes Fit to tempo is an offline operation and not meant for real-time tempo automation.

The `(none)` setting on TIME turns all of this off: the clip keeps constant pitch and length whatever the tempo does. Playlist drops default to it. [V]

**Per-clip properties (FL 2025.1 and later).** Alt+double-click a clip: per-instance Gain, Pan, `Pitch` (semitones) and `Fine` (cents), Mute, Reverse. The page documents this pitch as length-preserving. Keys 7 and 8 nudge selected clips a semitone. The stretch mode itself stays per channel and must be the same for all instances of a clip. FL 2026.1 added pitch and pan to the clip title bar and a cursor that distinguishes resize from stretch (hold A to switch). [V] ([Playlist audio clips](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/playlist_audioclip.htm), [new in FL 2025](https://www.image-line.com/fl-studio-learning-content/fl-studio-online-manual/html/basics_new_25.htm), [new in FL 26](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/basics_new.htm)) What per-clip Pitch does when the channel is in Resample mode is not documented. [U]

**Edison.** [V]

- `Time stretch / pitch shift` tool (Alt+T): Pitch coarse (semitones), Fine (cents), Mul (percent), Time mul (percent), Length (ms), formant controls, Method = Elastique e3/e2 only. There is **no Resample method**, so the tool cannot do linked speed-and-pitch in one field. The page itself tells you not to use Time mul for BPM matching and to tag the tempo and drop on the Playlist instead. ([Edison stretch tool](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/editortool_stretch.htm))
- Sample Properties > `Samplerate (Hz)` with the `Resample` switch **off** changes only playback speed (stored samples untouched), which is the old-school Hz-style varispeed. With it on, the data is converted and nothing audible changes. This is the one native place where "Hz" drives varispeed. (A5)
- Scrub: a 2024 thread found it the closest native route to a psytrance-style speed-up, but its parameter cannot be automated. [L] ([thread](https://forum.image-line.com/viewtopic.php?p=1949757))

**Browser.** Sample preview can sync to project tempo (and pitch) when the file has metadata; one-shots ignore it. The FL Cloud Sounds tab has BPM and Key controls with a semitone offset, and `Enable auto time stretch` / `Enable auto pitch shift` options that carry into the project on drop. [V] ([Browser](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/browser.htm)) No native key detection for the user's own local audio was found in the manual or in the FL 2025 and FL 26 feature lists; forum threads still request it and vendors pitch Mixed In Key and zplane tools for FL. [L]

**Other native bits.** The toolbar `Main pitch` control only affects channels that opt in and is not a project varispeed. [L] The FL 26 feature list has nothing new for time-stretching itself; the relevant 2026 items are PitchHiker (real-time pitch correction, 2026.2), MIDI chord detection, six-stem separation, and a Gross Beat fix for small tempo changes (2026.1). [V]

**What users say is missing.** [V]

- July 2026, Image-Line forum, thread titled "WHEN WILL FL ADD VARISPEED??!!": wants Logic-style project varispeed; today they export the project and speed the file up afterwards. No reply visible. ([thread](https://forum.image-line.com/viewtopic.php?p=2068060))
- March 2026, "Request for a basic tempo function": changing project tempo always moves or resizes existing audio clips in some way. ([thread](https://forum.image-line.com/viewtopic.php?p=2051380))
- ARA: site admin "reflex" wrote in May 2026 that ARA is on the roadmap; no timeline. ([thread](https://forum.image-line.com/viewtopic.php?p=2059331)) This matches the brief's binary scan finding no ARA host markers.

### 1.2 Ableton Live 12 Suite (Live 12 manual, read today)

- **Re-Pitch warp mode.** Adjusts the sample's playback rate so the clip follows the Set tempo; pitch moves with speed (double speed, up an octave), compared in the manual to DJ turntables and old samplers. The clip's transposition controls are deactivated in this mode. [V] ([warping chapter](https://www.ableton.com/en/live-manual/12/audio-clips-tempo-and-warping/))
- **Tempo following.** Warped clips follow the Set tempo by default, which includes tempo automation, because warping is computed during playback. Arrangement clips can instead be set to Lead, in which case Live generates tempo automation so the Set follows the clip's warp markers. With Warp off the clip plays at its original tempo and ignores the Set. [V] So Live also has host-tempo varispeed for clips, including ramps. (A1)
- **Declaring source BPM.** The clip's BPM field in the Audio Utilities panel (labelled `Seg. BPM` in older versions and in most third-party tutorials) shows Live's estimate; you can type the exact value, use the double and halve buttons for octave errors, or Shift-drag a clip edge in the Arrangement to scale the clip's tempo. Warp markers pin transients to beats. Long samples auto-warp by default; Beats is the default warp mode. [V] (A2)
- **Pitch controls.** Semitones plus a cents field. No documented range. [V] Whether changing pitch on an unwarped clip changes its speed like a sampler is not stated in the chapters read. [U]
- **Key.** No audio key detection found. Scale Mode is a setting passed to devices, not analysis. The Splice browser integration (12.3) can filter by the Set's key but does not analyse your audio. [L]
- **Limits a vendor article lists (September 2026):** Re-Pitch has to be chosen clip by clip, has no amount control of its own (the Set tempo is the control), does nothing to MIDI or instruments, and cannot touch a live input, a return or the main output. [V that the article says so; the facts follow from how clip warping works] ([Varispeed in Ableton Live](https://gazillionindustries.com/varispeed-in-ableton-live/))
- **Max for Live workaround.** "Varispeed 4" by Elisabeth Homeland (sold by Isotonik, about EUR 20, v4.5 dated 2026-01-11): transposes the whole Set, audio and MIDI clips alike, by up to plus or minus 24 semitones and can move the Set tempo with it like tape. Settings are locked unless the dial is at 0, and it warns when the result would leave Live's 20 to 999 BPM range. It is a Set-level controller, not an audio processor. [L: Isotonik documentation via search summary; the maker's own page returned 429] ([Isotonik product](https://isotonikstudios.com/product/varispeed-by-elisabeth-homeland), [v4 documentation PDF](https://isotonikstudios.com/wp-content/uploads/Varispeed-4-Documentation.pdf))
- **ARA.** Not in Live 12 (requests still open on the Ableton forum in June 2026). [L] **Live 13 was announced on 2026-11-10 with ARA 2 support**, in public beta now, release scheduled for early 2027, Suite bundling Melodyne Essential. [V: [RA](https://ra.co/news/86362), [The Fader](https://thefader.com/2026/11/10/ableton-announces-live-13-with-ara-2-support-and-a-new-step-sequencer), [CDM](https://cdm.link/ableton-live-13-hands-on-whats-new/)] One search summary of the beta notes says only one ARA plug-in can run at a time and some ARA plug-ins have compatibility problems. [U] CDM's author had not been able to test ARA in the pre-release build. The sibling note `host-and-sdk.md` (section 3) read the beta notes directly and has the firmer detail: Arrangement View clips only, loaded per clip, VST3 only.

### 1.3 Other DAWs (for precedent, not targets)

| DAW | Feature | Behaviour | Conf. |
|---|---|---|---|
| Logic Pro | `Varispeed` in the control bar | Whole-project speed from -50% to +100%. Three modes: Speed Only (pitch compensated at the output), Varispeed (Speed and Pitch) = tape behaviour, Varispeed and MIDI (also transposes non-drum MIDI in semitone steps). Display can be switched between Percentage, Resulting Tempo (BPM), Detune (semitones) and Tuning Reference (Hz). The main tempo display keeps showing the original tempo. Needs advanced tools enabled. Per a 2026 article it cannot be automated with a curve. | [V] from the Logic 10.2.1 help page (older, STALE? for labels); current guide page would not render. ([10.2.1 page](https://help.apple.com/logicpro/mac/10.2.1/en.lproj/lgcp1cc678a7.html), [current page](https://support.apple.com/guide/logicpro/lgcp1cc678a7/mac)) |
| Pro Tools | Elastic Audio `Varispeed` plug-in | Chosen as the track's Elastic Audio algorithm, real-time or rendered; links time and pitch; has no controls of its own. On tick-based tracks the tempo (conductor) track then drives tape-style ramps. Elastic Properties shows the pitch shift a speed change causes. Stretch outside roughly 25% to 400% is shaded red as a caution, not blocked. | [L]: Production Expert 2020 (STALE?), Avid help v12 via search (STALE?). ([tip](https://www.production-expert.com/home-page/2020/3/11/varispeed-the-forgotten-elastic-audio-mode-free-tip), [out-of-range page](https://apps.avid.com/proToolsFirstHelp/version12.0/enu/Pro%20Tools%20First%20Help/Proc2.ElasticAudio.37.43.html)) |
| REAPER | Master playrate + per-item rate | Transport playrate slider with a right-click option to preserve pitch or not; per-item preserve-pitch checkbox; playrate can be automated on the master track. Virtual instruments change speed but not pitch. A 2023 KVR user settled on playrate automation with preserve-pitch off and judged it adequate as an effect. | [L]: Sound On Sound 2016 (STALE?), KVR 2023. ([SOS](https://www.soundonsound.com/techniques/tape-effects-reaper)) |
| Studio One (now Fender Studio Pro 8.2) | Timestretch mode `Tape` | Track tempo mode Timestretch + stretch algorithm Tape: playback speed follows session tempo and pitch moves with it. In Tape mode the event's Speedup, Transpose and Tune fields are linked, so editing one changes all three. Source tempo is declared in the `File Tempo` field or by modifier-dragging an event edge. | [V] ([manual](https://fenderstudiopromanual.fender.com/en/Content/Editing_Topics/Timestretching.htm)) |
| Cubase | `elastique ... Tape` stretch algorithm | Pitch follows tempo like tape, but only engages through a project tempo change. A Steinberg feature request from August 2026 asks for a real transport-level tape mode with readouts in cents, semitones and percent, and says a plugin cannot do it because it cannot make the playback engine read faster. | [V] for the threads. ([2026 request](https://forums.steinberg.net/t/transport-level-tape-varispeed/1038399), [2011 thread, STALE?](https://forums.steinberg.net/t/how-to-use-the-elastique-tape-algo-without-changing-tempo/610190)) |
| Bitwig | `Repitch` stretch mode | Ties pitch to time. | [L] (Computer Music 2018, STALE?) |
| Adobe Audition | Multitrack clip stretch type `Varispeed` | Tape-style clip stretch. | [L] ([help](https://helpx.adobe.com/audition/desktop/mixing-multitrack-sessions/multitrack-clip-stretching.html)) |
| Audacity | `Change Speed and Pitch` effect | Offline. Fields: Speed Multiplier (0.01 to 50), Percent Change, Standard Vinyl rpm from/to, Current and New Length. All linked. | [V] ([manual](https://manual.audacityteam.org/man/change_speed.html)) |
| GarageBand | none | Pitch-only transpose. | [L] |

Cross-DAW survey used as a cross-check: [Varispeed in every DAW](https://gazillionindustries.com/varispeed-in-every-daw/) (September 2026; written by a plugin vendor, so read its conclusions as marketing).

### 1.4 Gaps left for an FL Studio user (what a plugin could fill)

| Gap | Evidence | Asks |
|---|---|---|
| **Live and non-clip signals.** Resample works on Sampler/Audio Clip channels only. Nothing native varispeeds a hardware input, a synth's output, a group bus or the master in real time except Gross Beat's drawn envelopes. | FL manual scope [V]; vendor article says the same of Live [V]. | A3, A7 |
| **A control you can ride.** In FL the only "amount" is project tempo or physically stretching the clip. There is no fader, no automation target, no MIDI-learnable speed. | FL manual [V]; KVR 2023 thread asking for exactly an automatable varispeed insert [V]. | A5 |
| **Numeric entry in musical units.** PITCH leaves Resample mode when touched; TIME has no BPM type-in; Edison's tool has no linked mode. To pitch a Resample clip by an exact number of cents you must compute a length. | FL manual [V]. | A5 |
| **One display for all units.** No native readout converts between percent, semitones/cents, source BPM, resulting BPM and Hz. Logic and Studio One do this; FL does not. | Section 1.3 [V]. | A5 |
| **Key awareness.** No native audio key detection, no "resulting key after the speed change" readout, no Camelot. | Section 1.1 [L]. | A6 |
| **Source BPM declaration is fiddly.** Metadata in Edison, a global F10 switch, a per-channel TIME menu and a separate Fit-to-tempo dialog; the manual itself warns detection is unreliable; half/double errors are common. | FL manual [V]. | A2 |
| **Whole-mix versions.** Making a slowed or sped-up version means export, re-import, Resample. | July 2026 thread [V]. | A4, A7 |
| **DJ-style workflow.** No pitch fader with range buttons, no Master Tempo style toggle, no nudge, no key readout. | By inspection of the manual [L]. | A5, A6 |

What a plugin **cannot** fix: a plugin on an insert cannot make FL read the Playlist faster or slower. If the source is a clip on the timeline and the goal is simply "fit it to project tempo with tape pitch", native Resample is the right tool and the plugin should say so (or generate the numbers for it). [V that the Steinberg and KVR threads make this point; it follows from how insert processing works]

---

## 2. Plugins and tools in this space

### 2.1 Four ways a tool gets its audio

| Model | How audio arrives | Examples | Slow down | Speed up | Stays in sync with host timeline |
|---|---|---|---|---|---|
| **A. Live rolling buffer** | Plugin sits on an insert, keeps the last N beats/seconds of what passed through | Gross Beat, TimeShaper, HalfTime, SKRUU, Baby Audio Warp, tape-stop plugins, Tape Fiasco, Sinevibes Skew, Helisert | Yes, lag grows | Only while a backlog exists (after having slowed), never past "now" | Only by returning to zero offset (loop boundary, spring-back, jump) |
| **B. Capture pass** | User arms capture and plays the passage once; the plugin keeps its own copy and afterwards replaces the track signal there | Melodyne Transfer (non-ARA), Auto-Tune Graph mode tracking, VocAlign-style tools | Yes | Yes (it owns the audio) | Yes, plugin maps host position to its copy; must re-capture if the source changes |
| **C. Loaded file** | Plugin opens a file itself (dialog or drag and drop), usually as an instrument | Serato Sample, samplers, Loopcloud and Splice Bridge (stream from a companion app), DJ-deck plugins such as the discontinued Deckadance | Yes | Yes | Yes, via host tempo/position; the track's own audio is not involved |
| **D. ARA** | DAW hands the plugin random access to the clip's audio and its position | Melodyne, RePitch, Auto-Tune in ARA hosts | Yes | Yes | Yes, best of all | 

Model D is not available in FL Studio (roadmap only) or Live 12; it arrives in Live 13 in early 2027. [V] No varispeed tool using ARA was found. [L]

### 2.2 What is and is not possible in real time (A4)

- **Slow-down of a live stream** at speed r < 1: the plugin receives 1 second of audio per second and plays r seconds of it, so the backlog grows by (1 - r) seconds of audio per second. At 0.94 (CDJ -6%) a 5-second buffer fills in 83 s; at 0.5 (half time) in 10 s. Tools handle this by making the slow-down periodic: HalfTime and Gross Beat's half-speed presets play each loop's first half at half speed and discard the rest at the loop boundary. [L for HalfTime's internals; V for Gross Beat's offset model]
- **Speed-up of a live stream** at r > 1: the plugin would need audio that has not arrived. It can run faster than 1 only by consuming a backlog, and a backlog of B seconds lasts B / (r - 1) seconds. A KVR poster put it exactly this way in 2023: real-time varispeed works with delay buffering until the point where playback overtakes recording. [V that the thread says this] Gross Beat's manual draws the same limit: the time envelope is an offset from "now", flat is normal speed, upward slopes are faster and higher, and the top edge is real time; you can step back at most 8 beats once 2 bars have been received. [V]
- **Ways prior art gets speed-up anyway:**
  1. *Own the audio first* (models B, C, D). Then any speed is trivial. This is how every sampler, DJ deck and Melodyne-style tool does it.
  2. *Repeat or skip content.* Looping a captured slice faster fills time by repetition; it is an effect, not a faithful faster rendition.
  3. *Declare latency.* To play a passage of length L at speed r from start to finish the plugin needs a head start of L x (1 - 1/r): 12 s for 3:30 at +6%, 18 s for 128 to 140 BPM. Hosts compensate reported latency within limits, but the output still drifts against the grid, so this only makes sense for free-running material. A vendor article states the trade plainly: a real-time varispeed insert either adds latency the host must offset, or it cannot hold its offset and drifts back to unity. [V that the article says it; maths in Appendix A]
- **A plugin cannot change the host transport.** Neither VST3 nor the DAWs let an insert tell the playback engine to read the timeline faster. [L: stated by users in the Steinberg and KVR threads; consistent with the plugin API model]

### 2.3 Tool by tool

| Tool | Audio model | How time is controlled | Host tempo | Units shown | Notes |
|---|---|---|---|---|---|
| **Image-Line Gross Beat** | A: 2-bar (8-beat) rolling buffer | 36 time + 36 volume envelope slots; envelope = offset from now over a 4-beat panel; slope sets speed and pitch; steeper than the Safety Line = reverse; scratch dial; Hold (bar repeat) | Slot changes quantised to host beats/bars; locator shown only while host plays | Slope can be nudged in semitone units; no percent/BPM readout | [V] ([manual](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/Gross%20Beat.htm)) |
| **Cableguys TimeShaper 3** | A: buffer; curve moves a virtual playhead | Drawn LFO curve of time offset; top = no offset, bottom = max offset; rising = faster, falling = slower, parallel to the grey diagonal = stop, steeper = reverse; loop 1/128 to 32 bars or Hz/ms; MIDI and audio triggering | Synced to host timing info; silent when the DAW is stopped | "Time offset display"; no semitone or BPM readout found | [V vendor page and FAQ; reviews L] ([product](https://www.cableguys.com/timeshaper), [FAQ](https://www.cableguys.com/support/audio-automation-midi-and-timing), [SOS review 2018, STALE?](https://www.soundonsound.com/reviews/cableguys-timeshaper)) |
| **Cableguys HalfTime** | A | Fixed ratios 2x, 1.5x, 4x slower; loop length 1/16 to 8 bars; Power button with fades up to 16 bars; band split; smoothing modes | Loop lengths in bars [L that they follow host tempo] | None beyond the ratio | EUR 12. Slow only, no speed-up. [V vendor page] ([product](https://www.cableguys.com/halftime)) |
| **Gazillion Industries SKRUU** | A (continuous capture implied) | `PITCH` knob = speed with pitch, -20% to +10%, 128 steps; separate `TIME` knob = length only, -50% to +25%; `ELASTIC` mode springs the knob back; `RETURN` free or bar-quantised; `DRAG` = how fast a change lands; `SLOPE` 16 curves | Display shows host tempo and whether it is locked, in time or drifting | Percent, semitones; no cents, BPM-match or Hz | USD 29, AU/VST3 Mac, VST3 Windows, vendor claims zero latency. [V vendor page; mechanism not disclosed] ([product](https://gazillionindustries.com/skruu.html)) |
| **Baby Audio Warp** (free, Dec 2024; module from Transit 2) | A | Three knobs: Speed (varispeed, down to a tape stop), Stretch (pitch against the speed change; 50% = keep pitch), Mix | Not described | None | At extreme settings the buffer gets too small and loops into a tone. How it handles Speed above normal on live input is not documented. [V reviews; U mechanism] ([CDM](https://cdm.link/free-baby-audio-warp/), [BPB](https://bedroomproducersblog.com/2024/12/16/baby-audio-warp/)) |
| **Kilohearts Tape Stop** (free) | A | Play button, Stop Time, Start Time, Curve | None stated | None | What you hear during the start ramp is not documented. [V page; U ramp content] ([product](https://kilohearts.com/products/tape_stop)) |
| **dBlue TapeStop** | A | Adjustable slowdown speed | None | None | Old freeware; sources disagree on 64-bit builds. STALE? [L] |
| **Tape Fiasco** (Jonas Eriksson, free) | A | Varispeed section: Speed 0% (stopped) to 100% (normal), nothing above; Stop control recovers on release; separate granular Stretch section with its own buffer | Tempo as a modulation target | Percent | Speed range stops at normal. [V listing] ([Plugin Boutique](https://www.pluginboutique.com/products/16884-Tape-Fiasco)) |
| **Sinevibes Skew** | A | Curve-based pitch/time bends over a tempo-synced window (1/16 to 16 bars) | Yes | - | USD 29. [L] (CDM 2022, STALE?) |
| **Kentaro Helisert** | A: rolling buffer read at a rate in Hz | Buffer playback rate; crossfade; freeze; feedback | No | Hz | Named in the KVR thread as the real-time pick besides TimeShaper. [L] |
| **Celemony Melodyne, Transfer mode** | B | User parks the playhead, arms Transfer, plays the passage; Melodyne keeps its own copy; where it has material its signal replaces the track's (the Replace Ranges, which can be shown and edited); readiness ends when the DAW stops | Follows host; a separate tempo dialog handles later tempo changes | n/a | Celemony itself calls ARA the more convenient route and Transfer the workaround for real-time plugin limits. [V] ([help](https://helpcenter.celemony.com/M5/doc/melodyneEssential5/en/M5tour_TransferARA?env=live)) |
| **Antares Auto-Tune, Graph mode** | B (D in ARA hosts) | Engage Track Pitch or Track Pitch + Time, start DAW playback, stop; the audio played loads into the editor | Host | n/a | ARA builds skip the play-through. Buffer limits not confirmed. [V blog 2022, STALE?; U limits] ([Antares blog](https://www.antarestech.com/blog/understanding-graph-mode-in-auto-tune-pro-x)) |
| **Serato Sample 2** | C: instrument; file by dialog or drag from the OS file manager | Detects tempo and key on import, time-stretches to host BPM with Pitch 'n Time; host sync toggle; key shift and fine detune; per-slice settings; stems | Yes | BPM, key | Cannot sample DAW output. Reviews say Pitch 'n Time processing can be switched off for a classic sampler feel; an older user review complains there is no simple re-pitch-to-DAW-tempo mode. Not usable in an FL effect slot. [V review Feb 2024; L/STALE? for the 2017 to 2020 points] ([MusicRadar](https://www.musicradar.com/reviews/serato-sample-2-review), [loading a file](https://support.serato.com/hc/en-us/articles/115000489094-Loading-a-file)) |
| **Loopcloud** | C: app + plugin on an instrument track | Auditions library sounds in the project's tempo and key | Yes | BPM, key | [L] (help article would not open) |
| **Splice Bridge** | C: VST3/AU on a MIDI/instrument track linked to Splice Desktop | Reads project BPM, previews on the grid; key via a transpose pane; speed 1x, half, double; the processed file reaches the DAW by "copy modified sample" then paste | Yes | BPM, key, semitones | The user already has it installed. [V Splice blog 2023, STALE?] ([how to](https://splice.com/blog/how-to-use-splice-bridge)) |
| **Mixed In Key Studio Edition** | A (analysis only): insert on a track, bus or master | Listens in real time; shows root key and scale, per-note usage, key changes | n/a | Key/scale | Requires an internet connection. Camelot display not confirmed for the plugin. [V vendor page; U Camelot] ([product](https://mixedinkey.com/studio-edition/)) |
| **Antares Auto-Key 2** | A, plus file drop | Key, scale and tempo from a few seconds of playback or a dropped file; pushes key to Auto-Tune instances; engine credited to zplane TONART | n/a | Key, BPM | [L retailer listings] |
| **HoRNet SongKey MK4** | A | Real-time key, chord and tempo with a confidence score per candidate key and a chromagram; follows key changes | n/a | Key, confidence | [L vendor claims] ([product](https://www.hornetplugins.com/plugins/hornet-songkey-mk4/)) |
| **Waves Key Detector** | file/track analysis | Tonic, mode and two alternative candidates | n/a | Key + alternates | [L] |
| **Serato Pitch 'n Time Pro** | offline (AudioSuite) | Has a dedicated Varispeed panel linking time and pitch; tempo range 1/8x to 8x, pitch to plus or minus 36 st; LE manual lists an input BPM calculator and pitch by semitones/cents or percent | n/a | BPM, percent, semitones/cents, length | UI precedent only. [L] (SOS 2006 and Serato support, STALE?) |
| **rekordbox / CDJ / XDJ-AZ** | C (deck): analysed at import | Tempo slider with range select; Master Tempo locks key while speed changes; Key Sync and Key Shift | n/a | Percent, BPM, key (Classic or Alphanumeric) | See section 3. [V/L] |
| **Isotonik Varispeed 4 (Max for Live)** | none: controls Live's clips and tempo | Set-wide transpose plus optional tempo | It *sets* host tempo | Semitones, BPM | Section 1.2. [L] |
| **VarispeedDelay** (open source, JUCE) | A (delay line) | Each echo replayed at a different tape speed (1/4x to 4x) | Tempo-synced up to 2 bars, anchored to host PPQ so a bounce matches what was auditioned | - | Not a varispeed tool, but an open implementation of host-anchored sync that lists FL Studio (VST3, Windows) as a tested host. Pre-release. [V README] ([repo](https://github.com/silvansky/VarispeedDelay)) |

Name collisions worth knowing: "GSi VariSpeed" is a free tape-echo emulation, "Varispeed" is the Isotonik device, "VarispeedDelay" is the repo above. [V]

### 2.4 What users praise and complain about

- **Gross Beat.** Praise: real-time, playable from MIDI or automation, the envelope editor is familiar to FL users, a staple in trap. Complaints: hard to understand at first; silence when the buffer has not filled (the reference line exists to show this); clicks that need the smoothing knobs; time envelopes are harder than volume ones; window/detach bugs reported in May 2026. [L] ([EDMProd 2023, STALE?](https://www.edmprod.com/gross-beat/), [bug thread 2026](https://forum.image-line.com/viewtopic.php?p=2057468))
- **TimeShaper.** Praise: the GUI and curve editing, works on single tracks and full mixes, cheap. Complaints: a KVR user (2023) said it can do varispeed but its scales are not precise enough to hit a stated BPM or semitone target; clicks when the playhead jumps (needs smoothing and snap); goes silent when the DAW is stopped; timing depends on the host's delay compensation, with Live and Logic named as problem hosts. [V FAQ and thread]
- **HalfTime.** Praise: instant result, cheap, low CPU. Complaints: one-trick, easy to overuse. [L retailer review summaries]
- **Baby Audio Warp.** Praise: clean sound, three knobs, free. Complaints: the Stretch knob's naming confuses (it is pitch, and inactive until Speed moves); less suited to live performance than the parent plugin. [V reviews]
- **Serato Sample.** Praise: stretch quality, speed of workflow, key/BPM detection. Complaints: no looping, sparse controls, online authorisation, no straightforward re-pitch-to-tempo mode (older review). [V/L]
- **Tape-stop plugins.** Fine for one-shot stops and starts; several users in the forum threads explicitly say they want an *automatable, continuous* speed control and not a one-off stop effect. [V KVR thread]
- **Native DAW routes.** A Cubase user (2026) calls the Tape-algorithm route only a partial workaround: every event needs preparing, VST instruments do not transpose with it, tempo has to be changed and restored. An FL user (2026) resents exporting and re-importing. [V]

### 2.5 Does anything already do "varispeed to host tempo"?

No plugin was found that takes a declared source BPM, reads host BPM and resamples to match while reporting the resulting pitch and key. [L: targeted searches today, plus a 42-post KVR thread from 2023 in which nobody could name one and the original poster wished a plugin would do the arithmetic for him] The pieces exist separately:

- clip-level in DAWs (FL Resample, Live Re-Pitch, Studio One Tape, Pro Tools Varispeed, Logic Varispeed);
- rideable live inserts without BPM matching (SKRUU, TimeShaper, Gross Beat, Warp);
- tempo-synced file players that time-stretch instead (Serato Sample, Loopcloud, Splice Bridge);
- key detectors that do nothing with speed (Mixed In Key SE, Auto-Key, SongKey);
- DJ decks, which do all of it but not inside a DAW (Deckadance used to run as a VST; discontinued). [L]

([KVR thread, first page](https://www.kvraudio.com/forum/viewtopic.php?p=8638367), [last page](https://www.kvraudio.com/forum/viewtopic.php?p=8646446))

---

## 3. UI patterns

### 3.1 The amount control: DJ pitch faders and ranges

- **Pioneer/AlphaTheta decks.** Tempo ranges plus or minus 6, 10, 16 and WIDE, cycled by a range button. [L: XDJ-AZ hardware diagram via search; matches the user's own description] On the CDJ-2000NXS2 the slider resolution is 0.02% at 6, 0.05% at 10 and 16, 0.5% at WIDE; WIDE is plus or minus 100% and the deck stops at -100%; power-on default is 10. [L: manual via search summary; older model, same family, STALE? for the XDJ-AZ] `MASTER TEMPO` holds the key while the slider changes speed; off is varispeed. `KEY SYNC` and `KEY SHIFT` exist on the CDJ-3000 and XDJ-AZ. [L]
- **Technics SL-1200MK7.** Plus or minus 8% and 16%, digital pitch with a reset. [V: Technics UK page via search]
- **In semitones** (Appendix A): 6% is about +1.01/-1.07 st, 10% is +1.65/-1.82, 16% is +2.57/-3.02, WIDE +100% is +12 and -50% is -12. One semitone up is +5.946%, one down is -5.613%. A 0.02% step is 0.35 cents; 0.05% is 0.87 cents; 0.5% is 8.6 cents. Near unity 1% is about 17 cents.
- **Implication:** a DJ reads percent on a fader with a selectable range; a producer reads semitones and cents. Percent is asymmetric in pitch (plus 6% and minus 6% are not the same interval), so the internal parameter should be a ratio or cents, with percent as a view. (A5)

### 3.2 Linked multi-unit displays (the strongest precedents for A5)

| Precedent | Units offered | Linking behaviour | Conf. |
|---|---|---|---|
| Logic Varispeed | Percent; resulting tempo in BPM; detune in semitones; tuning reference in Hz | One value, four views; drag or double-click to type | [V], older page |
| Fender Studio Pro, Tape mode | Speedup factor; Transpose (semitones); Tune (cents) | Editing one changes all three | [V] |
| Audacity Change Speed | Multiplier; percent; vinyl rpm from/to; new length | All controls linked; out-of-range disables OK | [V] |
| Pro Tools Elastic Properties | TCE factor percent; resulting pitch shift | Shows the pitch a speed change causes | [L] |
| Edison Sample Properties | Sample rate in Hz (Resample off) | Hz in, speed and pitch out | [V] |
| SKRUU | Percent with semitone readout | Readout only | [V] |
| Cubase feature request, Aug 2026 | Cents, semitones, percent, with an on/off toggle | A user's wish list, almost identical to A5 | [V] |

"Hz" has three legitimate meanings and the user's message does not say which:

1. **Tuning reference:** A4 = 440 to 432 Hz is a ratio of 0.98182, -1.818%, -31.77 cents; a 120 BPM track lands at 117.82 BPM. Logic exposes exactly this as a display unit. Web "432 Hz converters" show reference Hz, semitones and ratio side by side. [V/L]
2. **Sample-rate reinterpretation:** 44.1 kHz played as 48 kHz is +8.844% or +1.467 st (and the reverse is -8.125%, -1.467 st). Edison does this natively. [V]
3. **Note frequency:** "this note is 415 Hz, make it 440". Same maths, different input. [inference]

A single "from Hz -> to Hz" pair covers all three; a preset list (440/432, 44.1k/48k, 33 1/3 / 45 rpm) covers the common cases. Helisert's "rate in Hz" (buffer passes per second) is a fourth, niche meaning. [L]

### 3.3 BPM readouts (source -> target) (A1, A2)

- Source and target are separate concepts everywhere: FL (sample tempo metadata or TIME vs project tempo), Live (clip BPM field vs Set tempo), Studio One (File Tempo vs session tempo), Serato Sample (detected BPM vs host), Logic (project tempo stays on the main display while the Varispeed display shows the resulting tempo). [V]
- Half/double correction is always one click away: Live's double and halve buttons, Edison's `Limit`, FL's `MUL`, Splice Bridge's 1x / half / double. Tempo detection gets the octave wrong often enough that every tool ships this. [V]
- Manual entry routes seen: type the BPM, tap, say how many beats or bars the selection is (FL `Beat/Bar #`, Edison's length-in-beats field), or drag an edge to a bar line (Live, Studio One). [V]
- Hosts that give no tempo or position do exist (Cableguys names WaveLab), and their plugins simply cannot sync there. A manual target BPM is the fallback. [V]
- Suggested readout, matching what a DJ already reads on a deck: `140.00 -> 128.00 BPM (-8.57%)`, with the target labelled `HOST` or `MANUAL`.

### 3.4 Key readouts (A6)

- **Traktor Pro 3.2 "Resulting Key":** with key lock off, the deck header can show the nearest whole-semitone key plus the remaining offset in cents. This is the single best precedent for a varispeed key readout. [L] ([DJ TechTools 2019, STALE?](https://djtechtools.com/2019/07/02/traktor-pro-3-2-out-now-watch-chris-liebing-demo-better-harmonic-mixing-in-traktor/))
- **rekordbox:** key display format switchable between Classic (Abm, F#) and Alphanumeric (1A, 2B; Camelot-style). [V via search summary of the rekordbox FAQ] Whether the deck's key readout moves when Master Tempo is off could not be confirmed today. [U; the user will know from the XDJ-AZ]
- **Key detectors:** real-time plugins converge within seconds and show alternates or a confidence value (SongKey lists every candidate with a score; Waves gives two alternates; Mixed In Key SE shows per-note percentages and key changes). [L] A varispeed plugin should show confidence and let the user override the detected key, exactly as it lets them override BPM.
- **Camelot arithmetic:** the letter (A minor, B major) never changes under varispeed; +1 semitone moves the number by +7 (mod 12), +7 semitones moves it by +1. Example: 8A up 1 st is 3A, down 1 st is 1A, down 2 st is 6A. (Appendix A)
- **Varispeed rarely lands on a key.** 140 -> 128 BPM is -1.551 st: 2 semitones down and 45 cents sharp. The readout has to show the cents, and a colour or warning when the result is more than about 20 to 30 cents from any key would be honest. A detected tuning offset in the source (for example a track mastered 30 cents flat) shifts the same readout.

### 3.5 Snap and lock ideas

Seen in prior art or directly implied by it:

- **Snap to host BPM** (the core A1 behaviour): amount = host BPM / source BPM, live-updating with tempo automation.
- **Snap to semitone:** Logic's Varispeed and MIDI mode quantises MIDI transposition to semitones; Gross Beat lets you nudge slope by a semitone. [V] A "nearest semitone" snap trades exact tempo match for being in tune; show the BPM error it causes (one semitone is about 5.9%).
- **Lock to target key:** pick the nearest speed that puts the detected key on a chosen key (or on a Camelot-compatible one), and show the resulting BPM. No existing tool does this for varispeed. [L]
- **Lock one unit, edit another:** Studio One's linked trio and SKRUU's PITCH LOCK / TIME LOCK. [V]
- **Reset to unity:** double-click (SKRUU), a reset control (Technics), TEMPO RESET on decks. [V/L]

### 3.6 Tape ramp times

- Kilohearts Tape Stop: separate Stop Time and Start Time plus a Curve control. [V]
- SKRUU: `DRAG` sets how quickly a new speed lands (from instant to a slow, hand-braked platter feel); `RETURN` is free or bar-quantised; 16 slope shapes. [V]
- HalfTime: fade in/out of the effect up to 16 bars, plus smoothing modes to avoid clicks. [V]
- Tape Fiasco: a hold-to-stop control that recovers on release. [V]
- Pattern: two parameters are enough for most uses (glide time for speed changes, and a return time or quantise for getting back to sync), with a curve choice as an extra.

### 3.7 Showing "cannot keep up" states

| Tool | What it shows | Conf. |
|---|---|---|
| Gross Beat | A Safety Line on the envelope: audio above it is in the buffer, below it is not yet, and you hear silence there. After 2 bars any curve is safe. | [V] |
| TimeShaper | A grey dashed area in the editor marks offsets that reach before the audio started; output can go silent there. Muted while the DAW is stopped so stale buffer audio cannot play. | [V] |
| SKRUU | Status readout: locked to host, in time, or drifting. | [V vendor] |
| Pro Tools Elastic Audio | The over-stretched part of a clip is shaded red; it is a warning, the stretch still happens. | [L], old doc |
| Isotonik Varispeed | A notification when the requested change would leave the host's 20 to 999 BPM range; settings locked unless at zero. | [L] |
| Melodyne Transfer | Replace ranges can be displayed so you can see where the plugin, not the track, is playing. | [V] |
| Baby Audio Warp | No indicator; at extremes the buffer simply loops into a tone. | [V] |
| FL wrapper | Shows a plugin's latency as manual + reported milliseconds. | [V] |

A sensible vocabulary for this project, combining the above: `LOCKED` (zero offset, or steady declared latency), `BEHIND x.xx s` (slowed, backlog growing, time until the buffer is full), `CATCHING UP` (faster than 1, backlog shrinking, time until it reaches now), `STARVED` (speed-up asked for with no backlog: clamp to 1.0 and say so), `BUFFER FULL` (must jump or return), `FREE` (no host tempo or transport).

### 3.8 Two layout sketches for a producer-DJ

Both show the same worked example: a 140 BPM source in G#m (1A) pulled to a 128 BPM project.

**Layout A, "Deck".** DJ-first: a pitch fader with range buttons, source on the left, result on the right, sync state always visible.

```
+----------------------------------------------------------------------------------+
| VARISPEED        source: [ LIVE | CAPTURED | FILE ]        state: BEHIND 1.80 s  |
+----------------------------------------------------------------------------------+
|  SOURCE                    AMOUNT                     RESULT            TEMPO    |
|  BPM [140.00] (/2)(x2)     -8.57 %                    BPM 128.00  HOST  +------+ |
|      (detect)(tap)(bars)   -1.55 st                   KEY F#m 11A +45c  |  ^   | |
|  KEY [G#m  1A ] conf 84%   -155 cents                 A4  402.3 Hz      |  |   | |
|  A4  [440.0 Hz]            x 0.9143                                     | [=]  | |
|                                                                         |  |   | |
|  [ MATCH HOST BPM ]   snap: (off) (semitone) (key)                      |  v   | |
|  glide [ 250 ms ]     return: (free) (beat) (bar)                       +------+ |
|                                                              range (6)(10)(16)(W)|
|  buffer |##########------------------------------|  1.8 s of 20 s      (RESET)   |
|         ^ playing                            now ^                               |
+----------------------------------------------------------------------------------+
```

**Layout B, "Strip".** Producer-first: one row of linked fields you can type into, any of which drives the rest, plus a timeline that makes the lag visible.

```
+------------------------------------------------------------------------------------------+
| BPM  [140.00] -> [128.00 HOST]   |  % [ -8.57]  st [ -1.55]  cents [-155.1]  x [0.9143]  |
| KEY  [G#m 1A] -> [F#m 11A +45c]  |  Hz [440.0] -> [402.3]     lock: (BPM) (st) (Hz)      |
+------------------------------------------------------------------------------------------+
| snap (free)(1 st)(nearest key)(host BPM)    glide [250 ms] (linear)(tape)   return (bar) |
| |=====played=====|~~~~ backlog 1.8 s ~~~~|............ not received yet ............|    |
| state: BEHIND - buffer full in 3:32 at this speed - [JUMP TO NOW]                        |
+------------------------------------------------------------------------------------------+
```

Why these two: layout A maps one-to-one onto what the user already reads on the XDJ-AZ (percent on a fader, range buttons, key and BPM per deck). Layout B is the Logic / Studio One linked-field idea, which is what a producer wants when the target is a number ("down 31.77 cents", "to 128"). They are two skins over the same parameters, so offering both, or A with B's strip along the top, costs little.

---

## 4. Workflow realities

### 4.1 FL Studio: getting audio into a plugin

| Route | Status | Evidence |
|---|---|---|
| **FL Browser -> plugin window** | Works on Windows for plugins that implement a proper OLE drop target (`IDropTarget`). Synplant 2 failed in FL 21 while it only listened for the legacy `WM_DROPFILES` message and was fixed in 2.0.1 (November 2023) by adding an OLE drop target. JUCE developers report FL's sample browser and Explorer both working. | [V] ([Sonic Charge thread](https://cdn.soniccharge.com/forum/topic/2465-synplant-2-drag-drop-samples-not-working-on-win-11-fl-studio-21), [JUCE thread](https://forum.juce.com/t/drag-and-drop-to-vst-from-edison-in-fl-studio/49171)) |
| **Wrapper setting `Accept dropped files`** | Wrapper Settings > Settings tab > GUI group. When on, the plugin gets first claim on files dropped on its window; when off, FL takes them. On by default since FL 25.2.2. | [V] ([wrapper manual](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/wrapper.htm), FL 2025 feature list) |
| **Windows Explorer -> plugin window** | Works by the same mechanism. If FL runs elevated and Explorer does not, Windows blocks the drag. | [V] for the drag; [L] for the elevation point (general Windows behaviour, raised but not confirmed in the Synplant thread) |
| **Channel sampler waveform -> elsewhere** | Documented as draggable to FL-internal targets: Playlist, Fruity Slicer, DirectWave, Edison. Third-party plugin windows are not mentioned. The waveform's right-click menu has a show-in-file-manager command, after which an Explorer drag works. | [V] for the documented targets; [U] for third-party targets |
| **Playlist clip -> plugin window** | Not documented anywhere found. Dragging in the Playlist moves the clip. Treat as unsupported until tested. | [U]; needs a hands-on check in FL 26.2 |
| **Edison's drag button -> plugin** | Known trouble on Windows: JUCE plugins see the drag enter and then get a leave instead of a drop (reported 2021 to 2023, unresolved in the thread, yet Serum manages it). A VSTGUI developer fixed the same symptom by answering `DragEnter` and `DragOver` with `DROPEFFECT_COPY | DROPEFFECT_MOVE` combined instead of picking one. | [V] ([JUCE thread](https://forum.juce.com/t/drag-and-drop-to-vst-from-edison-in-fl-studio/49171), [Steinberg thread](https://forums.steinberg.net/t/drop-source-doesnt-work-on-fl20-and-windows-7-for-me/840328)) |
| **macOS** | FL's browser did not hand standard file drags to plugins in 2018. Out of scope here. | [V], STALE? |
| **File dialog inside the plugin** | Always works. Serato Sample offers both dialog and drop. | [V] |

Routing a clip's audio through an effect plugin: [V unless marked]

- An Audio Clip channel is routed to a Mixer track like any channel; the plugin sits in an effect slot on that track, a bus or the Master. [L, standard FL behaviour]
- **FL sends variable-size buffers to plugins.** The wrapper's `Use fixed size buffers` option forces fixed chunks (2 ms by default) at the cost of added delay, and `Process maximum size buffers` is a last resort with more latency. A plugin that needs fixed blocks should handle variable ones itself.
- **Latency display and correction.** The wrapper shows total latency as manual plus plugin-reported milliseconds and lets the user correct a misreporting plugin; there is a refresh button for latency that changed after load.
- **Sidechain / extra inputs.** Route the source Mixer track to the plugin's track, choose `Sidechain to this track` on the send, then map the plugin's inputs in the wrapper (`Auto map inputs` or assign by hand).
- Instruments are a different slot type: Serato's FL quick-start says its instrument cannot be used in an effect slot. [L, FL 12-era doc, STALE?] A plugin that wants to be both a "deck" (generator) and an insert (effect) needs to think about which it is in FL.

### 4.2 FL Studio: getting a rendered file out of a plugin

- Dropping an audio file on the Playlist creates an Audio Clip; dropping on the Channel Rack creates a Sampler channel. [V]
- A plugin-initiated OS file drag into FL works, with one documented trap: FL validates the fetched-count output of the data object's format enumerator (`IEnumFORMATETC::Next` must set `*pceltFetched`, even when one element is requested). A VSTGUI plugin whose enumerator did not fill it in got a forbidden cursor in FL 20.9 while the same drag worked on the desktop and in Ableton; setting it fixed the problem (May 2023). [V] ([Steinberg thread](https://forums.steinberg.net/t/drop-source-doesnt-work-on-fl20-and-windows-7-for-me/840328)) A JUCE 6 VST3 was reported dragging out fine in FL, Studio One and REAPER. [L]
- Splice Bridge's documented route avoids drag-out: a `Copy modified sample` button, then paste in the DAW. Whether FL's Playlist accepts a pasted file from the clipboard was not confirmed. [U]
- The rendered file must exist on disk before the drag starts (the failing VSTGUI case used a temp-folder file). A stable location inside the project folder is kinder than a temp path, because FL stores absolute sample paths. [L; the path point is from the user's own project notes about FL]
- Detached plugin windows are treated by Windows and FL as separate applications, which is a known source of focus and drag oddities. [V]

### 4.3 Ableton Live: in and out

- **Into a plugin.** Results vary by plugin and source. A plugin vendor's support advisor says DAW-to-plugin dragging is governed by the host, not the plugin; a JUCE developer found Live's browser dragging standard files (2018, macOS); a Native Instruments forum user reports drags from the Live 12 Suite browser doing nothing in one plugin; Splice says its samples in Live 12.3's browser cannot be dropped straight onto third-party plugins or Max for Live devices and must go to a track first. A Windows quirk: Live takes focus during the drag, so you hold the drag until the plugin window comes back. [L, mixed and partly STALE?]
- **Out of a plugin.** Many plugins drag audio and MIDI into Session or Arrangement, but the JUCE forum has threads about external drags failing or crashing in Live while working in other hosts. Treat as "works, test it". [L]
- **Routing.** A plugin on an audio track, group or the main track processes that signal; Re-Pitch cannot be applied to those, which is the gap. [L]
- **Capture-style workflows** have precedent in Live: Melodyne's non-ARA Transfer is how Live 12 users run it. [V]
- **Live 13** will change this for ARA-capable plugins from early 2027. [V]

### 4.4 Things the builders should test first (cheap, decisive)

1. Drop a WAV from FL's Browser, from Explorer, from Edison's drag button and from a Channel sampler waveform onto a minimal plugin window in FL 26.2; note which arrive.
2. Try dragging a Playlist clip onto the same window.
3. Drag a file out of the plugin onto FL's Playlist and Channel Rack, and into Live's Arrangement.
4. Confirm in FL that a Resample-mode clip with TIME locked follows a tempo automation ramp (expected yes).

---

## 5. What this means for the plan

Traced to the asks:

- **A1 (host BPM).** Table stakes; every synced tool reads host tempo and position. Anchor to host musical position, not just tempo, so renders match what was auditioned (the VarispeedDelay README makes this point). Cableguys' FAQ is a warning that host timing info can be wrong when delay compensation is involved in Live and Logic.
- **A2 (manual BPM).** Two different numbers: the *source* BPM (always needs manual entry, detect, tap, bars and half/double buttons) and the *target* BPM (host by default, manual when the host has none or the user wants an offset). Every tool surveyed keeps them apart.
- **A3 (capture buffer).** The user's rolling-buffer idea is Model A and is how Gross Beat, TimeShaper, HalfTime and SKRUU work. It is right for live sources and for riding speed, and it comes with a hard rule: lag grows while slowed, so there must be a designed way back to sync. For anything that has to stay aligned for more than a few bars, prior art uses Model B or C instead.
- **A4 (speed-up).** Impossible for a truly live stream beyond its backlog; fully possible once the plugin owns the audio (capture pass or loaded file); possible with caveats via declared latency. The plugin should say which case it is in rather than fail silently.
- **A5 (units).** Use one internal ratio and present percent, semitones, cents, BPM pair and Hz pair as linked views. Logic, Studio One and Audacity are the models. Decide what "Hz" means with the user (section 3.2).
- **A6 (key).** Nothing in FL or Live shows the resulting key. A detected key with confidence, user override, a resulting-key readout with cents (Traktor's pattern) and Camelot codes would be new in a DAW plugin. Snap-to-key is an obvious extension nobody ships.
- **A7 (better architecture).** The evidence points to a hybrid: a live rolling-buffer mode for inserts and performance, plus an owned-audio mode (capture and/or loaded file) for sustained sync and speed-up, behind one source abstraction that could later take ARA. For the plain "fit this clip to project tempo" job, be honest that native Resample / Re-Pitch already does it, and consider having the plugin act as the calculator that tells the user the exact values to use.

Positioning against the closest product: SKRUU covers the rideable insert with spring-back. It does not do source-to-host BPM matching, cents or Hz, key detection, a deck-style file source, or speed-up beyond +10%. Those are the open ground.

---

## 6. Open questions

1. Which meaning of "Hz" does the user want: tuning reference (440 -> 432), sample-rate style, note frequency, or all three?
2. Is the main use live or riding (insert on a track, bus or master), fitting a whole song or loop to project tempo, or producing slowed / sped-up versions of finished tracks? The right audio model differs for each.
3. Does a Playlist clip drag onto a third-party plugin window in FL 26.2? Does Edison's drag button work with the chosen framework? (Hands-on, section 4.4.)
4. Does FL's Playlist accept a file pasted from the clipboard (the Splice Bridge route)?
5. How do SKRUU and Baby Audio Warp actually behave when held slowed or pushed above normal on live input: silent drift back, growing delay, or looping? Neither vendor documents it; a trial install would answer it but is out of scope for this phase.
6. What does Kilohearts Tape Stop output during its start ramp?
7. Will the user move to Live 13? If so, an ARA 2 source becomes a realistic later addition for Live.
8. On the XDJ-AZ, does the key readout move when Master Tempo is off, and what are its slider step sizes? (The manual PDFs would not open; the user can answer from the hardware.)
9. Does Mixed In Key Studio Edition show Camelot codes in the plugin?
10. Per-clip Pitch in FL's Clip Properties when the channel is in Resample mode: length-preserving shift, or speed change?
11. How large a reported latency FL and Live will compensate, and how they react to latency changing while playing. (Belongs to the host-behaviour research; flagged here because the "declare latency" speed-up route depends on it.)

---

## 7. Sources

Image-Line / FL Studio

- Sampler channel settings (time stretching): https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/chansettings_sampler.htm
- Playlist audio clips and Clip Properties: https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/playlist_audioclip.htm
- Edison time stretch / pitch shift tool: https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/editortool_stretch.htm
- Edison sample properties: https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/Edison_14.htm
- Sample pitch or tempo problems: https://www.image-line.com/fl-studio-learning-content/fl-studio-online-manual/html/app_pitchtempo.htm
- Browser: https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/browser.htm
- New features in FL Studio 26: https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/basics_new.htm
- New features in FL Studio 2025: https://www.image-line.com/fl-studio-learning-content/fl-studio-online-manual/html/basics_new_25.htm
- Gross Beat: https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/Gross%20Beat.htm
- Gross Beat time settings: https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/GrossBeat_TimeSettings.htm
- Plugin wrapper: https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/wrapper.htm
- Channel misc settings: https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/chansettings_misc.htm
- Forum, varispeed request (Jul 2026): https://forum.image-line.com/viewtopic.php?p=2068060
- Forum, basic tempo function (Mar 2026): https://forum.image-line.com/viewtopic.php?p=2051380
- Forum, speeding up a sample (May 2024): https://forum.image-line.com/viewtopic.php?p=1949757
- Forum, ARA roadmap statement (May 2026): https://forum.image-line.com/viewtopic.php?p=2059331
- Forum, sampler pitch range (Oct 2024): https://forum.image-line.com/viewtopic.php?p=1972887
- Forum, Gross Beat bugs (May 2026): https://forum.image-line.com/viewtopic.php?p=2057468
- Forum, drag into third-party plugins (2018, macOS, STALE?): https://forum.image-line.com/viewtopic.php?p=1284758

Ableton

- Live 12 manual, audio clips, tempo and warping: https://www.ableton.com/en/live-manual/12/audio-clips-tempo-and-warping/
- Live 12 manual, clip view: https://www.ableton.com/en/live-manual/12/clip-view/
- Live 13 announcement coverage: https://ra.co/news/86362 , https://thefader.com/2026/11/10/ableton-announces-live-13-with-ara-2-support-and-a-new-step-sequencer , https://cdm.link/ableton-live-13-hands-on-whats-new/
- Splice in Live (drop limits): https://support.splice.com/en/articles/12059504-how-to-download-splice-samples-in-ableton-live-12-3
- Isotonik Varispeed: https://isotonikstudios.com/product/varispeed-by-elisabeth-homeland , https://isotonikstudios.com/wp-content/uploads/Varispeed-4-Documentation.pdf

Other DAWs and editors

- Logic Varispeed: https://help.apple.com/logicpro/mac/10.2.1/en.lproj/lgcp1cc678a7.html , https://support.apple.com/guide/logicpro/lgcp1cc678a7/mac
- Pro Tools Varispeed: https://www.production-expert.com/home-page/2020/3/11/varispeed-the-forgotten-elastic-audio-mode-free-tip , https://apps.avid.com/proToolsFirstHelp/version12.0/enu/Pro%20Tools%20First%20Help/Proc2.ElasticAudio.37.43.html
- REAPER tape effects: https://www.soundonsound.com/techniques/tape-effects-reaper
- Fender Studio Pro (Studio One) timestretching: https://fenderstudiopromanual.fender.com/en/Content/Editing_Topics/Timestretching.htm
- Cubase threads: https://forums.steinberg.net/t/transport-level-tape-varispeed/1038399 , https://forums.steinberg.net/t/how-to-use-the-elastique-tape-algo-without-changing-tempo/610190
- Audition clip stretching: https://helpx.adobe.com/audition/desktop/mixing-multitrack-sessions/multitrack-clip-stretching.html
- Audacity Change Speed: https://manual.audacityteam.org/man/change_speed.html

Plugins and tools

- KVR thread on a varispeed plugin (2023): https://www.kvraudio.com/forum/viewtopic.php?p=8638367 , https://www.kvraudio.com/forum/viewtopic.php?p=8646446
- SKRUU: https://gazillionindustries.com/skruu.html
- Vendor articles (Sept 2026, marketing): https://gazillionindustries.com/varispeed-in-every-daw/ , https://gazillionindustries.com/varispeed-in-ableton-live/ , https://gazillionindustries.com/best-varispeed-plugins/ , https://gazillionindustries.com/what-is-varispeed/ , https://gazillionindustries.com/tape-speed-plugins/
- Cableguys TimeShaper, HalfTime, FAQ: https://www.cableguys.com/timeshaper , https://www.cableguys.com/halftime , https://www.cableguys.com/support/audio-automation-midi-and-timing
- TimeShaper reviews: https://www.soundonsound.com/reviews/cableguys-timeshaper , https://www.musicradar.com/reviews/cableguys-timeshaper
- Baby Audio Warp: https://cdm.link/free-baby-audio-warp/ , https://bedroomproducersblog.com/2024/12/16/baby-audio-warp/ , https://www.kvraudio.com/product/warp-by-baby-audio
- Baby Audio HyperWarp (Oct 2026, granular, not varispeed): https://www.mixonline.com/technology/news-products/baby-audio-bends-time-with-hyperwarp-plugin
- Kilohearts Tape Stop: https://kilohearts.com/products/tape_stop
- Tape Fiasco: https://www.pluginboutique.com/products/16884-Tape-Fiasco
- Sinevibes Skew: https://cdm.link/2022/03/sinevibes-skew-bends-pitch-warps-time-on-any-curve-as-ukrainian-plug-ins-wont-stop/
- VarispeedDelay: https://github.com/silvansky/VarispeedDelay
- GSi VariSpeed manual (name collision): https://www.genuinesoundware.com/products/VariSpeed/files/GSi_VariSpeed.pdf
- Melodyne transfer: https://helpcenter.celemony.com/M5/doc/melodyneEssential5/en/M5tour_TransferARA?env=live
- Auto-Tune Graph mode: https://www.antarestech.com/blog/understanding-graph-mode-in-auto-tune-pro-x
- Serato Sample: https://www.musicradar.com/reviews/serato-sample-2-review , https://support.serato.com/hc/en-us/articles/115000489094-Loading-a-file , https://djtechtools.com/2017/07/31/review-serato-sample-auvst-plug
- Serato Pitch 'n Time Pro features: https://support.serato.com/hc/en-us/articles/202523160-What-are-the-features-of-Serato-Pitch-n-Time-Pro
- Splice Bridge: https://splice.com/blog/how-to-use-splice-bridge
- Loopcloud sync (did not open): https://help.loopmasters.com/hc/en-us/articles/27012746051740-How-to-sync-Loopcloud-with-your-DAW
- Mixed In Key Studio Edition: https://mixedinkey.com/studio-edition/
- HoRNet SongKey MK4: https://www.hornetplugins.com/plugins/hornet-songkey-mk4/
- Gross Beat overview: https://www.edmprod.com/gross-beat/

DJ hardware and software

- XDJ-AZ hardware diagrams: https://www.pioneerdj.com/-/media/pioneerdj/software-info/system/xdj-az/xdj-az_hardwarediagram_seratodjpro_e1.pdf , https://www.pioneerdj.com/-/media/pioneerdj/software-info/system/xdj-az/xdj-az_hardwarediagram_rekordbox_e1.pdf
- XDJ-AZ deck guide (third party): https://virtualdj.com/manuals/hardware/alphatheta/xdjaz/layout/decks.html
- CDJ-3000 specs and guide: https://www.pioneerdj.com/en/product/player/cdj-3000/black/specs/ , https://cdm.link/2020/09/guide-to-pioneer-cdj-3000/
- rekordbox key display format FAQ: https://rekordbox.com/en/support/faq/operation-hint
- Traktor Resulting Key: https://djtechtools.com/2019/07/02/traktor-pro-3-2-out-now-watch-chris-liebing-demo-better-harmonic-mixing-in-traktor/
- Technics SL-1210MK7: https://www.technics.com/uk/products/dj-series/sl-1210mk7.html

Drag and drop, developer threads

- Synplant 2 in FL 21: https://cdn.soniccharge.com/forum/topic/2465-synplant-2-drag-drop-samples-not-working-on-win-11-fl-studio-21
- JUCE, Edison to VST: https://forum.juce.com/t/drag-and-drop-to-vst-from-edison-in-fl-studio/49171
- JUCE, FL browser to plugin (2018, macOS): https://forum.juce.com/t/drag-and-drop-audio-file-from-fl-studio-into-plugin/28086
- JUCE, external drag in Ableton: https://forum.juce.com/t/performexternaldragdropoffiles-not-working-in-ableton/42675
- VSTGUI drop source in FL 20: https://forums.steinberg.net/t/drop-source-doesnt-work-on-fl20-and-windows-7-for-me/840328

Context

- Sped-up and slowed releases: https://www.rnz.co.nz/news/top/525509/tiktokers-are-speeding-up-songs-but-are-we-forgetting-the-originals , https://www.musicradar.com/news/sped-up-songs

---

## Appendix A: conversion maths (checked with a throwaway script)

Definitions: speed ratio r = output speed / original speed. Semitones = 12 x log2(r). Cents = 1200 x log2(r). Percent = (r - 1) x 100. Resulting BPM = source BPM x r. Resulting frequency = source Hz x r. Length = original length / r.

| Case | Ratio | Percent | Semitones | Cents |
|---|---|---|---|---|
| +1 semitone | 1.059463 | +5.946 | +1 | +100 |
| -1 semitone | 0.943874 | -5.613 | -1 | -100 |
| +1% | 1.01 | +1 | +0.172 | +17.2 |
| CDJ +6 / -6 | 1.06 / 0.94 | | +1.009 / -1.071 | +100.9 / -107.1 |
| CDJ +10 / -10 | 1.10 / 0.90 | | +1.650 / -1.824 | +165.0 / -182.4 |
| CDJ +16 / -16 | 1.16 / 0.84 | | +2.569 / -3.018 | +256.9 / -301.8 |
| WIDE +100 / -50 | 2.0 / 0.5 | | +12 / -12 | |
| A4 440 -> 432 Hz | 0.981818 | -1.818 | -0.318 | -31.77 |
| A4 440 -> 444 Hz | 1.009091 | +0.909 | +0.157 | +15.67 |
| 44.1 kHz as 48 kHz | 1.088435 | +8.844 | +1.467 | +146.7 |
| 48 kHz as 44.1 kHz | 0.918750 | -8.125 | -1.467 | -146.7 |
| 33 1/3 rpm at 45 | 1.35 | +35.0 | +5.196 | +519.6 |
| 45 rpm at 33 1/3 | 0.7407 | -25.93 | -5.196 | -519.6 |
| 140 -> 128 BPM | 0.914286 | -8.571 | -1.551 (= -2 st +44.9 c) | -155.1 |
| 128 -> 140 BPM | 1.093750 | +9.375 | +1.551 (= +2 st -44.9 c) | +155.1 |
| 126 -> 128 BPM | 1.015873 | +1.587 | +0.273 | +27.3 |
| 174 -> 140 BPM | 0.804598 | -19.54 | -3.764 | -376.4 |
| Slowed -15% / sped up +25% | 0.85 / 1.25 | | -2.81 / +3.86 | |

Deck slider steps in cents: 0.02% = 0.35, 0.05% = 0.87, 0.5% = 8.6.

Camelot under varispeed (letter unchanged; number shifts by 7 x semitones, mod 12):

| Semitones | -3 | -2 | -1 | 0 | +1 | +2 | +3 |
|---|---|---|---|---|---|---|---|
| Number shift | +3 | +10 (= -2) | +5 | 0 | +7 (= -5) | +2 | +9 (= -3) |
| Example from 8A | 11A | 6A | 1A | 8A | 3A | 10A | 5A |

Live-insert bookkeeping (input arrives at 1 s per second):

- Slowed, r < 1: stored audio grows at (1 - r) s per second. A sample that arrived at time p is heard at p / r.

| Speed | Backlog growth | Backlog after 8 bars at 128 BPM (15 s) | 5 s buffer full after |
|---|---|---|---|
| 0.98 | 0.02 s/s | 0.30 s | 250 s |
| 0.94 | 0.06 s/s | 0.90 s | 83 s |
| 0.90 | 0.10 s/s | 1.50 s | 50 s |
| 0.84 | 0.16 s/s | 2.40 s | 31 s |
| 0.75 | 0.25 s/s | 3.75 s | 20 s |
| 0.50 | 0.50 s/s | 7.50 s | 10 s |

  Whole-track example: 3:30 at 140 -> 128 (r = 0.9143). When the input ends, 18.0 s of audio is still stored and playback finishes 19.7 s later.

- Sped up, r > 1: a backlog of B seconds is used up at (r - 1) s per second, so it lasts B / (r - 1). To play a whole passage of length L sped up from its first sample, the plugin needs a head start of L x (1 - 1/r).

| Speed | 5 s backlog lasts | Head start needed for a 3:30 track |
|---|---|---|
| 1.02 | 250 s | 4.1 s |
| 1.06 | 83 s | 11.9 s |
| 1.09375 (128 -> 140) | 53 s | 18.0 s |
| 1.16 | 31 s | 29.0 s |
| 1.25 | 20 s | 42.0 s |
| 2.00 | 5 s | 105.0 s |
