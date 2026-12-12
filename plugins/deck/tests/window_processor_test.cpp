// What MS3's window asks of the Deck processor (PLAN T3.07; DESIGN 6.6.4, 6.6.6, 6.7, 8.7), in process, label "deck":
//   - hold to hear live: the real-time output crossfades to the input as THRU plays it, while TAPE carries on
//     underneath, so letting go returns to exactly where TAPE is (a Deck that never heard live is the reference);
//   - the monitor trim scales TAPE's real-time output only: not THRU, not a render;
//   - the loop control and Re-prime reach the engine, and what the window shows of loop slip comes back in the status;
//   - the gesture buttons set their host parameters inside change gestures: Dip and Return as presses, Stop as a switch,
//     the bend while held.
// Real-time behaviour is driven from a worker thread at real-time pace, as a host's audio thread would (on the message
// thread, or faster than real time, the Deck would take the blocks for an export, 6.8.4).

#include "Processor.h"
#include "deck_test_support.h"

#include "spool_core/LoopTracker.h"
#include "spool_core/Units.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

using namespace spool::deck;
namespace units = spool::units;

namespace
{
    constexpr double kFs = 48000.0;
    constexpr int kBlock = 512;
    constexpr int kL = 66;

    class Head final : public juce::AudioPlayHead
    {
    public:
        std::atomic<bool> playing{false};
        std::atomic<double> ppq{0.0};
        bool looping = false;
        double loopStart = 0.0;
        double loopEnd = 4.0;

        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying(playing.load());
            info.setPpqPosition(ppq.load());
            info.setBpm(140.0);
            info.setTimeSignature(TimeSignature{4, 4});
            if (looping)
            {
                info.setIsLooping(true);
                info.setLoopPoints(LoopPoints{loopStart, loopEnd});
            }
            return info;
        }
    };

    float inputAt(std::int64_t n, int channel)
    {
        const double t = static_cast<double>(n) / kFs;
        return static_cast<float>(0.3 * std::sin(2.0 * 3.141592653589793 * 220.0 * t)
                                  + 0.1 * std::sin(2.0 * 3.141592653589793 * (1234.0 + 3.0 * channel) * t));
    }

    // One block of the shared input from sample `first` through `p`; the output is appended to `out` (left channel).
    void runBlock(Processor& p, std::int64_t first, std::vector<float>* out)
    {
        juce::AudioBuffer<float> buffer(2, kBlock);
        for (int c = 0; c < 2; ++c)
            for (int n = 0; n < kBlock; ++n)
                buffer.setSample(c, n, inputAt(first + n, c));
        juce::MidiBuffer midi;
        {
            const juce::ScopedLock lock(p.getCallbackLock());
            p.processBlock(buffer, midi);
        }
        if (out != nullptr)
            for (int n = 0; n < kBlock; ++n)
                out->push_back(buffer.getSample(0, n));
    }

    void apply(Processor& p, const char* json)
    {
        REQUIRE(p.applySettings(juce::JSON::parse(json)));
    }

    std::unique_ptr<Processor> deck(Head& head, const char* settings)
    {
        auto p = std::make_unique<Processor>();
        p->setPlayHead(&head);
        p->setRateAndBufferSizeDetails(kFs, kBlock);
        p->prepareToPlay(kFs, kBlock);
        apply(*p, settings);
        return p;
    }

    // Two Decks fed the same blocks from a worker thread at real-time pace. `step(n)` runs before block n (any thread
    // calls the processors allow); the outputs are kept, block-aligned with the input.
    struct RealTimePair
    {
        Head head;
        std::unique_ptr<Processor> a;
        std::unique_ptr<Processor> b;
        std::vector<float> outA;
        std::vector<float> outB;

        void run(int stoppedUntilRing, int playingBlocks, const std::function<void(int)>& step)
        {
            std::thread worker([&] {
                const auto start = std::chrono::steady_clock::now();
                const auto blockTime = std::chrono::duration<double>(kBlock / kFs);
                std::int64_t first = 0;
                int n = 0;
                auto pace = [&] {
                    ++n;
                    std::this_thread::sleep_until(start + std::chrono::duration_cast<std::chrono::steady_clock::duration>(blockTime * n));
                };
                // Stopped until both rings are in use.
                for (int i = 0; i < stoppedUntilRing && (a->status().block.ringReady == 0 || b->status().block.ringReady == 0); ++i)
                {
                    runBlock(*a, first, nullptr);
                    runBlock(*b, first, nullptr);
                    first += kBlock;
                    pace();
                }
                head.playing = true;
                for (int i = 0; i < playingBlocks; ++i)
                {
                    step(i);
                    runBlock(*a, first, &outA);
                    runBlock(*b, first, &outB);
                    first += kBlock;
                    head.ppq = head.ppq.load() + kBlock * 140.0 / 60.0 / kFs;
                    pace();
                }
                firstPlayed = first - static_cast<std::int64_t>(playingBlocks) * kBlock;
            });
            worker.join();
        }

        std::int64_t firstPlayed = 0;

        // The input THRU plays at output sample i of the playing part: the input 66 samples earlier.
        [[nodiscard]] float thruAt(std::size_t i) const { return inputAt(firstPlayed + static_cast<std::int64_t>(i) - kL, 0); }
    };
}

