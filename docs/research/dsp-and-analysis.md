# Research notes: DSP, unit maths, key and tempo detection

Date: 2026-12-08. Phase: planning only. Nothing here is plugin code; the pseudo-code is formula-level.
Role: signal-processing research lead. Traces to asks A1-A7 are given per section and collected in section 7.

## How to read this

Evidence marks used throughout:

| Mark | Meaning |
|---|---|
| **[VERIFIED-N]** | Checked numerically today with a throwaway Python script (script named in brackets; all scripts are listed in Appendix A). |
| **[VERIFIED-S]** | Read today in a primary source (source id in brackets, list in section 9). |
| **[LIKELY]** | Consistent secondary sources or standard engineering knowledge, not directly confirmed today. |
| **[UNCERTAIN]** | Could not be confirmed. Needs a check at build time. |
| **[OLD]** | Source predates 2024. Theory does not go stale, benchmark numbers and product behaviour do. |

Notation:

- `r` = speed ratio the user thinks in. `r > 1` is faster and higher. `r = host BPM / source BPM` in sync mode.
- `rho` = read step = source samples advanced per output sample = `r * fs_src / fs_host`.
- `P` = host musical position in quarter notes (VST3 `projectTimeMusic`). `Bh` = host tempo, `Bs` = declared source tempo, both in quarter notes per minute.
- "taps" = source samples touched per output sample per channel.

## 0. Summary of findings

1. **True varispeed on a live insert stream cannot be sustained in either direction.** Reading at `r` from a stream that arrives at 1x changes the gap between write head and read head by `(1 - r)` seconds per second. Speed-up dies when the banked lead `D` is used up, after `D / (r - 1)` seconds (5 s banked at 140 -> 150 BPM lasts 70 s). Slow-down fails later, when the buffer is full. The user's hunch about "up" is right, and the fix is architectural: the plugin has to own the audio (load the file, or capture a pass and replay it). Then any ratio, seeking and even reverse are ordinary random-access reads. [VERIFIED-N units.py] (section 1.11)
2. **The read engine should be a position-addressed, variable-cutoff windowed-sinc reader** with 32 to 64 taps, a Kaiser window, a coefficient table of 256 to 512 points per zero crossing with linear interpolation, and a per-sample rate. Measured: 32 taps gives residuals at or below -92 dB for tones up to 20 kHz at 150/140, and it stays at its static error floor (about -100 dB) while the rate ramps, stops or passes through zero. [VERIFIED-N interp.py, interp2.py, dynamic.py]
3. **Polynomial interpolators alone are not good enough on full-band material.** Linear leaves a 5 kHz tone's image at -36 dB and a 10 kHz tone's at -24 dB; 4-point Hermite -49 / -29 dB; 6-point Lagrange -79 / -44 dB. These numbers do not improve at slow speeds. [VERIFIED-N]
4. **Anti-aliasing only starts to matter above about +9 % at 44.1 kHz and +17 % at 48 kHz.** Below that every alias lands above 20 kHz. Beyond it an un-scaled kernel aliases at full level, which is exactly what JUCE's built-in interpolators do. [VERIFIED-N; JUCE behaviour VERIFIED-S S5]
5. **The tempo-sync formula is exact varispeed and drift-free.** `S(P) = S0 + (P - P0) * 60 / Bs * fs_src` has derivative `(Bh/Bs) * (fs_src/fs_host)` per host sample for any tempo curve (checked to 1e-10). Recomputing from PPQ each block keeps the final error at zero; an open-loop accumulator is left 17 to 94 samples off after tempo automation (114 at worst along the way). [VERIFIED-N sync.py]
6. **Do not correct position per block ("deadbeat").** With FL-style variable block sizes it produced pitch wobble of 19 to 539 cents in simulation. Use feed-forward (tempo ratio) plus a slow, clamped position loop, and ramp the rate per sample. That held position within 0.4 samples on a slow tempo ramp and within 2.2 ms after an instant tempo step, with a rate that never jumps. [VERIFIED-N sync.py, sync2.py]
7. **A plain `double pos += rate` accumulator drifts**: 1.7 samples after 1 h and 804 samples after 24 h at 96 kHz. `float` is useless (8 samples wrong after one second). An `int64` index plus `double` fraction, or a position anchored to PPQ, does not drift. [VERIFIED-N phase.py]
8. **Unit maths is one number with several views.** Keep `log2(r)` (or cents) in a double as the single source of truth; percent, cents, semitones, BPM and all three kinds of Hz are conversions. Worked table in section 3.7. [VERIFIED-N units.py]
9. **Key after varispeed is arithmetic, not analysis.** Detect the source's key and its tuning offset once, then output key = source key shifted by `round(total/100)` semitones with a residual of `total - 100*round(total/100)` cents, where `total = source offset + 1200*log2(r)`. 140 -> 150 BPM turns A minor (8A) into Bb minor (3A) +19 cents. A circular-statistics tuning estimator recovered the offset within 1.1 cents on synthetic audio, and template key detection collapsed without that correction at 45-50 cents of detune. [VERIFIED-N key.py]
10. **From-paper key detection reaches roughly 56-64 % exact on EDM; rekordbox scored 72 % in the one published comparison (2015).** Let the user type the key and BPM they already have in rekordbox; treat auto-detection as a suggestion with a top-2 display. [VERIFIED-S S19, S18, S22]
11. **BPM detection's real problem is the octave (and 2/3, 4/3, 5/4) error**, even on clean synthetic drums. A user-chosen BPM range fixed every case in the test set, which matches what Traktor and rekordbox do. The exact-loop trick gives BPM to 0.0005 BPM when the loop length in beats is known. [VERIFIED-N tempo.py, tempo2.py]
12. **Both of the user's DAWs already have tempo-synced varispeed for clips**: FL Studio's sampler "Resample" mode with TIME locked to project tempo, and Ableton's Re-Pitch warp mode. The plugin's value is in what they lack: the unit readouts, key maths, manual source BPM, CDJ-style control, tape stop/start and identical behaviour in both hosts. [VERIFIED-S S11; LIKELY S12]

---

## 1. Varispeed resampling (A3, A4, A7)

### 1.1 The operation

Varispeed is resampling with a moving read position: `y[n] = x_c(p[n])`, where `x_c` is the band-limited continuous signal behind the stored samples and `p[n+1] = p[n] + rho[n]`. Every source frequency `f` comes out at `f * r`. There is no window, grain or phase vocoder anywhere, so there are no transient-smearing artefacts. The only quality questions are how well `x_c` is reconstructed between samples (imaging) and what happens to content pushed above the output Nyquist (aliasing).

### 1.2 Why speed-up needs a low-pass at Nyquist / rho, and when it actually matters

A source component at `f_src` leaves at `f_src * r`. If that exceeds `fs_host / 2` it folds to `fs_host - f_src * r`. To prevent it, the reconstruction kernel has to remove everything above `fs_host / (2 * r)` in source terms, that is, cut off at `0.5 / rho` cycles per source sample instead of 0.5. [VERIFIED-S S1: the ideal kernel becomes `min(1, Fs'/Fs) * sinc(min(Fs, Fs') * t)`.]

Where the aliases land decides whether this is audible. With the source at the host rate and content right up to Nyquist, the lowest alias is at `fs * (1 - r/2)`, so everything stays above 20 kHz while `r <= 2 * (1 - 20000 / fs)`. [VERIFIED-N interp.py]

| Host rate | Aliases stay above 20 kHz for all source content up to | If the source has nothing above 18 kHz | Nothing above 16 kHz |
|---|---|---|---|
| 44.1 kHz | r <= 1.093 (+9.3 %) | r <= 1.339 | r <= 1.506 |
| 48 kHz | r <= 1.167 (+16.7 %) | r <= 1.556 | r <= 1.750 |
| 96 kHz | r <= 1.583 (+58 %) | r <= 4.22 | r <= 4.75 |

Consequence: inside the CDJ +/-6 and +/-10 ranges at 48 kHz, an interpolator with no anti-aliasing at all produces no audible alias (at 44.1 kHz the limit is +9.3 %, so +10 % is marginal, and only if the source really has content at 21 to 22 kHz). From about +16 % up (WIDE range, octave jumps, sample-rate style ratios) it does, at full level. The experiment confirms both halves: a 32-tap kernel with a fixed cutoff shows no audible alias at +7 % and +16 % and a 0 dB alias at r = 1.5 and 2.0. [VERIFIED-N interp.py]

The opposite failure is **imaging**, and it applies at every ratio including slow-down. A kernel that does not suppress the spectral copies around multiples of `fs_src` lets them through at `(k * fs_src +/- f) * r`, and for most `r` those land in the audible band as inharmonic tones. At r = 140/150 the image of a 5 kHz tone lands at 7.9 kHz. Image rejection of a polynomial interpolator is a fixed property of its kernel, so it does not get better when you slow down: the measured residuals at r = 0.25, 0.1 and 0.01 equal those at r = 0.93. [VERIFIED-N interp2.py]

### 1.3 Interpolator families, measured

Continuous-time kernel responses for a 48 kHz source (multiply frequencies by 0.919 for 44.1 kHz). "Image leak" is the worst gain anywhere in the first image band of the stated content (around the source sample rate), so it is the level of the strongest unwanted tone relative to its parent. [VERIFIED-N interp2.py]

| Kernel (taps at rho <= 1) | -0.1 dB at | -1 dB at | Gain at 10 / 15 / 20 kHz (dB) | Image leak, content 0-10 kHz | Image leak, content 0-20 kHz |
|---|---|---|---|---|---|
| Linear (2) | 2.9 kHz | 8.9 kHz | -1.26 / -2.89 / -5.28 | -24.5 dB | -11.1 dB |
| Hermite, Catmull-Rom (4) | 7.7 kHz | 14.2 kHz | -0.28 / -1.22 / -3.33 | -29.4 dB | -10.3 dB |
| Lagrange 3rd order (4) | 7.3 kHz | 13.5 kHz | -0.34 / -1.46 / -3.94 | -34.8 dB | -12.1 dB |
| Lagrange 5th order (6) | 10.0 kHz | 15.6 kHz | -0.10 / -0.84 / -3.21 | -44.6 dB | -13.1 dB |
| Kaiser sinc, 60 dB (8) | 14.7 kHz | 18.5 kHz | 0.00 / -0.13 / -1.83 | -62.0 dB | -14.4 dB |
| Kaiser sinc, 80 dB (16) | 18.4 kHz | 20.7 kHz | 0.00 / 0.00 / -0.56 | -84.4 dB | -24.0 dB |
| Kaiser sinc, 90 dB (32) | 21.0 kHz | 22.3 kHz | 0.00 / 0.00 / 0.00 | -100.7 dB | -67.9 dB |
| Kaiser sinc, 100 dB (64) | 22.4 kHz | 23.1 kHz | flat | -116.7 dB | -104.2 dB |
| Kaiser sinc, 120 dB (128) | 23.1 kHz | 23.5 kHz | flat | -141.2 dB | -127.9 dB |
| Hann sinc, 200 taps (JUCE-like) | 23.7 kHz | 23.8 kHz | flat | -132.3 dB | -99.7 dB |

Single-tone tests at r = 150/140, 48 kHz. Cell = everything in the output below 20 kHz that is not the wanted tone, in dB relative to the tone. [VERIFIED-N interp.py]

