#pragma once

#include "spool_core/Fix.h"
#include "spool_core/GesturePlan.h"
#include "spool_core/LoopTracker.h"
#include "spool_core/RatioPipeline.h"
#include "spool_core/SincReader.h"
#include "spool_core/SourceRing.h"
#include "spool_core/TagTable.h"

#include <cstdint>
#include <memory>

namespace spool
{
    // What the host says about its transport for one block, read at the block's first sample (6.6.5).
    struct DeckTransport
    {
        bool playing = false;
        bool offline = false;        // an offline render: the resting lag is L_D, or L_D + LA while the lookahead is
                                     // reported, because FL trims exactly the reported latency from the export (6.6.1)
        bool hasPpq = false;         // ppq is valid
        double ppq = 0.0;            // the musical position of the block's first sample, in quarter notes
        bool hasTempo = false;       // bpm is valid
        double bpm = 120.0;
        bool looping = false;        // the host reports an active loop with valid points
        double loopStartPpq = 0.0;
        double loopEndPpq = 0.0;
    };

    // The controls for one block, read once at its first sample (6.11: scalars are read once per block). The
    // processor fills them from its parameters and settings.
    struct DeckControls
    {
        double speedCents = 0.0;        // the `amount` parameter: r = 2^(speed / 1200) (6.2)
        bool tape = false;              // TAPE engaged: mode TAPE and not bypassed. Without a ring the Deck stays IDLE
        double glideMs = 80.0;          // glideMs (6.14), 5 .. 2000
        bool returnToRest = false;      // Return, as a one-block trigger. MS1: an immediate resync (MS3 quantises it)
        bool discontinuity = false;     // a host reset or a gap in process calls: a seek (6.6.5) and a speed step (7.3)
        double lookaheadSeconds = 0.0;  // LA (6.6.2), 0 .. 60; a change is applied while the transport is stopped
        bool reportLookahead = false;   // "Report lookahead to host" (6.6.2), applied with LA. While it is on, LA is at
                                        // most kMaxReportedLookaheadSeconds (FL 26.2 M5)
        // The held speed is ignored: the rate is exactly 1 (times the gestures, 6.7), as in a MASTER-role render (6.3,
        // 6.8.4), whose output is the input delayed by the offline d0. Turned on while playing, the head goes back to
        // rest behind the fast-attack crossfade.
        bool ignoreSpeed = false;
        double hostTicksPerBeat = 96.0; // the host's PPQ grid, for the seek threshold (6.6.5, measure M15)
        // The loop control of the window (6.6.4, 8.7): auto (the host's loop points, confirmed by a wrap, and observed
        // wraps), off, or a length typed in bars, which Live's Session view needs because its clip loops are invisible
        // to plugins. A typed length is typedLoopBars * beatsPerBar beats.
        LoopTracker::Setting loop = LoopTracker::Setting::Auto;
        double typedLoopBars = 4.0;
        double beatsPerBar = 4.0;
        bool reprime = false;           // Re-prime (6.6.4), a one-block trigger: flush and start loop detection over
        // The gestures (6.7): stop, dip, bend and the quantised Return, with their settings. returnToRest above stays the
        // immediate resync (the window's MS1 Return); gestures.returnPressed waits for the next beat or bar as heard.
        GestureControls gestures;
        // An EFFECT-role render (6.6.5, 6.8.4): a transport stop with slowed audio waiting behind the head plays it out
        // before the stop's fade and flush, so FL's "Leave remainder" renders it (FL 26.2, MS3 checklist item 10).
        bool playOut = false;
    };

    // The corridor states of 6.6.3 that the Deck has. BANK is a speed-up spending audio banked by an earlier
    // slow-down, a lookahead or a pre-roll; PRIMING and LOOP are loop slip's (6.6.4); PRE-ROLL is the silence while a
    // bank fills after a start or a seek (6.6.2, 6.6.4); GESTURE and RETURNING are the gestures' (6.7). EXPORT is the
    // processor's (6.8.4).
    enum class CorridorState : std::uint8_t
    {
        Idle,     // THRU, bypassed, or no ring yet: the 66-sample delay, bit-exact ("PREPARING" while TAPE waits)
        Stopped,  // the transport is stopped: the delayed input at 1.00x
        Locked,   // ratio 1 at rest (d = d0): the delayed input, bit-exact
        Behind,   // ratio below 1: true varispeed, the lag growing (1 - r) s/s
        Holding,  // ratio back at exactly 1 with a lag left over: the input at 1.00x, late
        Bank,     // ratio above 1 with audio banked: true varispeed, the bank shrinking (r - 1) s/s
        Starved,  // ratio above 1 asked for with nothing banked: the input at 1.00x
        RingFull, // d reached the ring's capacity: a resync to rest behind the crossfade, once
        Priming,  // ratio above 1, nothing banked, and a loop that slip cannot use yet: the input at 1.00x
        Loop,     // loop slip running: true varispeed, the walls stepped through by checked splices
        PreRoll,  // silence while a bank fills: the lookahead's after a start or a seek (6.6.2), or the loop's pre-roll
                  // at a start (6.6.4); the head waits at 1.00x and plays from the first note when it ends
        Gesture,  // a closed move of 6.7 runs: a stop, stopped, a start, a dip or its catch-up (status.gesture says which)
        Returning, // a Return waits for the next beat or bar as heard ("RETURN in 0.4 bar", 6.7)
    };

    [[nodiscard]] const char* toString(CorridorState state) noexcept;

