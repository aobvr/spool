// The Deck's ring and its hand-over (T1.07; DESIGN 6.6.1, 6.11): one allocation per channel with mirrored guard
// zones, built and page-touched on a worker, published to the audio thread by pointer, handed back and freed off
// it. Until a ring arrives the Deck stays IDLE, and taking one inside process() allocates nothing.

#include "alloc_counter.h"
#include "deck_harness.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/SourceRing.h"
#include "spool_core/Units.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <thread>

using namespace spool;
using namespace spool::test::deck;

namespace
{
    // Polls `done` for up to `seconds`, sleeping a millisecond between tries.
    template <typename Done>
    bool waitFor(Done done, double seconds = 10.0)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
        while (!done())
        {
            if (std::chrono::steady_clock::now() > until)
                return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }
}

TEST_CASE("SourceRing: a pointer reads kGuard frames either side of its index across the wrap", "[corridor][ring]")
{
    constexpr std::int64_t kCapacity = 2 * SourceRing::kGuard + 37;
    SourceRing ring(kCapacity);
    ring.restart(-100);
    for (std::int64_t i = -100; i < -100 + 3 * kCapacity; ++i)
        ring.push(static_cast<float>(i), -static_cast<float>(i));

    CHECK(ring.nextIndex() == -100 + 3 * kCapacity);
    CHECK(ring.oldestIndex() == ring.nextIndex() - kCapacity);

    std::size_t wrong = 0;
    std::size_t checked = 0;
    for (std::int64_t i = ring.oldestIndex(); i < ring.nextIndex(); ++i)
    {
        const float* l = ring.left(i);
        const float* r = ring.right(i);
        for (std::int64_t j = -SourceRing::kGuard; j <= SourceRing::kGuard; ++j)
        {
            const std::int64_t at = i + j;
            if (at < ring.oldestIndex() || at >= ring.nextIndex())
                continue;
            ++checked;
            if (l[j] != static_cast<float>(at) || r[j] != -static_cast<float>(at))
                ++wrong;
        }
    }
    CHECK(checked > 100000);
    CHECK(wrong == 0);
}

TEST_CASE("SourceRing: built zeroed on the calling thread with the capacity asked for", "[corridor][ring]")
{
    SourceRing ring(4096);
    CHECK(ring.capacity() == 4096);
    CHECK(ring.builtOn() == std::this_thread::get_id());
    ring.restart(0);
    std::size_t nonZero = 0;
    for (std::int64_t i = 0; i < 4096; ++i)
        for (std::int64_t j = -SourceRing::kGuard; j <= SourceRing::kGuard; ++j)
            if (ring.left(i)[j] != 0.0f || ring.right(i)[j] != 0.0f)
                ++nonZero;
    CHECK(nonZero == 0);
    CHECK_THROWS_AS(SourceRing(2 * SourceRing::kGuard - 1), std::invalid_argument);
}

TEST_CASE("RingMailbox: offers take gives back and frees", "[corridor][ring]")
{
    RingMailbox box;
    CHECK_FALSE(box.hasOffer());
    CHECK(box.take() == nullptr);

    box.offer(std::make_unique<SourceRing>(1024));
    CHECK(box.hasOffer());
    // A second offer before the first was taken displaces it (and frees it there, off the audio thread).
    auto second = std::make_unique<SourceRing>(2048);
    const SourceRing* expected = second.get();
    box.offer(std::move(second));
    SourceRing* taken = box.take();
    CHECK(taken == expected);
    CHECK_FALSE(box.hasOffer());
    CHECK(box.take() == nullptr);

    CHECK(box.canGiveBack());
    CHECK(box.giveBack(taken));
    CHECK(box.hasReturned());
    CHECK_FALSE(box.canGiveBack());
    auto third = std::make_unique<SourceRing>(1024);
    CHECK_FALSE(box.giveBack(third.get())); // the slot is full: the ring stays with the caller
    CHECK(box.freeReturned());
    CHECK_FALSE(box.freeReturned());
    CHECK(box.canGiveBack());
}