| Reader | 1 kHz | 5 kHz | 10 kHz | 15 kHz | 18 kHz | 20 kHz |
|---|---|---|---|---|---|---|
| Linear | -64 | -36 | -24 | -16 | -13 | -11 |
| Hermite 4-point | -92 | -49 | -29 | -18 | -13 | -10 |
| Lagrange 4-point | -114 | -58 | -34 | -21 | -15 | -12 |
| Lagrange 6-point | -163 | -79 | -44 | -25 | -17 | -13 |
| 2x-oversampled store + Niemitalo optimal 6-point | -128 | -118 | -119 | -118 | -113 | -112 |
| Kaiser sinc 8 | -78 | -60 | -67 | -61 | -31 | -21 |
| Kaiser sinc 16 | -91 | -95 | -89 | -85 | -81 | -43 |
| Kaiser sinc 32 | -101 | -110 | -100 | -96 | -102 | -92 |
| Kaiser sinc 64 | -121 | -120 | -119 | -116 | -117 | -111 |
| Kaiser sinc 128 | -140 | -153 | -142 | -136 | -144 | -152 |

The slow-down case r = 140/150 gives the same picture (linear -64 / -36 / -24, sinc 32 between -96 and -104 across the band).

At r = 2.0, tones at 15, 18 and 20 kHz have to disappear. Measured alias level: every polynomial reader, 0 to -8 dB (they do nothing); sinc with scaled cutoff, 8 taps -21 / -61 / -65, 16 taps -43 / -82 / -100, 32 taps -93 / -114 / -101, 64 taps -110 / -128 / -118; a 32-tap sinc with a fixed cutoff and the JUCE-like kernel, 0.0 dB. [VERIFIED-N interp.py]

Niemitalo's 2001 comparison is still the reference for polynomial interpolators. It assumes the input is already oversampled and reports, at 2x oversampling: linear 19 dB, 4-point Hermite 23.5 dB, 4-point Lagrange 27.7 dB, 6-point Lagrange 35.2 dB, 4-point B-spline 38.2 dB, and his optimised designs 65.9 dB (4-point, 3rd order), 89.8 dB (6-point, 4th order) and 111.4 dB (6-point, 5th order); linear reaches 72 dB only at 32x. [VERIFIED-S S2] [OLD] My -112 to -119 dB measurement of the 6-point optimal design on ideal 2x data agrees with his 111.4 dB. Two cautions when using it: those designs droop in the passband (measured -1.2 dB at 10 kHz and -4.9 dB at 20 kHz for 48 kHz material) and the paper expects that to be pre-compensated in the oversampling filter, and they do not anti-alias.

Context from the user's own tools: FL Studio's sampler has historically offered linear, 6-point Hermite (the live default) and 64- to 512-point sinc for rendering [LIKELY, OLD, forum sources]; Mixxx has used hand-written linear interpolation for scratching and key-lock-off playback, and a 2025 GSoC project added a libsamplerate-based sinc option (its scratching change was not yet merged when the report was written). [VERIFIED-S S10]

### 1.4 The recommended reader: variable-cutoff windowed sinc

One prototype `g(u) = sinc(u) * w(u / Z)` serves every ratio:

```
fc    = min(1, 1 / rho)                    # optionally times a roll-off of 0.90-0.97
h(t)  = fc * g(fc * t)                     # t = tap index minus read position, |t| <= Z / fc
y[n]  = sum_k x[k] * h(k - p[n])           # then divide by sum_k h(k - p[n])
w(v)  = I0(beta * sqrt(1 - v^2)) / I0(beta)   (Kaiser);  beta = 0.1102 * (A_dB - 8.7) for A > 50
```

