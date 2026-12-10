// DESIGN 13.4 #3 (PLAN T1.09): 150 -> 140 for 180 s.
// Pass: the output equals the offline resample of the input (band-limited compare); the lag is 12.000 s at the end.
//
// TAPE at 1200 log2(140/150) c, typed (the window's RESULT 140 at SOURCE 150), so the Deck keeps the exact double
// and r = 14/15 to a few ulps. The input is a sum of partials up to 16 kHz under a long gate, whose exact value is
// known at any position, so "the offline resample" is the signal itself at each output sample's source position,
// p(n) = n r - 66 (the head starts at rest, 66 samples back, as the transport starts with the first sample). That is
// a stricter reference than a second resampler (as in deck_13_file_print.cpp). EFFECT role: see deck_support.h.

#include "deck_support.h"

#include <format>

using namespace deckscenario;

namespace
{
    // The 64-tap live reader against the exact signal. The first run measured -111.7 dB rms and -110.1 to -110.3 dB
    // peak in all three windows (T1.05 found the same floor at core level); the limits keep about 5 dB of margin and
    // are well inside 13.3's -100 dB for the reader.
    constexpr double kMaxRmsDb = -106.0;
    constexpr double kMaxPeakDb = -105.0;

    // The run's output against the signal at the source positions, over [begin, end), both channels.
    spool::testaudio::Residual compare(const std::vector<std::vector<float>>& output, const Partials& source, double rate,
                                       std::size_t begin, std::size_t end)
    {
        std::vector<spool::testaudio::Residual> channels;
        for (int c = 0; c < 2; ++c)
        {
            std::vector<double> ideal(end - begin);
            std::vector<double> test(end - begin);
            for (std::size_t n = begin; n < end; ++n)
            {
                ideal[n - begin] = source.at(c, static_cast<double>(n) * rate - kLatency);
                test[n - begin] = output[static_cast<std::size_t>(c)][n];
            }
            channels.push_back(spool::testaudio::residual(ideal, test));
        }
        return spool::testaudio::combineResiduals(channels);
    }
}

TEST_CASE("deck.3", "[fakehost-deck]")
{
    useLogFolder("deck.3");
    constexpr std::int64_t total = 180 * 48000; // 8,640,000 samples
    const double cents = 1200.0 * std::log2(140.0 / 150.0);
    const double rate = ratioFromCents(cents);
    const Partials source = makePartials(static_cast<double>(total) + 48000.0, 0.15, 303);

    FakeHost host;
    REQUIRE(host.load(scenario::requireBundle("deck")));
    const Channel channel(host);
    REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
    channel.settings(R"({"exportRole":"EFFECT"})");
    channel.command(TestCommand::SetSpeedCents, cents);
    channel.command(TestCommand::SetMode, 1.0);
    REQUIRE(channel.waitForRing(host));

    const auto transport = Transport(kFs).tempo(150.0).play();
    const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, total), .input = input(source)});
    INFO(host.report());
    CHECK(run.ok());
    REQUIRE(run.samples == total);

    // The lag after 180 s at 14/15: 12.000 s, within one sample (13.3 "Corridor", 13.4 #3).
    const DeckStatus s = channel.status();
    const double expectedLag = static_cast<double>(total) * (1.0 - rate);
    CAPTURE(s.block.lag, expectedLag, s.block.lag / kFs);
    CHECK(std::abs(s.block.lag - expectedLag) < 1.0);
    CHECK(std::format("{:.3f}", s.block.lag / kFs) == "12.000");
    CHECK(s.block.speedCents == cents);  // the typed double, not the parameter's float
    CHECK(s.block.engineState == static_cast<int>(EngineState::Behind));
    CHECK(s.block.seeks == 0);
    CHECK(s.block.ringFulls == 0);
    CHECK(s.block.wallViolations == 0);

    // The output against the exact signal at the source positions: the start (the gate opens 100 ms in), 20 s from
    // the middle, and the last 2 s.
    struct Window
    {
        const char* name;
        std::size_t begin;
        std::size_t end;
    };
    const std::size_t n = static_cast<std::size_t>(total);
    for (const Window& w : {Window{"start", 0, 96000}, Window{"middle", n / 2, n / 2 + 20 * 48000}, Window{"end", n - 96000, n}})
    {
        const auto r = compare(run.output, source, rate, w.begin, w.end);
        INFO(w.name << ": rms " << r.rmsDbRelative() << " dB, peak " << r.peakDbRelative() << " dB against the signal, at "
                    << r.peakIndex);
        CHECK(r.rmsDbRelative() <= kMaxRmsDb);
        CHECK(r.peakDbRelative() <= kMaxPeakDb);
    }

    CHECK(host.release());
    host.unload();
    CHECK(host.errors().empty());
    CHECK(host.juceAssertions() == 0);
}