TEST_CASE("window processor: hold to hear live plays the input and lets go exactly where TAPE is", "[deck][window-v2]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    RealTimePair pair;
    const char* settings = R"({"ringSec": 10})";
    pair.a = deck(pair.head, settings);
    pair.b = deck(pair.head, settings);
    for (auto* p : {pair.a.get(), pair.b.get()})
    {
        p->setMode(DeckMode::Tape);
        p->setSpeedCents(units::centsFromRatio(140.0 / 150.0));  // BEHIND: the output is resampled, not the input
    }

    constexpr int kHoldAt = 30;
    constexpr int kLetGoAt = 60;
    int liveSeen = 0;
    pair.run(400, 90, [&](int i) {
        if (i == kHoldAt)
            pair.a->setHearLive(true);
        if (i == kLetGoAt)
            pair.a->setHearLive(false);
        if (i > kHoldAt && i <= kLetGoAt)
            liveSeen += pair.a->status().block.hearLive;
    });
    REQUIRE(pair.outA.size() == pair.outB.size());
    REQUIRE(pair.a->status().block.engineState == static_cast<int>(EngineState::Behind));
    CHECK(liveSeen == kLetGoAt - kHoldAt);

    const auto at = [](int block) { return static_cast<std::size_t>(block) * kBlock; };
    // Before the hold the two Decks are the same TAPE, and TAPE is not the input (the test has teeth).
    int differFromThru = 0;
    for (std::size_t i = at(2); i < at(kHoldAt); ++i)
    {
        REQUIRE(pair.outA[i] == pair.outB[i]);
        differFromThru += std::abs(pair.outB[i] - pair.thruAt(i)) > 1e-4f ? 1 : 0;
    }
    CHECK(differFromThru > 1000);

    // Held, after the 10 ms crossfade: the input, 66 samples late, bit for bit.
    const std::size_t fade = static_cast<std::size_t>(std::ceil(Processor::kLiveFadeMs * kFs / 1000.0));
    for (std::size_t i = at(kHoldAt) + fade + 1; i < at(kLetGoAt); ++i)
    {
        INFO("sample " << i);
        REQUIRE(pair.outA[i] == pair.thruAt(i));
    }
    // During the fade both are heard: no jump from one to the other.
    CHECK(pair.outA[at(kHoldAt) + fade / 2] != pair.thruAt(at(kHoldAt) + fade / 2));

    // Let go: after the fade, exactly the Deck that never heard live (TAPE carried on underneath).
    for (std::size_t i = at(kLetGoAt) + fade + 1; i < pair.outA.size(); ++i)
    {
        INFO("sample " << i);
        REQUIRE(pair.outA[i] == pair.outB[i]);
    }
    CHECK(pair.a->status().block.hearLive == 0);
}

