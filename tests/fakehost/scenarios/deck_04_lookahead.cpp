// DESIGN 13.4 #4 (PLAN T3.03): 140 -> 150 with 1.5 s lookahead.
// Pass: runs LA / (r - 1) minus the sag, within one sample; BANK counts down; the rate glides continuously to 1;
// STARVED is raised; the output is never earlier than 66 samples.
//
// TAPE at 1200 log2(150/140) c, typed, so r = 15/14 to a few ulps; the lookahead 1.5 s, not reported (the default).
// The play starts with the first sample: the output is silent for 66 + LA while the bank fills (6.6.2), then the head
// plays from the input's first sample at r, the bank (d - 66) shrinking (r - 1) a sample. The input is a sum of partials
// whose exact value is known at any position, so the head's whole trajectory is checked against the signal itself: in
// BANK the output is the signal at (n - 66 - LA) r, never later than n - 66; after the sag the input 66 late, bit for
// bit. The run is cut into pieces so the status can be read along the way. EFFECT role (see deck_support.h): the fast
// run is taken for a render after 2 s, which drops an unreported lookahead from d0 but leaves the bank as it is.
//
// Also here, the offline rule at plugin level (6.6.1, FL 26.2 M5): FL removes exactly the reported latency from the
// export's head, so a render keeps a reported lookahead as delay (FL's file is the input 66 + LA late, in the MASTER role
// as in the EFFECT role) and ignores an unreported one (66 late).

#include "deck_support.h"

#include <string>

using namespace deckscenario;

namespace
{
    // The run's output against the signal at the head's positions p(n) = (n - first) r, over [begin, end), both channels.
    spool::testaudio::Residual compareBank(const Channels& output, const Partials& source, double rate, std::int64_t first,
                                           std::size_t begin, std::size_t end)
    {
        std::vector<spool::testaudio::Residual> channels;
        for (int c = 0; c < 2; ++c)
        {
            std::vector<double> ideal(end - begin);
            std::vector<double> test(end - begin);
            for (std::size_t n = begin; n < end; ++n)
            {
                ideal[n - begin] = source.at(c, static_cast<double>(static_cast<std::int64_t>(n) - first) * rate);
                test[n - begin] = output[static_cast<std::size_t>(c)][n];
            }
            channels.push_back(spool::testaudio::residual(ideal, test));
        }
        return spool::testaudio::combineResiduals(channels);
    }

    // The input as the fake host feeds it (the generator's floats).
    Channels inputOf(const Partials& source, std::int64_t frames)
    {
        Channels in(2, std::vector<float>(static_cast<std::size_t>(frames)));
        for (int c = 0; c < 2; ++c)
            for (std::int64_t n = 0; n < frames; ++n)
                in[static_cast<std::size_t>(c)][static_cast<std::size_t>(n)] = static_cast<float>(source.at(c, static_cast<double>(n)));
        return in;
    }

    void finish(FakeHost& host)
    {
        checkNoAllocations(host);
        CHECK(host.release());
        host.unload();
        CHECK(host.errors().empty());
        CHECK(host.juceAssertions() == 0);
    }
}