TEST_CASE("RingMailbox: offers and returns race safely between two threads", "[corridor][ring]")
{
    // One thread offers rings and frees the returned ones while another takes each ring and hands it back, as a
    // worker and the audio thread would. Every ring ends up freed exactly once: displaced by a newer offer,
    // freed after its return, or freed by the mailbox at the end.
    constexpr int kRings = 2000;
    RingMailbox box;
    std::atomic<bool> done{false};
    std::atomic<int> taken{0};
    std::thread audio([&] {
        SourceRing* held = nullptr;
        while (!done.load(std::memory_order_acquire) || box.hasOffer() || held != nullptr)
        {
            if (held != nullptr && box.giveBack(held))
                held = nullptr;
            if (held == nullptr && box.canGiveBack())
                if (SourceRing* ring = box.take())
                {
                    ring->restart(0);
                    ring->push(1.0f, 1.0f); // touch it: a freed ring here would be a use after free
                    held = ring;
                    taken.fetch_add(1, std::memory_order_relaxed);
                }
            std::this_thread::yield();
        }
    });
    for (int i = 0; i < kRings; ++i)
    {
        box.offer(std::make_unique<SourceRing>(SourceRing::kGuard * 2));
        (void)box.freeReturned();
        if (i % 16 == 0)
            std::this_thread::yield();
    }
    done.store(true, std::memory_order_release);
    while (box.hasReturned() || box.hasOffer())
    {
        (void)box.freeReturned();
        std::this_thread::yield();
    }
    audio.join();
    (void)box.freeReturned();
    CHECK(taken.load() > 0);
    CHECK(taken.load() <= kRings);
    CHECK_FALSE(box.hasOffer());
}

TEST_CASE("SourceRingWorker: builds rings on its own thread and frees the ones given back", "[corridor][ring]")
{
    RingMailbox box;
    {
        SourceRingWorker worker(box);
        const std::int64_t frames = CorridorEngine::ringFramesFor(10.0, 48000.0);
        worker.request(frames);
        REQUIRE(waitFor([&] { return box.hasOffer(); }));
        SourceRing* ring = box.take();
        REQUIRE(ring != nullptr);
        CHECK(ring->builtOn() != std::this_thread::get_id());
        CHECK(ring->capacity() == frames);
        CHECK(worker.built() == 1);
        CHECK_FALSE(worker.failed());

        REQUIRE(box.giveBack(ring));
        CHECK(waitFor([&] { return !box.hasReturned(); }));

        // A size the ring refuses fails on the worker, without escaping it.
        worker.request(1);
        CHECK(waitFor([&] { return worker.failed(); }));
        CHECK_FALSE(box.hasOffer());
    } // the worker is joined here
}

TEST_CASE("Corridor: TAPE stays IDLE until the worker's ring arrives, and adopting it allocates nothing", "[corridor][ring]")
{
    constexpr int kBlock = 512;
    CorridorEngine engine;
    SourceRingWorker worker(engine.ringMailbox());
    engine.prepare(kFs, kBlock);

    const Stereo in = noise(static_cast<std::size_t>(kBlock), 3);
    Stereo out(static_cast<std::size_t>(kBlock));
    DeckTransport t;
    t.playing = true;
    t.hasTempo = true;
    t.bpm = 140.0;
    DeckControls c;
    c.tape = true;
    c.speedCents = units::centsFromRatio(14.0 / 15.0);

    std::uint64_t allocations = 0;
    auto block = [&] {
        spool::test::AllocationCounter counter;
        engine.process(in.left.data(), in.right.data(), out.left.data(), out.right.data(), kBlock, t, c);
        allocations += counter.allocations();
    };

    for (int i = 0; i < 8; ++i)
        block();
    CHECK(engine.status().state == CorridorState::Idle);
    CHECK_FALSE(engine.status().ringReady);
    CHECK(engine.status().tapeRequested);

    worker.request(CorridorEngine::ringFramesFor(10.0, kFs));
    const bool adopted = waitFor([&] {
        block();
        return engine.status().ringReady;
    });
    REQUIRE(adopted);
    const std::int64_t adoptedAt = engine.written() - kBlock;
    for (int i = 0; i < 200; ++i)
        block();
    CHECK(engine.status().state == CorridorState::Behind);
    CHECK(engine.status().ringsAdopted == 1);
    // The head starts at rest when the ring is adopted, and the lag grows from there at 1 - 14/15 per sample.
    const double expectedLag = static_cast<double>(engine.written() - adoptedAt) / 15.0;
    CHECK(std::abs(engine.status().lag - expectedLag) < 1.0);

    // A second ring (another size) is not taken while the TAPE backlog is being heard. It is taken once the stop's
    // flush has finished (the stop fade still reads the first ring), and the first goes back through the mailbox
    // to be freed by the worker.
    worker.request(CorridorEngine::ringFramesFor(12.0, kFs));
    REQUIRE(waitFor([&] { return worker.built() == 2; }));
    for (int i = 0; i < 20; ++i)
        block();
    CHECK(engine.status().ringsAdopted == 1);
    t.playing = false;
    block(); // the stop: a 10 ms flush on the first ring
    block();
    CHECK(engine.status().ringsAdopted == 2);
    CHECK(engine.status().corridor == CorridorEngine::ringFramesFor(12.0, kFs) - CorridorEngine::ringSlackFrames(kFs));
    CHECK(waitFor([&] { return !engine.ringMailbox().hasReturned(); }));

    CHECK(allocations == 0);
}