- `Z` is the number of zero crossings per side. Taps per output sample are `2 * Z * max(1, rho)`: a 32-tap design uses 32 taps up to unity, 36 at 150/140, 38 at +16 %, 48 at 1.5, 64 at 2.0 and 128 at 4.0. Cost grows only when speeding up. [VERIFIED-N interp.py] This is the same rule as J. O. Smith's resampler (work proportional to `(2*Nz + 1) * max(Fs, Fs')`) and as libsamplerate, whose sinc converter multiplies its table stride by the ratio when downsampling, widens the tap count by the inverse and rescales the output. [VERIFIED-S S1, S3]
- The `fc` gain factor keeps DC gain at 1; normalising the taps per output sample removes the last ripple.
- Taps enter and leave at zero crossings of the kernel, so changing `fc` every sample is continuous. Measured error with the cutoff changing per sample: -99.8 dB during a tempo ramp, -99.7 dB for 1.5 -> 0.25 in one second, -100.5 dB for tape stops, -100.1 dB for 6 Hz wow, -100.3 dB for a scratch through zero and into reverse, against -98.8 dB static. [VERIFIED-N dynamic.py]
- Coefficient table: store `g` at `L` points per zero crossing and interpolate linearly between entries. This is the polyphase form of the filter: `L` phases of one long prototype, with the phase chosen by the fractional read position. Measured for the 32-tap design with a 10 kHz tone: L = 32 gives -84 dB, 64 gives -95 dB, 128 reaches the kernel's own floor (-102 dB). Without interpolation even L = 4096 only reaches -80 dB. `float` coefficients are sufficient. Use L = 256 or 512; a 32-tap table is then 16 * 512 = 8k floats. [VERIFIED-N interp2.py] J. O. Smith's rule of thumb gives 512 for 16-bit accuracy. [VERIFIED-S S1]
- Guard zones: pad the stored buffer with `Z * rho_max` samples at both ends (zeros, or the wrapped audio for a looped source) so the inner loop has no edge branches.
- Latency: none when reading from memory, because the kernel simply reads ahead. A live ring buffer has to stay `Z * max(1, rho)` samples behind the write head (16 samples for a 32-tap design up to unity, 32 at rho = 2, 64 at rho = 4).
- Source and host sample rates differ: fold the factor into `rho` and convert in the same pass. No separate conversion stage, no double filtering.

Quality is set by the source rate and cost by the host rate. For a 96 kHz source, read the tables in 1.3 one octave down: 20 kHz content behaves like 10 kHz content at 48 kHz, so shorter kernels go further. For a 44.1 kHz source the top of the band is slightly worse than at 48 kHz (scale frequencies by 0.919).

Choice of length: 32 taps is transparent for any realistic programme material (worst case -68 dB only for full-scale content at 20 kHz). 64 taps buys a flat response to 22.4 kHz and -104 dB worst case for roughly twice the arithmetic. A quality switch (16 / 32 / 64) is cheap to offer.

### 1.5 The alternative: 2x-oversampled storage plus a short polynomial

Upsample the file by 2 once at load (offline, any quality), read with a 6-point optimised polynomial at twice the output rate, then decimate by 2 with a half-band filter. This gives about 110 dB, anti-aliasing up to rho = 2 for free, and a fixed cost of roughly two 47-operation evaluations plus the half-band per output sample. It doubles memory and needs a 4x store for ratios above 2. [LIKELY; the interpolator part is VERIFIED-N, the decimating pipeline was not simulated] It is a reasonable second choice. The variable-cutoff sinc is simpler, uses native-rate storage and has no upper ratio limit.

### 1.6 Libraries

Ratio convention warning: libsamplerate's `src_ratio` is output rate over input rate, the inverse of `rho`.

| Library | Licence | Ratio can vary while running | Random access / seek | Facts | Fit here |
|---|---|---|---|---|---|
| libsamplerate 0.2.2 | BSD-2-Clause since 0.1.9 (Sept 2016), not "since 0.2" [VERIFIED-S S3] | Yes, designed in: the ratio is interpolated linearly across each `src_process` call from the previous value; `src_set_ratio` forces a step [VERIFIED-S S3] | No. Stream with internal history; `src_reset` on a seek, two instances for a crossfade | Sinc converters: fastest 97 dB / 80 % bandwidth, medium 97 dB / 90 %, best 97 dB / 97 %. Tables: 128, 491 and 2381 entries per input sample with linear lookup; half-widths of about 19, 46 and 143 samples, so about 39, 91 and 286 taps per output sample. Cutoff scales when downsampling. Valid ratios 1/256 to 256. [VERIFIED-S S3] Last release 2021 [OLD but stable] | The only stock library that does varispeed properly. Good as a reference to A/B against and as a fallback engine. Awkward for seek, loop and reverse. |
| r8brain-free-src 7.x | MIT [VERIFIED-S S4] | No documented API; ratio is fixed per object [LIKELY] | No | 2x oversampling plus an interpolated sinc fractional-delay bank of 8-30 taps; stop band 49-218 dB, transition 0.5-45 % selectable; about 38 million samples per second per core for 24-bit 44.1 -> 96 kHz mono on a Ryzen 3700X, which its README equates to about 860 real-time streams per core [VERIFIED-S S4] | Best choice for one-off conversion at load (or building a 2x store). Not the varispeed reader. |
| JUCE `Interpolators` (master branch as fetched today) | JUCE licence (AGPLv3 or commercial) [LIKELY] | Yes, `speedRatio` per call (constant within a call) | No. Stateful stream; reset after discontinuities | `WindowedSinc`: Hann window, 100 zero crossings per side (200 taps), about 100 table points per crossing with linear lookup, 100 samples base latency. `Lagrange` (5 samples of state), `CatmullRom` (4), `Linear`, `ZeroOrderHold`. `speedRatio` only advances the position; the kernel never sees it, so **there is no anti-aliasing above 1x**. [VERIFIED-S S5; table layout partly inferred] | Fine for slow-down and for speed-up inside the alias-safe range of section 1.2. Wrong for WIDE. 200 taps is about six times the arithmetic of a 32-tap kernel. |
| SoX resampler (soxr 0.1.3) | LGPL-2.1-or-later [VERIFIED-S S6] | Yes via `SOXR_VR` and `soxr_set_io_ratio(ratio, slew_len)`; maximum ratio fixed at creation; its own example calls the mode experimental [LIKELY] | No | Fixed-ratio quality presets up to 28-bit. Last release 2018 [OLD] | Excellent fixed-ratio converter. Variable mode usable but LGPL, experimental and stream-only. |
| speexdsp resampler | BSD-3-Clause (Xiph) [LIKELY] | Only by re-setting integer or fractional rates; built for speech and VoIP, quality 0-10 [LIKELY] | No | Tuned for speed and perceptual quality, not for gliding ratios | No. |
| zita-resampler `VResampler` | GPL-3 [LIKELY] | Yes, within 0.95x to 16x of the configured ratio [LIKELY S8] | No | Real-time oriented | Licence rules it out unless the plugin is GPL. |
| rubato (Rust) | MIT [LIKELY] | Yes, asynchronous sinc or polynomial resamplers; allocation-free processing path [LIKELY S9] | No | Only relevant if the engine is written in Rust | Possible in a Rust build. |

Recommendation: write the reader of section 1.4 (about 150 lines of real code when the time comes), keep libsamplerate (BSD) as the golden reference in tests, and use r8brain (MIT) for any load-time conversion.

### 1.7 CPU per stereo voice

Multiply-adds per second are `taps * 2 * fs` (plus one table interpolation per tap, shared by both channels). [VERIFIED-N arithmetic]

| Taps | 44.1 kHz | 48 kHz | 96 kHz |
|---|---|---|---|
| 4 / 6 (polynomial) | 0.35 / 0.53 M | 0.38 / 0.58 M | 0.77 / 1.15 M |
| 16 | 1.4 M | 1.5 M | 3.1 M |
| 32 | 2.8 M | 3.1 M | 6.1 M |
| 64 | 5.6 M | 6.1 M | 12.3 M |
| 128 | 11.3 M | 12.3 M | 24.6 M |

Scale by `max(1, rho)` when speeding up. A desktop core executes in the order of 10^9 multiply-adds per second in scalar code and several times that with SIMD, so a 32-tap stereo voice at 48 kHz should cost a few tenths of a percent of one core and a 64-tap voice at 96 kHz around one percent. [LIKELY, operation-count estimate; not benchmarked in C++] Data points: an unoptimised NumPy version of the 32-tap table reader ran 25x faster than real time on this machine, which is a floor, not an estimate [VERIFIED-N interp2.py]; Mixxx measured libsamplerate at 10 microseconds per buffer for linear, 57 for its fastest sinc (about 39 taps) and 448 for its best (about 286 taps), buffer size and hardware not stated [VERIFIED-S S10]. The 7.9x ratio between those two matches the tap ratio. CPU is not a design constraint here; a crossfade needs two voices for a few milliseconds.

### 1.8 Time-varying ratios without zipper noise or clicks

Position is the integral of rate, so position never jumps when the rate changes. What is audible is the *shape* of the rate. Holding the rate for a whole block turns a smooth glide into a staircase, which frequency-modulates every partial at the block rate. For a rate step `dr` per block of `N` samples the peak phase deviation of a partial at `f0` is `2*pi*f0*dr*N / (8*fs)` radians (two thirds of that after removing the mean). [VERIFIED-N zipper.py, formula and simulation agree]

| Scenario, 48 kHz | Block | Step per block | Sidebands on a 1 kHz / 5 kHz partial |
|---|---|---|---|
| Tempo ramp 140 -> 150 BPM in 1 s | 64 | 0.16 cents | -89 / -75 dBc |
| same | 512 | 1.3 cents | -53 / -39 dBc |
| same | 2048 | 5.3 cents | -29 / -15 dBc |
| Tape stop in 0.5 s | 64 | 4.6 cents | -60 / -46 dBc |
| same | 512 | 37 cents | -24 / -10 dBc |
| same | 2048 | 142 cents | about 0 dBc, gross |

Ramping the rate linearly across each block (previous value to new value, one increment per sample) reproduced the per-sample reference exactly in all of these cases. [VERIFIED-N zipper.py] So:

- Update the rate target once per block, apply it as a per-sample linear ramp (or a short smoother of a few milliseconds).
- Never sample-and-hold the block-start value in a ramp: it also lags the position by 2 to 800 samples in the same tests.
- The kernel cutoff follows the per-sample rate (section 1.4).
- Tape stop: rate goes to zero over `T`. A linear ramp (constant deceleration) overruns the stop point by `r*T/2` seconds of source (268 ms for T = 0.5 s at 150/140), an exponential one by `r*tau`. Pitch falls as `1200*log2(1 - t/T)` cents: -1200 at half way, -3986 at 90 %, -7973 at 99 %. [VERIFIED-N tapestart.py]
- Near zero rate the output tends towards a held value. Fade the last few milliseconds (or scale gain with rate below about 5 % speed, as a velocity-sensitive pickup would) so the stop does not end on a DC step. [LIKELY]
- Reverse and scratching are free with a position-addressed reader (use `abs(rho)` for the cutoff). [VERIFIED-N dynamic.py]

### 1.9 Precision of the read position

| Representation | Behaviour | Evidence |
|---|---|---|
| `float` accumulator | 8 samples wrong after 1 s, 1384 after 10 s; position resolution 0.4 % of a sample after 1 s and gone entirely at 2^24 samples (349 s at 48 kHz). Never use. | [VERIFIED-N phase.py] |
| `double pos += rate` | Rounds the increment to the current exponent's grid, so the error is systematic: -0.012 samples after 15 min, +1.7 after 1 h, -24 after 4 h, +326 after 12 h, -804 after 24 h (96 kHz, r = 150/140). Resolution at 24 h is still 1.9e-6 samples, which is fine for interpolation (a 1e-6 sample position error is a -118 dB amplitude error on a full-scale 20 kHz tone at 96 kHz). | [VERIFIED-N phase.py] |
| `int64` index + `double` fraction in [0, 1) | Error below 1e-6 samples worst case over 24 h (zero in a 3-million-step exact test). | [VERIFIED-N phase.py] |
| Q32.32 fixed point | Increment quantised to 2^-32 gives 0.55 samples per 24 h at 96 kHz, and a 32-bit integer part wraps after 12.4 h at 96 kHz. An `int64` index with a 64-bit fraction has neither problem. | [VERIFIED-N phase.py] |
| Anchored: recompute from host PPQ | No accumulation. PPQ in a double resolves 1.2e-6 source samples after 24 h at 150 BPM. | [VERIFIED-N phase.py] |

Use anchoring for sync mode and an `int64` plus `double` fraction for the per-sample walk inside a block and for free-running mode.

### 1.10 Sane ratio range

- DJ practice: Technics SL-1200 +/-8 % [VERIFIED-S S15 thesis, OLD]; Pioneer and AlphaTheta players +/-6, +/-10, +/-16 and WIDE (+/-100 %; -100 % is a dead stop). [LIKELY S13]
- For tempo matching, 0.5 to 2.0 covers every case, because beyond that you would declare the source at half or double tempo instead.
- Engine range to plan for: 0 (stopped) to 4 (two octaves up), plus the same in reverse if scratching is wanted. Cap the kernel stretch at rho = 4 (four times the taps) and let anything faster alias, or refuse it.
- UI ranges: +/-6, +/-10, +/-16, +/-50, WIDE as fader ranges; +/-12 or +/-24 semitones for the pitch view.

### 1.11 What is and is not possible in real time (answer to A4)

Model: input arrives at one second per second. Let the newest input available be `w(t)` and the source time being played be `x(t)` with `dx/dt = r`. The gap `g = w - x` must stay within `0 <= g <= C` (causality, buffer capacity `C`).

- `r > 1`: the gap shrinks at `r - 1`. Starting with `D` seconds banked, the audio runs out after `D / (r - 1)`.
- `r < 1`: the gap grows at `1 - r`. The buffer overflows after `(C - g0) / (1 - r)`.

| Banked lead D | 150/140 (+7.1 %) | +6 % | +16 % | 1.5x | 2x |
|---|---|---|---|---|---|
| 1 s | 14 s | 16.7 s | 6.3 s | 2 s | 1 s |
| 5 s | 70 s | 83 s | 31 s | 10 s | 5 s |
| 10 s | 140 s | 167 s | 63 s | 20 s | 10 s |
| 30 s | 420 s | 500 s | 188 s | 60 s | 30 s |

[VERIFIED-N units.py] Slow-down at 140/150 fills a 10 s buffer in 150 s.

Reporting latency to the host does not change the arithmetic: the host then delivers input `D` seconds early, which is the same banked lead. Speeding up a whole 3.5-minute track by 7 % would need 15 s of look-ahead, an octave up would need the whole track. Offline rendering does not help an insert either. ARA would (random access to the clip), but the scan of this machine found no ARA host support in FL Studio 2026 or Live 12.

So the user's capture-buffer idea (A3) works for bounded gestures only: tape stop, a half-speed bar, a short pre-buffered speed-up, each ending in a jump back to live with a crossfade. For the main use case the audio has to be in the plugin's memory before it is needed:

1. **Load the file** (sampler or "deck" model). State is a path plus settings. Works for rendering.
2. **Capture a pass, then replay.** Record the host-fed input into memory indexed by host position while passing it through at 1x, then play from the capture at any ratio. Useful for material that only exists as host audio. The capture has to exist again before an export, so it either lives in the plugin state (large) or is re-captured.
3. **Windowed live mode** for slow-down only: each musical window of `W` beats plays the first `r*W` beats of its input and drops the rest, with a crossfade at the window boundary. This is how half-speed effects behave and it keeps the plugin a plain insert.

---

## 2. Tempo-synced mapping (A1, A2)

### 2.1 The mapping and why it is exact

Declare: the source has tempo `Bs`, and its reference beat (source sample `S0`) sits at host position `P0`.

```
t_src(P) = (P - P0) * 60 / Bs                         seconds of source
S(P)     = S0 + (P - P0) * 60 / Bs * fs_src           source samples
```

The host advances `dP/dt = Bh(t) / 60`, so `dS/dn = (Bh(t) / Bs) * (fs_src / fs_host)` source samples per host sample, at every instant, whatever `Bh(t)` does. The instantaneous ratio is `Bh / Bs` and the sample-rate factor falls out of the same formula. Numerical check against closed-form tempo maps (constant, linear ramp, sinusoidal): maximum relative difference between the finite-difference derivative and the formula 1.7e-11 to 6e-10. [VERIFIED-N sync.py]

Because `S` depends on `P` only, a seek, a loop wrap or a tempo change can never leave a permanent error. That is the whole case for anchoring to PPQ instead of integrating tempo.

### 2.2 Per-block strategies, simulated

Five minutes at 48 kHz host, 44.1 kHz source, `Bs` = 140. "smp-acc" means the host changes tempo sample-accurately but only reports the block-start value. Position errors in source samples. The loop in the last column uses a 0.05 s time constant and a 0.1 % clamp with the rate held per block; section 2.3 refines it. [VERIFIED-N sync.py]

| Host tempo | Blocks | Open-loop accumulate | Jump to S(P) each block | Deadbeat (land on predicted block end) | Feed-forward + slow loop |
|---|---|---|---|---|---|
| Constant 150 | any | 0 | 0 | 0 | 0 |
| Ramp 140 -> 150 in 8 s, smp-acc | 512 | **16.8, permanent** | 0.022, with a 0.022-sample jump every block | 0.022, rate off by 0.06 c | 0.105, rate off by 0.08 c |
| same | 16..2048 random | **45.5, permanent** | 0.36, jumps | 0.36, but rate off by **18.8 c** | 0.41, rate off by 0.30 c |
| Ramp, host holds tempo per block | any | 0 | 0 | 0 | 0 |
| Sine 145 +/-5 BPM at 0.5 Hz, smp-acc | 512 | 8.4 | 0.28, jumps | 0.28 | 1.3 |
| same | 16..2048 random | **113.6** (93.7 left at the end) | 4.5, jumps | 4.5, rate off by **539 c** | 19.5, rate off by 3.8 c |

Readings:

- Under constant tempo everything is exact. All differences come from tempo automation that the plugin sees only at block starts.
- Open-loop integration accumulates a permanent error. Anything anchored to PPQ ends at zero.
- Jumping to `S(P)` every block is accurate but puts a small discontinuity at every block edge during automation.
- Deadbeat correction divides the error by the block length. A 16-sample block after a long one turned 0.36 samples into 19 cents and 4.5 samples into 539 cents. FL Studio is known to hand plugins variable, sometimes very small blocks unless its fixed-size-buffer option is on. [LIKELY S33] Do not use per-block deadbeat.

### 2.3 Recommended control law

```
per block of N samples:
  rate_nom  = (Bh / Bs) * (fs_src / fs_host)             # feed-forward, from host tempo
  e         = S(P_start) - pos                           # position error in source samples
  if |e| > jump_threshold:  relocate (section 2.4)
  corr      = clamp(e / (tau * fs_host), +/- c_max * rate_nom)
  target    = rate_nom + corr
  ramp the applied rate linearly from the previous block's final rate to target, one step per sample