    // What the engine reports after each block (the window reads it through the processor's atomics). Samples are
    // input samples at the host's rate; positions and lags are those of the next output sample.
    struct CorridorStatus
    {
        CorridorState state = CorridorState::Idle;
        std::int64_t stateSince = 0;     // the input index (w) of the first sample spent in `state`
        bool tapeRequested = false;      // the controls asked for TAPE
        bool ringReady = false;          // a ring is in use (TAPE without one shows PREPARING)
        bool playing = false;
        bool offline = false;
        bool crossfading = false;        // a relocation or splice crossfade is running, or a relocation waits
        bool lookaheadPending = false;   // a lookahead change waits for the transport to stop (6.6.2)
        std::int64_t lookahead = 0;      // LA in samples, as applied (the window's lookahead field)
        bool lookaheadCapped = false;    // a reported lookahead was cut to kMaxReportedLookaheadSeconds (6.6.2, M5)
        bool speedClamped = false;       // the speed asks for more than the rate range 0 .. 2 allows ("CLAMPED")
        std::int64_t written = 0;        // w: input samples since prepare
        std::int64_t lastDiscontinuity = 0; // wD: the last transport start, seek or flush (6.6.1)
        std::int64_t restLag = 66;       // d0, the resting lag
        double lag = 0.0;                // d - d0 of the read head: HOLDING's and BEHIND's amount
        double bank = 0.0;               // d - L_D: what a speed-up can spend
        std::int64_t corridor = 0;       // C, the far wall (the ring's usable capacity); 0 without a ring
        double requestedRate = 1.0;      // 2^(c / 1200) from the ratio pipeline, within the Deck's range
        double playedRate = 1.0;         // what the read head advanced at the block's last sample
        std::int64_t sagStartedAt = -1;  // w at which the latest bank ran out (its sag to 1.00x began); -1: none
        std::int64_t sagLength = 0;      // the sag's length, 50 ms in samples
        std::uint64_t starts = 0;
        std::uint64_t stops = 0;
        std::uint64_t seeks = 0;
        std::uint64_t returns = 0;
        std::uint64_t ringFulls = 0;
        std::uint64_t sags = 0;
        std::uint64_t ringsAdopted = 0;
        std::uint64_t floorReads = 0;    // reads whose kernel reached below wD - d0, read as silence (expected at starts and seeks)
        std::uint64_t wallViolations = 0; // must stay 0: a head nearer than L_D, or a read the ring no longer holds

        // The play-out at a stop in an EFFECT-role render (6.6.5, DeckControls::playOut).
        bool playingOut = false;         // the transport is stopped and the head plays out the slowed audio behind it
        std::uint64_t playOuts = 0;      // play-outs begun
        std::int64_t playOutAt = -1;     // w of the latest one's stop
        double playOutBacklog = 0.0;     // the input it had to play at its stop: from the head to the last sound, in samples
        std::int64_t lastSound = -1;     // the newest input sample above kSilence on either channel; -1: none since prepare

        // Loop slip (6.6.4): the loop as the tracker knows it and what slip makes of it, for the LOOP and PRIMING
        // lines, LOOP NOT REPEATING and the corridor meter (8.7).
        LoopStatus loopStatus = LoopStatus::None;
        LoopSource loopSource = LoopSource::None;
        LoopCause loopCause = LoopCause::None; // why the last loop was dropped ("pattern changed"); None after a start
        LoopTracker::CheckReport loopCheck;    // the tracker's last comparison of a pass with the one before, in full
        double loopBeats = 0.0;          // the loop's length in beats, snapped to 16ths; 0 when none is known
        double loopSamples = 0.0;        // Lambda, the same in samples at the current tempo
        bool loopFitsRing = false;       // Lambda fits in the corridor with a second to spare ("loop longer than the ring")
        bool loopTempoSteady = true;     // the tempo held for the whole last pass (slip is off while it does not)
        bool slipReady = false;          // a confirmed loop that slip may splice now
        bool notRepeating = false;       // the latest splice was refused (LOOP NOT REPEATING), and none was made since
        std::int64_t primingLeft = 0;    // input samples until enough of the loop is recorded for the first splice
        std::int64_t nextSpliceIn = -1;  // output samples until the next splice is due at the current rate; -1: none
        std::uint64_t splices = 0;
        std::uint64_t refusals = 0;      // splices refused for a correlation below 0.9
        std::uint64_t reprimes = 0;
        std::int64_t lastSpliceAt = -1;  // w at which the latest splice began, or was refused
        bool lastSpliceRefused = false;
        double lastSpliceCorrelation = 0.0; // its normalised correlation c
        double lastSpliceJump = 0.0;     // the head's jump in samples: negative back (near wall), positive forward (far wall)
        Fix lastSpliceFrom;              // the head's position where it began
        double lastSpliceRate = 1.0;     // the rate both voices ran at through its crossfade
        TagTable::Tag heard;             // the musical position of the audio under the read head ("hearing bar X")

        // PRE-ROLL (6.6.2, 6.6.4): the silence a start or a seek adds while the bank fills, beyond the L_D every start
        // has. It is the lookahead after a start or a seek in real time (or offline while the lookahead is reported),
        // or the loop's pre-roll, (Lambda + 1 beat)(1 - 1/r) + 20 ms rounded up, at a start at the remembered loop's
        // start or with a typed loop, whichever is longer.
        std::int64_t preRoll = 0;        // the latest one, in samples: "PRE-ROLL 0.51 s"; 0 if the latest start or seek
                                         // had none
        bool preRollLoop = false;        // it is the loop's pre-roll (6.6.4), not the lookahead's silence (6.6.2)
        std::int64_t preRollLeft = 0;    // output samples until the first note while in PRE-ROLL, else 0
        std::uint64_t preRolls = 0;      // loop pre-rolls since prepare