TEST_CASE("deck.4", "[fakehost-deck]")
{
    useLogFolder("deck.4");

    SECTION("140 -> 150 with a 1.5 s lookahead")
    {
        const double cents = 1200.0 * std::log2(150.0 / 140.0);
        const double rate = ratioFromCents(cents);
        constexpr std::int64_t la = 72000;            // 1.5 s
        constexpr std::int64_t first = kLatency + la; // the first note
        constexpr std::int64_t sagLength = 2400;
        const double lifetime = static_cast<double>(la) / (rate - 1.0) - static_cast<double>(sagLength) / 2.0;
        const std::int64_t sagAt = first + std::llround(lifetime); // 1,078,866
        const std::int64_t total = sagAt + sagLength + 48000;      // and 1 s of STARVED
        const Partials source = makePartials(static_cast<double>(total) + 48000.0, 0.15, 404);

        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        channel.settings(R"({"exportRole":"EFFECT","lookaheadSec":1.5})");
        channel.command(TestCommand::SetSpeedCents, cents);
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));

        // The run in pieces, the status read at each piece's end.
        const auto transport = Transport(kFs).tempo(140.0).play();
        const std::vector<std::int64_t> ends{first - 1000, first + 4800, 8 * 48000, 14 * 48000, 20 * 48000,
                                             sagAt + 600, sagAt + 1200, sagAt + 1800, total};
        Channels output(2);
        std::vector<DeckStatus> statuses;
        std::int64_t at = 0;
        for (const std::int64_t end : ends)
        {
            const auto run = host.run({.transport = &transport,
                                       .blocks = BlockPlan::flLike(transport, end - at, 96, 512, true, at),
                                       .input = input(source), .startSample = at});
            INFO(host.report());
            REQUIRE(run.ok());
            for (int c = 0; c < 2; ++c)
                output[static_cast<std::size_t>(c)].insert(output[static_cast<std::size_t>(c)].end(),
                                                           run.output[static_cast<std::size_t>(c)].begin(),
                                                           run.output[static_cast<std::size_t>(c)].end());
            statuses.push_back(channel.status());
            at = end;
        }
        REQUIRE(output[0].size() == static_cast<std::size_t>(total));

        // PRE-ROLL: silence while the bank fills. (spool::CorridorState::PreRoll is 10; DeckStatus.h's EngineState gains
        // it with the window's task, T3.07, and the fake host does not link spool_core.)
        const DeckStatus& filling = statuses[0];
        CHECK(filling.block.engineState == 10);
        CHECK(filling.block.bank == static_cast<double>(la));
        CHECK(maxAbs(output, 0, static_cast<std::size_t>(first)) == 0.0);

        // BANK counts down from LA at (r - 1) a sample, from the first note.
        double previousBank = static_cast<double>(la) + 1.0;
        for (std::size_t i = 1; i <= 4; ++i)
        {
            const DeckStatus& s = statuses[i];
            INFO("at " << ends[i] << ": bank " << s.block.bank);
            CHECK(s.block.engineState == static_cast<int>(EngineState::Bank));
            const double expected = static_cast<double>(la) - (rate - 1.0) * static_cast<double>(ends[i] - first);
            CHECK(std::abs(s.block.bank - expected) < 1e-6);
            CHECK(s.block.bank < previousBank);
            CHECK(s.block.playedRate == s.block.requestedRate);
            CHECK(std::abs(s.block.requestedRate - rate) < 1e-12);
            previousBank = s.block.bank;
        }

        // The sag: the rate glides continuously from r to 1 over T, falling at every reading.
        const DeckStatus& sag1 = statuses[5];
        const DeckStatus& sag2 = statuses[6];
        const DeckStatus& sag3 = statuses[7];
        CHECK(sag1.block.playedRate < rate);
        CHECK(sag2.block.playedRate < sag1.block.playedRate);
        CHECK(sag3.block.playedRate < sag2.block.playedRate);
        CHECK(sag3.block.playedRate > 1.0);

        // The bank ran LA / (r - 1) less the sag from the first note, within one sample; then STARVED.
        const DeckStatus& last = statuses.back();
        CAPTURE(last.block.sagStartedAt, sagAt, lifetime);
        CHECK(last.block.sags == 1);
        CHECK(std::abs(static_cast<double>(last.block.sagStartedAt - first) - lifetime) <= 1.0);
        CHECK(last.block.engineState == static_cast<int>(EngineState::Starved));
        CHECK(last.block.bank == 0.0);
        CHECK(last.block.playedRate == 1.0);
        CHECK(last.block.wallViolations == 0);
        CHECK(last.block.seeks == 0);

        // Never earlier than 66 samples: in BANK the output is the signal at (n - first) r, which never passes n - 66; from
        // the landing on, the input 66 samples late, bit for bit.
        const auto bank = compareBank(output, source, rate, first, static_cast<std::size_t>(first + 9600),
                                      static_cast<std::size_t>(last.block.sagStartedAt - 64));
        // The 64-tap reader's floor: the first run measured -114.3 dB rms and -114.2 dB peak; the limits keep about 6 dB of
        // margin, as deck.3's do.
        INFO("BANK: rms " << bank.rmsDbRelative() << " dB, peak " << bank.peakDbRelative() << " dB against the signal");
        CHECK(bank.rmsDbRelative() <= -108.0);
        CHECK(bank.peakDbRelative() <= -108.0);
        const Channels in = inputOf(source, total);
        CHECK(firstDelayMismatch(output, in, kLatency, static_cast<std::size_t>(last.block.sagStartedAt + sagLength)) == -1);

        host.idle(std::chrono::milliseconds(150)); // the Deck's timer writes the log
        CHECK(logged(host, "state PRE-ROLL -> BANK at w=" + std::to_string(first)));
        CHECK(logged(host, "state BANK -> STARVED at w=" + std::to_string(last.block.sagStartedAt + sagLength)));
        finish(host);
    }

    SECTION("an offline render ignores an unreported lookahead and keeps a reported one as delay")
    {
        struct Case
        {
            const char* name;
            const char* settings;
            double cents;
            std::int64_t delay;
            bool masterOverride;
            bool tapeEngaged;
        };
        const double held = 1200.0 * std::log2(150.0 / 140.0);
        constexpr std::int64_t la = 12000; // 0.25 s
        for (const Case& c : {Case{"MASTER role, reported", R"({"lookaheadSec":0.25,"reportLookahead":true})", held,
                                   kLatency + la, false, true},
                              Case{"MASTER role, not reported", R"({"lookaheadSec":0.25})", held, kLatency, true, false},
                              Case{"EFFECT role, reported", R"({"exportRole":"EFFECT","lookaheadSec":0.25,"reportLookahead":true})",
                                   0.0, kLatency + la, false, true},
                              Case{"EFFECT role, not reported", R"({"exportRole":"EFFECT","lookaheadSec":0.25})", 0.0,
                                   kLatency, false, true}})
        {
            INFO(c.name);
            FakeHost host;
            REQUIRE(host.load(scenario::requireBundle("deck")));
            std::unique_ptr<Channel> channel = std::make_unique<Channel>(host);
            REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
            channel->settings(c.settings);
            channel->command(TestCommand::SetSpeedCents, c.cents);
            channel->command(TestCommand::SetMode, 1.0);
            REQUIRE(channel->waitForRing(host));

            // Stopped in real time first: the lookahead is applied and the latency follows (6.13).
            const auto stopped = Transport(kFs).tempo(140.0);
            REQUIRE(host.run({.transport = &stopped, .blocks = BlockPlan::flLike(stopped, 12000)}).ok());
            host.idle(std::chrono::milliseconds(150));
            const bool reported = c.delay != kLatency;
            CHECK(host.latencySamples() == static_cast<std::uint32_t>(reported ? kLatency + la : kLatency));

            // The render: the offline flag at setup and on every block, the transport playing from its first sample.
            REQUIRE(host.release());
            REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512, .offline = true}));
            const std::int64_t total = 48000;
            const auto transport = Transport(kFs).tempo(140.0).play();
            const Channels in = noise(static_cast<std::size_t>(total), 0.5, 4040);
            const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total),
                                       .input = InputSource::buffer(in)});
            INFO(host.report());
            CHECK(run.ok());
            // FL's file after it removes the reported latency: the input from its first sample, so the output is the
            // input exactly as late as the latency, bit for bit.
            CHECK(firstDelayMismatch(run.output, in, c.delay) == -1);
            const DeckStatus s = channel->status();
            CHECK(s.block.rendering == 1);
            CHECK(s.block.lastRenderDetector == static_cast<int>(RenderDetector::OfflineFlag));
            CHECK(s.block.masterOverride == (c.masterOverride ? 1 : 0));
            CHECK(s.block.tapeEngaged == (c.tapeEngaged ? 1 : 0));
            if (c.tapeEngaged)
            {
                // TAPE at its offline rest; the held speed ignored in the MASTER role.
                CHECK(s.block.restLag == c.delay);
                CHECK(s.block.requestedRate == 1.0);
                CHECK(s.block.engineState == static_cast<int>(EngineState::Locked));
            }
            channel.reset();
            finish(host);
        }
    }
}