```

With `tau` = 0.1 s, `c_max` = 0.05 % (0.87 cents) and the per-sample ramp, over 60 s: [VERIFIED-N sync2.py]

| Host tempo | Blocks | Max position error | Largest rate change |
|---|---|---|---|
| Constant | any | 0 | 0 |
| Ramp 140 -> 150 in 8 s | 512 / random | 0.42 / 1.55 samples (0.01 / 0.04 ms) | 0.0004 / 0.02 cents per sample |
| Ramp in 1 s | 512 / random | 11.8 / 61 samples (0.27 / 1.4 ms) | 0.003 / 0.15 cents per sample |
| Instant step 140 -> 150 | 512 / random | 33 / 96 samples (0.76 / 2.2 ms), then pulled back | glide over one block, no jump |
| Sine +/-5 BPM at 0.5 Hz | 512 / random | 15 / 58 samples (0.35 / 1.3 ms) | 0.004 / 0.42 cents per sample |

Worst-case errors of one or two milliseconds, decaying within seconds, are far below anything audible as a flam, and the rate is always continuous. The loop constants are tunable; the clamp bounds the pitch deviation the loop can ever add.

Robustness to a host that reports imperfect PPQ (constant 150 BPM, 512 blocks): [VERIFIED-N sync.py]

| Reported PPQ | Deadbeat: rate wobble | Loop, tau 1 s, clamp 0.02 %: rate wobble | Position error |
|---|---|---|---|
| Exact | 0 | 0 | 0 |
| Jitter +/-1e-6 quarter notes | 0.13 c | 0.0007 c | 0.002 samples |
| Jitter +/-1e-4 quarter notes | 12.8 c | 0.07 c | 0.23 samples |
| Quantised to 1/960 quarter note | 41 c | 0.35 c | 8.9 samples |
| Quantised to 1/96 quarter note | 427 c | 0.35 c | 95 samples |

Whether FL Studio 2026 and Live 12 report exact PPQ per block, and whether they automate tempo per block or per sample, is not known from sources. [UNCERTAIN] A logging test plugin answers it in minutes: record `P_start`, `N` and tempo per block and look at `P_start[k+1] - (P_start[k] + N*Bh/(60*fs))`. The loop above is safe either way.

### 2.4 Discontinuities: seeks, loop wraps, relocation

Detection: `|e|` beyond a threshold that no legitimate automation reaches. From the tables, 10 ms of source (441 to 480 samples) leaves a wide margin. Also treat "transport just started" as a relocation and a change of `Bs`, `P0` or `S0` as one unless the mode says otherwise (section 2.8).

The plugin learns of a jump in the block where it has already happened, so there is no look-ahead for a centred crossfade unless the host announces the loop (VST3 exposes cycle start and end; whether the two DAWs fill them in is for the host research [UNCERTAIN]). The practical scheme is two voices:

- The old voice keeps reading past the jump point at its current rate and fades out over 5 to 10 ms. The audio is in memory, so "past the loop end" exists.
- The new voice starts at `S(P_start)` at once.

Fade laws: [VERIFIED-N sync.py]

| Law | Correlated material (same audio either side) | Uncorrelated material |
|---|---|---|
| Linear | flat | dips 3.0 dB at the middle |
| Equal power (sin/cos) | bumps +3.0 dB at the middle | flat |

Loop wraps and seeks are almost always uncorrelated, so equal power is the default.

The fade-in is the delicate part, because a loop usually starts on a kick. A raised-cosine fade-in attenuates the first millisecond by 6 dB when it is 2 ms long, 20 dB at 5 ms, 32 dB at 10 ms and 44 dB at 20 ms. [VERIFIED-N sync.py] So: fade the new voice in over at most 1 to 2 ms (or not at all when it starts on a transient or a zero crossing), and put the length into the old voice's fade-out. FL Studio's own audio-clip declick modes follow the same logic and are vocabulary the user already has: "Out only" (no fade-in, 10 ms S-shaped fade-out), "Transient" (only the first few samples ramped, 10 or 20 ms out), "Generic" (20 ms in and out), "Smooth" (100 ms), "Crossfade" (200 ms). [VERIFIED-S S11] Offering "Transient", "Generic" and "Smooth" as the plugin's declick options would feel native.

### 2.5 Transport start and stop

Hosts normally keep calling the plugin while stopped, with the position frozen. [LIKELY] That lets a tape stop ring out after the transport stops; it consumes `r*T/2` seconds beyond the stop point for a linear ramp, which is in memory.

A spin-up covers less ground than the grid during the ramp, so a head that starts on the grid ends late by the deficit `D_ramp = integral of (r - rate(t)) dt`: `r*T/2` for a linear or smoothstep ramp, `2*r*T/3` for a quadratic one. Three honest options: [VERIFIED-N tapestart.py]

| Start style | What happens | Numbers at 150/140 |
|---|---|---|
| Hard | Start on the grid at full speed, 1-2 ms declick | exact from the first sample |
| Tape start, land in sync | Start the head *ahead* by the deficit; it is on the grid exactly when the ramp ends | T = 0.1 s: start 53.6 ms ahead; T = 0.5 s: 268 ms; T = 1 s: 536 ms |
| Tape start, catch up | Start on the grid, then overspeed by `x` until the deficit is repaid, `deficit / (r*x)` seconds | T = 0.1 s: +2 % (34 c sharp) for 2.5 s, or +6 % (101 c) for 0.83 s |

"Land in sync" is the musical one: the spin-up plays material slightly ahead, slowed down, and nothing afterwards is off. The same formula re-syncs after a tape-stop effect released mid-song.

### 2.6 Time signatures

PPQ counts quarter notes regardless of metre, and tempo is quarter notes per minute, so the mapping does not care about the time signature. [VERIFIED-S S14 for the position unit; LIKELY for tempo always meaning quarter notes per minute in both hosts] Bars only matter for conveniences such as "place the source's beat 1 on bar N": bar length is `numerator * 4 / denominator` quarter notes (4/4 = 4, 3/4 = 3, 6/8 = 3, 7/8 = 3.5, 12/8 = 6). A source counted in dotted quarters has to be declared in quarter notes: 6/8 at dotted-quarter = 100 is `Bs` = 150. [VERIFIED-N sync.py]

### 2.7 How accurate the declared source BPM has to be

The mapping pins the source's *nominal* grid to the host. If `Bs` is wrong by `dB`, the audible beats slide against the host by `t * dB / Bs` seconds after `t` seconds of source. [VERIFIED-N units.py]

| Error | Drift per minute | After 5 minutes |
|---|---|---|
| 0.1 BPM at 140 | 43 ms | 214 ms |
| 0.01 BPM at 140 | 4.3 ms | 21 ms |
| 0.001 BPM at 140 | 0.43 ms | 2.1 ms |

Staying inside 10 ms over a five-minute track needs `Bs` to within 0.0047 BPM. So: three decimals in the BPM field, and a two-anchor option (first beat and a later beat with the number of beats between them) that computes `Bs` exactly. Sources with a wandering tempo cannot be locked by varispeed alone; that is warp-marker territory and outside this tool's premise.

### 2.8 Two modes that should not be confused

- **Grid-locked**: position is `S(P)`. Host tempo changes glide naturally. Changing `Bs` or the anchor moves the target, so it is a relocation, unless the control re-anchors (solve for a new `P0` that keeps the current source position) and only the rate changes.
- **Free-running**: position is the integral of the rate, like tape. Turning the speed control never jumps the audio. This is the mode for the manual percent, cents, semitone and Hz controls when no beat relationship is wanted, and for hosts that provide no tempo (A2).

---

## 3. Unit maths (A5)

### 3.1 Conversions

Everything is a view of one ratio `r > 0`. [VERIFIED-N units.py: round trips over 10,676 ratios from 0.05 to 4 are exact to 9e-16]

| Unit | From ratio | To ratio |
|---|---|---|
| Percent | `p = (r - 1) * 100` | `r = 1 + p/100` |
| Cents | `c = 1200 * log2(r)` | `r = 2^(c/1200)` |
| Semitones | `s = 12 * log2(r)` | `r = 2^(s/12)` |
| BPM | `B_out = r * B_src` | `r = B_target / B_src` |
| Length | `len_out = len_src / r` | `r = len_src / len_out` |
| Hz (a), reference retune | `f_ref_out = f_ref * r` | `r = f_new / f_old` |
| Hz (b), move a frequency | `f2 = f1 * r` | `r = f2 / f1` |
| Hz (c), sample-rate style | `fs_play = r * fs_native` | `r = fs_play / fs_native` |
| Turntable speed | | `r = rpm_play / rpm_cut` |

Useful constants: 1 % near unity is 17.3 cents; 1 cent is 0.0578 %; +1 semitone is +5.9463 %; -1 semitone is -5.6126 %.

### 3.2 The meanings of "Hz"

- **(a) Reference retune.** "A4 = 440 to 432": `r = 432/440 = 0.981818`, -31.77 cents, -1.818 %. The inverse, 432 to 440, is +1.852 %, not +1.818 %. 440 to 444 is +15.67 cents. The reference can be the detected one: a source measured at A4 = 437.2 Hz is brought to concert pitch with `r = 440 / 437.2`.
- **(b) Move a known or detected frequency.** `r = f2 / f1`. Example: a bass note at 98.00 Hz to 103.83 Hz is +100 cents. Needs `f1` typed or detected.
- **(c) Sample-rate style, as in samplers and trackers.** Play 44.1 kHz material as if it were 48 kHz: `r = 48000/44100 = 160/147 = 1.088435`, +146.71 cents. "Play at N Hz" for a file with native rate `fs` is `r = N / fs`.
- **Not varispeed:** a fixed offset in Hz (a frequency shifter). 440 + 8 and 880 + 8 are different ratios. Worth one line in the manual so nobody expects it.

A fourth display that falls out for free: the tuning reference the result corresponds to, `440 * 2^(residual cents / 1200)` (section 4.4).

### 3.3 CDJ ranges in cents

[VERIFIED-N units.py; the ranges themselves LIKELY S13]

| Range | Top | Bottom | Fader resolution on Pioneer players |
|---|---|---|---|
| +/-6 % | +100.9 c (+1.009 st) | -107.1 c (-1.071 st) | 0.02 % = 0.35 c |
| +/-8 % (SL-1200) | +133.2 c | -144.4 c | |
| +/-10 % | +165.0 c | -182.4 c | 0.05 % = 0.87 c |
| +/-16 % | +257.0 c (+2.57 st) | -301.9 c (-3.02 st) | 0.05 % |
| WIDE, +/-100 % | +1200 c | stop | 0.5 % = 8.6 c |

Two things a DJ will recognise: +6 % is one semitone up to within a cent, and -16 % is a minor third down to within two cents.

### 3.4 Snapping to semitones

`r = 2^(n/12)` with `n = round(12 * log2(r))`. The tempo that results is `Bs * 2^(n/12)`, which generally is not the project tempo: [VERIFIED-N units.py]

| Wanted | Exact | Snaps to | Resulting BPM | Off the target by |
|---|---|---|---|---|
| 140 -> 150 | +1.194 st | +1 st | 148.325 | -1.675 BPM (-1.12 %) |
| 128 -> 124 | -0.550 st | -1 st | 120.816 | -3.184 BPM |
| 174 -> 170 | -0.403 st | 0 st | 174.000 | +4.000 BPM |
| 120 -> 128 | +1.117 st | +1 st | 127.136 | -0.864 BPM |
| 140 -> 174 | +3.764 st | +4 st | 176.389 | +2.389 BPM |

Semitone ladder from 140 BPM: 117.725, 124.726, 132.142, 140, 148.325, 157.145, 166.489. Snap is therefore a choice between "in tune with the project" and "in time with the project". In sync mode the snapped ratio would fight the grid, so snap belongs to free-running mode, or it should come with the hint "set the project to 148.33 BPM".

### 3.5 Why percent is asymmetric

Ratios multiply; percentages are offsets from 1. +10 % then -10 % is `1.10 * 0.90 = 0.99`, which is -1 % or -17.4 cents. The inverse of +10 % is -9.0909 %, the inverse of -10 % is +11.111 %. +6 % twice is +12.36 %. Cents and semitones add and invert exactly. A fader that is symmetric in percent is asymmetric in pitch (the +/-16 % row above). Both behaviours are legitimate: percent is linear in tempo, which is what a pitch fader is for; cents are linear in pitch. The parameter that the host automates should be the pitch-linear one (semitones or cents) so automation curves are symmetric, with percent and BPM as displays and text-entry units.

### 3.6 Display precision that does not mislead

What a rounding error costs if the engine were driven by the rounded number: [VERIFIED-N units.py]

| Rounding | Relative error | Drift |
|---|---|---|
| 0.01 % | 1e-4 | 6 ms per minute, 0.84 beats per hour at 140 |
| 0.001 % | 1e-5 | 0.6 ms per minute |
| 1 cent or 0.01 semitone | 5.8e-4 | 35 ms per minute |
| 0.1 cent | 5.8e-5 | 3.5 ms per minute |
| 0.01 BPM at 140 | 7.1e-5 | 4.3 ms per minute |

Rules:

1. The engine never reads a displayed value. It holds a double; what the user typed is stored in the unit they typed it in and converted once.
2. In sync mode the ratio is defined by two BPM values. Show those as primary ("140.000 -> 150.000") and the rest as derived.
3. Suggested display: ratio 6 decimals, percent 2 (3 on entry), cents 0.1 (0.01 on entry), semitones 3 decimals, BPM 2 (3 on entry), reference Hz 0.1.
4. Mark derived, rounded values as approximate, and never show a bare "+1 st" for +1.19 st; show "+1.19 st" or "+1 st +19 c".
5. Host automation of a normalised parameter has ample resolution in a double. If a host quantises automation coarsely the pitch view suffers first: 24 semitones over 127 steps is 19 cents per step. [UNCERTAIN how FL Studio quantises plugin automation] Tempo-derived ratios should always come from the host tempo, never from an automated ratio parameter.

### 3.7 Worked examples

[VERIFIED-N units.py] "Reads as" is the nearest equal-tempered transposition plus the residual, and the tuning reference that residual corresponds to.

| Case | Ratio r | Percent | Cents | Semitones | Length x | 440 Hz becomes | Reads as |
|---|---|---|---|---|---|---|---|
| 140 -> 150 BPM | 1.071429 | +7.1429 | +119.44 | +1.1944 | 0.93333 | 471.43 Hz | +1 st, +19.4 c (A4 = 445.0) |
| 128 -> 124 BPM | 0.968750 | -3.1250 | -54.96 | -0.5496 | 1.03226 | 426.25 Hz | -1 st, +45.0 c (A4 = 451.6); a quarter-tone, see 4.4 |
| 174 -> 170 BPM | 0.977011 | -2.2989 | -40.26 | -0.4026 | 1.02353 | 429.89 Hz | 0 st, -40.3 c (A4 = 429.9) |
| +1 semitone | 1.059463 | +5.9463 | +100.00 | +1.0000 | 0.94387 | 466.16 Hz | +1 st exactly; 140 BPM becomes 148.33 |
| 440 -> 432 Hz | 0.981818 | -1.8182 | -31.77 | -0.3177 | 1.01852 | 432.00 Hz | 0 st, -31.8 c; 140 BPM becomes 137.45 |
| 44.1 k -> 48 k | 1.088435 | +8.8435 | +146.71 | +1.4671 | 0.91875 | 478.91 Hz | +1 st, +46.7 c (A4 = 452.0); 140 BPM becomes 152.38 |
| 33 1/3 -> 45 rpm | 1.350000 | +35.000 | +519.55 | +5.1955 | 0.74074 | 594.00 Hz | +5 st, +19.6 c |
| Octave up / down | 2 / 0.5 | +100 / -50 | +/-1200 | +/-12 | 0.5 / 2 | 880 / 220 Hz | |

---

## 4. Key detection and tuning (A6)

### 4.1 The classical pipeline

1. Mix to mono, optionally downsample (libKeyFinder decimates by 10 to 4410 Hz). [VERIFIED-S S15]
2. Short-time spectrum with a long window (libKeyFinder: 16384-point FFT, hop 4096, Blackman window, at the decimated rate; Essentia-style: 4096 to 8192 at 44.1 kHz). [VERIFIED-S S15]
3. Map energy to pitch classes: a constant-Q style kernel per semitone (libKeyFinder: 72 bands, six octaves, C1 32.7 Hz to B6 1975.5 Hz, with per-octave weights), or spectral peaks spread into bins with a cosine-squared weight (HPCP: reference frequency parameter, default 440 Hz; 40 to 5000 Hz; 12, 24 or 36 bins). [VERIFIED-S S15, S16]
4. Average over time into one 12-bin chroma vector.
5. Correlate with 24 rotated key profiles (Pearson correlation in Essentia; cosine similarity is an option in KeyFinder) and take the best. The margin to the runner-up is a usable confidence. [VERIFIED-S S16]

### 4.2 Key profiles

Major then minor, tonic first. Values rounded; the papers and the cited files have full precision. [VERIFIED-S S16 for all rows except the last, S15 for the last]

| Profile | Major | Minor | Notes |
|---|---|---|---|
| Krumhansl-Kessler | 6.35 2.23 3.48 2.33 4.38 4.09 2.52 5.19 2.39 3.66 2.29 2.88 | 6.33 2.68 3.52 5.38 2.60 3.53 2.54 4.75 3.98 2.69 3.34 3.17 | Probe-tone ratings; general purpose |
| Temperley (1999) | 5.0 2.0 3.5 2.0 4.5 4.0 2.0 4.5 2.0 3.5 1.5 4.0 | 5.0 2.0 3.5 4.5 2.0 4.0 2.0 4.5 3.5 2.0 1.5 4.0 | Corpus-tuned for euroclassical |
| Sha'ath, as in Essentia | 6.6 2.0 3.5 2.3 4.6 4.0 2.5 5.2 2.4 3.7 2.3 3.4 | 6.5 2.7 3.5 5.4 2.6 3.5 2.5 5.2 4.0 2.7 4.3 3.2 | Krumhansl adjusted by hand for dance music |
| EDMA (Faraldo 2016) | 1.00 0.29 0.50 0.40 0.60 0.56 0.32 0.80 0.31 0.45 0.42 0.39 | 1.00 0.31 0.44 0.58 0.33 0.49 0.29 0.78 0.43 0.29 0.53 0.32 | Learned from an EDM corpus |
| bgate (Faraldo 2017) | 1.00 0 0.42 0 0.53 0.37 0 0.77 0 0.38 0.21 0.30 | 1.00 0 0.36 0.39 0 0.38 0 0.74 0.27 0 0.42 0.23 | Essentia's default; median EDM profile with the four weakest degrees zeroed |
| libKeyFinder (current constants) | 7.24 3.50 3.58 2.85 5.82 4.56 2.45 6.99 3.39 4.56 4.07 4.46 | 7.00 3.14 4.36 5.40 3.67 4.09 3.91 6.20 3.63 2.87 5.35 3.83 | Used with octave weights 0.40 0.56 0.52 0.61 0.60 0.49 |

EDM is mostly minor (84.8 % of the GiantSteps key set [VERIFIED-S S19]), which is why EDM-tuned profiles, and Essentia's "edmm" variant that effectively never answers major, do well there and badly on pop.

### 4.3 Tuning-offset estimation

Needed for two reasons: sources that are not at A440 (old records, samples that were already varisped, deliberate 432 tunings) smear across chroma bins, and the plugin has to state its result as key plus or minus cents.

Circular-statistics estimator (Dressler and Streich 2007): [VERIFIED-S S23] [OLD]

```
for each spectral peak i with frequency f_i and magnitude a_i:
    c_i   = 1200 * log2(f_i / 440)
    phi_i = 2*pi * c_i / 100                      # one semitone is one turn
