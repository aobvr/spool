#pragma once

#include "spool_core/Fix.h"
#include "spool_core/TagTable.h"

#include <atomic>
#include <cstdint>

namespace spool
{
    // Return's quantisation (6.14 returnQuant): at once, or on the next beat or bar of the audio being heard (6.7).
    enum class ReturnQuant : std::uint8_t
    {
        Off,
        Beat,
        Bar,
    };

    // The gestures' parameters and settings for one block (DESIGN 6.7, 6.14), read once at its first sample. The
    // processor fills the levels from the parameters and the edges from a GestureLatch.
    struct GestureControls
    {
        bool stop = false;          // the `stop` parameter now: on holds the tape stopped, off lets it start again
        bool stopPressed = false;   // a rising edge of `stop` since the last block (latched: a pulse is never lost)
        bool dipPressed = false;    // a rising edge of `dip`
        bool returnPressed = false; // a rising edge of `return`: back to rest on the next beat or bar as heard
        double bend = 0.0;          // the `bend` parameter, -1 .. +1, a fraction of the bend range
        double stopMs = 500.0;      // stopMs, 20 .. 4000: the stop's ramp from the speed to 0
        double startMs = 500.0;     // startMs, 20 .. 4000: the start's ramp from 0 to the speed
        double dipRatio = 0.5;      // dipRatio, 0.25 .. 0.9: the dip's rate, as a factor of the speed
        double dipBeats = 4.0;      // dipBeats, 1 .. 16: the dip's length
        double bendRangePct = 4.0;  // bendRangePct, 1 .. 16: the rate offset at bend = +/-1
        ReturnQuant returnQuant = ReturnQuant::Bar;
    };

    // The closed move in progress (6.6.3's GESTURE state).
    enum class GestureKind : std::uint8_t
    {
        None,
        Stop,    // the rate ramps to 0 over the stop time
        Stopped, // stopped: silent until `stop` is released
        Start,   // the head placed ahead of where steady playback would be, the rate ramping from 0 to the speed
        Dip,     // the rate at dipRatio of the speed for the dip's length
        CatchUp, // the dip's way back: twice the speed (at most 2x) until the head is where steady playback would be
    };

    [[nodiscard]] const char* toString(GestureKind kind) noexcept;

    // The latched triggers of 6.7. A rising edge of `stop`, `dip` or `return` is remembered until the audio thread takes
    // it, so a pulse shorter than a block is never lost: the window or the host can switch a parameter on and off between
    // two blocks, and the next block still sees the press (with the level already off). note() may be called from any
    // thread, and from several at once (a parameter listener on the message thread, the audio thread's own read of the
    // parameter each block); take() is the audio thread's alone. Lock-free and allocation-free.
    class GestureLatch
    {
    public:
        enum class Trigger : std::uint8_t
        {
            Stop,
            Dip,
            Return,
        };

        struct Edges
        {
            bool stopPressed = false;
            bool dipPressed = false;
            bool returnPressed = false;
        };

        // The trigger's value now. Off to on is a press. While muted (a restored state sets the parameters), levels
        // follow but no press is counted.
        void note(Trigger trigger, bool on) noexcept;
        // The presses since the last take().
        [[nodiscard]] Edges take() noexcept;
        // The last value noted.
        [[nodiscard]] bool level(Trigger trigger) const noexcept;

        // Around a state restore: the parameters change, but nobody pressed anything.
        void mute() noexcept;
        void unmute() noexcept;
        // Drops the presses not taken yet (prepare). Audio thread, or while it cannot run.
        void discard() noexcept;

    private:
        struct Line
        {
            std::atomic<bool> on{false};
            std::atomic<std::uint32_t> presses{0};
            std::uint32_t taken = 0; // the audio thread's
        };

        Line& line(Trigger trigger) noexcept;
        [[nodiscard]] const Line& line(Trigger trigger) const noexcept;

        Line stop_;
        Line dip_;
        Line return_;
        std::atomic<int> muted_{0};
    };

