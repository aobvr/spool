#pragma once

#include "spool_core/Fix.h"

#include <cstdint>
#include <memory>
#include <string>

namespace spool
{
    // What the host says about its transport at a block's first sample, as the tag table and the loop tracker read it
    // (DESIGN 6.6.1, 6.6.4). The Deck fills it from the same PositionInfo as DeckTransport (hasLoop is DeckTransport's
    // `looping`). There is no field for the host's sample position, on purpose: it is never used. In a slot behind a
    // latent plugin it runs 214 to 429 samples ahead of the PPQ until the first wrap, and wraps at another block than
    // the PPQ [FL 26.2 M20].
    struct HostPosition
    {
        bool playing = false;
        bool hasPpq = false;          // ppq is valid
        double ppq = 0.0;             // quarter notes, as the host sends it: behind latent plugins FL already gives the
                                      // PPQ of the audio this plugin receives, so nothing is subtracted (M20)
        bool hasTempo = false;        // bpm is valid
        double bpm = 120.0;
        bool hasLoop = false;         // the host reports loop points. FL 26.2 sends them in every block while playing,
        double loopStartPpq = 0.0;    // the whole song when nothing is selected, and its cycle flag is the play flag,
        double loopEndPpq = 0.0;      // so they seed a loop length but do not prove looping (M4)
    };

    // The Deck's tag table (DESIGN 6.6.1): the musical position of every sample the ring holds, by write position, not
    // per block [rev-host H6, rev-dsp F8].
    //
    // Entries are {w, PPQ, tempo, playing}. There is an entry at least every 256 written samples (a stride, counted
    // from the latest entry of any kind), plus one at every discontinuity (start, stop, a jump of the PPQ, the position
    // appearing or going) and at every tempo step larger than 0.01 BPM. The PPQ inside a stride is interpolated from
    // the entry's tempo; while stopped it stands still, because the PPQ is then the restart position [FL 26.2 M2]. The
    // table is sized from the corridor: C / 256 entries plus 4,096 for discontinuities, 24 bytes each, which is 2.8 MB
    // at 300 s and 96 kHz. When it is full the oldest entry goes, so the table always covers the newest audio.
    //
    // The PPQ is tagged as the host sends it [FL 26.2 M20]. With L the latency of the plugins before the Deck:
    //   1. the host's sample position is never used (HostPosition has none);
    //   2. a backward jump that lands below the loop start (below 0 when the host gives no loop points) is a wrap seen
    //      L early: FL wraps the PPQ L samples before the audio, to the loop start minus L. The audio wraps L later, so
    //      the table tags those L samples as the old pass running on (the host's PPQ plus the loop length) and puts the
    //      wrap at the sample where the host's PPQ reaches the loop start again;
    //   3. the PPQ keeps running for about L after a stop while the delayed audio plays out: those samples keep their
    //      running tags, and the stop is tagged where the playing flag clears.
    // A host that does not split its block at a loop wrap reports the next block's PPQ already past the loop start;
    // with loop points the table moves the wrap back to the sample where it happened.
    //
    // write(), at(), findPpq() and restart() are noexcept, take no lock and never allocate (7.8): the audio thread
    // writes the table and looks positions up. Only the constructor allocates; build the table off the audio thread,
    // with the ring. Nothing here is synchronised, so once the table is built every call on it is an audio-thread call
    // (or one made while the audio thread is held off, as at prepare). The window never reads the table: the audio
    // thread looks up the Tag it needs and publishes a copy (with the engine's status atomics), and the message thread
    // formats that copy with hearingText.
    class TagTable
    {
    public:
        static constexpr std::int64_t kStride = 256;                // samples between entries at most
        static constexpr std::int64_t kDiscontinuityEntries = 4096; // room for discontinuities and tempo steps
        static constexpr double kTempoStepBpm = 0.01;               // a larger step makes an entry
        static constexpr double kJumpSamples = 0.5;                 // a block-start PPQ further than this from the host's
                                                                    // own running position makes an entry
        static constexpr double kLoopLengthTolerance = 0.001;       // beats: a backward jump this close to the loop
                                                                    // points' length is their wrap (6.6.4's snap)

        // One entry: 24 bytes, so 2.8 MB at 300 s and 96 kHz (6.6.1).
        struct Entry
        {
            std::int64_t w = 0;       // the write position it starts at
            double ppq = 0.0;         // the musical position of sample w
            float bpm = 0.0f;         // the tempo inside the entry
            std::uint8_t flags = 0;   // kPlaying, kHasPpq
        };
        static constexpr std::uint8_t kPlaying = 1;
        static constexpr std::uint8_t kHasPpq = 2;

        // A looked-up position.
        struct Tag
        {
            bool known = false;    // the table holds it: written, and not yet dropped
            bool hasPpq = false;   // the host sent a position for it
            bool playing = false;
            double ppq = 0.0;      // the musical position of the audio at that sample
            double bpm = 0.0;
        };