        // The fader's reach (6.6.3, 8.5, 8.8 [rev-pu PU16]): what the speed fader can honour now, from the bank and the
        // loop state, for the shading and the bank's lifetime beside it.
        double reachMaxRate = 1.0;       // the fastest rate honoured now: kMaxRatio with a bank to spend (a pre-roll's
                                         // included) or loop slip ready; 1 otherwise, so the fader shades above 1.00x
        bool reachUnlimited = false;     // loop slip is ready: any rate up to kMaxRatio lasts as long as the loop runs
        std::int64_t bankLeft = -1;      // output samples until a speed-up at the requested rate reaches the near wall,
                                         // its sag included (BANK's "= 8.7 s left"); -1 unless playing above 1.00x
                                         // without loop slip
        std::int64_t ringFullIn = -1;    // output samples until a slow-down at the requested rate reaches the far wall
                                         // (BEHIND's "ring full in 14:00"); -1 unless playing below 1.00x without loop
                                         // slip

        // Gestures (6.7): the GESTURE line ("STOP", "DIP"), Return's wait ("RETURN in 0.4 bar") and the bend.
        GestureKind gesture = GestureKind::None; // the closed move running at the block's end
        double gestureFactor = 1.0;      // its factor on the speed (0 stopped, 1 none)
        std::int64_t gestureLeft = -1;   // output samples left in its ramp, hold or dip; -1 when open-ended or none
        double bendFactor = 1.0;         // the bend's factor on the speed (1 + bend * range)
        bool returnPending = false;      // a Return waits for the next beat or bar as heard
        double returnBeatsLeft = 0.0;    // how far the heard audio is from it, in beats ("RETURN in 0.4 bar")
        std::int64_t returnIn = -1;      // output samples until it, at the head's rate now; -1 while not yet known
        std::uint64_t gestureStops = 0;  // stops begun
        std::uint64_t gestureStarts = 0; // starts begun (the head placed)
        std::uint64_t dips = 0;          // dips begun
        std::uint64_t lateStarts = 0;    // starts that landed late, too little bank (Return took over)
        double lastLate = 0.0;           // by how many samples the latest start landed late; 0 if it landed exactly
        std::int64_t lastLandingAt = -1; // w of the output sample on which the latest move landed
        std::int64_t lastReturnAt = -1;  // w at which the latest Return's crossfade began
    };

