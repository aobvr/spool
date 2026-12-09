# Host integration, plugin SDKs and frameworks - research notes

Research date: 2026-12-08. Planning phase only: nothing was built, installed or downloaded into the project.

**Asks covered here:** A1 (host tempo), A2 (manual BPM), A3 (capture buffer vs better mechanism), A4 (what "speed up" needs from the host), A7 (architecture), plus the framework and test-lever questions.

**Method.** Primary sources were read directly: SDK headers and framework sources on GitHub, vendor manuals, release notes and help-centre articles. Three kinds of local evidence from this PC were added: the changelog FL Studio 2026 ships with (`C:\Program Files\Image-Line\FL Studio 2026\WhatsNew.rtf`, covers up to 26.2 of 2026-11-30), version resources of the installed hosts, and a read-only byte scan of the host binaries for VST3/ARA interface IDs. Forum posts and third-party project notes are used only where the vendors are silent.

**Confidence marks**

| Mark | Meaning |
|---|---|
| VERIFIED | Read today in a primary source (vendor doc, release notes, SDK or framework source), or observed on this machine |
| LIKELY | Secondary evidence (developer-forum measurements, third-party project notes), or a direct inference from VERIFIED facts |
| UNCERTAIN | No reliable evidence either way. Must be measured; see section 10 |

Vendor text is paraphrased throughout. Option labels and API identifiers are given literally.

---

## 0. Headlines (the facts that change design decisions)

1. **JUCE 8 is no longer current.** JUCE 9.0.0 shipped 2026-07-21; 9.0.7 shipped 2026-12-07. JUCE 8 now only gets `-security` releases. Licence is AGPLv3 or the commercial JUCE 9 EULA, which has a free "Starter" tier. VERIFIED (section 6).
2. **The VST3 SDK is MIT-licensed** since 3.8.0 (2025-10-20). Current is 3.8.1 (2026-08-11). No agreement to sign. VERIFIED.
3. **No ARA in either of the user's DAWs today.** FL Studio 26.2 has none. Live 12 has none. Live 13 (public beta since 2026-11-10, release "early 2027") adds ARA 2, in Arrangement View only, per audio clip. VERIFIED (section 3).
4. **The installed Live is old:** `Ableton Live 12 Suite.exe` reports version 12.1, built 2024-09-26. Current Live 12 is 12.4.16 (2026-10-30). Several plug-in fixes landed in between. VERIFIED (section 9).
5. **VST3 gives one tempo value per process block** and no tempo map. Tempo automation is visible only as a staircase, one step per block. VERIFIED from the struct.
6. **FL Studio calls plugins with small, irregular blocks** that appear to follow its tick (PPQ) grid, down to 1 sample. Live uses the device buffer size and splits at loop points. VERIFIED that FL varies; LIKELY for the tick alignment and for Live.
7. **In FL's pattern mode the PPQ position wraps at the pattern length** while the transport keeps running. LIKELY. Position jumps backwards are normal in both hosts.
8. **Reported latency is the only host-provided way to see audio ahead of the output**, and it is a whole-project output delay, not a free lookahead. No cap is documented for either host. FL's *manual* latency control stops at 5 s. Live's manual warns that large reported latencies make the program sluggish. VERIFIED for the documented parts; caps UNCERTAIN.
9. **A latency of L seconds buys L / (s - 1) seconds of speed-up playback** at speed ratio s before the lookahead runs out (1.5 s at +6% lasts 25 s). So latency cannot deliver sustained speed-up. Sustained speed-up needs audio the plugin already owns: a loaded file or a captured pass. Inference from VERIFIED facts plus arithmetic.
10. **FL's Smart disable can stop a plugin that is making sound without being driven by notes or automation.** Image-Line's own knowledge base documents this for a third-party instrument. VERIFIED.
11. **Do not store audio in plugin state.** Every precedent checked (Melodyne transfers, Auto-Tune time tracking, Serato Sample) keeps audio in external files and stores references. FL autosaves copy the whole project, plugin state included, every few minutes. VERIFIED for the precedents and the autosave rule.
12. **Both DAWs already do tempo-locked varispeed on audio clips**: Live's Re-Pitch warp mode and FL's Resample stretch mode with the clip locked to project tempo. The plugin has to earn its place beside these. VERIFIED.
13. **Linked automatable parameters are against the VST3 rules and misbehave in Live.** Steinberg's parameter documentation says an automated parameter must not influence another automated parameter. In Live 11 and 12 a VST3 whose "meta" parameter moves other parameters has had those values overwritten by Live's last-known ones, and Ableton's developer portal warns that bursts of `performEdit` calls lag Live. Percent, cents, semitones and Hz are one quantity and should be one host parameter. VERIFIED for the rule and the portal warning; LIKELY for the Live report.
14. **pluginval 2.0 (beta) builds in Steinberg's validator and adds golden-file "acceptance" renders**, but its scripted playhead is a fixed tempo only. Loops, jumps, tempo ramps and odd block sizes need a harness of our own. VERIFIED.
15. **FL Studio can render a project from the command line** (`FL64.exe /R ... project.flp`). That is an end-to-end test lever inside the real host. VERIFIED.
16. **Neither host gives a trustworthy continuous sample clock.** In FL `continousTimeSamples` has been seen flagged valid but stuck at 0. In Live the sample position jumps whenever tempo changes, a bug Ableton acknowledged in 2018 and that was still there in 2023. PPQ is the dependable position in both. LIKELY.
17. **In Live a changed latency may not take effect until playback restarts** (Live 11 report, 2025), and a latency change makes Live deactivate and reactivate the plugin. Report one fixed value. LIKELY.
18. **Dragging audio from FL's Edison onto a JUCE plugin fails on Windows**; drops from Explorer and from FL's Browser work. LIKELY.

---

## 1. Transport and timing: what a VST3 plugin receives

### 1.1 `Vst::ProcessContext` (VST 3.8.1)

Source: <https://github.com/steinbergmedia/vst3_pluginterfaces/blob/master/vst/ivstprocesscontext.h> (read raw today; `kVstVersionString` in `vsttypes.h` is "VST 3.8.1"). All VERIFIED.