TEST_CASE("window processor: the monitor trim scales TAPE's live output only", "[deck][window-v2]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    RealTimePair pair;
    pair.a = deck(pair.head, R"({"ringSec": 10, "monitorTrimDb": -6})");
    pair.b = deck(pair.head, R"({"ringSec": 10})");
    for (auto* p : {pair.a.get(), pair.b.get()})
    {
        p->setMode(DeckMode::Tape);
        p->setSpeedCents(units::centsFromRatio(140.0 / 150.0));
    }
    pair.run(400, 40, [&pair](int i) {
        if (i == 0)
        {
            // The peaks from here on: the trim glides in over the first 5 ms after the prepare.
            (void) pair.a->takeOutputPeak();
            (void) pair.b->takeOutputPeak();
        }
    });
    REQUIRE(pair.outA.size() == pair.outB.size());
    CHECK(pair.a->status().block.monitorTrimDb < -5.99);
    const float gain = static_cast<float>(std::pow(10.0, -6.0 / 20.0));
    for (std::size_t i = kBlock; i < pair.outA.size(); ++i)
    {
        INFO("sample " << i);
        REQUIRE(pair.outA[i] == pair.outB[i] * gain);
    }
    // The output peak the window shows is what goes out, after the trim.
    CHECK(pair.a->takeOutputPeak() < 0.55f * pair.b->takeOutputPeak());

    // In THRU the trim does nothing: the input, 66 samples late.
    {
        Head head;
        auto thru = deck(head, R"({"monitorTrimDb": -6})");
        std::vector<float> out;
        std::thread worker([&] {
            head.playing = true;
            for (int i = 0; i < 4; ++i)
                runBlock(*thru, static_cast<std::int64_t>(i) * kBlock, &out);
        });
        worker.join();
        for (std::size_t i = kL; i < out.size(); ++i)
            REQUIRE(out[i] == inputAt(static_cast<std::int64_t>(i) - kL, 0));
        CHECK(thru->status().block.monitorTrimDb == 0.0);
    }
}