    // The Spool Deck engine for TAPE (DESIGN 6.6, 7.4): the ring, per-sample walls, the resting lag, the corridor
    // states above, seek detection, resyncs behind the normalised fast-attack crossfade, Return as an immediate
    // resync, the stop cut with its flush, and loop slip with checked splices.
    //
    // Signal flow (6.3): every input sample goes to a 66-sample delay line (THRU) and, once it exists, to the ring.
    // In TAPE a read head (voice A, and voice B during a relocation) reads the ring with the 64-tap sinc reader at
    // rate r = 2^(c / 1200), c being the speed through the ratio pipeline (knots, 80 ms glide by default, 7.3),
    // clamped to 0.25 .. 2. A linear 10 ms crossfade joins THRU and TAPE whenever TAPE engages or lets go (except on
    // the first block after prepare, which has no earlier output to fade from); samples the two paths agree on pass
    // through bit for bit. Outside TAPE (IDLE) the head waits at rest, so TAPE engages from rest.
    //
    // Positions (6.6.1). w counts input samples since prepare. Output sample n of a block whose first input is w0
    // may use input up to w0 + n and never a later one, so every decision is per sample and the output does not
    // depend on how the host cuts its blocks. p (Fix) is the head's position in the same coordinates, and the lag
    // is d = (w0 + n) - p. The near wall is d >= L_D = 66, the reported latency, so the bank is d - L_D exactly and
    // the output is never earlier than the latency. The far wall is the ring's capacity C.
    //
    // The resting lag d0 (6.6.1) is L_D + LA while the transport plays in real time; in an offline render L_D while
    // the lookahead is not reported (an export is never shifted by a lookahead left set for auditioning) and L_D + LA
    // while it is, because FL removes exactly the reported latency from the export's head [FL 26.2 M5]; while stopped
    // L_D, unless the lookahead is reported (then L_D + LA, so a bus stays aligned with the host's compensation). Never
    // more than half the corridor. At rest and at ratio 1 the output is the input delayed by d0, bit for bit; with LA = 0
    // that is exactly THRU. A lookahead change waits for the transport to stop (lookaheadPending). While reported, LA is
    // at most kMaxReportedLookaheadSeconds, far below any loop: FL gave later slots a wrong PPQ at 12 and 30 s [M5].
    //
    // PRE-ROLL (6.6.2, 6.6.4). After a start or a seek the head may not read the audio before it: that place's audio
    // was heard already, or belongs to another place in the song. So when the start or seek leaves a bank to fill (the
    // lookahead's, or the loop's pre-roll at a start at the remembered loop's start or with a typed loop), the head is
    // placed L_D + F behind the newest input, F being the larger of the two, with its floor at the new place's first
    // sample (the start, the seek's jump, or later behind a latent plugin [M20]). It waits there at 1.00x, reading
    // silence, and plays from the first note when it reaches it, with F banked: silence for F beyond THRU's L_D, then
    // true varispeed, the bank lasting F / (r - 1) less the sag's share. The voice that played before fades out before
    // it reaches the new place's audio, so nothing of it is heard early. Without such a bank (LA = 0, no pre-roll) a
    // start reads the d0 samples before it, as THRU does [rev-dsp F18]. The loop's pre-roll, (Lambda + 1 beat) *
    // (1 - 1/r) + 20 ms, lets a whole loop and a beat be recorded before the bank runs out, so the first splice is a
    // normal one at the near wall and STARVED never shows.
    //
    // Walls are met predictively at exact samples. A speed-up spends the bank at the requested rate until exactly
    // (r - 1) T / 2 is left, then sags linearly to 1.00x over T = 50 ms along a closed-form trajectory that lands on
    // the near wall at a whole position: from then on the head copies samples (STARVED, bit-exact). A head back at
    // exactly ratio 1 with a fractional position glides it away at 1 + 2^-14 (as the Host's unity micro-glide, 6.4.4)
    // so HOLDING copies samples too. Reaching C resyncs to rest once (RING FULL).
    //
    // Relocations (6.6.3): a second voice starts at rest and the two crossfade. Seek, RING FULL, Return, a host
    // reset, Re-prime, a dropped loop and a splice refused at the far wall use the normalised fast-attack law (7.4:
    // sine in over 1.5 ms, cosine out over 12 ms, both divided by sqrt(in^2 + out^2)); a stop uses a 10 ms raised
    // cosine out, with its complement in. The outgoing voice keeps the rate it had, never closer than L_D. A
    // relocation asked for during another crossfade starts when that one ends (RING FULL first). A head already at
    // rest is not relocated at all, so unity stays bit-exact across starts, stops, seeks and Returns.
    //
    // Transport (6.6.5). A start sets wD = w and the head reads from d0, back to wD - d0 and no further (older taps
    // read as silence), or, with a bank to fill, waits in PRE-ROLL (above). A stop flushes: the head returns to rest
    // behind the stop fade and wD = w; with the lookahead reported nothing moves, as d0 is the same. In an EFFECT-role
    // render (DeckControls::playOut) a stop with slowed audio waiting behind the head (the ratio at most 1, the head
    // behind rest and not past the last input sample with sound) plays it out first: the head moves on as if the
    // transport played, at the requested ratio, a move of 6.7 finishing as it would play, until it has passed the
    // newest input sample above kSilence (input that arrives after the stop counts too); then the stop's fade and
    // flush, with wD there. FL's "Leave remainder" renders only while the output has sound [FL 26.2 M27], so this keeps
    // the backlog in FL's file. A start during it is a normal start; a host reset, Re-prime, the flag clearing or TAPE
    // letting go ends it with the flush; it never splices. A PPQ jump larger than max(10 ms, 2.5 host ticks) that is
    // not the loop's wrap, whose mismatch persists into the next block, is a seek: a resync to rest, with wD at the
    // jump. The loop's wrap is the host's (the tag table's hostLoopWrap: a jump by its loop points' length, also seen L
    // early behind a latent plugin [FL 26.2 M20], or inside the last block), or a backward jump the loop tracker took
    // for one (6.6.4: a provisional loop does not resync). The latter must persist into the next block too, so a
    // one-block glitch backwards stays a glitch; if the audio after it then fails to match the audio one span earlier,
    // the jump was a seek after all, and the head resyncs where the tracker decides it, with wD at the jump. A host
    // reset or a gap in calls (controls.discontinuity) is a seek at once.
    //
    // The speed (7.3) is a knot at each block's first sample, read D samples late. A start, a seek, and a host reset or
    // a gap in calls are discontinuities: the knots before the block are dropped and the speed steps to the block's
    // value (still behind the glide), so a speed that arrives with one of them acts from that block's first sample. For
    // a seek that is the block that confirms it, the same block the resync starts in. A stop and the known loop wrap
    // are not discontinuities.
    //
    // Loop slip (4.2, 6.6.4, 7.4). The engine keeps a tag table and a loop tracker (T3.01) and writes and feeds them
    // every block in every mode. Slip may splice while the tracker's loop is confirmed (from the sample its decision
    // fell on), Lambda fits in the ring with a second to spare, and the tempo held for the last pass. A speed-up meets
    // the near wall by jumping back by one loop; a slow-down jumps forward by one loop once the head is a loop and the
    // search span behind rest (and far enough behind the newest input for the new voice's crossfade to be recorded),
    // so the audio heard is never more than about a loop and a beat old. Each splice:
    //   - is placed in the quietest 20 ms window of the last beat before the wall, found from audio already in the
    //     ring: one loop back at the near wall, the head's own audio at the far wall. The near wall's latest start
    //     leaves a bank of (r - 1) * max(20 ms + 64, T / 2), enough for the crossfade and for the sag if the splice is
    //     refused, and at least the crossfade's own span, so the head's audio through it is recorded when it starts;
    //   - is checked over that span (the crossfade window), now and one loop away: the normalised correlation at the
    //     exact fractional Lambda (read with the sinc reader), at whole lags round(Lambda) +/- 2, nearest first, and at
    //     the parabolic peak around the best whole lag; a later candidate replaces an earlier one only by measuring
    //     higher. Silence on both sides (below -90 dBFS) is a match, on one side a mismatch. A splice made from the
    //     near wall at 1.00x (the first after PRIMING, or a retry), whose own audio after the place is not recorded
    //     yet, is checked over the span just before the place;
    //   - with c >= 0.9 crossfades over 20 ms with gains from c (ga^2 + gb^2 + 2 c ga gb = 1), the new voice running
    //     at the old one's rate through the fade, then rising linearly to the requested rate over T when the old voice
    //     ran slower (a splice from the wall at 1.00x);
    //   - with c < 0.9 is refused (LOOP NOT REPEATING): at the near wall the head goes on to the wall (STARVED) and
    //     tries again a beat later; at the far wall it resyncs.
    // Behind latent plugins the PPQ wraps L early [FL 26.2 M20]; the splice never looks at the wrap block, only at the
    // audio and Lambda. Without a usable loop a speed-up at the wall shows PRIMING while a loop that fits the ring is
    // expected (the tracker's cause names a restart), else STARVED. A loop that drops after slip has spliced resyncs
    // the head. Re-prime flushes (wD = w), resyncs and starts loop detection over.
    //
    // Gestures (6.7, GesturePlan). Bend multiplies the requested rate, and the walls apply to it as to any speed. Stop,
    // start, dip and its catch-up are closed moves the planner steps sample by sample, relative to where steady playback
    // would be (the shadow); while one runs the state is GESTURE, loop slip does not plan, and the sag stays off. A
    // move begins at the first sample where nothing else moves the head (no crossfade, relocation or PRE-ROLL; a press
    // waits until then); a relocation (seek, stop, RING FULL, Return) ends it, the outgoing voice keeping the gain it
    // had. Offline, moves are planned from the offline d0 (6.6.1): L_D unless the lookahead is reported, so a start
    // lands r T / 2 late. A start that lands late hands over to Return. Return (the `return` press, and a late start)
    // waits for the next beat or bar as heard: the tag table gives the sample where the audio under the head reaches the
    // grid line (or the loop wraps back before it; without a PPQ, whole beats of the tempo from the transport start),
    // and the resync to rest starts when the head gets there, behind the fast-attack crossfade (RETURNING meanwhile).
    // With returnQuant OFF, and for controls.returnToRest, it starts at once.
    //
    // The ring (6.6.1) is built by a SourceRingWorker and handed over through ringMailbox(); until one arrives the
    // Deck is IDLE. A ring is adopted at a block start, primed with the last 256 inputs from the delay line, and
    // written in every mode from then on. A replacement ring (another size) is adopted only while no TAPE backlog is
    // being heard (stopped, or IDLE); the old one goes back through the mailbox to be freed off the audio thread. The
    // tag table is sized at prepare for the largest ring, so adopting a ring never allocates.
    //
    // process() is noexcept and allocation-free, takes no lock and does no I/O (7.8). prepare() allocates.
    class CorridorEngine
    {
    public:
        static constexpr int kLatency = 66;                   // L_D (6.6.1, 6.13)
        static constexpr double kDefaultRingSeconds = 60.0;   // C (6.6.1, 6.14 ringSec 10 .. 300)
        static constexpr double kMinRingSeconds = 10.0;
        static constexpr double kMaxRingSeconds = 300.0;
        static constexpr double kMaxLookaheadSeconds = 60.0;  // lookaheadSec (6.14)
        // A reported lookahead stays far below any loop length (6.6.2): FL 26.2 handled a reported Master latency
        // cleanly up to 5 s, but at 12 and 30 s, longer than the loop, gave later slots a wrong PPQ [M5]. 0.5 s is
        // half a bar at 240 BPM, and 6.6.2's limit for a bus.
        static constexpr double kMaxReportedLookaheadSeconds = 0.5;
        static constexpr double kPreRollMarginMs = 20.0;      // the loop's pre-roll's + 20 ms (6.6.4)
        static constexpr double kDefaultGlideMs = 80.0;       // the Deck's glideMs default (6.14, 7.3)
        static constexpr double kMinRatio = 0.25;             // the pipeline's clamp for the Deck (7.3)
        static constexpr double kMaxRatio = 2.0;
        static constexpr double kSagMs = 50.0;                // T, the sag to 1.00x as a bank runs out (6.6.3)
        static constexpr double kResyncInMs = 1.5;            // the fast-attack law (7.4)
        static constexpr double kResyncOutMs = 12.0;
        static constexpr double kStopFadeMs = 10.0;           // the stop cut (7.4)
        static constexpr double kModeFadeMs = 10.0;           // THRU <-> TAPE (7.4)
        static constexpr double kSeekMinMs = 10.0;            // the seek threshold, max(10 ms, 2.5 ticks) (6.6.5)
        static constexpr double kSeekTicks = 2.5;
        static constexpr int kHistory = 256;                  // the delay line's length, and the history a new ring gets
        static constexpr std::uint64_t kMicroGlide = std::uint64_t{1} << 50; // 2^-14 sample per sample (+0.1 c)
        static constexpr double kSpliceMs = 20.0;             // a loop splice's crossfade and its comparison window (7.4)
        static constexpr double kSpliceCorrelation = 0.9;     // below it a splice is refused: LOOP NOT REPEATING (6.6.4)
        static constexpr int kSpliceSearch = 2;               // the jump is tuned within +/-2 samples (6.6.4)
        static constexpr std::int64_t kWallMargin = 64;       // samples between a splice's crossfade and the wall (6.6.3)
        // Input at or below this is silence for the play-out's end (6.6.5) and the EFFECT render's note (6.8.4): -90 dBFS.
        static constexpr float kSilence = 3.1622777e-5f;