z      = sum(a_i * exp(j*phi_i)) / sum(a_i)
offset = 100 / (2*pi) * arg(z)                    # cents, in [-50, +50)
f_ref  = 440 * 2^(offset/1200)
|z|    = confidence, 0..1
streaming form: z <- (1-alpha)*z + alpha*a_i*exp(j*phi_i),  alpha = 1 - 0.5^(dt / T_half),
                normalised by the same recursion applied to a_i alone
```

No histogram, no quantisation, a built-in confidence, and a streaming form with a half-life (they use 0.5 s for fast and 2 s for stable tracking). Alternatives: a histogram of peak deviations at 1-cent resolution (Essentia `TuningFrequency`, librosa `estimate_tuning`), or analysing with three bins per semitone and interpolating the peak (Harte; implemented and then switched off in KeyFinder). [VERIFIED-S S16, S15]

Test on synthetic material (A-minor progression with bass, chords, arpeggio, kick and hats; peaks from an 8192-point Hann STFT with parabolic interpolation, 55 to 2000 Hz): [VERIFIED-N key.py]

| Case | True offset | Estimate | Confidence (resultant length) |
|---|---|---|---|
| A4 = 440, unity | 0.00 c | -0.74 c | 0.77 |
| A4 = 432 | -31.77 c | -32.65 c | 0.77 |
| A4 = 444 | +15.67 c | +14.57 c | 0.77 |
| Varispeed 140 -> 150 | +19.44 c | +18.68 c | 0.75 |
| Varispeed 128 -> 124 | +45.04 c | +44.03 c | 0.77 |
| Varispeed 174 -> 170 | -40.26 c | -41.13 c | 0.78 |
| Varispeed +6 % | +0.88 c | -0.20 c | 0.76 |
| Varispeed -8 % | -44.35 c | -44.98 c | 0.78 |
| Varispeed +50 c | +/-50 (ambiguous) | +49.35 c | 0.76 |

Errors are within 1.1 cents with a consistent bias of about -0.9 c. That is synthetic audio. On real recordings the original paper reports confident, consistent results for synthetic and stable-pitched material and unreliable ones when a singing voice dominates: on its pop and opera examples the confidence is 0.13 to 0.31 and its three variants disagree with each other by 10 to 30 cents. It gives no ground truth. [VERIFIED-S S23] Real-music accuracy of this estimator inside this plugin is [UNCERTAIN] until tested on the user's library.

Does it matter for the key decision? Same synthetic track, three profile sets, chroma built with and without the estimated reference: [VERIFIED-N key.py]

| Detune | Without tuning correction | With correction |
|---|---|---|
| 0 c, and +0.9 c (+6 %) | correct, normal margins | identical |
| +19 c (140 -> 150) | Krumhansl flips to the parallel major by a margin of 0.001; others correct with reduced margins | all correct |
| +45 c (128 -> 124) | Sha'ath picks the wrong mode; Temperley's runner-up is a different key (E major) at margin 0.009; correlations fall from about 0.85 to 0.5-0.67 | all correct, correlations back to 0.82-0.85 |
| 50 c | all profiles commit to the upper neighbour with weak correlation (0.53-0.57) | consistent answer with the cents attached |

For the record, Sha'ath found that neither tuning method improved KeyFinder on his dance-music set (Harte's reduced accuracy there and helped on the Beatles), so libKeyFinder ships with tuning compensation off. [VERIFIED-S S15] [OLD] That is consistent: club tracks are nearly all at 440, so correction only pays when the offset is real. Apply it when the estimate is confident and larger than about 10 to 15 cents.

### 4.4 The readout: key plus or minus cents

Analyse the **source** once at its native speed. Let its key be `K0` and its tuning offset `d0` cents. For any ratio:

```
total  = d0 + 1200 * log2(r)
n      = round(total / 100)                # semitone transposition
resid  = total - 100 * n                   # in [-50, +50)
key    = K0 transposed by n semitones, same mode
A4_eq  = 440 * 2^(resid / 1200)
Camelot number: + 7 * n (mod 12), letter unchanged
```

No analysis of the output is needed, the display updates instantly while the user moves a control, and it is exact given `K0` and `d0`. [VERIFIED-N key.py, including the Camelot rule for all 24 keys]

Starting from A minor (8A) at A440:

| Change | Cents | Readout |
|---|---|---|
| 140 -> 150 BPM | +119.4 | Bb minor (3A) +19 c, A4 = 445.0 |
| 128 -> 124 BPM | -55.0 | Ab minor (1A) +45 c, A4 = 451.6 |
| 174 -> 170 BPM | -40.3 | A minor (8A) -40 c, A4 = 429.9 |
| +6 % | +100.9 | Bb minor (3A) +1 c |
| -6 % | -107.1 | Ab minor (1A) -7 c |
| +16 % | +257.0 | C minor (5A) -43 c |
| -16 % | -301.9 | F# minor (11A) -2 c |
| 440 -> 432 | -31.8 | A minor (8A) -32 c, A4 = 432.0 |
| 44.1 k -> 48 k | +146.7 | Bb minor (3A) +47 c |

Display rule for the gap between keys: when `|resid|` exceeds about 35 cents, show both neighbours ("between Ab minor and A minor, 45 c above Ab") instead of pretending the track is in one of them. A related feature that costs nothing: show the ratio that would land exactly on the nearest key (`r_snap = 2^((100*n - d0)/1200)`) and the BPM it implies.

### 4.5 Accuracy on electronic music

MIREX weighted score: 1.0 for the exact key, 0.5 for a fifth, 0.3 for the relative, 0.2 for the parallel key; implementations differ on whether a fifth below counts, which moves scores by a point or two. [VERIFIED-S S18, S24]

GiantSteps key set: 604 two-minute Beatport excerpts. [VERIFIED-S for every row, source in the last column]

| System | Type | Exact | Weighted | Source |
|---|---|---|---|---|
| Essentia (2015 defaults) | templates | 30.5 | 44.9 | S19 |
| QM key detector | templates (Bach-derived) | 39.4 | 52.9 | S19 |
| KeyFinder (Sha'ath) | templates | 45.4 | 59.3 | S19 |
| EDMA profiles | templates, EDM-learned | 57.8 | 65.6 | S18 (stricter fifth rule) |
| stratum-dsp 2.x | HPCP + Faraldo profiles | 56.3 | 65.3 (63.6 by mir_eval default) | S22, self-reported, Dec 2026 |
| EDMM profiles | templates, hand-tuned, minor only | 63.7 | 70.1 | S18 |
| Mixed In Key 7 | commercial | 67.2 | 74.6 | S19 |
| CNN, trained on EDM | neural | 67.9 | 74.3 / 74.6 | S18 (2017 and 2018 papers) |
| madmom CNN, re-run in 2025 | neural | | 71.0 | S20 |
| S-KEY, self-supervised | neural | | 72.1 | S20 |
| rekordbox 3.2.2 | commercial | 71.9 | 79.6 | S19 |

Other points of reference: on a pop-leaning set a chroma-template analyser scored 61.1 weighted and 52.3 % exact, and a 21.5k-parameter learned reranker on top of it reached 73.6 and 67.1 %, next to 74.2 for madmom's CNN [VERIFIED-S S21, Nov 2026]; on Sha'ath's own 100-track dance set KeyFinder had 59 exact and 68.6 weighted against Mixed In Key 4.1's 51 and 62.1 [VERIFIED-S S15, OLD]. The commercial numbers are from 2015 [OLD]; current versions are unmeasured here.

Takeaways: a from-paper template detector with EDM profiles should land around 56 to 64 % exact and 65 to 70 weighted on club music, with most misses being the fifth, relative or parallel key (stratum-dsp reports 19 % unrelated and 14 % relative or parallel). Neural and the best commercial analysers are about ten points better. The user's rekordbox library already carries keys from the analyser that topped the one published comparison. Therefore: manual key entry is a first-class input, the detector shows its top two candidates with a confidence, and Camelot neighbours of a wrong guess are usually still mixable.

### 4.6 Whole file versus streaming, and cost

- Whole file, off the audio thread, is the natural fit when the plugin owns the audio. Cost is negligible: about one 16k FFT per second of audio in the libKeyFinder scheme; a current pure-Rust analyser reports a median of 0.36 s for a two-minute track for tempo, key and beat grid together (hardware not stated). [VERIFIED-S S22]
- Streaming (live or capture mode): keep an exponentially decaying chroma sum and the complex tuning accumulator, re-evaluate about once per second, apply hysteresis before changing the displayed key. On the synthetic track the answer was stable from the first second [VERIFIED-N key.py], which says nothing about real music. Published evidence points the other way: on a rock corpus the median length of correctly classified excerpts was 131 s against 51 s for the misclassified ones. [VERIFIED-S S18] Present streaming results as provisional until tens of seconds have been heard.
- A key can change inside a track. Global key is what DJ tools show; segment-wise key is optional.

### 4.7 Licences

Not legal advice. Personal use that is never distributed triggers no copyleft obligations, so everything below is usable in a private build. The column that matters is the last one.

| Component | Licence | If the plugin is shared publicly |
|---|---|---|
| libKeyFinder | GPL-3.0-or-later; needs FFTW3 (GPL) [VERIFIED-S S15] | Whole plugin must be GPL-compatible, with source |
| Essentia | AGPL-3.0, commercial licence on request [VERIFIED-S S16] | Same, under AGPL; or buy a licence |
| aubio | GPL-3 (no key detector; has onset, tempo, pitch) [LIKELY] | GPL |
| QM Vamp plugins / qm-dsp | GPL [LIKELY] | GPL |
| madmom | Code BSD; trained models CC BY-NC-SA 4.0; Python [LIKELY S32, via search results] | Models are non-commercial share-alike; not embeddable in a native plugin as is |
| S-KEY | Code public; no licence found for weights [UNCERTAIN] | Unknown |
| stratum-dsp (Rust) | MIT or Apache-2.0; no C dependencies; no tuning step described; its README warns of a large slowdown on Windows when several tracks are analysed on parallel threads [VERIFIED-S S22] | Free to use; link from Rust, or wrap behind a C interface |
| trail mix (Rust) | MIT or Apache-2.0; tuned pitch-class profiles plus an optional small learned reranker compiled in [VERIFIED-S S21] | Free to use |
| librosa | ISC, Python [LIKELY] | Reference implementation to read, not to ship |
| VST3 SDK | MIT since 3.8.0 (October 2025) [VERIFIED-S S14] | No longer a GPL constraint by itself |

An open-source release under GPL or AGPL can use any of them; the framework's own licence then has to be compatible, which is a question for the framework research. A closed-source release (even freeware) cannot ship GPL or AGPL analysis code.

Simple enough to implement from the papers, with no licence entanglement: the STFT-peak chroma, the published profile numbers, Pearson correlation over 24 keys, and the circular tuning estimator. The prototype in key.py is about 80 lines of NumPy. Not reproducible from a paper alone: the neural models, which need trained weights.

### 4.8 Recommendation

Analyse the loaded or captured source on a worker thread: tuning offset by circular statistics, tuned chroma, EDM-oriented profiles (bgate or EDMA) with Krumhansl as a fallback for non-EDM, top two candidates plus confidence. Accept a typed key (note name or Camelot) as an override. Compute the displayed result from section 4.4. Check the detector against the keys in the user's own rekordbox library before trusting it.

---

## 5. Source BPM detection (A2)

### 5.1 Pipeline

1. Onset strength: half-wave-rectified spectral flux of log-magnitude spectra. Hop 128 at 44.1 kHz gives a 344.5 Hz envelope (the rate Percival and Tzanetakis use). [LIKELY for their exact parameters]
2. Periodicity: autocorrelation of the envelope (or a tempogram, or a comb-filter bank).
3. Candidate scoring: sum the autocorrelation at 1, 2, 3 and 4 times each candidate lag, or cross-correlate the envelope with pulse trains (Percival and Tzanetakis). This rejects lags that only the hi-hats support.
4. Octave decision: a prior or a hard range.
5. Refinement: maximise the autocorrelation at a lag of many beats, or least-squares fit a grid to the onset times.

### 5.2 Octave and ratio errors, measured

Synthetic loops (kick, clap or snare, hats; 16 bars; 1 ms timing jitter). [VERIFIED-N tempo.py, tempo2.py]

| Pattern, true BPM | Plain autocorrelation peak | Comb score, no prior | Comb + log-normal prior at 120, 1 octave wide | Comb + prior at 140, half octave | Comb + hard range 88-176 |
|---|---|---|---|---|---|
| Four-on-the-floor 128 | 64 (half) | 64 (half) | 128 | 128 | 128 |
| Four-on-the-floor 140 | 70 (half) | 70 (half) | 140 | 140 | 140 |
| Four-on-the-floor 174 | 43.5 (quarter) | 87 (half) | 87 (half) | 174 | 174 |
| Half-time 140 | 46.7 (third) | 70 (half) | 140 | 140 | 140 |
| Two-step 174 | 43.5 | 69.6 | 116 (2/3) | 116 (2/3) | 174 |
| Four-on-the-floor 99 | | 99 | 99 | 132 (4/3) | 99 |
| Two-step 170 | | 68 | 113 (2/3) | 170 | 170 |
| Half-time 150 | | 75 (half) | 150 | 150 | 150 |

The plain peak (with a prior but without comb scoring) also produced 102.4 for 128 (a 4:5 error) and 116 for 174 (2:3). Half, double, 2/3, 4/3 and 5/4 are exactly the error ratios a current open analyser reports on real EDM (58 half, 35 double and 93 other-ratio misses out of 186). [VERIFIED-S S22] The literature measures the same thing as the gap between Accuracy1 (within 4 %) and Accuracy2 (also accepting factors of 2 and 3).

GiantSteps tempo set, 664 EDM tracks: [VERIFIED-S]

| System | Accuracy1 | Accuracy2 | Source |
|---|---|---|---|
| Percival and Tzanetakis | 51.4 | 88.4 | S19 |
| Boeck et al., range 50-240 / 95-190 | 56.3 / 76.5 | 88.3 / 86.6 | S19 |
| Traktor, range 60-200 / 88-175 | 64.6 / 77.0 | 88.7 / 88.7 | S19 |
| rekordbox 3.2.2 | 74.5 | 89.2 | S19 |
| CrossDJ, range 75-150 | 63.4 | 90.2 | S19 |
| stratum-dsp 2.x | 71.9 | 85.9 | S22, self-reported, Dec 2026 |
| Neural (2018-2021 literature) | 65 to 83 | 83 to 93 | S28 [LIKELY, via a secondary summary] |

The same paper notes that commercial tools let or make the user choose the output range precisely to deal with octave errors, and that the range choice moved Traktor's Accuracy1 by 12 points. So: a range selector (for example 60-120, 75-150, 88-176, 100-200) and half and double buttons are not optional extras, they are the fix.

### 5.3 Precision

- One autocorrelation lag at a one-beat lag is coarse: 0.95 BPM per lag at 140 BPM with a 344.5 Hz envelope, 3.8 BPM at an 86 Hz envelope. Use a lag of many beats (0.06 BPM per lag at 16 beats) or interpolate. [VERIFIED-N tempo.py]
- A grid fit over `N` beats with onset jitter `sigma` has period error `sigma * sqrt(12 / (N*(N^2 - 1)))`: 0.018 BPM for 16 beats at 1 ms, 0.0008 BPM for 256 beats at 3 ms (Monte Carlo 0.00082 against the formula's 0.00083). A whole track pins a steady tempo to about a thousandth of a BPM, which is the precision section 2.7 asks for. [VERIFIED-N tempo.py]
- Material made in a DAW sits on round tempos. If the estimate is within 0.05 BPM of an integer, offer the integer.

### 5.4 The exact-loop trick

If a loop is known to be `N` beats long, `BPM = N * 60 * fs / length_in_samples`. One sample of trim changes a 4-bar 140 BPM loop by 0.00046 BPM; a loop trimmed 5 ms long reads 139.898. [VERIFIED-N tempo.py] The octave ambiguity remains: 16 beats at 140 is 8 beats at 70. Enumerate bar counts and keep those inside the user's range:

| Loop | Candidates in 70-180 BPM |
|---|---|
| 302,400 samples at 44.1 kHz (4 bars at 140) | 8 beats = 70.000, 12 = 105.000, 16 = 140.000 |
| 486,621 samples at 44.1 kHz (8 bars at 174) | 16 = 87.000, 24 = 130.500, 32 = 174.000 |
| 180,000 samples at 48 kHz (2 bars at 128) | 8 = 128.000 |

Combine with detection: let the detector choose among the exact candidates. That gives the detector's octave decision and the loop's exactness.

### 5.5 Sources of BPM and key that need no detection

- The user's rekordbox values, typed in.
- File tags (ID3 TBPM and TKEY, where the files carry them). [LIKELY]
- The WAV `acid` chunk used by loop libraries: flags (one-shot or loop, root note valid), root note, number of beats, metre, tempo as a float. The layout is known from reverse engineering, not from a published specification. [LIKELY S34]
- File names from sample packs, which very often contain "140bpm" and a key token.

### 5.6 Implementations and licences

| Implementation | Licence | Notes |
|---|---|---|
| Beat-and-Tempo-Tracking (Krzyzaniak) | MIT, ANSI C, no dependencies [VERIFIED-S S26] | Causal, streaming; follows Percival and Tzanetakis for tempo; 50-200 BPM search with a log-Gaussian prior at 100 BPM; the author reports it needs about a fifth of real time on a laptop and gives no accuracy figures |
| stratum-dsp | MIT or Apache-2.0, Rust [VERIFIED-S S22] | Numbers above; slow estimates are only ever doubled, never halved |
| trail mix | MIT or Apache-2.0, Rust [VERIFIED-S S21] | 24-band flux, autocorrelation, dynamic-programming beats; reports 40-70 % within 4 % |
| librosa | ISC, Python [LIKELY] | Reference for tempogram and prior design |
| SoundTouch BPMDetect | LGPL-2.1 [LIKELY] | |
| BTrack | GPL-3; needs libsamplerate and an FFT library [VERIFIED-S S26] | Causal beat tracker |
| aubio, Essentia, QM, MiniBPM | GPL-3, AGPL-3, GPL, GPL or commercial [LIKELY] | |
| madmom | BSD code, non-commercial models [LIKELY S32] | |
| Beat This! (ISMIR 2024) | MIT code, 78 MB models [LIKELY S27] | State of the art for beats; far too heavy for this job |
| Percival and Tzanetakis reference code | In Marsyas plus stand-alone versions; licence not confirmed [UNCERTAIN] | The paper is enough to implement from |

### 5.7 Recommendation

Implement onset flux, comb-scored autocorrelation, a range selector and long-lag or grid-fit refinement from the papers (the prototypes are about 100 lines of NumPy). Add the exact-loop candidates, integer snapping as a suggestion, half and double buttons and a three-decimal manual field. Treat every automatic value as a suggestion the user confirms.

---

## 6. Real-time safety

### 6.1 Rules for the audio thread

Nothing on the audio thread may take an unbounded or unknown amount of time. In practice: no heap allocation or free (including hidden ones: growing a `std::vector`, `std::string`, `std::function` captures, releasing the last `shared_ptr` reference), no mutex that another thread can hold, no file or network I/O, no logging or console output, no system calls that can block, no waiting on other threads, no exceptions as control flow, and no first touch of freshly allocated memory (a page fault is an unbounded stall). These are the long-standing rules from Bencina's 2011 article and later conference material. [LIKELY; S31 was unreachable today, restated from standard practice] Denormal numbers in decaying filters (the rate smoother, tape-stop tails) are a performance trap: enable flush-to-zero and denormals-are-zero in the processing scope. [LIKELY]

### 6.2 Handoff patterns

| Need | Pattern | Notes |
|---|---|---|
| Give the audio thread a newly loaded or captured source | Build an immutable object (samples, guard zones, rate, metadata) on a worker thread, pre-touch its pages, publish the pointer through a single-producer single-consumer queue or an atomic exchange. The audio thread adopts it at a block boundary and sends the old pointer back through a second queue for a non-real-time thread to delete. | Never let the audio thread destroy the object. `std::atomic<std::shared_ptr>` is not lock-free in common standard libraries [LIKELY]; use raw pointers with explicit ownership. Swap with a crossfade (section 2.4) so a reload does not click. |
| Scalar parameters | `std::atomic<float>` or `<double>`, read once per block, smoothed in the audio thread | Lock-free on x64 for 8 bytes or less |
| A consistent group of values (anchor, source BPM, offset) | Sequence lock, or a triple buffer (three slots, one atomic index with a dirty bit; writer and reader never wait). A plain double buffer with an atomic flip also works, but only if the writer may wait until the reader has left the old slot | The sequence lock and the triple buffer never block the audio thread; all three avoid a half-updated anchor |
| Commands and events (load, seek, capture start) | SPSC FIFO of small trivially copyable structs | One FIFO per direction and per producer thread |
| Analysis results to the UI and to the audio thread | Triple buffer or atomics. Key, tuning and BPM are advisory and only the BPM affects audio, and only after the user confirms it | |
| Live capture | The audio thread writes into a buffer preallocated by another thread and publishes the write index atomically. Growth comes from a pool of preallocated chunks handed over by FIFO, never from a reallocation | The analysis thread reads behind the published index |
| Metering and playhead display | Atomics or a small FIFO read by a UI timer | |

Ready-made building blocks with permissive licences: farbot (MIT: `RealtimeObject` for either-direction sharing, a configurable FIFO that never locks, an async caller for deferring frees and logging) [VERIFIED-S S30]; crill (Boost licence, described as work in progress) [VERIFIED-S S30]; the framework's own FIFO primitives.

A `try_lock` on the audio thread with a fallback path is tolerable only when the fallback is harmless (keep using the old data), and even then releasing the lock can make a system call to wake a waiter. Prefer the patterns above.

### 6.3 Memory budget

Stereo 32-bit float, native rate: [VERIFIED-N units.py]

| Rate | Per minute | 5 min | 10 min | 60 min |
|---|---|---|---|---|
| 44.1 kHz | 20.2 MiB | 101 MiB | 202 MiB | 1.21 GiB |
| 48 kHz | 22.0 MiB | 110 MiB | 220 MiB | 1.32 GiB |
| 96 kHz | 43.9 MiB | 220 MiB | 439 MiB | 2.64 GiB |

Double these for a 2x-oversampled store; halve them for 16-bit storage. A track-length source is 100 to 220 MiB per instance, which is fine on a desktop but argues for sharing one decoded buffer between instances that load the same file, and for storing the file path rather than the audio in the plugin state. A long live capture needs a cap and a clear indicator.

### 6.4 Windows specifics

- Decode files fully into memory on a worker thread and touch every page before publishing. Do not read a memory-mapped file from the audio thread. [LIKELY]
- Large fresh allocations are zero-filled lazily, so the first touch faults. Pre-touch on the worker. [LIKELY]
- The host owns the audio thread's priority and scheduling class; the plugin's own worker threads should stay at normal priority.

### 6.5 Checking it

RealtimeSanitizer (recent Clang, `-fsanitize=realtime` with `[[clang::nonblocking]]` on the process function) aborts on allocation, locks and other blocking calls at run time, with a compile-time companion analysis. [VERIFIED-S S29 for the behaviour; LIKELY that it arrived with LLVM 20] It does not appear to support Windows or MSVC [UNCERTAIN, likely unsupported], so on this machine it would mean compiling the DSP core and its tests with Clang under Linux. The engine in section 1.4 has no data-dependent allocation at all, which makes a plain "allocation counter in the test host" check sufficient as a baseline.

---

## 7. What this means for the architecture, by ask

| Ask | Finding |
|---|---|
| A1 Follow host BPM | `r = Bh / Bs` falls out of the position mapping `S(P)`; anchor to PPQ every block with feed-forward plus a slow clamped loop and per-sample rate ramps (2.1-2.3). Detect relocations by position error and crossfade (2.4). |
| A2 Manual BPM | Two distinct numbers: the source tempo `Bs` (always needed, three decimals, with suggestions from detection, loop length and metadata) and a manual project tempo for hosts that send none, which puts the plugin in free-running mode (2.8, section 5). |
| A3 Capture buffer | Works only for bounded gestures on a live stream. The durable form of the idea is "capture a pass indexed by host position, then replay", alongside loading a file (1.11). |
| A4 Speed-up | Impossible to sustain on a live insert: `D / (r - 1)` seconds, table in 1.11. Trivial once the plugin holds the audio. Needs the scaled-cutoff kernel above about +9 % at 44.1 kHz or +17 % at 48 kHz (1.2). |
| A5 Units | One stored value, pitch-linear for automation, with exact conversions and the display rules of 3.6. Three meanings of Hz (3.2). CDJ ranges and semitone snap as views (3.3, 3.4). |
| A6 Key and "etc." | Analyse the source once; the displayed key is arithmetic with a cents residual and a Camelot code (4.4). Tuning estimate, top-2 keys, manual override, snap-to-key ratio, source BPM suggestion. |
| A7 Better architecture | Position-addressed reader over audio the plugin owns; analysis on worker threads; immutable buffers handed over lock-free. Note that FL Studio (sampler "Resample" mode locked to tempo) and Live (Re-Pitch) already do tempo-following varispeed on clips, so the plugin has to earn its place with control, readouts and cross-host consistency. |

## 8. Open questions

1. Do FL Studio 2026 and Live 12 report exact PPQ at each block start, do they change tempo per block or per sample, and what block sizes do they deliver? A logging test plugin settles it and fixes the loop constants (2.3).
2. Do those hosts fill in the VST3 cycle (loop) fields, so a loop wrap can be anticipated and crossfaded centred instead of after the fact (2.4)?
3. Kernel length: 32 or 64 taps as the default? Needs a listening test and a real C++ benchmark; the CPU figures here are operation counts (1.7).
4. How well do the from-paper key, tuning and tempo estimators do on real club tracks? The user's rekordbox library is a ready ground truth. The tuning estimator in particular is only verified on synthetic audio and is known to struggle with dominant vocals (4.3).
5. When `Bs` or the anchor changes during playback in grid-locked mode: relocate with a crossfade, or re-anchor so the audio position holds and only the rate changes (2.8)?
6. Is reverse playback or scratching in scope? The reader supports it for free; the sync logic does not need it.
7. How coarsely does FL Studio quantise automation of a plugin parameter (3.6)?
8. Should a public release ever happen, which licence? That decides whether GPL analysis libraries are admissible or the detectors must be written from the papers (4.7). The recommendation here (write them) keeps both doors open.
9. soxr's variable-rate quality, speexdsp's behaviour under changing ratios, and RealtimeSanitizer on Windows are unverified; none is on the recommended path.

## 9. Sources

Fetched 2026-12-08 unless noted. Old sources are marked.

| Id | Source | Year | Used for |
|---|---|---|---|
| S1 | J. O. Smith, Digital Audio Resampling Home Page (theory and implementation pages), https://ccrma.stanford.edu/~jos/resample/ | 1984-2020 [OLD, theory] | Kernel scaling, work rate, table size |
| S2 | O. Niemitalo, "Polynomial Interpolators for High-Quality Resampling of Oversampled Audio", http://yehar.com/blog/wp-content/uploads/2009/08/deip.pdf | 2001 [OLD] | Polynomial interpolator SNR table |
| S3 | libsamplerate documentation and source (`api_misc`, `api_full`, FAQ, `src_sinc.c`, coefficient headers, history), https://libsndfile.github.io/libsamplerate/ and https://github.com/libsndfile/libsamplerate | 0.2.2, 2021 | Variable ratio semantics, quality figures, licence history |
| S4 | r8brain-free-src README, https://github.com/avaneev/r8brain-free-src | 7.x, current | Licence, algorithm, speed |
| S5 | JUCE `juce_Interpolators.h`, `juce_GenericInterpolator.h`, `juce_WindowedSincInterpolator.cpp` (master), https://github.com/juce-framework/JUCE/tree/master/modules/juce_audio_basics/utilities | current | Interpolator set, absence of cutoff scaling |
| S6 | soxr `soxr.h`, https://github.com/chirlu/soxr | 0.1.3, 2018 [OLD] | Licence, variable-rate API |
| S7 | speexdsp `speex_resampler.h`, https://github.com/xiph/speexdsp | [OLD] | API |
| S8 | zita-resampler documentation, https://kokkinizita.linuxaudio.org/linuxaudio/zita-resampler/resampler.html | [OLD] | VResampler range |
| S9 | rubato crate documentation, https://docs.rs/rubato | current | Variable-ratio resampling in Rust |
| S10 | Mixxx GSoC 2025 report, https://mixxx.org/news/2025-08-04-gsoc-2025-report-armaan-chowfin/ | Aug 2025 | Linear interpolation in DJ software, libsamplerate timings |
| S11 | FL Studio manual, Channel Sampler settings, https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/chansettings_sampler.htm | current | Declick modes, Resample mode |
| S12 | Ableton Live 12 manual chapter 9 and a 2013 Ableton article on Re-Pitch, https://www.ableton.com/en/live-manual/12/audio-clips-tempo-and-warping/ | current, body text not retrieved | Re-Pitch |
| S13 | Pioneer DJ / AlphaTheta XDJ-AZ hardware diagrams and CDJ-2000NXS2 manual (via search results) | 2015-2024 | Tempo ranges and resolution |
| S14 | Steinberg VST3 documentation (`ProcessContext`; licence page), https://steinbergmedia.github.io/vst3_doc/vstinterfaces/structSteinberg_1_1Vst_1_1ProcessContext.html and https://steinbergmedia.github.io/vst3_dev_portal/pages/VST+3+Licensing/VST3+License | VST 3.8, Oct 2025 | Position unit; MIT licence |
| S15 | libKeyFinder `constants.h`, `constants.cpp`, README, https://github.com/mixxxdj/libkeyfinder ; I. Sha'ath, "Estimation of key in digital music recordings", http://www.ibrahimshaath.co.uk/keyfinder/KeyFinder.pdf | code current; thesis 2011 [OLD] | Parameters, profiles, tuning experiments, comparison |
| S16 | Essentia reference: Key, HPCP, TuningFrequency, and `key.cpp`, https://essentia.upf.edu/reference/std_Key.html | current | Profiles, correlation, licence |
| S17 | Faraldo et al., "Key Estimation in Electronic Dance Music", ECIR 2016; Faraldo et al., AES Semantic Audio 2017 (cited through S16 and S18) | 2016-2017 [OLD] | EDM profiles |
| S18 | Korzeniowski and Widmer, arXiv:1706.02921 (2017) and arXiv:1808.05340 (2018) | [OLD] | Key accuracy tables, score definition, excerpt-length effect |
| S19 | Knees et al., "Two data sets for tempo estimation and key detection in electronic dance music annotated from user corrections", ISMIR 2015, https://archives.ismir.net/ismir2015/paper/000246.pdf | 2015 [OLD] | GiantSteps sets; commercial tool comparison |
| S20 | Kong et al., "S-KEY", arXiv:2501.12907 | 2025 | Recent neural key accuracy |
| S21 | P. Noorzad, "Deployment-constrained key estimation with a DSP-guided transformer reranker", arXiv:2611.02408; trail mix, https://github.com/djpardis/trailmix | Nov 2026 | Template versus learned accuracy; permissive Rust analyser |
| S22 | stratum-dsp 2.2.0 README, https://docs.rs/crate/stratum-dsp/latest | benchmarks dated 2026-12-03 | Open analyser accuracy, speed, error breakdown |
| S23 | Dressler and Streich, "Tuning frequency estimation using circular statistics", ISMIR 2007, https://archives.ismir.net/ismir2007/paper/000357.pdf | 2007 [OLD] | Tuning estimator |
| S24 | mir_eval key evaluation documentation, https://mir-eval.readthedocs.io/latest/api/key.html | current | Weighted score conventions |
| S25 | Percival and Tzanetakis, "Streamlined tempo estimation based on autocorrelation and cross-correlation with pulses", IEEE/ACM TASLP 22(12), 2014 (abstract only) | 2014 [OLD] | Tempo algorithm |
| S26 | Beat-and-Tempo-Tracking, https://github.com/michaelkrzyzaniak/Beat-and-Tempo-Tracking ; BTrack, https://github.com/adamstark/BTrack | current | Licences, design |
| S27 | Beat This!, https://github.com/CPJKU/beat_this (via search results) | 2024 | State-of-the-art beat tracking |
| S28 | "Music Tempo Estimation via Neural Networks: A Comparative Analysis", arXiv:2107.09208 (via search results) | 2021 [OLD] | Neural tempo accuracy |
| S29 | Clang RealtimeSanitizer documentation, https://clang.llvm.org/docs/RealtimeSanitizer.html | current | Real-time checking |
| S30 | farbot, https://github.com/hogliux/farbot ; crill, https://github.com/crill-dev/crill | current | Lock-free building blocks |
| S31 | R. Bencina, "Real-time audio programming 101: time waits for nothing", http://www.rossbencina.com/code/real-time-audio-programming-101-time-waits-for-nothing | 2011 [OLD], site unreachable today | Audio-thread rules |
| S32 | madmom README and licence, https://github.com/CPJKU/madmom | current | Code versus model licences |
| S33 | JUCE forum, "Dealing with variable block size and dsp in FL Studio", https://forum.juce.com/t/dealing-with-variable-block-size-and-dsp-in-fl-studio/51385 | about 2022 [OLD] | Variable block sizes in FL Studio |
| S34 | KVR forum thread on the ACID chunk layout, https://www.kvraudio.com/forum/viewtopic.php?p=3061898 | 2007 [OLD] | `acid` chunk fields |

## Appendix A. Verification scripts

Throwaway Python (NumPy 2.4, SciPy not needed), kept outside the project. Every number marked VERIFIED-N above comes from the consolidated log `checks\dsp\results.txt`.

| Script (same directory as the log) | Checks |
|---|---|
| `units.py` | Unit conversions and round trips, worked examples, CDJ ranges, percent asymmetry, semitone snap, drift from rounding, live-buffer lifetimes, memory budget |
| `interp.py` | Tone tests of twelve readers at six ratios; alias landing rule; tap counts |
| `interp2.py` | Continuous-time kernel responses; slow-speed imaging; coefficient table resolution; NumPy throughput floor |
| `dynamic.py` | Per-sample cutoff changes under ramps, tape stops, wow and through-zero scratching |
| `zipper.py` | Sidebands from block-stepped rates versus per-sample ramps, with the analytic formula |
| `phase.py` | Accumulator precision: float, double (8.3 billion steps), split, fixed point, anchored |
| `sync.py` | Mapping derivative check; four per-block strategies under tempo automation; noisy and quantised PPQ; crossfade laws; fade-in cost |
| `sync2.py` | The recommended control law with per-sample rate ramps |
| `tapestart.py` | Tape start that lands in sync, catch-up alternative, tape-stop overrun |
| `key.py` | Circular tuning estimator, key detection with and without tuning correction, key-plus-cents readout, Camelot rule |
| `tempo.py`, `tempo2.py` | Onset autocorrelation, octave and ratio errors, comb scoring with priors and ranges, lag resolution, grid-fit precision, exact-loop trick |

Limits of this verification: all audio in these tests is synthetic. Interpolation results are exact statements about the kernels. Sync results are exact statements about the control laws under the modelled host behaviours, not about FL Studio or Live. Key, tuning and tempo results show that the algorithms and formulas are right, not how accurate they are on real music.