    // The gesture planner (DESIGN 6.7): closed moves planned in closed form, as piecewise-linear rate segments with
    // breakpoints at exact output samples, independent of block edges, integrated in Fix.
    //
    // The moves are relative to "steady playback": the shadow, the position the head would have had without the move,
    // advancing at the requested rate from where the move began (and never past the near wall, which a head cannot
    // pass; a shadow that falls a whole corridor behind goes back to rest, as RING FULL would take the head).
    //   - Stop: the rate ramps linearly from the speed r to 0 over the stop time T_stop; below 5 % speed the gain
    //     follows the rate, so it does not end on a DC step. Stopped: silent (the head keeps its lag; nothing is heard)
    //     until `stop` is released.
    //   - Start: the head is placed r T / 2 ahead of the shadow and the rate ramps from 0 to r over the start time T. A
    //     spin-up covers exactly r T / 2 less ground than steady playback, so it lands on the shadow, exactly: the last
    //     sub-sample of error (rounding) is taken out by landing on the shadow itself. With less bank ahead of the shadow
    //     than r T / 2 the head is placed at the near wall and lands late by the difference, on the closed form (where
    //     it was placed plus r T / 2, so at unity a whole lag): `late` says by how much, and the engine hands over to
    //     Return.
    //   - Dip: the rate at x r (dipRatio) for the dip's length, then a catch-up at 2 r (at most 2x) until the head is on
    //     the shadow: at r <= 1 it lasts (1 - x) of the dip's length, lands exactly and needs no bank.
    // Each sample of a ramp runs at the ramp's value at the sample's middle, so a ramp of L samples from a to b covers
    // (a + b) / 2 * L times the speed: the closed form. A stop pressed during a start or a dip ramps down from the rate it
    // has (keeping the stop's slope), and the start that follows still lands on the same shadow. A dip pressed during a
    // move is dropped. A move never brings the head nearer than L_D (the near wall) and never moves it backwards.
    //
    // Bend (6.7) is not a closed move: it is a factor on the requested rate, 1 + bend * range, gliding linearly to a
    // new value over 10 ms, and the corridor's walls apply to it as to any speed.
    //
    // Everything here is for the audio thread (or while it cannot run, as prepare()), noexcept and allocation-free (7.8).
    class GesturePlan
    {
    public:
        static constexpr double kSilentRate = 0.05;   // below 5 % speed the gain follows the rate (6.7)
        static constexpr double kCatchUp = 2.0;       // the dip's catch-up factor (6.6.3's "Catch-up: run at 2x")
        static constexpr double kMaxRate = 2.0;       // the Deck's rate range is 0 .. 2 (6.6.1)
        static constexpr double kLandingTolerance = 1e-6; // samples: a landing this close to the shadow is on it
        static constexpr double kBendGlideMs = 10.0;
        static constexpr double kGridTolerance = 1e-6;    // beats: FL's PPQ at a true grid line can read -9e-13 (6.8.3)
        // A backward step of the heard PPQ larger than this is a wrap (or a seek): the grid line comes there (T3.01).
        static constexpr double kWrapBeats = 0.01;

        // Where the head may be at the next output sample, and where it would rest.
        struct Bounds
        {
            Fix wall;  // the near wall: newest + 1 - L_D, the furthest the head may be
            Fix rest;  // the resting position, newest + 1 - d0
            Fix farWall; // newest + 1 - C: a shadow at or behind it is lost to RING FULL and goes back to rest
        };

        // One output sample of a closed move.
        struct Step
        {
            Fix at;              // the position read for this sample (a start places the head here)
            Fix next;            // the head's position for the next sample
            double rate = 1.0;   // the step, the rate the kernel reads at
            double gain = 1.0;   // the output's gain: follows the rate below 5 % speed in a stop or a start; 0 stopped
            bool landed = false; // the move ended with this sample
            double late = 0.0;   // a start that landed behind the shadow: by how many samples; 0 otherwise
            GestureKind kind = GestureKind::None; // the move this sample belonged to
        };

        void prepare(double sampleRate) noexcept;
        // Forgets the move and every press (prepare, a transport start or stop, TAPE letting go).
        void reset() noexcept;
        // Ends the move in progress: a relocation took the head. Presses not yet begun still wait.
        void cancel() noexcept;

        // The block's controls: the stop level, the latched presses, the settings, and the tempo for the dip's length
        // (120 BPM when the host sends none).
        void control(const GestureControls& controls, double bpm) noexcept;