        CorridorEngine();
        ~CorridorEngine();

        CorridorEngine(const CorridorEngine&) = delete;
        CorridorEngine& operator=(const CorridorEngine&) = delete;

        // Not real-time: sizes the delay line, the ratio pipeline's knots (D = maxBlockSize) and the tag table,
        // restarts every position at w = 0 and drops the ring's history (the ring itself is kept). Call it while
        // process() cannot run.
        void prepare(double sampleRate, int maxBlockSize);
        // Development only: the loop tracker's wide search at each check (LoopTracker::setDiagnostics).
        void setLoopDiagnostics(bool on) noexcept { tracker_.setDiagnostics(on); }

        // The ring a SourceRingWorker should build for a corridor of `ringSeconds` (clamped to 10 .. 300) at this
        // sample rate: C plus a slack that covers the outgoing voice of a RING FULL resync and the reader's reach.
        [[nodiscard]] static std::int64_t ringFramesFor(double ringSeconds, double sampleRate) noexcept;
        [[nodiscard]] static std::int64_t ringSlackFrames(double sampleRate) noexcept;
        // The smallest corridor the engine accepts, so tests can use short rings.
        static constexpr std::int64_t kMinCorridorFrames = 4096;

        // Where a worker offers rings and collects the ones the engine gave back.
        [[nodiscard]] RingMailbox& ringMailbox() noexcept { return mailbox_; }