TEST_CASE("window processor: neither the trim nor hold to hear live reaches a render", "[deck][window-v2]")
{
    // Blocks on the message thread are a render (detector 2); the EFFECT role renders what TAPE plays.
    const juce::ScopedJuceInitialiser_GUI juce;
    Head head;
    auto a = deck(head, R"({"ringSec": 10, "exportRole": "EFFECT", "monitorTrimDb": -6})");
    auto b = deck(head, R"({"ringSec": 10, "exportRole": "EFFECT"})");
    for (auto* p : {a.get(), b.get()})
    {
        p->setMode(DeckMode::Tape);
        p->setSpeedCents(units::centsFromRatio(140.0 / 150.0));
    }
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    std::int64_t first = 0;
    while ((a->status().block.ringReady == 0 || b->status().block.ringReady == 0) && std::chrono::steady_clock::now() < until)
    {
        runBlock(*a, first, nullptr);
        runBlock(*b, first, nullptr);
        first += kBlock;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    a->setHearLive(true);
    head.playing = true;
    std::vector<float> outA;
    std::vector<float> outB;
    for (int i = 0; i < 40; ++i)
    {
        runBlock(*a, first, &outA);
        runBlock(*b, first, &outB);
        first += kBlock;
        head.ppq = head.ppq.load() + kBlock * 140.0 / 60.0 / kFs;
    }
    REQUIRE(a->status().block.rendering == 1);
    CHECK(a->status().block.hearLive == 0);
    CHECK(a->status().block.monitorTrimDb == 0.0);
    CHECK(outA == outB);
}

namespace
{
    // The blocks of a render on this thread (EFFECT role: TAPE plays), as the gesture tests of T3.04 drive it.
    struct RenderDeck
    {
        Head head;
        std::unique_ptr<Processor> p;
        std::int64_t first = 0;

        explicit RenderDeck(const char* settings)
        {
            p = deck(head, settings);
            p->setMode(DeckMode::Tape);
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            while (p->status().block.ringReady == 0 && std::chrono::steady_clock::now() < until)
            {
                blocks(1);
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            REQUIRE(p->status().block.ringReady == 1);
            head.playing = true;
        }

        void blocks(int count)
        {
            for (int i = 0; i < count; ++i)
            {
                runBlock(*p, first, nullptr);
                first += kBlock;
                if (head.playing)
                {
                    double next = head.ppq.load() + kBlock * 140.0 / 60.0 / kFs;
                    if (head.looping && next >= head.loopEnd)
                        next -= head.loopEnd - head.loopStart;
                    head.ppq = next;
                }
            }
        }
    };

    struct GestureCounter final : juce::AudioProcessorListener
    {
        int begins = 0;
        int ends = 0;
        int changes = 0;
        void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override { ++changes; }
        void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails&) override {}
        void audioProcessorParameterChangeGestureBegin(juce::AudioProcessor*, int) override { ++begins; }
        void audioProcessorParameterChangeGestureEnd(juce::AudioProcessor*, int) override { ++ends; }
    };
}

TEST_CASE("window processor: the loop control and Re-prime reach the engine and its loop comes back in the status",
          "[deck][window-v2]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    RenderDeck d(R"({"ringSec": 10, "exportRole": "EFFECT"})");
    d.head.looping = true;  // FL sends loop points from the first block (M4)
    d.blocks(20);
    auto b = d.p->status().block;
    CHECK(b.loopStatus == static_cast<int>(spool::LoopStatus::Seeded));
    CHECK(b.loopBeats == 4.0);
    CHECK(b.beatsPerBar == 4.0);

    // OFF: no loop tracking.
    apply(*d.p, R"({"loopSlip": "OFF"})");
    d.blocks(4);
    CHECK(d.p->status().block.loopStatus == static_cast<int>(spool::LoopStatus::None));

    // TYPED 2 bars: source 3, eight beats.
    apply(*d.p, R"({"loopSlip": "TYPED", "loopBars": 2})");
    d.blocks(4);
    b = d.p->status().block;
    CHECK(b.loopSource == static_cast<int>(spool::LoopSource::Typed));
    CHECK(b.loopBeats == 8.0);
    CHECK(b.loopSamples > 0.0);

    // Re-prime: once per press.
    const auto before = d.p->status().block.reprimes;
    d.p->requestReprime();
    d.blocks(3);
    CHECK(d.p->status().block.reprimes == before + 1);
}

TEST_CASE("window processor: the gesture buttons set their parameters inside host gestures", "[deck][window-v2]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    RenderDeck d(R"({"ringSec": 10, "exportRole": "EFFECT"})");
    d.blocks(10);
    GestureCounter host;
    d.p->addListener(&host);

    // Dip: a press. The parameter is off again at once, the latch keeps the edge for the next block.
    d.p->pressGesture(Processor::GestureButton::Dip);
    CHECK_FALSE(d.p->gestureSwitch(Processor::GestureButton::Dip));
    CHECK(host.begins == 1);
    CHECK(host.ends == 1);
    CHECK(host.changes == 2);
    d.blocks(2);
    CHECK(d.p->status().block.dips == 1);
    CHECK(d.p->status().block.engineState == static_cast<int>(EngineState::Gesture));
    CHECK(d.p->status().block.gesture != 0);

    // Stop: a switch, held on until let go.
    d.blocks(400);  // past the dip and its catch-up
    d.p->setGestureSwitch(Processor::GestureButton::Stop, true);
    CHECK(d.p->gestureSwitch(Processor::GestureButton::Stop));
    d.p->setGestureSwitch(Processor::GestureButton::Stop, true);  // no second edit
    CHECK(host.begins == 2);
    d.blocks(2);
    CHECK(d.p->status().block.gestureStops == 1);
    d.p->setGestureSwitch(Processor::GestureButton::Stop, false);
    CHECK(host.begins == 3);
    CHECK_FALSE(d.p->gestureSwitch(Processor::GestureButton::Stop));

    // Return: a press of the quantised `return` parameter.
    d.blocks(200);
    d.p->pressGesture(Processor::GestureButton::Return);
    CHECK_FALSE(d.p->gestureSwitch(Processor::GestureButton::Return));
    CHECK(host.begins == 4);

    // Bend: held as one gesture, back to 0 when let go.
    d.p->beginBend(1.0);
    d.p->beginBend(0.5);
    CHECK(host.begins == 5);
    CHECK(d.p->settings().bend == 0.5);
    d.blocks(40);
    CHECK(std::abs(d.p->status().block.bendFactor - 1.02) < 1e-9);
    d.p->endBend();
    CHECK(host.ends == 5);
    CHECK(d.p->settings().bend == 0.0);
    d.p->removeListener(&host);
}