        // A move runs, or a press waits to begin one.
        [[nodiscard]] bool busy() const noexcept;
        [[nodiscard]] bool moving() const noexcept { return kind_ != GestureKind::None; }
        [[nodiscard]] GestureKind kind() const noexcept { return kind_; }
        // The move's factor on the speed at its last sample (1 when none runs).
        [[nodiscard]] double factor() const noexcept { return factor_; }
        // Where steady playback would be now (meaningful while a move runs).
        [[nodiscard]] Fix shadow() const noexcept { return shadow_; }
        // Samples left in the current ramp, hold or dip; -1 while stopped or catching up (open-ended).
        [[nodiscard]] std::int64_t remaining() const noexcept;

        // One output sample at the requested rate (the speed, with the bend). Begins a press that waits (the shadow
        // starts at p), or steps the move in progress. Call it only where a move may run (playing, TAPE, no crossfade or
        // relocation waiting, no PRE-ROLL). Returns false, leaving `step` alone, when no move runs.
        bool advance(double requested, Fix p, const Bounds& bounds, Step& step) noexcept;

        // The bend factor for the next output sample: 1 + bend * range, reached linearly 10 ms after each change.
        [[nodiscard]] double nextBend() noexcept;
        [[nodiscard]] double bendFactor() const noexcept { return bend_; }

        // Moves begun since prepare().
        [[nodiscard]] std::uint64_t stops() const noexcept { return stops_; }
        [[nodiscard]] std::uint64_t starts() const noexcept { return starts_; }
        [[nodiscard]] std::uint64_t dips() const noexcept { return dips_; }

        // ---- closed forms, for the engine, the tests and the window ----

        [[nodiscard]] static std::int64_t samplesFor(double ms, double sampleRate) noexcept;
        // The dip's length in output samples: beats at the tempo, rounded to whole samples, at least 1.
        [[nodiscard]] static std::int64_t dipSamples(double beats, double bpm, double sampleRate) noexcept;
        // The ground a ramp from factor a to b over `length` samples covers at the rate r: (a + b) / 2 * length * r.
        [[nodiscard]] static double rampGround(double a, double b, std::int64_t length, double rate) noexcept;
        // The bank a start needs ahead of steady playback to land on it: r * T / 2 (268 ms for 0.5 s at 140 -> 150).
        [[nodiscard]] static double startBank(double rate, std::int64_t startSamples) noexcept;

        // The grid line at or after `ppq`: multiples of `grid` beats from PPQ 0 (a bar of 4/4 is 4 beats). Within
        // kGridTolerance of a line is on it.
        [[nodiscard]] static double nextGridLine(double ppq, double grid) noexcept;
        // "On the next beat or bar as heard" (6.7, found through the tag table): the first sample in [from, to) whose
        // audio reaches the PPQ `boundary` (within kGridTolerance), or at which the heard PPQ steps back (a loop wrap or
        // a seek: take the loop's start as the next bar), or stops playing. -1 if none of these is written yet.
        [[nodiscard]] static std::int64_t findReturnPoint(const TagTable& tags, std::int64_t from, std::int64_t to,
                                                          double boundary) noexcept;

    private:
        void beginStop(double fromFactor) noexcept;
        // Places the head for a start at the rate r: r T / 2 ahead of the shadow, at most at this sample's near wall.
        [[nodiscard]] Fix beginStart(double rate, const Bounds& bounds) noexcept;

        double fs_ = 48000.0;
        std::int64_t stopLength_ = 24000;
        std::int64_t startLength_ = 24000;
        double dipRatio_ = 0.5;
        double dipBeats_ = 4.0;
        double bpm_ = 120.0;
        double bendRange_ = 0.04;

        bool stopLevel_ = false;
        bool stopPress_ = false;
        bool dipPress_ = false;

        GestureKind kind_ = GestureKind::None;
        std::int64_t k_ = 0;          // samples into the current ramp or dip
        std::int64_t length_ = 0;     // the current ramp's or dip's length
        double from_ = 1.0;           // the current ramp's factor at its start
        double to_ = 0.0;             // and at its end
        double factor_ = 1.0;         // the factor of the last sample
        Fix shadow_;
        Fix planEnd_;                 // a start's landing in closed form: where it was placed plus r T / 2
        std::uint64_t stops_ = 0;
        std::uint64_t starts_ = 0;
        std::uint64_t dips_ = 0;

        double bend_ = 1.0;           // the bend factor now
        double bendTarget_ = 1.0;
        double bendStep_ = 0.0;       // per sample, toward the target
        std::int64_t bendLeft_ = 0;   // samples of the glide left
        std::int64_t bendGlide_ = 480;
    };
}