        // One block. The buffers may be the same (in place); left and right may be the same for mono. frames <= 0
        // returns at once (6.6.5: empty calls).
        void process(const float* inLeft, const float* inRight, float* outLeft, float* outRight, int frames,
                     const DeckTransport& transport, const DeckControls& controls) noexcept;

        [[nodiscard]] const CorridorStatus& status() const noexcept { return status_; }

        // The read head's position for the next output sample, the input samples written so far, and their
        // difference minus d0: the lag in exact 64.64.
        [[nodiscard]] Fix readPosition() const noexcept { return main_.p; }
        [[nodiscard]] std::int64_t written() const noexcept { return w_; }
        [[nodiscard]] Fix lagExact() const noexcept;

        [[nodiscard]] double sampleRate() const noexcept { return fs_; }

        // The tag table and the loop tracker (6.6.1, 6.6.4). Like the engine they are the audio thread's: read them on
        // it (the window gets what it shows through the status), or in tests between process() calls.
        [[nodiscard]] const TagTable& tags() const noexcept { return tags_; }
        [[nodiscard]] const LoopTracker& loopTracker() const noexcept { return tracker_; }

        // The crossfade laws of 7.4, for k samples into a crossfade (k = 0: all old, k >= the length: all new).
        struct Gains
        {
            double in = 0.0;
            double out = 1.0;
        };
        // Seek, resync, RING FULL, Return: sine in over inLength, cosine out over outLength, both divided by
        // sqrt(in^2 + out^2), so the power stays flat for uncorrelated audio.
        [[nodiscard]] static Gains resyncGains(std::int64_t k, std::int64_t inLength, std::int64_t outLength) noexcept;
        // The stop cut: a raised cosine out over `length`, and its complement in.
        [[nodiscard]] static Gains stopGains(std::int64_t k, std::int64_t length) noexcept;
        // A loop splice (the same music one loop apart): the linear pair (1 - t, t) divided by
        // sqrt(u^2 + v^2 + 2 c u v), so ga^2 + gb^2 + 2 c ga gb = 1 along the fade: linear when c = 1, equal power when
        // c = 0. c is clamped to 0 .. 1.
        [[nodiscard]] static Gains spliceGains(std::int64_t k, std::int64_t length, double correlation) noexcept;

        // The lengths in samples at the prepared rate.
        [[nodiscard]] std::int64_t resyncInLength() const noexcept { return resyncIn_; }
        [[nodiscard]] std::int64_t resyncOutLength() const noexcept { return resyncOut_; }
        [[nodiscard]] std::int64_t stopFadeLength() const noexcept { return stopFade_; }
        [[nodiscard]] std::int64_t modeFadeLength() const noexcept { return modeFade_; }
        [[nodiscard]] std::int64_t sagLength() const noexcept { return sagLength_; }
        // A splice's crossfade (20 ms), and the latest it may start before the near wall at the current rate, in output
        // samples: max(the crossfade + 64, T / 2), so a refused splice still leaves the bank the sag needs (6.6.3).
        [[nodiscard]] std::int64_t spliceFadeLength() const noexcept { return spliceFade_; }
        [[nodiscard]] std::int64_t spliceLeadLength() const noexcept { return spliceLead_; }

        // The loop's pre-roll (6.6.4), in samples: (Lambda + 1 beat)(1 - 1/r) + 20 ms, for a loop of `loopSamples`
        // (Lambda) with beats of `beatSamples` at the rate r; 0 for r <= 1. The engine rounds it up to whole samples.
        // At 140 -> 150, 4 bars: 0.506 s; 8 bars 0.963 s; at 125 -> 140 (r = 1.12): 0.894 s and 1.717 s.
        [[nodiscard]] static double preRollSamples(double loopSamples, double beatSamples, double rate,
                                                   double sampleRate) noexcept;
        // How long a bank lasts at the rate r: bank / (r - 1) output samples, infinity for r <= 1 (6.6.2, 8.7: "2.00 s
        // covers 0:16" at 125 -> 140). The sag takes the last (r - 1) T / 2 of it over T, so the head meets the wall T / 2
        // after this.
        [[nodiscard]] static double bankLifetime(double bankSamples, double rate) noexcept;

    private:
        enum class Relocation : std::uint8_t
        {
            None, Start, Seek, Return, RingFull, Flush, Settle,
            Reprime,   // Re-prime's flush while playing
            LoopDrop,  // the loop slip spliced on dropped
            Refused,   // a splice refused at the far wall
        };

        enum class Law : std::uint8_t { Resync, Stop, Splice };

        static constexpr std::int64_t kNoCeiling = INT64_MAX;

        struct Voice
        {
            Fix p;                   // the position read for the current output sample
            std::int64_t floor = 0;  // the oldest index it may read (wD - d0 when it started); older reads as silence
            std::int64_t ceiling = kNoCeiling; // an outgoing voice reads nothing from here on: the new place's audio,
                                               // which the head plays after its PRE-ROLL (6.6.2)
            Fix step{1, 0};          // the old voice's rate, frozen when the relocation began
        };