        // What write() found at a block's first sample, for the loop tracker and the engine.
        struct Change
        {
            enum class Kind : std::uint8_t
            {
                None,   // nothing that matters to the transport (a small PPQ correction or a tempo step may still have
                        // made an entry; a PPQ change while stopped is never a seek, 6.6.5)
                Start,  // the playing flag set (or the first block written is playing)
                Stop,   // the playing flag cleared; the PPQ is now the restart position
                Jump,   // playing, and the PPQ left the host's own running position by more than kJumpSamples
            };
            Kind kind = Kind::None;
            std::int64_t at = 0;          // the block's first sample
            double expectedPpq = 0.0;     // Jump: where the host's previous block said this sample would be
            double reportedPpq = 0.0;     // what the host says now (Start and Stop too)
            bool hostLoopWrap = false;    // Jump: a backward jump by the host's loop length, landing at the loop start,
                                          // inside the last block (a wrap the host did not split at), or below it (rule 2)
            bool earlyWrap = false;       // Jump: rule 2, a wrap seen latencySamples early
            double latencySamples = 0.0;  // L of an early wrap: how far the PPQ landed below the loop start
            std::int64_t audioAt = 0;     // where the audio itself jumps: at + L for an early wrap, back inside the last
                                          // block for a wrap the host did not split at, else at
            bool tempoStep = false;       // the tempo moved more than kTempoStepBpm from the entry in force
        };

        // An empty table: write() still classifies blocks, but stores nothing, and at() knows nothing.
        TagTable() noexcept = default;
        // Allocates entriesFor(corridorFrames) entries. Not real-time.
        TagTable(std::int64_t corridorFrames, double sampleRate);

        TagTable(TagTable&&) noexcept = default;
        TagTable& operator=(TagTable&&) noexcept = default;
        TagTable(const TagTable&) = delete;
        TagTable& operator=(const TagTable&) = delete;

        // C / 256 entries, rounded up, plus 4,096 (6.6.1).
        [[nodiscard]] static std::int64_t entriesFor(std::int64_t corridorFrames) noexcept;

        [[nodiscard]] std::int64_t capacity() const noexcept { return capacity_; }
        [[nodiscard]] std::int64_t size() const noexcept { return count_; }
        [[nodiscard]] double sampleRate() const noexcept { return fs_; }

        // Forgets every entry and the host's last block; the next write() starts at w. For prepare and Re-prime.
        void restart(std::int64_t w) noexcept;

        // Records the block [w0, w0 + frames) as the host describes it at w0, and says what changed there. Blocks are
        // expected in order without gaps; a block that does not start where the last one ended is a discontinuity.
        Change write(std::int64_t w0, int frames, const HostPosition& host) noexcept;

        // The position of the audio at input sample w, or at a fractional read position (the read head's p).
        [[nodiscard]] Tag at(std::int64_t w) const noexcept;
        [[nodiscard]] Tag at(Fix position) const noexcept;

        // The oldest position held, and the first one not written yet. Both equal the restart position when empty.
        [[nodiscard]] std::int64_t oldest() const noexcept;
        [[nodiscard]] std::int64_t next() const noexcept { return next_; }

        // The first sample in [from, to) that is playing with a PPQ of at least target - toleranceBeats, or -1. For
        // "as heard" quantising and the export's head trim (6.7, 6.8.3: FL's PPQ at the true start of a render read
        // -8.6e-15 and -9.3e-13, so the test is not a strict PPQ >= target).
        [[nodiscard]] std::int64_t findPpq(double target, std::int64_t from, std::int64_t to,
                                           double toleranceBeats = 1e-6) const noexcept;

        // Entry `index` from the oldest (0) to size() - 1, for the tests and for audio-thread readers. Like at(), it is an
        // audio-thread call: the corridor meter gets what it shows published by the audio thread.
        [[nodiscard]] const Entry& entry(std::int64_t index) const noexcept;

    private:
        struct Report
        {
            std::int64_t w = 0;
            double ppq = 0.0;
            double bpm = 120.0;
            bool playing = false;
            bool hasPpq = false;
        };

        void push(std::int64_t w, double ppq, double bpm, bool playing, bool hasPpq) noexcept;
        void popFrom(std::int64_t w) noexcept; // drops the entries at w and after
        void classifyJump(Change& change, const HostPosition& host, double slope,
                          std::int64_t lastBlockFrames) const noexcept;
        [[nodiscard]] std::int64_t physical(std::int64_t index) const noexcept;
        [[nodiscard]] std::int64_t find(std::int64_t w) const noexcept; // the index of the entry holding w, or -1
        [[nodiscard]] Tag tagOf(const Entry& e, double offsetSamples) const noexcept;

        std::unique_ptr<Entry[]> entries_;
        std::int64_t capacity_ = 0;
        std::int64_t head_ = 0;   // physical index of the oldest entry
        std::int64_t count_ = 0;
        double fs_ = 48000.0;

        std::int64_t start_ = 0;  // the restart position
        std::int64_t next_ = 0;   // the first position not written yet
        bool haveLast_ = false;   // a block has been written since the restart
        Report last_;             // the host's report at the last block's first sample
        double offset_ = 0.0;     // rule 2: beats added to the host's PPQ until offsetUntil_
        std::int64_t offsetUntil_ = 0;
        bool offsetActive_ = false;
        std::int64_t tagW_ = 0;   // the latest entry's position (the stride clock), stored or not
        double tagBpm_ = 0.0;     // and its tempo, as stored
    };

    // 1 + ppq / beatsPerBar: the bar a position is in, with its fraction (bar 37.2 is a fifth of the way into bar 37).
    [[nodiscard]] double barOf(double ppq, double beatsPerBar) noexcept;

    // "hearing bar 37.2, FL at 39.7" (6.6.1, 8.7): the bar of the audio under the read head and the host's bar, each to
    // one decimal and rounded down, so a bar is never shown before it starts. An unknown position reads "-". Builds a
    // string: message thread only, on a copy of a Tag and a HostPosition the audio thread published (the message thread
    // never calls at()).
    [[nodiscard]] std::string hearingText(const TagTable::Tag& heard, const HostPosition& host, double beatsPerBar = 4.0,
                                          const char* hostName = "FL");
}