| Field | Type | Valid when | Meaning |
|---|---|---|---|
| `state` | uint32 | always | Bit set of the flags below |
| `sampleRate` | double | always | Current sample rate |
| `projectTimeSamples` | int64 | always | Project position in samples at block start |
| `systemTime` | int64 | `kSystemTimeValid` (1<<8) | System time, nanoseconds |
| `continousTimeSamples` | int64 | `kContTimeValid` (1<<17) | Project time that ignores loop jumps (spelling is the SDK's) |
| `projectTimeMusic` | double | `kProjectTimeMusicValid` (1<<9) | Position in quarter notes (PPQ) |
| `barPositionMusic` | double | `kBarPositionValid` (1<<11) | Start of the current bar, quarter notes |
| `cycleStartMusic`, `cycleEndMusic` | double | `kCycleValid` (1<<12) | Loop range, quarter notes |
| `tempo` | double | `kTempoValid` (1<<10) | BPM. One value per block |
| `timeSigNumerator`, `timeSigDenominator` | int32 | `kTimeSigValid` (1<<13) | Time signature |
| `chord` | struct | `kChordValid` (1<<18) | Host chord track info (key note, root note, mask) |
| `smpteOffsetSubframes`, `frameRate` | int32, struct | `kSmpteValid` (1<<14) | SMPTE offset and frame rate |
| `samplesToNextClock` | int32 | `kClockValid` (1<<15) | Distance to nearest MIDI clock (24 ppq), can be negative |

Transport bits in `state`: `kPlaying` (1<<1), `kCycleActive` (1<<2), `kRecording` (1<<3).

Things the struct does **not** contain: any tempo ramp or tempo map, the project length, the position of the *output* after delay compensation, or the host's latency for this plugin.

### 1.2 Rules from the spec

| Fact | Mark | Source |
|---|---|---|
| The header's own comment says a host that supports jumps (cycle) *may* split a block so the position is right inside each part, but does not have to. Position is right again at the next block start | VERIFIED | same header |
| `IProcessContextRequirements` (since 3.7.0, marked mandatory): the plugin states which fields it needs. A plugin that does not implement it may get no context. The host asks once, between `initialize` and `setActive` | VERIFIED | <https://github.com/steinbergmedia/vst3_pluginterfaces/blob/master/vst/ivstaudioprocessor.h> |
| `ProcessData::processContext` itself is optional and may be null | VERIFIED | same header |
| `numSamples` can change on every call but never exceeds `maxSamplesPerBlock`. `maxSamplesPerBlock` and sample rate change only while the component is inactive | VERIFIED | <https://steinbergmedia.github.io/vst3_dev_portal/pages/FAQ/Processing.html> |
| A host may call `process` with no audio buffers (zero inputs and outputs) just to flush parameter changes | VERIFIED | same FAQ |
| `setProcessing(true/false)` can be toggled without any `process` call in between | VERIFIED | same FAQ |
| Process modes: `kRealtime`, `kPrefetch`, `kOffline`. Switching to or from offline goes through `setupProcessing` | VERIFIED | `ivstaudioprocessor.h` |
| To be processed even with silent input, use a Generator sub-category or return `kInfiniteTail` from `getTailSamples` | VERIFIED | same FAQ |
| `getState`/`setState` normally arrive on the UI thread while the audio thread is running | VERIFIED | same FAQ |

### 1.3 FL Studio 2025 / 2026

| Fact | Mark | Source |
|---|---|---|
| FL hands plugins variable-sized chunks by design. The wrapper option `Use fixed size buffers` forces a fixed size (default 2 ms) at the cost of extra delay, doubled for effects. Two sub-options switch to FL's maximum block size instead | VERIFIED | <https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/wrapper.htm> |
| The hint text compiled into FL 26.2 says the VST standard allows variable buffers and asks users to send the developer to Image-Line if the fixed-size option fixes a plugin. Image-Line treats variable blocks as the plugin's job | VERIFIED | string in `FLEngine_x64.dll` 26.2.0.5858 (local scan) |
| Block lengths seen by a logging VST3 in FL 21 lined up with the tick grid: about 21 samples at PPQ 960 and 130 BPM, whatever the audio buffer size. With the fixed-size option the plugin got 88-sample blocks (2 ms at 44.1 kHz) | LIKELY | <https://forum.image-line.com/viewtopic.php?t=301476> (user measurement, 2023) |
| Arithmetic check of that claim: 44100 x 60 / (130 x 960) = 21.2 samples per tick. At FL's default 96 PPQ and 140 BPM a tick is 196.9 samples at 44.1 kHz, 214.3 at 48 kHz. So default projects give blocks of roughly 200 samples or less | inference | scratch arithmetic |
| Developers report block sizes such as 312, 45, 52 and 1 sample, and more splitting during offline render than live | LIKELY | <https://www.kvraudio.com/forum/viewtopic.php?t=558420> (2020), <https://forum.juce.com/t/issue-with-timing-in-processblock-in-fl-studio-solved/35989> (2019) |
| In the same measurement, automation reached the plugin only at block starts, never mid-block | LIKELY | forum thread above |
| FL has a troubleshooting switch `Align tick lengths` for plugins that click, drift in renders or burn CPU. A tick is FL's smallest unit for automation and note events | VERIFIED | <https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/envsettings_audio.htm> |
| FL's wrapper does not reference the `IProcessContextRequirements` interface ID, so it does not ask what the plugin needs. Which fields it fills is therefore fixed by FL | VERIFIED (absence in binary); consequence LIKELY | local IID scan of `Fruity Wrapper_x64.dll` 2.7.0.5858, section 9 |
| Pattern mode: the PPQ position loops with the pattern while playback continues. A plugin author fixed exactly this for FL Studio 2025 (their 8-bar phrase restarted every 4 bars) | LIKELY | <https://github.com/mabe8056/rolla/pull/59> (2026-10-18) |
| Pattern mode, switching patterns while playing (FL 2026, read off FL's position display at 130 BPM): the switch is immediate. Position carries over if it fits in the new pattern, otherwise it lands in bar 1 at the same place within the bar | LIKELY | <https://github.com/ItsAlphaNeon/Lemon-Studio/pull/435> (2026-11-21) |
| Loop start and end positions are governed by the wrapper option `Send loop position`. The manual says the values are calculated by the wrapper and are not available until FL has looped once. So the first pass through a loop carries no loop points | VERIFIED | wrapper manual page |
| Wrapper option `Use time offset` adjusts the time information reported to the plugin. The manual says to turn it off only for projects made before FL 20.7 that drift. Changelog entry 9082 (20.7 era) fixed time info being late behind a latent plugin. Reading: FL shifts a plugin's time info to match the delay-compensated audio it is fed | VERIFIED (option, hint, changelog); mechanism LIKELY | wrapper manual page; local changelog; hint string in the wrapper binary |
| Past bugs, all fixed before 26.2: PPQ value not updated (17829, FL 2024.1 RC1, 2024-06); wrong time signature for VST/VST3/AU (16922, 21.2.3, 2024-01); song position not updated when latency changes during playback (8925, 21.2.3); bar start not updated every bar (older) | VERIFIED | local changelog |
| `Reset plugins on transport` (audio settings) resets plugins on start, stop and position moves. The wrapper has a per-plugin override | VERIFIED | audio-settings and wrapper manual pages |
| Export: `Notify about rendering mode` tells the plugin it is rendering. Smart disable is switched off during rendering. Render length in pattern mode follows the pattern. Tail option `Wrap remainder` starts the render at the last bar and folds the tail onto the start | VERIFIED | wrapper page; audio settings; <https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/fformats_save_export.htm> |
| JUCE's VST3 wrapper carries an FL-only lock because FL's Patcher calls `process` before or during `setActive` | VERIFIED (JUCE source says so) | <https://github.com/juce-framework/JUCE/blob/master/modules/juce_audio_plugin_client/juce_audio_plugin_client_VST3.cpp> |
| FL fixed two related host bugs: VST3 plugins processed while not activated (15327, 21.0.3) and asked to process when inactive (20024, mid-2025) | VERIFIED | local changelog |
| What FL reports while **stopped** (does PPQ hold, is tempo still valid, is `process` still called) | UNCERTAIN | no source found |
| What FL does at a **song-mode loop wrap** (split block or mid-block jump; `kCycleActive`) | UNCERTAIN | no source found |
| `continousTimeSamples` is unusable in FL: a developer found the valid flag set but the value stuck at 0 (FL release of May 2024). REAPER did not set the flag at all. The same test saw FL's `systemTime` wrap about every 4.2 s, which looks like a 32-bit truncation | LIKELY | <https://forums.steinberg.net/t/availability-of-continoustimesamples/915184> (2024) |
| In that test the plugin's `getProcessContextRequirements` was never called, which agrees with the binary scan above | LIKELY | same thread |
| A Steinberg developer's reply in that thread: some hosts simply do not support all fields, and the only field that keeps increasing is `systemTime`, when valid. `projectTimeSamples` stands still while the transport is stopped (host not named) | LIKELY | same thread |
| Whether FL sets `kBarPositionValid` and `kCycleValid` in 26.2 | UNCERTAIN | no source found |
| FL's binaries contain interfaces named `IFLStudioPlayback`, `IFLStudioTempoMap`, `IFLStudioProjectInfo`. No public documentation exists. Do not plan around them | VERIFIED (names exist); meaning UNCERTAIN | local string scan |

### 1.4 Ableton Live 12

| Fact | Mark | Source |
|---|---|---|
| Plugins get the **Arrangement** timeline, also while Session clips play. Clip loops are invisible to a plugin. Celemony tells Melodyne users to work in Arrangement View for this reason | VERIFIED (vendor doc describing Live) | <https://helpcenter.celemony.com/M5/doc/melodyneStudio5/en/M5tour_DAW_Live> |
| Live does not compensate the beat-time a device sees for latency **before** it in the chain. A tempo-synced plugin after a latent one runs early. This is a documented limitation | VERIFIED | <https://help.ableton.com/hc/en-us/articles/209072409-Delay-Compensation-FAQ> (updated 2026-12-07) |
| Live and REAPER split a block when playback crosses a loop point so the plugin sees the right time after the jump | LIKELY | <https://www.kvraudio.com/forum/viewtopic.php?t=558420> (developer test, 2020) |
| Live kept one block size in a side-by-side test with FL and delivered automation at positions inside the block | LIKELY | <https://forum.image-line.com/viewtopic.php?t=301476> (Live 11) |
| Ableton tells users to pick power-of-two buffer sizes. Nothing stops a driver offering other sizes | VERIFIED | <https://help.ableton.com/hc/en-us/articles/209071269-Reducing-the-CPU-load-on-Windows> |
| Live's "parameter flush" call sets the channel count to zero rather than the sample count | LIKELY | comment in <https://github.com/robbert-vdh/nih-plug/blob/master/src/wrapper/vst3/wrapper.rs> |
| Under tempo automation Live's **sample** position is not continuous: it jumps at tempo changes (a logged example moved back about 1,260 samples between 512-sample blocks). PPQ stays continuous. Reported with VST2 on Live 9.6 in 2018, acknowledged by Ableton as a bug, and seen again with VST3 on Live 11.3.11 in 2023 | LIKELY | <https://forum.juce.com/t/26387> (2018 to 2023), <https://forum.juce.com/t/56843> (2023) |
| The same developer notes the limit of PPQ too: when tempo changes inside a block, the plugin learns the new tempo only at the next block, so a predicted PPQ is slightly off for one block | LIKELY | <https://forum.juce.com/t/56843> |
| Reported sample positions can be off by a sample between blocks in some hosts (Bitwig), and by tens of samples in one mobile host. A continuity check needs a tolerance | LIKELY | same thread |
| While Live is stopped the sample position reads 0 | UNCERTAIN | single forum post: <https://forum.juce.com/t/positioninfo-in-ableton-live/61572> (2024) |
| Export renders offline, as fast as possible, usually faster than real time. 12.3 fixed latency compensation in bounced audio for plugins that have a separate latency for offline processing. That implies Live switches plugins to offline mode and re-reads latency; the installed 12.1 predates the fix | VERIFIED (both notes); implication LIKELY | <https://help.ableton.com/hc/en-us/articles/209067709-How-to-render-audio-in-real-time>; <https://www.ableton.com/en/release-notes/live-12/> (12.3) |
| After loading state Live reads parameter values back from the edit controller and can write stale values over a correctly restored processor if the controller was not brought in sync (`setComponentState`) | LIKELY | <https://github.com/free-audio/clap-wrapper/issues/475> (2026) |
| Whether Live sets `kCycleActive`/`kCycleValid` from the Arrangement loop brace, what it reports during count-in, and block sizes during export and freeze | UNCERTAIN | no source found |

### 1.5 Direct answers to the brief

| Question | Answer | Mark |
|---|---|---|
| Is tempo automation only visible as the tempo at block start? | Yes in VST3: one `tempo` per block, no ramp. FL's small tick-aligned blocks make the staircase fine-grained (about 200 samples at default settings). Live's steps are one buffer long. CLAP's transport event carries a per-sample tempo increment, but Live does not host CLAP | VERIFIED (struct, CLAP header); host granularity LIKELY |
| Does PPQ jump backwards? | Yes: loop wraps in both hosts, FL pattern loops, user seeks | LIKELY |
| Does PPQ repeat or go negative (pre-roll, count-in)? | Hosts differ. Cubase and REAPER have been seen reporting positions before zero. For FL and Live this is unmeasured | UNCERTAIN for FL and Live. Other hosts: <https://forum.juce.com/t/ppq-position-and-actual-transport-start-point/65933> |
| Variable block sizes? | FL: always, down to 1 sample. Live: buffer-sized with shorter blocks at loop points | VERIFIED / LIKELY |
| Zero-length process calls? | Allowed by the spec for parameter flushes. Must return early without touching buffers | VERIFIED |

Sources for the CLAP remark: <https://github.com/free-audio/clap/blob/main/include/clap/events.h> (`tempo_inc`); Live's formats: <https://help.ableton.com/hc/en-us/articles/5937501570460-Supported-Plug-in-Formats>.

---

## 2. Plugin latency

### 2.1 What the spec says

| Fact | Mark | Source |
|---|---|---|
| `getLatencySamples` returns the plugin's delay in samples as `uint32`. The header's own advice: keep it zero or small for live playing | VERIFIED | `ivstaudioprocessor.h` |
| To change latency the controller calls `restartComponent(kLatencyChanged)`. The host should deactivate and reactivate the component and then re-read the value. The header warns this can interrupt playback while the host rebuilds its compensation | VERIFIED | `ivsteditcontroller.h`, `ivstaudioprocessor.h` |
| `IAudioPresentationLatency` (optional) lets the host tell the plugin how much latency lies before its input and after its output | VERIFIED | `ivstaudioprocessor.h` |
| Hosts differ in practice. REAPER has been reported to re-read latency inside the restart call without cycling activation. Steinberg staff warn that frequent latency changes cause dropouts because the host rebuilds its compensation graph | LIKELY | <https://github.com/jrp2014/convolver/pull/134> (2026); <https://forums.steinberg.net/t/reporting-latency-change/201601> |
| JUCE sends `kLatencyChanged` from the message thread when `setLatencySamples` changes the value | VERIFIED | JUCE VST3 wrapper source |

### 2.2 FL Studio 2026

| Fact | Mark | Source |
|---|---|---|
| Automatic PDC works for instrument and effect plugins, covers inter-track routing, multi-I/O plugins and sidechains, and updates when a change is detected | VERIFIED | <https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/mixer_trackprops.htm>, <https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/mixer_mixermenu.htm> |
| PDC works by delaying every other mixer track. FL stops responding instantly; output is late by the PDC amount | VERIFIED | same manual page |
| The **manual** latency control tops out at 5 seconds (raised from 1 s in FL 20.7) | VERIFIED | local changelog |
| A cap on **plugin-reported** latency | UNCERTAIN | none documented. A 2019 forum report says a linear-phase EQ above 65,000 samples was fine in FL: <https://kvraudio.com/forum/viewtopic.php?p=7381342> |
| Largest latency hosts meet routinely: FabFilter Pro-Q 4 linear phase "Maximum" = 66,560 samples at 44.1 kHz, about 1.5 s | VERIFIED | <https://www.fabfilter.com/help/pro-q/using/processingmode> |
| The wrapper shows total latency and offers a manual offset. A `Refresh plugin properties` button re-reads inputs, outputs and latency for properties that changed after load | VERIFIED | wrapper manual page |
| FL implements `IAudioPresentationLatency` (interface ID present in the wrapper; a 25.2.1 fix made FL report the latency before and after the plugin) | VERIFIED | local IID scan; local changelog 21135 |
| Latency can change during playback: a bug where the reported song position went stale after such a change was fixed in 21.2.3 | VERIFIED that the case is handled; smoothness UNCERTAIN | local changelog 8925 |
| On the Master track latency is plain output delay. Export option `Trim PDC silence` (on by default, WAV only) removes it from the start of the file | VERIFIED | export manual page |
| Since 24.2.1 a mixer track can bypass PDC for monitoring ("low latency track mode"; `Delay audio output` settings) | VERIFIED | local changelog 9487; mixer track manual page |
| Loop recording once failed when latency exceeded the loop length (fixed 20.9). Long latencies do reach untested corners | VERIFIED | local changelog 11389 |

### 2.3 Ableton Live 12

| Fact | Mark | Source |
|---|---|---|
| Delay compensation covers built-in devices and plugins, including return tracks. All tracks are delayed to match the slowest path | VERIFIED | <https://www.ableton.com/en/live-manual/12/working-with-instruments-and-effects/> section 23.3; Delay Compensation FAQ |
| Unusually high track delays or plugin-reported latencies make the software noticeably sluggish | VERIFIED | same manual section |
| A switched-off device keeps its latency. Only freezing and flattening or deleting the device removes it | VERIFIED | <https://help.ableton.com/hc/en-us/articles/360001820360-Viewing-the-latency-of-a-plugin-or-Live-device> |
| Not compensated: graphics, video, devices synced to song position that sit after latent devices, and return tracks routed back to an audio track whose send is active | VERIFIED | Delay Compensation FAQ |
| `Reduced Latency When Monitoring` bypasses compensation for monitored tracks but not latency on the track itself, its group, or the Main track | VERIFIED | <https://help.ableton.com/hc/en-us/articles/209072249-Reduced-Latency-When-Monitoring-FAQ> |
| Device latency is shown in the status bar when hovering the device title bar | VERIFIED | latency-viewing article above |
| A latency change makes Live deactivate and reactivate the plugin (seen as a release and re-prepare on each change in one report) | LIKELY | <https://forum.juce.com/t/ableton-vst3-96khz-calling-preparetoplay-for-every-buffer/48140> (2021) |
| A developer found in November 2025 that Live 11 did not apply a newly reported latency to its compensation until playback was stopped and started again. The usual cure, used by commercial dynamics plugins, is to report one fixed maximum and do any variable delay inside the plugin | LIKELY | <https://forum.juce.com/t/67582> (2025) |
| A cap on reported latency, and how audible a latency change is while playing | UNCERTAIN | none documented |

### 2.4 What a reported latency actually buys

With latency L the host feeds the plugin audio L ahead of where its output is due. A varispeed read head moving at ratio s > 1 eats that lead at (s - 1) seconds per second.

| Latency L | +2% | +6% | +8% | +10% | +16% | +50% | +100% |
|---|---|---|---|---|---|---|---|
| 0.5 s | 25 s | 8.3 s | 6.3 s | 5 s | 3.1 s | 1 s | 0.5 s |
| 1.5 s | 75 s | 25 s | 18.8 s | 15 s | 9.4 s | 3 s | 1.5 s |
| 5 s | 250 s | 83 s | 62.5 s | 50 s | 31 s | 10 s | 5 s |
| 10 s | 500 s | 167 s | 125 s | 100 s | 62.5 s | 20 s | 10 s |

Costs of that route, all VERIFIED above: every other track is delayed by L, the project answers L late to play, stop and tweaks, and Live describes the result as sluggish. A 5 s latency means 5 s of silence after every press of play.

Slow-down has the opposite problem: the unread backlog grows at (1 - s) seconds per second. Half speed for 5 minutes holds 150 s of audio, 57.6 MB as stereo float at 48 kHz. That is cheap in memory but the output drifts ever further behind the project unless it re-syncs.

### 2.5 Can a plugin get audio ahead of the playhead any other way?

| Route | Available in FL 26.2 | Available in Live 12 | Mark |
|---|---|---|---|
| Reported latency (PDC) | Yes | Yes | VERIFIED |
| ARA 2 random access | No | No (Live 13: Arrangement clips only) | VERIFIED |
| VST3 prefetch (`kPrefetch`, `IPrefetchableSupport`) | No. Interface ID absent from FL's wrapper. Prefetch means the host runs the plugin early, it does not expose future audio to it anyway | Not a route for the same reason | VERIFIED / inference |
| Any other VST3 or CLAP interface for reading project audio | None exists in either SDK | None | VERIFIED (SDK headers) |
| Plugin loads the audio file itself | Yes (file drop or browse) | Yes | VERIFIED that drops reach plugins, section 6.4 |
| Plugin captures a pass, then plays its own copy | Yes | Yes | precedent: Melodyne transfer, section 5 |

So the answer to "any route other than reported latency" is: none from the host. The plugin has to own the audio.

---

## 3. ARA 2 host support

| Host | ARA 2 | Detail | Mark | Source |
|---|---|---|---|---|
| FL Studio 2025 / 2026 | No | No mention in the shipped changelog up to 26.2. ARA interface IDs and the ARA factory class string are absent from `FLEngine_x64.dll` and `Fruity Wrapper_x64.dll`. The manual lists VST 1/2/3, CLAP, AU and native only | VERIFIED | local changelog; local IID scan; <https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins_supported.htm> |
| Ableton Live 12 (to 12.4.16) | No | No mention in the Live 12 release notes. ARA IDs absent from the installed 12.1 binaries | VERIFIED | <https://www.ableton.com/en/release-notes/live-12/>; local IID scan |
| Ableton Live 13 (beta) | Yes | Since beta 13.0b25 (2026-11-10). Arrangement View only, loaded per audio clip or take-lane clip from the Clip View, VST3 only, with a "Bounce ARA Edits" command. Not supported in Session View. Known problems with some ARA plugins. Release announced for early 2027; Suite bundles Melodyne essential | VERIFIED | <https://www.ableton.com/en/release-notes/live-13-beta/>; <https://www.ableton.com/en/live/> |
| REAPER | Yes | 5.97 and later | LIKELY | <https://en.wikipedia.org/wiki/Audio_Random_Access> (edited 2026-12-07) |
| Studio One (now Fender Studio Pro) | Yes | ARA 1 from v2, ARA 2 from v4 | LIKELY | same |
| Cubase / Nuendo | Yes | Cubase 10.0.30, Nuendo 10.1 | LIKELY | same |
| Logic Pro | Yes | 10.4 and later. The table lists Intel, or Apple silicon through Rosetta (stated as 2025 status) | LIKELY, may be stale | same |
| Pro Tools | Yes | 2022.9 and later | LIKELY | same; <https://www.celemony.com/en/service1/about-celemony/technologies> |
| Cakewalk / Sonar | Yes | ARA 1 from SONAR X3, ARA 2 from 2019.05 | LIKELY | same |
| Bitwig Studio | No | No vendor statement found. Forum consensus in 2025 groups Bitwig with Live, Reason and FL as hosts without ARA | LIKELY | KVR threads, 2025 |
| Others with ARA 2 | Yes | Digital Performer 11.2, LUNA 2.0, Samplitude X5, ACID Pro Next. Celemony also lists Sequoia, Sound Forge, Mixcraft, Waveform | LIKELY | both sources above |

ARA SDK itself: release 2.3.0 (2025-11-06), <https://github.com/Celemony/ARA_SDK/releases>. JUCE asserts that a plugin bound to ARA reports zero latency.

Reading for this project: an ARA build would do nothing in FL Studio, the user's main DAW, and in Live it would work only from Live 13 and only on Arrangement clips. ARA cannot be the main architecture.

---

## 4. Sidechain inputs, and instrument versus effect

### 4.1 FL Studio 2026

| Fact | Mark | Source |
|---|---|---|
| Extra plugin inputs are mapped on the wrapper's Processing tab under Connections. For effects, the input numbers index the tracks routed to the effect's mixer track. The sending track should use `Sidechain to this track` so its audio is not also mixed in | VERIFIED | wrapper manual page |
| For plugins loaded as **channels (generators)** the manual gives two statements that pull apart: `Auto map inputs` is for effects only, on the stated ground that instrument channels cannot receive audio input; yet manual assignment for channel plugins is described, with input numbers as mixer-track offsets from the channel's own track | VERIFIED that both statements are in the manual | wrapper manual page |
| FL 26.2 reworked this area: "absolute routing" for the wrapper (22851), then fixes for all inputs sharing one assignment (23103), a crash loading projects with **synth plugins that have inputs** (23109), and side inputs that could not be assigned on some effects (23204, in the final 26.2) | VERIFIED | local changelog |
| So audio into a generator is supported in 26.2 but the code is weeks old. Audio into an **effect** on a mixer insert is the long-standing, safe path | inference | from the two rows above |
| A secondary source claims Arturia lists FL among hosts where its instrument-type vocoder cannot take audio | UNCERTAIN, likely predates 26.2 | <https://mixelite.com/blog/best-vocoder-plugins/> |
| DPF's VST3 code skips sample-offset points in *output* parameter changes because FL mishandles them | VERIFIED (DPF source says so) | <https://github.com/DISTRHO/DPF/blob/main/distrho/src/DistrhoPluginVST3.cpp> |

### 4.2 Ableton Live 12

| Fact | Mark | Source |
|---|---|---|
| Since Live 10.1 a plugin with a sidechain bus shows Live's sidechain chooser, fed from any internal routing point, with Gain and Mix controls. The source is never heard directly | VERIFIED | <https://help.ableton.com/hc/en-us/articles/209775325-Sidechaining-a-third-party-plug-in>; <https://www.ableton.com/en/live-manual/12/using-plug-ins/> section 24.2 |
| With Mix below 100% Live blends the track's own signal into what the plugin gets on that bus | VERIFIED | same manual section |
| Plugin instruments can only sit on MIDI tracks. Plugin effects go on audio tracks or after an instrument | VERIFIED | same manual chapter |
| An older method routes a track's output to the plugin by name in the `Audio To` chooser | VERIFIED | sidechain help article |
| Whether the sidechain chooser also appears for an *instrument* plugin with an aux input | LIKELY (the manual speaks of plug-in devices with sidechain support in general and does not exclude instruments) | same manual section |

### 4.3 Is an instrument processed when no notes arrive?

| Fact | Mark | Source |
|---|---|---|
| FL's Smart disable stops plugins it considers idle. It works per plugin (wrapper menu) under a global switch, is active only in live playback and is off during rendering. The manual warns it can break time-based plugins: audio cutting out, late starts, lost sync | VERIFIED | wrapper and audio-settings manual pages |
| Image-Line's knowledge base lists a third-party drum instrument that goes silent under Smart disable when only its internal sequencer plays, because FL sees no MIDI or automation driving it. The fix is to untick `Allow smart disable` for that plugin | VERIFIED | <https://support.image-line.com/action/knowledgebase?ans=145> |
| Whether FL honours `kInfiniteTail` or a Generator category as "never idle" | UNCERTAIN | no source |
| The optimisation guide describes the trigger as plugins that are producing no sound, and says the user must enable the global switch **and** run a macro to switch it on for all plugins. So it is probably off for a freshly added plugin unless the user ran the macro. `Allow smart disable` is remembered per plugin type once changed | VERIFIED (text); default state LIKELY off | <https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/app_opt.htm> |
| Consequence: a plugin that outputs silence while it is still working (capturing a pass, waiting for a buffer to fill, holding at a gate) looks idle to FL and may stop receiving `process` calls. Gaps would show as a jump in `projectTimeSamples` between blocks | inference | from the rows above |
| Live: users and developers describe third-party plugins as running whenever loaded; no suspend-when-silent setting exists for plugins | LIKELY | forum consensus only |

Reading: a plugin that plays its own audio with no notes and no input is exactly the case Smart disable misjudges. An effect on a mixer insert with real input is the least surprising shape in FL.

---

## 5. Plugin state size, and how others persist audio

### 5.1 Limits and behaviour

| Fact | Mark | Source |
|---|---|---|
| JUCE passes state as one in-memory block with `int` sizes. Hard ceiling just under 2 GiB. The whole blob is built in RAM on every save | VERIFIED | JUCE VST3 wrapper source (`getState`, `readFromUnknownStream`) |
| JUCE's fast read path needs `ISizeableStream` and a size under 100 MiB. In FL it is skipped on purpose and the state is read in 4096-byte calls | VERIFIED | same source |
| FL's stream object does not offer `ISizeableStream` (interface ID absent from the wrapper), which fits JUCE's special case | VERIFIED | local IID scan |
| FL stores VST3 state in the project as a small header followed by typed chunks with 64-bit lengths: component state, controller state (if separate), parameter IDs. Surveyed on 251 real VST3 states | LIKELY | <https://github.com/ItsAlphaNeon/Lemon-Studio/pull/179> (third-party reverse engineering, 2026) |
| When FL loads a project it calls `getState` on the new instance first, then creates the editor, then calls `setState`. A plugin that assumes its state is loaded before the editor exists breaks here (logged on FL 20 in 2019; a similar report exists for FL 21) | LIKELY | <https://forum.juce.com/t/fl-studio-20-vst-3-getstateinformation-called-when-plugin-is-being-created/32381>, <https://forum.juce.com/t/plugin-loaded-with-no-state-in-fl-21/57600> |
| FL's autosave writes a backup on every manual save and on a timer. The "Frequently" and "Very frequently" settings also save during playback and before adding plugins. So `getState` runs while audio runs, and a large blob is copied into every backup | VERIFIED | <https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/envsettings_files.htm> |
| On this PC FL's backup folder holds 53 GB in 8,742 entries today. Anything embedded in plugin state is multiplied by that habit | VERIFIED (measured today) | `Documents\Image-Line\FL Studio\Projects\Backup` |
| Live sets are gzip-compressed XML. Plugin state sits in the XML as hex text, so every state byte becomes two characters before compression | LIKELY | <https://github.com/jbremz/als-parser> |
| Arithmetic: 5 minutes of stereo 48 kHz audio is 115 MB as float32, 86 MB as 24-bit. As hex text that is 230 MB or 173 MB of XML per instance per save | inference | scratch arithmetic |
| A hard size limit for state in `.flp` or `.als` | UNCERTAIN | none documented |
| How often FL and Live call `getState` (undo steps, duplicate, freeze) | UNCERTAIN | no measurement found. Some hosts are aggressive: REAPER was seen calling it on every slider move, for its undo history: <https://forum.juce.com/t/how-to-prevent-getstateinformation-being-called-on-slider-movement/57791> (2023) |
| FL 25.2.x had a bug where undo of a third-party plugin parameter after reopening a project went to the default value (21949). Fixed in 26.1. FL 2025 (25.2.5) on this PC still has it | VERIFIED | local changelog; <https://forum.image-line.com/viewtopic.php?p=2060865> |

### 5.2 Precedents

| Product | Where the audio lives | Mark | Source |
|---|---|---|---|
| Melodyne, non-ARA transfer | External files in a "transfers" folder. The user sets the path per project (Celemony recommends inside the DAW project folder). Changing the path moves existing transfers. Copying a project means pointing the copy at the copied folder. A separate audio cache is rebuilt on demand | VERIFIED | Celemony "Melodyne in Live" page above |
| Auto-Tune Pro, Graph mode | Pitch-only tracking data stays in the plugin instance. "Track Pitch + Time" copies the audio to separate files in a data folder that can be moved or renamed from the plugin. Antares advises keeping it with the project | LIKELY | Antares user guides: <https://antares-web-frontend.sfo3.cdn.digitaloceanspaces.com/documentation/pdfs/Auto-Tune_Pro_11_User_Guide.pdf> (read through search summary) |
| Serato Sample | References the source file by path. A missing-file warning appears per instance if it moved. Serato advises collecting sample files in one folder when sharing | LIKELY | <https://support.serato.com/hc/en-us/articles/115000416594-How-to-share-a-Sample-project> (old article) |
| Gross Beat | Nothing persists. It keeps a rolling 2-bar buffer of live input and can only step *back* in time. The manual's "safety line" marks where the buffer is still empty at song start and suggests two lead-in bars | VERIFIED | <https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/Gross%20Beat.htm> |
| Splice Bridge / Splice app | Samples are dragged from the app as files; edited versions need an explicit copy step. On-disk location not documented | UNCERTAIN | <https://splice.com/blog/how-to-use-splice-bridge> |
| Loopcloud | Not found | UNCERTAIN | - |

Gross Beat is the closest existing relative of ask A3, and its own manual spells out the limit: a capture buffer can replay the past, never the future, and is empty at the start.

---

## 6. Frameworks for a VST3 on Windows with MSVC, December 2026

### 6.1 Versions and licences

| Framework | Current | Licence | Mark | Source |
|---|---|---|---|---|
| JUCE | 9.0.7 (2026-12-07). 9.0.0 was 2026-07-21. JUCE 8 line ended at 8.0.15, now security-only (8.0.18-security) | AGPLv3, or JUCE 9 EULA: Starter free up to $20,000 a year; Indie $40 per user per month or $800 perpetual, up to $300,000; Pro $175 per month or $3,500 perpetual; Educational free | VERIFIED | <https://github.com/juce-framework/JUCE/releases>, <https://github.com/juce-framework/JUCE/blob/master/LICENSE.md>, <https://juce.com/get-juce/>, <https://juce.com/legal/juce-9-licence/> |
| JUCE Starter limit, detail | For an individual the limit counts revenue or funding generated by that person's use of JUCE. A personal tool that earns nothing sits inside Starter and may stay closed-source. No splash-screen clause was found in the EULA text | VERIFIED (limit); splash absence LIKELY | JUCE 9 EULA section 1.2.1 |
| VST3 SDK | 3.8.1, build 84 (2026-08-11). 3.8.0 was 2025-10-20 | MIT since 3.8.0. Nothing to sign, no fee. The old proprietary and GPLv3 options are withdrawn. VST logo use still follows Steinberg's trademark guidelines. VST 2 is not covered | VERIFIED | <https://github.com/steinbergmedia/vst3sdk/blob/master/LICENSE.txt>, <https://steinbergmedia.github.io/vst3_dev_portal/pages/VST+3+Licensing/VST3+License.html>, <https://forums.steinberg.net/t/vst-3-8-0-sdk-released/1011988> |
| VST3 SDK 3.8.1 news | New `ITransportControl` (plugin asks the host for transport actions), a text-based "Clipboard VST-XML" format for dragging audio files and clips between plugins and applications, VSTGUI 4.15.1. Host support for either is unknown; FL's wrapper has no `ITransportControl` ID | VERIFIED (SDK); host support UNCERTAIN | <https://steinbergmedia.github.io/vst3_dev_portal/pages/Versions/Version+3.8.1.html> |
| iPlug2 | Active; commits on 2026-12-07. Tagged release v1.0.0-beta (2024-11) | zlib-style, closed source allowed | VERIFIED | <https://github.com/iPlug2/iPlug2> |
| nih-plug (Rust) | In maintenance mode by its own README; last push 2026-09 | ISC, but its VST3 bindings (`vst3-sys`) are still GPLv3, so a VST3 built with it is GPLv3 | VERIFIED | <https://github.com/robbert-vdh/nih-plug> |
| nice-plug (Rust, community successor) | 0.4.2 (2026-09). README calls it experimental after large recent changes | ISC throughout. Uses the `vst3` crate 0.3.0, generated from the MIT SDK headers and licensed MIT or Apache-2.0. The GPL problem is gone on this branch | VERIFIED | <https://codeberg.org/RustAudio/nice-plug>, <https://crates.io/crates/vst3> |
| DPF | Active (pushes 2026-12; last main-branch commit 2025-10) | ISC | VERIFIED | <https://github.com/DISTRHO/DPF> |
| CLAP + clap-wrapper | clap-wrapper v0.18.0 (2026-11-19) | MIT | VERIFIED | <https://github.com/free-audio/clap-wrapper> |
| JUCE bundles | VST3 SDK 3.8.0 (MIT), FLAC 1.5.0, libvorbis 1.3.7, Opus 1.6.1, AAX SDK 2.10 | - | VERIFIED | <https://github.com/juce-framework/JUCE/blob/master/JUCE.spdx.json> |

### 6.2 Comparison on the brief's criteria

| Criterion | JUCE 9 | VST3 SDK + VSTGUI | iPlug2 | nih-plug / nice-plug | DPF | CLAP + clap-wrapper |
|---|---|---|---|---|---|---|
| VST3 track record in FL and Live | Strongest. The wrapper carries FL-specific code (process-before-activate lock, FL state-stream path) and long-standing Live handling | Reference implementation; its validator runs at build time. Host quirks are yours to find | Long-lived VST3 target; no FL or Live special cases in the two main VST3 source files checked | nih-plug: frozen, has Live-specific flush handling. nice-plug: young | Has an FL workaround in its VST3 code. Small user base on Windows DAWs | One more layer between plugin and host. A Live state-restore bug in the wrapper was reported and closed in mid-2026 |
| GUI toolkit | Mature component library; Direct2D renderer on Windows; optional WebView2 UI; variable fonts and new SVG parser in 9 | VSTGUI 4.15: workable, plainer, good drag support | IGraphics on NanoVG or Skia; lean | egui, iced or VIZIA through baseview; quality varies | DGL (OpenGL), optional Dear ImGui or web view | Bring your own |
| Drop a file **into** the plugin | `FileDragAndDropTarget` | VSTGUI drop targets | `OnDrop`, `OnDropMultiple` | baseview drop events | Not found | Depends on GUI |
| Drag a file **out** to the host | `performExternalDragDropOfFiles` (OLE drag with a file list, runs asynchronously) | `CView::doDrag` | `InitiateExternalFileDragDrop` | Not found in baseview | Not found | Depends on GUI |
| Audio decoding | Built in: WAV, AIFF, FLAC, Ogg Vorbis, Opus, MP3 (on by default since 9.0.2), Windows Media | None | None (bring dr_libs or similar) | Rust crates (symphonia etc.) | None | None |
| Threading helpers | Threads, pools, time-slice threads, lock-free FIFO, async updater, buffering reader | Minimal; VSTGUI 4.15 adds a task API; SDK has `ringbuffer.h`, `rttransfer.h` | Lock-free queue for UI/DSP messages | Rust's own; background task executor in the framework | Few | None |
| CMake with BuildTools + Ninja | First-class. Needs CMake 3.22 or newer. 9.0.0 improved headless builds | Needs CMake 3.25 or newer. By default creates a symlink into the VST3 folder and runs the validator after each build | CMake files and presets now in the repo | Cargo, not CMake. Rust 1.95 on this PC meets nice-plug's 1.88 minimum | CMake supported | CMake; build a CLAP, then wrap it |
| Headless harness with scripted transport | Drive the `AudioProcessor` directly with your own `AudioPlayHead`, or load the built `.vst3` through the headless host module, which turns the playhead into a `ProcessContext` each block | Hosting helpers (`Module`, `PlugProvider`, `HostProcessData`) let a test fill `ProcessContext` by hand, including fields JUCE hides | Write your own, or host the VST3 with the SDK helpers | Standalone target with CLI; or host the VST3 externally | Write your own | Test the CLAP directly, plus the wrapped VST3 |

Sources for the table, all read today: JUCE wrapper and headless host sources (`modules/juce_audio_plugin_client/juce_audio_plugin_client_VST3.cpp`, `modules/juce_audio_processors_headless/format_types/juce_VST3PluginFormatImpl.h`), JUCE `CHANGE_LIST.md`, `docs/CMake API.md`, `modules/juce_audio_formats/juce_audio_formats.h`, `modules/juce_gui_basics/mouse/juce_DragAndDropContainer.h`, `modules/juce_gui_basics/native/juce_DragAndDrop_windows.cpp`; VST3 SDK `public.sdk/source/vst/hosting`, `public.sdk/source/vst/utility`, `vst3_cmake/modules/SMTG_AddVST3Library.cmake`, VSTGUI `lib/cview.h`; iPlug2 `IGraphics/IGraphics.h`; baseview `src/event.rs`; DPF `distrho/src/DistrhoPluginVST3.cpp`; clap-wrapper issue 475. Marks: capabilities are VERIFIED where a named API or file is given. The "track record" row, and the GUI and threading cells for iPlug2, the Rust frameworks and DPF, come from general knowledge of those projects and were not re-read today: LIKELY.

### 6.3 Framework details that matter here

| Fact | Mark | Source |
|---|---|---|
| JUCE's playhead object does not expose `continousTimeSamples`. The wrapper asks the host for it but never passes it on. Loop-proof time must be rebuilt from block lengths, or read by bypassing JUCE | VERIFIED | JUCE VST3 wrapper source (`getPosition`) |
| JUCE passes `projectTimeSamples` through unchanged, including negative values | VERIFIED | same |
| JUCE maps an infinite tail length to `kInfiniteTail` | VERIFIED | same |
| JUCE can tell the plugin which host it is in (`PluginHostType`): FL Studio is recognised by an executable name starting with "FL" or the FL bridge process; Live 12 and 13 fall under a generic "Ableton Live" case. Useful for host-specific hints in the UI, not for changing DSP | VERIFIED | <https://github.com/juce-framework/JUCE/blob/master/modules/juce_audio_processors/utilities/juce_PluginHostType.cpp> |
| JUCE builds one plugin type per target. An effect and an instrument flavour mean two targets sharing code | LIKELY | JUCE CMake API docs |
| JUCE's `VST3_AUTO_MANIFEST` (default on) adds a post-build step that writes `moduleinfo.json`, and needs the plugin to be loadable right after the build. It can be turned off or run later | VERIFIED | `docs/CMake API.md` |
| JUCE 9 minimum toolchain on Windows: Visual Studio 2019, C++17. This PC has Build Tools 2022 17.14, CMake 3.31.6, Ninja 1.12.1 | VERIFIED | JUCE README; local `cmake --version`, `ninja --version` |
| VST3 SDK option `SMTG_CREATE_PLUGIN_LINK` is on by default and makes a symbolic link in the VST3 folder. Its own description says this needs Administrator rights on Windows or a group-policy change. This PC's VST3 folder is a junction to `C:\VST\VST3` and writable, so switching the option off and copying is simpler | VERIFIED (option and default); advice is inference | `vst3_cmake/modules/SMTG_AddCommonOptions.cmake` |
| The SDK ships a **HostChecker** sample plugin that logs what a host really does: which `ProcessContext` fields it fills, position discontinuities, process modes, flush calls, latency queries, threading mistakes | VERIFIED | <https://github.com/steinbergmedia/vst3_public_sdk/tree/master/samples/vst/hostchecker> |
| Ableton runs a small developer portal and takes developer support requests. Its first article says: do not call `performEdit` for many parameters in a row; Live handles each call synchronously in its mapping system and lags | VERIFIED | <https://ableton.github.io/plugins/>, <https://ableton.github.io/plugins/vst3-preset-recall-lag> |
| Steinberg's parameter rules: an automated parameter must not influence another automated parameter. Read-only parameters (`kIsReadOnly`, not automatable) exist for values the plugin only reports | VERIFIED | <https://steinbergmedia.github.io/vst3_dev_portal/pages/Technical+Documentation/Parameters+Automation/Index.html> |
| In Live 11 and 12, a VST3 with more than 64 parameters whose "meta" parameter changed other parameters without telling the host had those parameters reset by Live to the last value Live knew, at the next edit gesture. VST2 and AU builds were unaffected. The JUCE-side advice was to make the meta parameter non-automatable and report every change | LIKELY | <https://forum.juce.com/t/super-specific-and-nasty-vst3-ableton-bug-progress-achieved/60565> (2024 to 2025) |
| In one report Live re-prepared a VST3 on every buffer because the plugin kept calling `setLatencySamples`. The call stack went through `setActive`, which fits Live deactivating and reactivating on a latency change | LIKELY | <https://forum.juce.com/t/ableton-vst3-96khz-calling-preparetoplay-for-every-buffer/48140> (2021) |
| CLAP in FL: supported since FL 2024 (first as "preliminary", 2024-03). The wrapper implements latency, state, audio-ports, track-info, render and project-location extensions. A fix for CLAP plugins not receiving song position and tempo landed in 2024. Live does not host CLAP, in 12 or in the 13 beta | VERIFIED | local changelog; local string scan; Live 13 beta notes |
| A native FL plugin (Image-Line's own SDK) is not a realistic alternative: the public SDK archive dates from 2021 (FL 20.8) and a developer reported header mismatches against 25.2 in October 2026 | LIKELY | <https://forum.image-line.com/viewtopic.php?p=2078131> |

### 6.4 Drag and drop with the two hosts

| Fact | Mark | Source |
|---|---|---|
| FL: wrapper option `Accept dropped files` gives the plugin first refusal on files dropped on its window. On by default since 25.2.2 | VERIFIED | wrapper manual page; local changelog 21271 |
| FL's Playlist turns an audio file dropped from its Browser or from an external file browser into an Audio Clip. The same file dropped on the Channel Rack becomes a Sampler channel instead | VERIFIED | <https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/playlist_audioclip.htm>; local changelog 22921 (a crash fix for drags coming from other applications) |
| File drops **into** a JUCE plugin inside FL on Windows work from Explorer, from FL's Browser and from a sample. A DPI-related JUCE 6 regression was fixed in 2020 and re-tested in FL 12, FL 20 and Live 10 at several scaling settings | LIKELY | <https://forum.juce.com/t/49171> (2021 to 2023), <https://forum.juce.com/t/40538> (2020) |
| One source does **not** work: dragging from **Edison** (its drag-sample button) onto a JUCE plugin on Windows. FL ends the drag with a leave instead of a drop. Known for years, unsolved in 2023, fine on macOS | LIKELY | <https://forum.juce.com/t/49171> |
| Windows blocks drags between a normal and an elevated process. If the host runs as administrator, Explorer drops will fail for that reason alone | LIKELY | <https://forum.juce.com/t/62765> (2024) |
| JUCE's external file drag is a standard OLE file-list drag, the same kind Explorer starts. So a drop from a JUCE plugin onto FL's Playlist should be accepted | LIKELY | JUCE `juce_DragAndDrop_windows.cpp` plus the Playlist row above |
| No report was found, either way, of a JUCE plugin's file drag failing in FL specifically. FL did have a bug in 2025 where file drops onto FL failed while a plugin window was open (20255, fixed 25.1.3) | UNCERTAIN until tried | local changelog |
| A clip dropped on FL's Playlist plays unstretched by default. If the file carries tempo information and `Read sample tempo information` is on, FL may stretch it to the project. Decide deliberately what tempo metadata a bounced file carries | VERIFIED | <https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/chansettings_sampler.htm> |
| Live: samples can be dropped from Session or Arrangement View onto plugin windows. A bug that broke this was fixed in 12.3.5. Whether 12.1 (installed) has the bug is unknown | VERIFIED (fix); 12.1 status UNCERTAIN | Live 12 release notes |
| Live 13 beta switches `Auto-Scale Plugin Window` off by default so HiDPI-aware plugins draw at native resolution. Plugins should handle scaling themselves; this PC's main display is 5120 x 1440 | VERIFIED | Live 13 beta notes |
| JUCE forum advice on external drags: start the drag once per gesture from the mouse-drag callback, and do not trust the return value | LIKELY | <https://forum.juce.com/t/resolved-problems-with-performexternaldragdropoffiles/64486> |

### 6.5 A Mac build

Every candidate framework is cross-platform. JUCE, iPlug2, DPF and CLAP with clap-wrapper produce VST3 and AU from the same code. The cost is a second toolchain, signing for anything shared, and a second round of host testing. Not free, so it stays out of scope.

---

## 7. Validation tools

### 7.1 Steinberg validator

| Fact | Mark | Source |
|---|---|---|
| Command line: `validator [options] plugin.vst3`. Options: `-e` extensive tests, `-q` errors only, `-l` fresh instance per test, `-suite <name>`, `-cid <class id>`, `-test-component <path>` for custom tests, `-list`, `-snapshots`, `-selftest`, `-version`, `-help` | VERIFIED | <https://github.com/steinbergmedia/vst3_public_sdk/blob/master/samples/vst-hosting/validator/source/validator.cpp> |
| Exit code 0 on success, -1 on a failed test or a module that will not load, 1 for usage errors. Console only, no GUI | VERIFIED | same |
| The SDK's CMake runs it after every plugin build when `SMTG_RUN_VST_VALIDATOR` is on (default) | VERIFIED | `SMTG_AddVST3Library.cmake` |
| 3.8.1 added a parameter string round-trip test and fixed a test that broke the processor call sequence | VERIFIED | 3.8.1 change history |

### 7.2 pluginval (Tracktion)

| Fact | Mark | Source |
|---|---|---|
| Latest stable is 1.0.4 (2024-12). 2.0.0 is at beta 3 (2026-10-14) and is built on JUCE 9.0.4. GPLv3; used as a tool, not linked | VERIFIED | <https://github.com/Tracktion/pluginval/releases>, `CHANGELIST.md` |
| Headless use: `pluginval.exe validate --strictness-level N --skip-gui-tests --output-dir <dir> <plugin.vst3>`. Exit code 0 or 1. Also `--timeout-ms`, `--repeat`, `--randomise`, `--sample-rates`, `--block-sizes`, `--disabled-tests`, `--random-seed`, `--junit-xml`, `--json-results`. Every option can also be an environment variable | VERIFIED | <https://github.com/Tracktion/pluginval/blob/develop/docs/Command%20line%20options.md> |
| Validation runs in a child process so a crash does not take the tool down | VERIFIED | pluginval README |
| Strictness 1 to 10, default 5. Level 5 is the usual floor for host compatibility. Higher levels add parameter fuzzing and repeated state restore | VERIFIED | README |
| In 2.0 Steinberg's validator is built in and runs for VST3 at level 5 and above. The old `--vst3validator` flag is gone and now an error. 1.x needed the path passed in | VERIFIED | `CHANGELIST.md` |
| 2.0 adds `pluginval test <config.json>`: a deterministic render compared against a stored WAV, with fixed sample rate and block size and an optional playhead of constant tempo and time signature whose position advances with the render | VERIFIED | <https://github.com/Tracktion/pluginval/blob/develop/docs/Acceptance%20testing.md> |
| That playhead cannot script loops, jumps, stops, tempo changes or varying block sizes | VERIFIED | same |
| Real-time safety checking (`--rtcheck`) is macOS only | VERIFIED | `CHANGELIST.md` |
| Can be added to a JUCE 8 or 9 CMake project as a target for debugging | VERIFIED | README |

### 7.3 Known false alarms

| Issue | Mark | Source |
|---|---|---|
| pluginval "Plugin state restoration" at level 8 and above fails JUCE boolean parameters. Workarounds: use a two-option choice parameter, or list the test in `--disabled-tests`. 2.0 fixed part of this and added a separate discrete-parameter test that still flags the JUCE behaviour | LIKELY | <https://github.com/Tracktion/pluginval/issues/188>, <https://github.com/Tracktion/pluginval/pull/191> |
| With `--skip-gui-tests` the editor is never exercised. A Windows VST3 has crashed in "Editor Automation" at level 10 after passing everything else | LIKELY | project issue reports, 2026 |
| Steinberg validator versus JUCE: JUCE 7.0.6-era builds failed because of a clash between `moduleinfo.json` and the compatibility interface. Status with JUCE 9 and SDK 3.8 unknown | UNCERTAIN, old | <https://forum.juce.com/t/juce-7-0-6-vst3-dont-pass-vst3-sdk-validator-anymore/57481>, <https://github.com/steinbergmedia/vst3_public_sdk/issues/63> |
| The validator's bus-activation test tries to switch off main buses, which some plugins reject | LIKELY, old (2017) | <https://forum.juce.com/t/vst3-validator-error/21438> |
| Neither tool exercises the controller-side state path the way Live does (see the clap-wrapper case in 1.4). Passing both does not prove state restore in Live | LIKELY | <https://github.com/free-audio/clap-wrapper/issues/475> |

### 7.4 Other test levers found

| Lever | Mark | Source |
|---|---|---|
| FL Studio command-line render: `FL64.exe /R[file] /E<formats> /O<folder> project.flp`, plus `/D` diagnostics defaults and `/F<folder>` batch mode. A saved test project with the plugin in it can be rendered without touching the GUI | VERIFIED | export manual page |
| FL test switches `/TestMode` and `/Test openplugins` exist. What they do is not documented further | VERIFIED (exist) | same |
| SDK HostChecker plugin as a host probe (section 6.3) | VERIFIED | SDK source |
| FL's MIDI scripting `transport` module offers `start`, `stop`, `isPlaying`, `getLoopMode`, `setLoopMode` (pattern or song), `getSongPos`, `setSongPos`, `getSongLength`, `setPlaybackSpeed`. The existing FL bridge can therefore switch modes and move the playhead while a logging plugin records what it receives, which automates most FL rows of section 10 | VERIFIED (API); plan is inference | <https://il-group.github.io/FL-Studio-API-Stubs/midi_controller_scripting/transport/> |

---

## 8. Context for ask A7: both hosts already varispeed audio clips

| Fact | Mark | Source |
|---|---|---|
| Live's Re-Pitch warp mode changes playback rate so pitch follows tempo, the way a turntable does. Double speed is one octave up | VERIFIED | <https://www.ableton.com/en/live-manual/12/audio-clips-tempo-and-warping/> section 9.3.4 |
| FL's stretch mode `Resample`, with the clip's time locked to project tempo, behaves like tape or vinyl: audio clips change pitch as project tempo changes. The manual warns that tempo automation needs `Stretch` mode instead if pitch should hold | VERIFIED | <https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/chansettings_sampler.htm> |

What neither host offers on a clip: the amount shown and set as percent, cents, semitones and Hz together; the resulting key; a declared source BPM that differs from the detected one with all readouts following; or the same treatment for live or bussed audio passing through an insert. That is where a plugin adds something.

---

## 9. This machine

| Fact | Mark |
|---|---|
| FL Studio 2026: `FL64.exe` and `FLEngine_x64.dll` 26.2.0.5858 (2026-11-30). Wrapper `Fruity Wrapper_x64.dll` file version 2.7.0.5858 | VERIFIED |
| FL Studio 2025: 25.2.5.5319 (2026-03-06) | VERIFIED |
| Ableton Live 12 Suite: version 12.1, binary dated 2024-09-26. Not the current 12.4.16 | VERIFIED |
| CMake 3.31.6-msvc6 and Ninja 1.12.1 inside Build Tools; both above JUCE's (3.22) and the VST3 SDK's (3.25) minimums | VERIFIED |
| FL wrapper, VST3 interface IDs **present**: `IAudioProcessor`, `IComponent`, `IEditController`, `IEditController2`, `IComponentHandler`, `IComponentHandler2`, `IComponentHandler3`, `IContextMenuTarget`, `IHostApplication`, `IMessage`, `IConnectionPoint`, `IUnitHandler`, `IUnitInfo`, `IProgramListData`, `IAttributeList`, `IInfoListener`, `IMidiMapping`, `IAudioPresentationLatency`, `IPlugFrame`, `IPlugViewContentScaleSupport`, `IBStream`, `IPluginFactory2`, `IParameterChanges`, `IParamValueQueue`, `IEventList` | VERIFIED |
| FL wrapper, **absent**: `IProcessContextRequirements`, `IComponentHandlerBusActivation`, `IPrefetchableSupport`, `IPlugInterfaceSupport`, `ISizeableStream`, `INoteExpressionController`, `ITransportControl`, `IDataExchangeHandler`, `IParameterFunctionName`, `IMidiLearn`, all three ARA IDs | VERIFIED |
| Live 12.1 binaries: the whole Steinberg interface set is compiled in, so presence proves little. Absent: all three ARA IDs, `IDataExchangeHandler`, `IRemapParamID`, `ITransportControl`. No CLAP strings | VERIFIED |

Scan method: each interface ID from the SDK and ARA headers was converted to its Windows byte layout and counted in the binary. Interfaces a host only receives from the plugin without asking for them by ID (for example `IPlugView`) do not show up, so absence means "never asked for and never offered", which is the useful reading for the IDs listed above. Scripts are in the session scratch folder, not in the project.

---

## 10. What could not be settled from documents, and how to measure it

These decide details of the transport follower and of latency handling. All can be answered in an afternoon with a logging plugin: either the SDK's HostChecker (already written) or a tiny logger of our own that records every block's `numSamples`, `state`, positions, tempo and wall-clock time to a file from a non-audio thread.

| # | Question | Host | Why it matters |
|---|---|---|---|
| 1 | Which validity flags are set, and do the flagged fields hold real values? In particular `continousTimeSamples` (0 in FL in 2024), `barPositionMusic`, the cycle fields | FL, Live | Decides which fields the follower may read at all |
| 2 | Stopped transport: is `process` still called, does PPQ hold or reset, is tempo valid? | FL, Live | Idle behaviour, preview while stopped |
| 3 | Pattern mode: wrap point, value after wrap, block split at the wrap or not | FL | Sync in the user's everyday mode |
| 4 | Song-mode loop and Arrangement loop brace: block split at the wrap, `kCycleActive`, loop points | FL, Live | Seamless loops |
| 5 | Tempo automation: step size seen by the plugin, and whether PPQ advance matches the stepped tempo exactly | FL, Live | Drift control when following a tempo ramp |
| 6 | Block size distribution in play and in export. Any block above the announced maximum? | FL, Live | Buffer sizing and tests |
| 7 | Largest reported latency accepted: 1 s, 5 s, 10 s, 30 s. Is the position reported to the plugin the position of its input? Silence at start equal to the latency? | FL, Live | Whether any lookahead mode is usable at all |
| 8 | `kLatencyChanged` while playing: glitch length, does the host re-read, does it cycle activation? | FL, Live | Whether latency may ever change at run time |
| 9 | Smart disable: default state for a new third-party plugin, and whether `kInfiniteTail` or a Generator category protects the plugin | FL | Silent-start bugs |
| 10 | Audio into a generator-slot plugin via the 26.2 routing; sidechain chooser on a Live instrument | FL, Live | Effect-only, or effect plus instrument |
| 11 | When and how often `getState` is called: autosave, undo, duplicate, during playback | FL, Live | Cost of state, thread safety |
| 12 | File drag out of the plugin onto FL's Playlist and Live's Arrangement, and file drop in from FL's Browser and Live's browser and clips | FL, Live | The bounce workflow |
| 13 | Offline flag during export: FL with and without `Notify about rendering mode`; Live export and freeze | FL, Live | Quality switch and deterministic renders |
| 14 | FL's scripting API has `setPlaybackSpeed`, a transport speed multiplier. Does the tempo a plugin sees include it? | FL | A tempo follower would otherwise disagree with what the user hears |
| 15 | Live under tempo automation: does the sample position still jump in 12.x, and by how much does PPQ lag a mid-block tempo change? | Live | Confirms the PPQ-first follower design |

Live should be updated to 12.4.x before these runs, or the results will describe a two-year-old build.

---

## 11. Sources that may be stale

| Source | Age | Risk |
|---|---|---|
| KVR thread on variable buffer sizes | 2020 | Host behaviour may have changed. FL's design has not, per the 26.2 hint text |
| JUCE forum threads on FL block sizes | 2017 to 2019 | Same |
| Image-Line forum measurement of tick-aligned blocks | 2023, FL 21 | Forum posts mention mixer-engine rework since then. Re-measure |
| Steinberg forum test of `continousTimeSamples` in FL | 2024 | FL version not stated beyond "latest". Re-measure on 26.2 |
| JUCE forum reports of Live's sample position jumping at tempo changes | 2018 and 2023 (Live 9.6, 11.3.11) | Not re-checked on Live 12 |
| JUCE forum report that Live needs a transport restart to apply new latency | 2025, but on Live 11 | Not re-checked on Live 12 |
| JUCE forum log of FL's state call order | 2019, FL 20 | Old, but a matching FL 21 report exists |
| JUCE forum thread on Edison drags | 2021 to 2023 | May have changed with JUCE 9 or FL 2026 |
| KVR thread on PDC limits | 2019 | Anecdote only |
| Image-Line knowledge-base article on wrapper fixes | undated, old entries | The Smart disable entry matches the current manual |
| Serato "share a Sample project" article | about 2017 | Behaviour of current Serato Sample not re-checked |
| Wikipedia ARA table | edited 2026-12-07 | Secondary; Logic row carries a 2025 caveat |
| JUCE forum threads on validator failures | 2017, 2023 | Predate JUCE 9 and SDK 3.8 |
| FL online manual pages | live pages, no version stamp | Read today; assumed to describe 2026 |

---

## 12. Implications for the architecture (research lead's reading, not a decision)

1. **Sustained speed-up needs plugin-owned audio.** Hosts give no random access here and latency runs out in seconds to minutes. A loaded file or a captured pass is the only source that supports any speed for any length. This matches the user's hunch in A4 and bounds A3: a live capture buffer covers slow-down and replay, not speed-up.
2. **Treat latency as zero by default.** If a lookahead mode exists at all it should be an explicit choice with one fixed value, set before playback and never changed while playing (Live has been seen to need a transport restart before a new value takes effect), and sized with the table in 2.4.
3. **Follow the transport from PPQ, not from counted samples.** Expect backward jumps, pattern wraps and stops at any block. Keep the plugin's own running sample counter for continuity: JUCE hides `continousTimeSamples`, FL has been seen to deliver 0 in it, FL's `systemTime` wraps, and Live's sample position jumps at tempo changes. Detect real jumps on PPQ with a small tolerance.
4. **Smooth the tempo inside the plugin.** The host gives a staircase. Use each block's PPQ as ground truth to cancel drift.
5. **Be block-size agnostic down to one sample, and return early on empty blocks.** Do not ask users to enable FL's fixed-size option; it adds delay.
6. **Prefer an effect on an insert as the primary shape.** Audio input, transport and continuous processing are all on the well-trodden path in both hosts. An instrument flavour can share the code later if note triggering is wanted. Document "untick Allow smart disable" for FL regardless.
7. **State holds a file reference and small settings, not audio.** Keep captured audio as files beside the project, with a relocate path, as Melodyne and Auto-Tune do. Make `getState` valid at any moment, including straight after construction and during playback.
8. **Expose one automatable speed parameter.** Percent, cents, semitones and Hz are views of it in the editor (or read-only output parameters at most). Four linked automatable parameters would break Steinberg's own parameter rule, risk Live overwriting values, and trigger the `performEdit` bursts Ableton warns about.
9. **JUCE 9 is the lowest-risk framework for this brief**: it alone covers file decoding, file drag in and out, threading helpers and a headless host in one dependency, and it already contains FL and Live workarounds. Starter tier or AGPLv3 both fit a personal tool. The raw SDK or iPlug2 are viable if a lighter dependency matters more than those batteries. The Rust route is in flux.
10. **Plan three test layers.** Our own headless harness for scripted transport (loops, jumps, tempo ramps, FL-like block patterns); pluginval at level 5 or higher plus the Steinberg validator; and in-host checks using FL's command-line render and a HostChecker or logger run for the items in section 10.
11. **ARA is a later option for Live 13 only.** It does nothing for FL and nothing for Live 12.
12. **State the overlap with host features honestly in the design** (section 8), so the plugin's scope is set by what Re-Pitch and Resample cannot do.