        // A start's or a seek's bank to fill (6.6.2, 6.6.4): F samples of silence beyond L_D, the head waiting at 1.00x
        // until it reaches `from`, the new place's first sample.
        struct Fill
        {
            std::int64_t length = 0;  // F; 0: none
            std::int64_t from = 0;
            bool loop = false;        // the loop's pre-roll decided F (6.6.4), not the lookahead
        };

        struct Crossfade
        {
            bool active = false;
            Law law = Law::Resync;
            bool ringFull = false;   // for the state line
            double correlation = 1.0; // a splice's c
            std::int64_t k = 0;
            std::int64_t length = 0;
        };

        struct Sag
        {
            bool active = false;
            double bank0 = 0.0;      // the bank when it began, in samples
            std::int64_t k = 0;      // samples into it
        };

        struct SeekDetector
        {
            bool reference = false;  // a trajectory to compare with exists
            double ppq = 0.0;        // the accepted position at `at`
            double bpm = 120.0;
            std::int64_t at = 0;
            bool pending = false;    // a jump was seen, and waits for the next block to persist
            bool pendingWrap = false; // the jump is a loop wrap the tracker took without the host's loop points
            double pendingPpq = 0.0;
            double pendingBpm = 120.0;
            std::int64_t pendingAt = 0;
        };

        // Loop slip's own state (6.6.4).
        struct Slip
        {
            bool planned = false;      // a splice place is chosen
            bool back = true;          // near wall: back by a loop (speed-up); far wall: forward (slow-down)
            bool wall = false;         // made from the near wall at 1.00x: checked over the span before the place
            std::int64_t at = 0;       // the head position (a source index) at which the splice starts
            std::int64_t retryFrom = 0; // after a refusal: no new place until the head reaches this position
            bool notRepeating = false; // shown until a splice is made or the loop changes
            bool spliced = false;      // the head was moved by a splice, so a drop of the loop resyncs it
            bool rising = false;       // after a splice from a slower old voice: the rate rises to the requested one
            double riseFrom = 1.0;
            std::int64_t riseK = 0;
        };

        // A splice candidate: the jump (whole, the exact Lambda, or the parabolic peak) and its correlation.
        struct SpliceChoice
        {
            bool valid = false;
            Fix jump;
            double jumpSamples = 0.0;
            double correlation = -1.0;
        };

        void beginBlock(const DeckTransport& transport, const DeckControls& controls, int frames) noexcept;
        void adoptOfferedRing() noexcept;
        void seedRingHistory() noexcept;
        void applyLookahead(const DeckControls& controls) noexcept;
        [[nodiscard]] std::int64_t computeRestLag() const noexcept;
        void acceptPosition(const DeckTransport& transport) noexcept;
        // true: a seek confirmed in this block. hostWrap: the host's loop wrap; observedWrap: a backward jump the
        // loop tracker took for a loop's wrap without loop points.
        [[nodiscard]] bool detectSeek(const DeckTransport& transport, bool hostWrap, bool observedWrap) noexcept;
        void onStart(const DeckTransport& transport, const DeckControls& controls) noexcept;
        void onStop() noexcept;
        void onSeek(std::int64_t at) noexcept;
        // The play-out (6.6.5): slowed audio waits behind the head at a stop, so it may play out; and its end, the
        // stop's fade and flush from the next output sample.
        [[nodiscard]] bool backlogWaiting() const noexcept;
        void endPlayOut() noexcept;
        // The head moves as if the transport played: it plays, or plays out a backlog after a stop.
        [[nodiscard]] bool running() const noexcept { return playing_ || playOut_; }
        // The lookahead's bank to fill after a start or a seek: d0 - L_D (6.6.2).
        [[nodiscard]] std::int64_t lookaheadFill() const noexcept;
        // The loop's pre-roll at this start (6.6.4), or a Fill of length 0.
        [[nodiscard]] Fill loopPreRoll(const DeckTransport& transport, const DeckControls& controls) const noexcept;
        void requestRelocation(Relocation kind, Fill fill) noexcept;
        // No bank to fill. An overload rather than a default argument: clang needs Fill's member initializers before
        // the class is complete, which a default argument "= {}" inside the class does not give it.
        void requestRelocation(Relocation kind) noexcept { requestRelocation(kind, Fill{}); }
        // A seek's, a refuted loop's or Re-prime's resync from the new place at `at`, with the lookahead's bank to fill.
        void requestSeekRelocation(Relocation kind, std::int64_t at) noexcept;
        void startRelocation(Relocation kind, std::int64_t newest) noexcept;
        void restAll(std::int64_t newest) noexcept;
        [[nodiscard]] bool tapeActive() const noexcept;
        void noteState(CorridorState state, std::int64_t newest) noexcept;
        [[nodiscard]] StereoFrame tapeSample(std::int64_t newest, double requested) noexcept;
        [[nodiscard]] StereoFrame readVoice(const Voice& voice, double rate, std::int64_t newest) noexcept;
        void endBlock(double requested) noexcept;
        // Output samples until a head with `bank` reaches the near wall at the rate r, its sag included.
        [[nodiscard]] double wallIn(double bank, double rate) const noexcept;

