// The Deck processor's gesture wiring (T3.04; DESIGN 6.7, 6.14), in process:
//   - a gesture switch turned on and off again between two blocks (as the window's button, or a host's edit, may do) is
//     still a press: the parameter listener latches it;
//   - restoring a state whose stop switch is on presses nothing.
// The processor is driven on this thread, the message thread, so it takes the calls for a render (detector 2); the
// EFFECT role makes a render play TAPE, as in the fake host's fast runs.

#include "Processor.h"
#include "deck_test_support.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <memory>
#include <thread>

using namespace spool::deck;

namespace
{
    constexpr int kGesture = 11; // spool::CorridorState::Gesture
    constexpr double kFs = 48000.0;
    constexpr int kBlock = 512;

    class Head final : public juce::AudioPlayHead
    {
    public:
        bool playing = false;
        double ppq = 0.0;

        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying(playing);
            info.setPpqPosition(ppq);
            info.setBpm(140.0);
            return info;
        }
    };

    void block(Processor& p, Head& head)
    {
        juce::AudioBuffer<float> buffer(2, kBlock);
        for (int c = 0; c < 2; ++c)
            for (int n = 0; n < kBlock; ++n)
                buffer.setSample(c, n, 0.25f * std::sin(0.01f * static_cast<float>(n + c)));
        juce::MidiBuffer midi;
        {
            const juce::ScopedLock lock(p.getCallbackLock());
            p.processBlock(buffer, midi);
        }
        if (head.playing)
            head.ppq += kBlock * 140.0 / 60.0 / kFs;
    }

    // A Deck in TAPE at unity with its ring, playing.
    std::unique_ptr<Processor> playingDeck(Head& head)
    {
        auto p = std::make_unique<Processor>();
        p->setPlayHead(&head);
        p->prepareToPlay(kFs, kBlock);
        juce::DynamicObject::Ptr settings = new juce::DynamicObject();
        settings->setProperty("exportRole", "EFFECT");
        settings->setProperty("restoreTape", true);
        REQUIRE(p->applySettings(juce::var(settings.get())));
        p->setMode(DeckMode::Tape);
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (p->status().block.ringReady == 0 && std::chrono::steady_clock::now() < until)
        {
            block(*p, head);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        REQUIRE(p->status().block.ringReady == 1);
        head.playing = true;
        for (int i = 0; i < 20; ++i)
            block(*p, head);
        REQUIRE(p->status().block.engineState == static_cast<int>(EngineState::Locked));
        return p;
    }
}

TEST_CASE("processor: a gesture switch on and off between two blocks is still a press", "[deck][processor][gesture]")
{
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const spool::test::deck::LogFolder logs("gesture-press");
    Head head;
    auto p = playingDeck(head);
    auto* stop = p->getParameters()[1];
    REQUIRE(stop->getName(32) == "Tape stop");

    // Between two blocks: on, then off. The block after sees the switch off, but the press was latched: the tape
    // stops, then starts again (6.7).
    stop->setValueNotifyingHost(1.0f);
    stop->setValueNotifyingHost(0.0f);
    block(*p, head);
    CHECK(p->status().block.engineState == kGesture);

    // The same for Dip.
    for (int i = 0; i < 200; ++i)
        block(*p, head);
    REQUIRE(p->status().block.engineState != kGesture);
    auto* dip = p->getParameters()[2];
    dip->setValueNotifyingHost(1.0f);
    dip->setValueNotifyingHost(0.0f);
    block(*p, head);
    CHECK(p->status().block.engineState == kGesture);
}

TEST_CASE("processor: bend is the parameter times the window's bend range", "[deck][processor][gesture]")
{
    // 6.7, 6.14: bend -1 .. +1 is a fraction of bendRangePct. At +1 with an 8 % range the requested rate is 1.08 once
    // its 10 ms glide is over; at -0.5, 0.96.
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const spool::test::deck::LogFolder logs("gesture-bend");
    Head head;
    auto p = playingDeck(head);
    juce::DynamicObject::Ptr settings = new juce::DynamicObject();
    settings->setProperty("bendRangePct", 8.0);
    REQUIRE(p->applySettings(juce::var(settings.get())));
    auto* bend = p->getParameters()[3];
    REQUIRE(bend->getName(32) == "Bend");
    bend->setValueNotifyingHost(1.0f); // normalised 1: +1
    for (int i = 0; i < 4; ++i)
        block(*p, head);
    CHECK(std::abs(p->status().block.requestedRate - 1.08) < 1e-12);
    bend->setValueNotifyingHost(0.25f); // -0.5
    for (int i = 0; i < 4; ++i)
        block(*p, head);
    CHECK(std::abs(p->status().block.requestedRate - 0.96) < 1e-12);
}

TEST_CASE("processor: restoring a state with the stop switch on presses nothing", "[deck][processor][gesture]")
{
    const juce::ScopedJuceInitialiser_GUI juceRuntime;
    const spool::test::deck::LogFolder logs("gesture-restore");

    // A state saved with the switch on (in TAPE, reopening in TAPE).
    juce::MemoryBlock saved;
    {
        Head idle;
        Processor source;
        source.setPlayHead(&idle);
        juce::DynamicObject::Ptr settings = new juce::DynamicObject();
        settings->setProperty("restoreTape", true);
        settings->setProperty("exportRole", "EFFECT");
        REQUIRE(source.applySettings(juce::var(settings.get())));
        source.setMode(DeckMode::Tape);
        source.getParameters()[1]->setValueNotifyingHost(1.0f);
        source.getStateInformation(saved);
    }

    Head head;
    auto p = playingDeck(head);
    p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    CHECK(p->settings().stop);
    for (int i = 0; i < 50; ++i)
    {
        block(*p, head);
        CHECK(p->status().block.engineState != kGesture);
    }
    CHECK(p->status().block.engineState == static_cast<int>(EngineState::Locked));

    // A press after it still acts: off, then on.
    auto* stop = p->getParameters()[1];
    stop->setValueNotifyingHost(0.0f);
    block(*p, head);
    CHECK(p->status().block.engineState == static_cast<int>(EngineState::Locked));
    stop->setValueNotifyingHost(1.0f);
    block(*p, head);
    CHECK(p->status().block.engineState == kGesture);
}