        // Loop slip (6.6.4).
        void observeLoop(const DeckTransport& transport, const DeckControls& controls, int frames, bool& hostWrap,
                         bool& observedWrap) noexcept;
        void feedLoop(const float* inLeft, const float* inRight, int frames) noexcept;
        void dropLoop() noexcept;
        void reprime() noexcept;
        void refute() noexcept;
        [[nodiscard]] bool slipReady(std::int64_t newest) const noexcept;
        [[nodiscard]] bool loopExpected() const noexcept;
        [[nodiscard]] std::int64_t recordedFrom() const noexcept;
        [[nodiscard]] double beatSamples() const noexcept;
        [[nodiscard]] std::int64_t spliceSpan(double rate) const noexcept;
        [[nodiscard]] double nearLatest(double rate) const noexcept;
        [[nodiscard]] double farOpening(double rate) const noexcept;
        void slipAt(std::int64_t newest, double requested, Fix d) noexcept;
        void planSplice(std::int64_t newest, bool back, bool wall, std::int64_t from, std::int64_t to,
                        std::int64_t span) noexcept;
        void attemptSplice(std::int64_t newest, bool back, bool wall) noexcept;
        [[nodiscard]] SpliceChoice searchSplice(std::int64_t newest, bool back, bool wall, double rate) const noexcept;
        [[nodiscard]] double correlationOf(double ab, double aa, double bb, std::int64_t length) const noexcept;
        [[nodiscard]] double fractionalCorrelation(std::int64_t first, std::int64_t end, bool back, Fix jump,
                                                   double aa) const noexcept;
        void startSplice(std::int64_t newest, const SpliceChoice& choice, bool back, double rate) noexcept;
        void noteSplice(std::int64_t newest, const SpliceChoice& choice, bool back, bool refused, double rate) noexcept;

        // Gestures (6.7).
        // A Return: at once (OFF), or armed for the next beat or bar of the audio under the head, which is read for the
        // output sample whose newest input is `newest`. Nothing to do for a head at rest with no move running.
        void armReturn(ReturnQuant quant, std::int64_t newest) noexcept;
        // Where an armed Return starts: the sample the head must reach, or -1 while the tag table does not hold it yet.
        void resolveReturn() noexcept;
        void dropReturn() noexcept;

        RatioPipeline pipeline_;
        SincReader reader_;
        RingMailbox mailbox_;
        SourceRing* ring_ = nullptr;     // owned; freed off the audio thread through the mailbox, or in the destructor
        SourceRing* rejected_ = nullptr; // an offered ring too small to use, waiting to go back through the mailbox

        std::unique_ptr<float[]> delayLeft_;  // kHistory frames, slot = index & (kHistory - 1)
        std::unique_ptr<float[]> delayRight_;

        double fs_ = 48000.0;
        double glideMs_ = kDefaultGlideMs;
        std::int64_t w_ = 0;                  // the index of the next input sample
        std::int64_t wD_ = 0;
        std::int64_t ringValidFrom_ = 0;      // the oldest index the ring holds real input for
        std::int64_t corridor_ = 0;           // C
        std::int64_t restLag_ = kLatency;     // d0 now
        std::int64_t lookahead_ = 0;          // LA in samples, applied
        bool reportLookahead_ = false;
        bool lookaheadPending_ = false;
        bool lookaheadCapped_ = false;
        bool ignoreSpeed_ = false;            // DeckControls::ignoreSpeed of this block
        double ticksPerBeat_ = 96.0;
        double lastRequested_ = 1.0;

        bool playing_ = false;
        bool offline_ = false;
        bool playOut_ = false;                // the transport stopped and the head plays out the backlog (6.6.5)
        std::int64_t lastSound_ = -1;         // the newest input sample above kSilence; -1: none since prepare
        bool tapeWanted_ = false;
        std::int64_t modeCount_ = 0;          // the THRU -> TAPE crossfade, 0 .. modeFade_

        Voice main_;
        Voice old_;
        bool oldActive_ = false;
        Fix lastStep_{1, 0};                  // the main voice's step at the previous sample
        Crossfade xfade_;
        Relocation pending_ = Relocation::None;
        Fill pendingFill_;                    // the bank to fill that goes with pending_
        Sag sag_;
        SeekDetector seek_;
        // PRE-ROLL: the head waits at 1.00x, reading silence, until it reaches `fillUntil_`.
        bool filling_ = false;
        std::int64_t fillUntil_ = 0;

        TagTable tags_;                       // sized at prepare for the largest ring (6.6.1)
        LoopTracker tracker_;
        Slip slip_;
        bool loopConfirmed_ = false;          // the tracker's loop is confirmed...
        std::int64_t loopConfirmedFrom_ = 0;  // ...from this sample on (its decision's)
        std::int64_t refuteAt_ = -1;          // a backward jump the audio refuted: a seek, acted on at this sample
        std::int64_t refuteWrap_ = 0;         // and dated at the jump

        GesturePlan gestures_;                // 6.7
        double gain_ = 1.0;                   // the main voice's gesture gain at the last sample
        double oldGain_ = 1.0;                // the outgoing voice's, kept from when its crossfade began
        ReturnQuant returnQuant_ = ReturnQuant::Bar; // this block's, for a start that lands late
        double beatsPerBar_ = 4.0;
        double bpm_ = 120.0;                  // this block's tempo (120 without one)
        std::int64_t startW_ = 0;             // w of the latest transport start: the time grid without a PPQ
        bool returnArmed_ = false;            // a Return waits for its grid line
        bool returnByPpq_ = true;             // the line is a PPQ (the tag table's), or a whole sample (no PPQ)
        double returnBoundary_ = 0.0;         // the PPQ of the line
        double returnGrid_ = 4.0;             // its grid in beats
        std::int64_t returnAt_ = -1;          // the sample the head must reach; -1 not known yet
        bool returnSearch_ = false;           // look it up at the next sample (a new block, or the head jumped)

        std::int64_t resyncIn_ = 72;
        std::int64_t resyncOut_ = 576;
        std::int64_t stopFade_ = 480;
        std::int64_t modeFade_ = 480;
        std::int64_t sagLength_ = 2400;
        std::int64_t spliceFade_ = 960;
        std::int64_t spliceLead_ = 1200;

        CorridorStatus status_;
    };
}
