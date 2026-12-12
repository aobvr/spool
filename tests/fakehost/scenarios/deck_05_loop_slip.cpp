// DESIGN 13.4 #5 (PLAN T3.02, T3.08): loop slip.
// Pass: 4 bars at 140 BPM (329,142.857 samples), wraps split and unsplit, with and without loop points, events placed on
// whole samples, then a pattern switch: the first backward jump is a provisional loop (no resync); splices 96 s apart,
// each correlation-checked; audio never older than one loop; the switch re-primes with the cause shown.
//
// The Deck is in TAPE at 1200 log2(15/14) c, typed before the play (r = 15/14, 140 -> 150), and every section plays from
// the loop's start in pieces that end on FL's 512-sample buffer edges, reading the window's status at each piece's end.
// EFFECT role (see deck_support.h). Until the first splice the head plays 1.00x at the wall, so the output is the input
// 66 samples late, bit for bit: PRIMING while the loop is not yet confirmed, LOOP from the sample the audio confirmed it.
// The first splice comes from the wall within a beat or so after that, and the head then plays at r, one loop back, until
// it meets the near wall 96 s later: 14 Lambda = 4,608,000 samples between splices made at the same place of the loop.
//
//   - FL 26.2 (M4): loop points from the first block, wraps on whole samples with the block cut there. The loop is Seeded
//     ("loop not yet known") until the first wrap, then provisional, then confirmed by the audio. The audio is exactly
//     periodic (24 partials at whole multiples of fs / Lambda, 60 Hz to 16 kHz), so a splice by Lambda leaves its phase
//     where it was: after the first splice the output is that signal at the head's position, q0 + r (n - n0), through
//     every later splice, compared band-limited against the exact signal; and through the first splice itself, whose
//     rise from 1.00x must start on a whole sample just after its crossfade for the fitted position to come out.
//   - The same with each wrap inside a block (unsplit).
//   - No loop points: STARVED until the first wrap (no loop is known), then the first backward jump is a provisional
//     loop. No seek, no resync: the output is still the input 66 samples late through the wrap. Each later wrap is held
//     one block before it counts, as a seek would be (6.6.5), and the state shows BANK for that one block.
//   - Events on whole samples: a noise clip restarted at each wrap, so the passes are whole-sample copies 329,142 or
//     329,143 samples apart. Each splice must find that whole lag and correlate at 1; the fixed Lambda would correlate
//     near 0.97 on this noise.
//   - Audio that stops repeating after the first splice: the near-wall splice correlates below 0.9 and is refused (LOOP
//     NOT REPEATING), the head plays at 1.00x at the wall (STARVED), and each retry a beat on is refused too.
//   - A pattern switch: after the first splice the loop points change to 2 bars with the position kept (M4). The loop
//     drops with the cause "pattern changed" (PRIMING), the head goes back to the wall (the output is the input 66 late
//     again), the 2-bar loop's next wrap re-primes it, and it splices again.
//
// The audio's age is d, the read head's lag behind the newest input. A splice is made in the last beat before the near
// wall's latest start (a bank of 966 samples at 15/14) and jumps one loop back, so d after it is at most
// L_D + Lambda + 966 + (r - 1) beat / r = 331,546.3 samples: a loop and 50 ms (T3.02 design note 8, which reads
// "never older than one loop" as this). d at a splice is bounded from the next piece end's status: between splices d
// falls (rate - 1) a sample, never faster than (r - 1).

#include "deck_support.h"

#include <functional>
#include <string>

using namespace deckscenario;

namespace
{
    constexpr double kBpm = 140.0;
    constexpr double kBeat = 60.0 * kFs / kBpm;         // 20,571.43 samples
    constexpr double kLoopBeats = 16.0;                 // 4 bars
    constexpr double kLambda = kLoopBeats * kBeat;      // 329,142.857 samples
    constexpr std::int64_t kSteady = 4608000;           // 14 Lambda: 96 s at 15/14
    constexpr double kNearBank = 966.0;                 // the near wall's latest splice start at 15/14 (T3.02)
    constexpr std::int64_t kPiece = 96 * 512;           // 1.024 s, on FL's buffer edges
    constexpr std::int64_t kCrossfade = 960;            // a splice's 20 ms (7.4)

    // spool::LoopStatus, LoopSource and LoopCause as DeckBlockStatus carries them (the fake host does not link spool_core).
    constexpr int kSeeded = 1;
    constexpr int kProvisional = 2;
    constexpr int kConfirmed = 3;
    constexpr int kHostPoints = 1;
    constexpr int kObservedWrap = 2;
    constexpr int kHostLoopChanged = 3;

    // Measured on 2026-12-12 over the three exactly periodic sections, in windows around each splice and away from them:
    // rms -112.94 dB and peak -111.74 dB at worst against the loop's own audio at the head's position, the same around a
    // splice as away from one (the 64-tap reader's floor for partials up to 16 kHz). The worst plus 1 dB, to the tenth
    // above.
    constexpr double kMaxLoopRmsDb = -111.9;
    constexpr double kMaxLoopPeakDb = -110.7;

    const double kCents = 1200.0 * std::log2(15.0 / 14.0);
    const double kRate = ratioFromCents(kCents);
    // The bound on the audio's age after a splice (see above).
    const double kMaxAge = kLatency + kLambda + kNearBank + (kRate - 1.0) * kBeat / kRate;

    // Partials at whole multiples of fs / period, from 60 Hz to 16 kHz, summed at any input position q: exactly periodic
    // in `period` samples, counted from `origin`.
    struct Periodic
    {
        double period = kLambda;
        double origin = 0.0;
        std::vector<double> harmonic;
        std::vector<double> amplitude;
        std::vector<double> phase;

        [[nodiscard]] double at(double q) const
        {
            const double cycles = (q - origin) / period;
            double x = 0.0;
            for (std::size_t k = 0; k < harmonic.size(); ++k)
            {
                double turns = harmonic[k] * cycles;
                turns -= std::floor(turns);
                x += amplitude[k] * std::sin(2.0 * std::numbers::pi * turns + phase[k]);
            }
            return x;
        }
    };

    Periodic periodic(double period, std::uint64_t seed, double origin = 0.0)
    {
        Periodic p;
        p.period = period;
        p.origin = origin;
        std::uint64_t state = seed;
        const double f0 = kFs / period;
        for (int k = 0; k < 24; ++k)
        {
            const double hz = 60.0 * std::pow(16000.0 / 60.0, spool::testaudio::nextUniform(state));
            p.harmonic.push_back(std::max(1.0, std::round(hz / f0)));
            p.amplitude.push_back(0.02);
            p.phase.push_back(2.0 * std::numbers::pi * spool::testaudio::nextUniform(state));
        }
        return p;
    }

    // The input, the same on both channels, by timeline sample.
    using Audio = std::function<float(std::int64_t)>;

    InputSource inputOf(Audio audio)
    {
        // The host fills each channel of a block in turn: the second channel copies what the first computed.
        struct Block
        {
            std::int64_t first = -1;
            std::vector<float> values;
        };
        auto last = std::make_shared<Block>();
        return InputSource::generator([audio = std::move(audio), last](std::int64_t first, std::int32_t count, std::int32_t, float* out) {
            if (last->first != first || last->values.size() != static_cast<std::size_t>(count))
            {
                last->values.resize(static_cast<std::size_t>(count));
                for (std::int32_t i = 0; i < count; ++i)
                    last->values[static_cast<std::size_t>(i)] = audio(first + i);
                last->first = first;
            }
            std::copy(last->values.begin(), last->values.end(), out);
        });
    }

    Audio periodicAudio(Periodic p)
    {
        return [p = std::move(p)](std::int64_t n) { return static_cast<float>(p.at(static_cast<double>(n))); };
    }

    struct Splice
    {
        std::int64_t at = 0;        // lastSpliceAt
        double correlation = 0.0;
        double age = 0.0;           // d at the splice, at most
        std::int64_t seenAt = 0;    // the piece end whose status showed it
    };

    struct Played
    {
        Channels output{2};
        std::vector<std::int64_t> ends;
        std::vector<DeckStatus> statuses;
        std::vector<Splice> splices;
    };

    // Plays [from, to) in pieces ending every kPiece samples of the timeline and at each of `extraEnds`, appending the
    // output, the status at each piece's end and each new splice to `p`.
    void play(FakeHost& host, const Channel& channel, const Transport& transport, const InputSource& input, bool split,
              std::int64_t from, std::int64_t to, std::vector<std::int64_t> extraEnds, Played& p)
    {
        std::vector<std::int64_t> ends = std::move(extraEnds);
        for (std::int64_t e = (from / kPiece + 1) * kPiece; e < to; e += kPiece)
            ends.push_back(e);
        ends.push_back(to);
        std::sort(ends.begin(), ends.end());
        ends.erase(std::unique(ends.begin(), ends.end()), ends.end());
        std::erase_if(ends, [&](std::int64_t e) { return e <= from || e > to; });

        std::int64_t at = from;
        for (const std::int64_t end : ends)
        {
            const auto run = host.run({.transport = &transport, .blocks = BlockPlan::flLike(transport, end - at, 96, 512, split, at),
                                       .input = input, .startSample = at});
            INFO(host.report());
            REQUIRE(run.ok());
            REQUIRE(run.samples == end - at);
            for (std::size_t c = 0; c < 2; ++c)
                p.output[c].insert(p.output[c].end(), run.output[c].begin(), run.output[c].end());
            const DeckStatus s = channel.status();
            const std::uint64_t before = p.statuses.empty() ? 0 : p.statuses.back().block.splices;
            if (s.block.splices != before)
            {
                INFO("piece " << at << " to " << end);
                REQUIRE(s.block.splices == before + 1); // one splice a piece at most: each is seen on its own
                Splice splice;
                splice.at = s.block.lastSpliceAt;
                splice.correlation = s.block.lastSpliceCorrelation;
                splice.age = s.block.bank + kLatency + (s.block.requestedRate - 1.0) * static_cast<double>(end - splice.at);
                splice.seenAt = end;
                p.splices.push_back(splice);
            }
            p.ends.push_back(end);
            p.statuses.push_back(s);
            at = end;
        }
    }

    // The status at the first piece end at or after `w`.
    const DeckStatus& statusAt(const Played& p, std::int64_t w)
    {
        for (std::size_t i = 0; i < p.ends.size(); ++i)
            if (p.ends[i] >= w)
                return p.statuses[i];
        FAIL("no piece ends at or after " << w);
        return p.statuses.back();
    }

    // The first output sample in [begin, end) that is not the input 66 samples late, bit for bit, or -1.
    std::int64_t firstNotDelayed(const Played& p, const Audio& audio, std::int64_t begin, std::int64_t end)
    {
        for (std::int64_t n = begin; n < end; ++n)
        {
            const float expected = n >= kLatency ? audio(n - kLatency) : 0.0f;
            for (std::size_t c = 0; c < 2; ++c)
                if (std::memcmp(&p.output[c][static_cast<std::size_t>(n)], &expected, sizeof(float)) != 0)
                    return n;
        }
        return -1;
    }

    // The output against the periodic signal at the head's input position path(n), over [begin, end), both channels.
    template <typename Path>
    spool::testaudio::Residual againstPath(const Played& p, const Periodic& x, Path&& path, std::int64_t begin, std::int64_t end)
    {
        std::vector<double> ideal(static_cast<std::size_t>(end - begin));
        for (std::int64_t n = begin; n < end; ++n)
            ideal[static_cast<std::size_t>(n - begin)] = x.at(path(n));
        std::vector<spool::testaudio::Residual> channels;
        for (std::size_t c = 0; c < 2; ++c)
        {
            const std::vector<double> test(p.output[c].begin() + begin, p.output[c].begin() + end);
            channels.push_back(spool::testaudio::residual(ideal, test));
        }
        return spool::testaudio::combineResiduals(channels);
    }

    // The same with the head at q0 + rate (n - n0).
    spool::testaudio::Residual againstHead(const Played& p, const Periodic& x, double q0, std::int64_t n0, double rate,
                                           std::int64_t begin, std::int64_t end)
    {
        return againstPath(p, x, [&](std::int64_t n) { return q0 + rate * static_cast<double>(n - n0); }, begin, end);
    }

    // The head's position at n0, fitted to the output over [n0, n0 + 8192): from the status's d at a later piece end
    // (between splices d falls r - 1 a sample), refined on a grid of 1/50 sample over +/-4 samples, then by golden
    // section to 1e-5 sample.
    double fitHead(const Played& p, const Periodic& x, std::int64_t n0, double rate)
    {
        std::size_t i = 0;
        while (i < p.ends.size() && p.ends[i] < n0 + 8192)
            ++i;
        REQUIRE(i < p.ends.size());
        const DeckStatus& s = p.statuses[i];
        const double d = s.block.bank + kLatency + (rate - 1.0) * static_cast<double>(p.ends[i] - n0);
        const double guess = static_cast<double>(n0) - d;
        auto error = [&](double q0, std::int64_t length) {
            return againstHead(p, x, q0, n0, rate, n0, n0 + length).rms;
        };
        double best = guess;
        double bestError = std::numeric_limits<double>::infinity();
        for (int k = -200; k <= 200; ++k)
        {
            const double q0 = guess + 0.02 * k;
            const double e = error(q0, 2048);
            if (e < bestError)
            {
                bestError = e;
                best = q0;
            }
        }
        double a = best - 0.02;
        double b = best + 0.02;
        const double g = (std::sqrt(5.0) - 1.0) / 2.0;
        double c1 = b - g * (b - a);
        double c2 = a + g * (b - a);
        double e1 = error(c1, 8192);
        double e2 = error(c2, 8192);
        while (b - a > 1e-5)
        {
            if (e1 < e2)
            {
                b = c2;
                c2 = c1;
                e2 = e1;
                c1 = b - g * (b - a);
                e1 = error(c1, 8192);
            }
            else
            {
                a = c1;
                c1 = c2;
                e1 = e2;
                c2 = a + g * (b - a);
                e2 = error(c2, 8192);
            }
        }
        UNSCOPED_INFO("the head at " << n0 << ": fitted " << (a + b) / 2.0 << ", the status's d gives " << guess);
        return (a + b) / 2.0;
    }

    struct Transition
    {
        std::string from;
        std::string to;
        std::int64_t w = 0;
    };

    // The Deck's "state X -> Y at w=N" log lines, in order.
    std::vector<Transition> transitions(const FakeHost& host)
    {
        std::vector<Transition> out;
        for (const auto& line : host.debugOutput())
        {
            const std::string& text = line.text;
            const auto state = text.find("state ");
            const auto arrow = text.find(" -> ", state == std::string::npos ? 0 : state);
            const auto at = text.find(" at w=", arrow == std::string::npos ? 0 : arrow);
            if (state == std::string::npos || arrow == std::string::npos || at == std::string::npos)
                continue;
            out.push_back({text.substr(state + 6, arrow - state - 6), text.substr(arrow + 4, at - arrow - 4),
                           std::stoll(text.substr(at + 6))});
        }
        return out;
    }

    std::string describe(const std::vector<Transition>& states)
    {
        std::string text;
        for (const Transition& t : states)
            text += t.from + " -> " + t.to + " at " + std::to_string(t.w) + "; ";
        return text;
    }

    // The Deck (loaded) in TAPE at 15/14, EFFECT role, its ring ready.
    void start(FakeHost& host, const Channel& channel)
    {
        REQUIRE(host.prepare({.sampleRate = kFs, .maxBlock = 512}));
        channel.settings(R"({"exportRole":"EFFECT"})");
        channel.command(TestCommand::SetSpeedCents, kCents);
        channel.command(TestCommand::SetMode, 1.0);
        REQUIRE(channel.waitForRing(host));
    }

    void finish(FakeHost& host, const DeckStatus& last)
    {
        CHECK(last.block.wallViolations == 0);
        CHECK(last.block.seeks == 0);
        CHECK(last.block.refusals == 0);
        CHECK(last.block.notRepeating == 0);
        checkNoAllocations(host);
        CHECK(host.release());
        host.unload();
        CHECK(host.errors().empty());
        CHECK(host.juceAssertions() == 0);
    }

    // What every section checks of its splices: each correlation-checked and accepted, and the audio's age.
    void checkSplices(const Played& p, double minCorrelation)
    {
        for (const Splice& s : p.splices)
        {
            INFO("the splice at " << s.at << " (seen at " << s.seenAt << ")");
            CHECK(s.correlation >= minCorrelation);
            CHECK(s.age <= kMaxAge);
        }
    }

    // The first wrap's sample on the timeline: the first sample whose position has reached the loop's end.
    std::int64_t firstWrap(const Transport& transport)
    {
        for (const auto& jump : transport.jumps(0, static_cast<std::int64_t>(kLambda) + 2))
            if (jump.kind == Jump::Wrap)
                return jump.sample;
        FAIL("the transport does not wrap");
        return 0;
    }

    // The exactly periodic sections: the first splice from the wall, then splices at the near wall 96 s apart; the
    // output the input 66 late until the first splice, then the loop's own audio at r through every later splice.
    void periodicSection(bool split, LoopReport report, std::int64_t total, std::size_t splicesExpected)
    {
        const auto transport = Transport(kFs).tempo(kBpm).loop(0.0, kLoopBeats, report).play(0);
        const Periodic x = periodic(kLambda, 505);
        const Audio audio = periodicAudio(x);
        const std::int64_t wrap = firstWrap(transport);
        const std::int64_t afterWrap = (wrap / 512 + 2) * 512; // a piece end between the wrap and its confirmation

        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        start(host, channel);
        Played p;
        play(host, channel, transport, inputOf(audio), split, 0, total, {afterWrap}, p);
        host.idle(std::chrono::milliseconds(150)); // the Deck's timer writes the log
        const std::vector<Transition> states = transitions(host);
        INFO("the Deck's states: " << describe(states));
        const DeckStatus& last = p.statuses.back();

        // From the start: PRIMING with the loop seeded from the loop points ("loop not yet known"), or STARVED without
        // them (no loop is known); 1.00x at the wall either way.
        const DeckStatus& early = p.statuses.front();
        CHECK(early.block.playedRate == 1.0);
        if (report == LoopReport::Always)
        {
            CHECK(early.block.engineState == static_cast<int>(EngineState::Priming));
            CHECK(early.block.loopStatus == kSeeded);
            CHECK(early.block.loopSource == kHostPoints);
            CHECK(early.block.loopBeats == kLoopBeats);
        }
        else
        {
            CHECK(early.block.engineState == static_cast<int>(EngineState::Starved));
            CHECK(early.block.loopStatus == 0);
        }
        // The wrap: a provisional loop, no seek; then confirmed by the audio.
        const DeckStatus& wrapped = statusAt(p, afterWrap);
        CHECK(wrapped.block.loopStatus == kProvisional);
        CHECK(wrapped.block.loopSource == (report == LoopReport::Always ? kHostPoints : kObservedWrap));
        CHECK(wrapped.block.seeks == 0);
        CHECK(wrapped.block.engineState == static_cast<int>(EngineState::Priming));
        CHECK(statusAt(p, afterWrap + kPiece).block.loopStatus == kConfirmed);

        // The splices: each correlation-checked; the first from the wall a little after the loop is confirmed, the
        // others at the near wall, 14 Lambda apart once they come at the same place of the loop.
        REQUIRE(p.splices.size() == splicesExpected);
        checkSplices(p, 0.999);
        CHECK(p.splices[0].at > wrap);
        CHECK(p.splices[0].at < wrap + static_cast<std::int64_t>(3.0 * kBeat));
        for (std::size_t k = 1; k < p.splices.size(); ++k)
        {
            const std::int64_t interval = p.splices[k].at - p.splices[k - 1].at;
            INFO("splice " << k << ", " << interval << " samples after the one before");
            if (k == 1)
                CHECK(std::abs(static_cast<double>(interval - kSteady)) < 48000.0);
            else
                CHECK(std::abs(interval - kSteady) <= 1);
        }

        // Until the first splice: the input 66 samples late, bit for bit, through the wrap (no resync).
        CHECK(firstNotDelayed(p, audio, 0, p.splices[0].at) == -1);

        // After the first splice's crossfade and its 50 ms rise to r: the loop's audio at the head's position, through
        // every later splice.
        const std::int64_t n0 = p.splices[0].at + kCrossfade + 2400 + 4800;
        const double rate = last.block.requestedRate;
        CHECK(std::abs(rate - kRate) < 1e-12);
        const double q0 = fitHead(p, x, n0, rate);
        std::vector<std::pair<std::int64_t, std::int64_t>> windows{{n0, n0 + 48000}, {total - 48000, total}};
        for (std::size_t k = 1; k < p.splices.size(); ++k)
            windows.emplace_back(p.splices[k].at - 24000, p.splices[k].at + 24000);
        // And the whole run after the first splice in one window: a short glitch anywhere (at a wrap away from the
        // splices, or in the one-block BANK hold at each wrap without loop points) shows in its peak.
        windows.emplace_back(n0, total);
        double worstRms = -std::numeric_limits<double>::infinity();
        double worstPeak = -std::numeric_limits<double>::infinity();
        const auto measure = [&](const spool::testaudio::Residual& r, std::int64_t begin, std::int64_t end) {
            INFO("against the loop's audio over " << begin << " to " << end << ": rms " << r.rmsDbRelative() << " dB, peak "
                 << r.peakDbRelative() << " dB at " << begin + static_cast<std::int64_t>(r.peakIndex));
            worstRms = std::max(worstRms, r.rmsDbRelative());
            worstPeak = std::max(worstPeak, r.peakDbRelative());
            CHECK(r.rmsDbRelative() <= kMaxLoopRmsDb);
            CHECK(r.peakDbRelative() <= kMaxLoopPeakDb);
        };

        // The first splice, from the wall at 1.00x: the new voice reads one loop back at the old voice's rate through the
        // crossfade, then rises linearly to r over T = 50 ms (6.6.4), so (one loop on) the head's position is n - 66 until
        // the rise starts at n_x, and n_x - 66 + m + (r - 1) S(m) after, m = n - n_x, with S(m) = m (m + 1) / 2T up to T
        // and (T + 1) / 2 + m - T beyond. The n_x that gives the fitted position must be a whole sample, just after the
        // crossfade: the splice jumped exactly one loop and kept the audio's phase. Through it, the output is that audio.
        constexpr double kRise = 2400.0;
        const double gained = (q0 + kLambda - static_cast<double>(n0 - kLatency)) / (rate - 1.0);
        const double riseStart = static_cast<double>(n0) - kRise + (kRise + 1.0) / 2.0 - gained;
        const auto risesAt = static_cast<std::int64_t>(std::llround(riseStart));
        INFO("the rise after the first splice starts at " << riseStart << ", the splice at " << p.splices[0].at);
        CHECK(std::abs(riseStart - static_cast<double>(risesAt)) < 0.01);
        CHECK(risesAt - p.splices[0].at >= kCrossfade);
        CHECK(risesAt - p.splices[0].at <= kCrossfade + 2);
        const auto firstPath = [&](std::int64_t n) {
            const double m = static_cast<double>(n - risesAt);
            if (m <= 0.0)
                return static_cast<double>(n - kLatency);
            const double gain = m <= kRise ? m * (m + 1.0) / (2.0 * kRise) : (kRise + 1.0) / 2.0 + m - kRise;
            return static_cast<double>(risesAt - kLatency) + m + (rate - 1.0) * gain;
        };
        const std::int64_t aroundFrom = p.splices[0].at - 24000;
        measure(againstPath(p, x, firstPath, aroundFrom, n0 + 24000), aroundFrom, n0 + 24000);

        for (const auto& [begin, end] : windows)
        {
            measure(againstHead(p, x, q0, n0, rate, begin, end), begin, end);
        }
        UNSCOPED_INFO("worst against the loop's audio: rms " << worstRms << " dB, peak " << worstPeak << " dB");

        // The states: PRIMING (STARVED before the first wrap without loop points), then LOOP from the sample the audio
        // confirmed the loop, with the head still at the wall until the first splice. Without loop points each later wrap
        // is held one block before it counts (6.6.5: a backward jump must persist like a seek), and the state shows BANK
        // for that block only: LOOP -> BANK at the wrap's sample, back to LOOP at the next block.
        std::vector<std::int64_t> wraps;
        for (const auto& jump : transport.jumps(0, total))
            if (jump.kind == Jump::Wrap)
                wraps.push_back(jump.sample);
        std::vector<Transition> expected;
        if (report == LoopReport::Always)
            expected.push_back({"IDLE", "PRIMING", 0});
        else
            expected.insert(expected.end(), {{"IDLE", "STARVED", 0}, {"STARVED", "PRIMING", wrap}});
        REQUIRE(states.size() >= expected.size() + 1);
        for (std::size_t i = 0; i < expected.size(); ++i)
        {
            INFO("transition " << i);
            CHECK(states[i].from == expected[i].from);
            CHECK(states[i].to == expected[i].to);
            CHECK(states[i].w == expected[i].w);
        }
        const Transition& looped = states[expected.size()];
        CHECK(looped.from == "PRIMING");
        CHECK(looped.to == "LOOP");
        CHECK(looped.w > wrap);
        CHECK(looped.w < p.splices[0].at);
        std::size_t held = 0;
        for (std::size_t i = expected.size() + 1; i < states.size(); i += 2)
        {
            INFO("transition " << i);
            CHECK(report == LoopReport::Never);
            CHECK(states[i].from == "LOOP");
            CHECK(states[i].to == "BANK");
            CHECK(std::find(wraps.begin(), wraps.end(), states[i].w) != wraps.end());
            REQUIRE(i + 1 < states.size());
            CHECK(states[i + 1].from == "BANK");
            CHECK(states[i + 1].to == "LOOP");
            CHECK(states[i + 1].w > states[i].w);
            CHECK(states[i + 1].w - states[i].w <= 512);
            ++held;
        }
        if (report == LoopReport::Never)
            CHECK(held == wraps.size() - 1);
        CHECK(last.block.engineState == static_cast<int>(EngineState::Loop));
        CHECK(last.block.loopStatus == kConfirmed);
        CHECK(last.block.splices == splicesExpected);
        finish(host, last);
    }
}

TEST_CASE("deck.5", "[fakehost-deck]")
{
    useLogFolder("deck.5");

    SECTION("FL 26.2: loop points from the first block and wraps split on whole samples")
    {
        // Three splices: from the wall, then two at the near wall 96 s apart.
        periodicSection(true, LoopReport::Always, 196 * kPiece, 3);
    }

    SECTION("the wraps inside FL-like blocks")
    {
        periodicSection(false, LoopReport::Always, 104 * kPiece, 2);
    }

    SECTION("no loop points: the first backward jump is a provisional loop, with no resync")
    {
        periodicSection(true, LoopReport::Never, 104 * kPiece, 2);
    }

    SECTION("events on whole samples: the passes are whole-sample copies and each splice finds their lag")
    {
        const auto transport = Transport(kFs).tempo(kBpm).loop(0.0, kLoopBeats).play(0);
        const std::int64_t total = 104 * kPiece;
        std::vector<std::int64_t> passes{0};
        for (const auto& jump : transport.jumps(0, total))
            if (jump.kind == Jump::Wrap)
                passes.push_back(jump.sample);
        REQUIRE(passes.size() > 10);
        std::vector<std::int64_t> lengths;
        for (std::size_t k = 1; k < passes.size(); ++k)
            lengths.push_back(passes[k] - passes[k - 1]);
        CHECK(*std::min_element(lengths.begin(), lengths.end()) == 329142);
        CHECK(*std::max_element(lengths.begin(), lengths.end()) == 329143);
        const auto clip = std::make_shared<std::vector<double>>(spool::testaudio::whiteNoise(329200, 0.3, 515));
        const Audio audio = [clip, passes](std::int64_t n) {
            const auto pass = std::upper_bound(passes.begin(), passes.end(), n) - 1;
            return static_cast<float>((*clip)[static_cast<std::size_t>(n - *pass)]);
        };

        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        start(host, channel);
        Played p;
        play(host, channel, transport, inputOf(audio), true, 0, total, {}, p);
        REQUIRE(p.splices.size() == 2);
        // The tuned whole lag: the copies line up exactly.
        checkSplices(p, 0.99999);
        CHECK(firstNotDelayed(p, audio, 0, p.splices[0].at) == -1);
        const DeckStatus& last = p.statuses.back();
        CHECK(last.block.engineState == static_cast<int>(EngineState::Loop));
        finish(host, last);
    }

    SECTION("audio that stops repeating: the next splice is refused and retried a beat on, LOOP NOT REPEATING")
    {
        // 6.6.4: each splice is correlation-checked. After the first splice the input turns to noise that never repeats
        // (a new take, a free-running synth). A confirmed loop is not checked again at its wraps, so the near-wall splice
        // 96 s on is the first to meet it: it correlates near 0, below 0.9, and is refused. LOOP NOT REPEATING; the head
        // runs on to the wall and plays at 1.00x there (STARVED); a beat on it tries again, and is refused again.
        const auto transport = Transport(kFs).tempo(kBpm).loop(0.0, kLoopBeats).play(0);
        const Periodic x = periodic(kLambda, 535);
        const std::int64_t noiseFrom = 40 * kPiece;  // 41 s: after the first splice, long before the second
        const Audio audio = [x, noiseFrom](std::int64_t n) {
            if (n < noiseFrom)
                return static_cast<float>(x.at(static_cast<double>(n)));
            std::uint64_t state = 0x9E3779B97F4A7C15ull * static_cast<std::uint64_t>(n) + 536u;
            return static_cast<float>(0.1 * (2.0 * spool::testaudio::nextUniform(state) - 1.0));
        };
        const std::int64_t total = 112 * kPiece;

        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        start(host, channel);
        Played p;
        play(host, channel, transport, inputOf(audio), true, 0, total, {}, p);
        host.idle(std::chrono::milliseconds(150));
        INFO("the Deck's states: " << describe(transitions(host)));

        // The first splice, on the periodic audio, is made.
        REQUIRE(p.splices.size() == 1);
        CHECK(p.splices[0].correlation >= 0.999);
        CHECK(p.splices[0].at < noiseFrom);
        CHECK(statusAt(p, noiseFrom).block.refusals == 0);

        // The next is refused where it was due, about 96 s on.
        std::size_t first = p.statuses.size();
        for (std::size_t i = 0; i < p.statuses.size() && first == p.statuses.size(); ++i)
            if (p.statuses[i].block.refusals > 0)
                first = i;
        REQUIRE(first < p.statuses.size());
        const DeckStatus& refused = p.statuses[first];
        INFO("refused at " << refused.block.lastSpliceAt << ", seen at " << p.ends[first]);
        CHECK(refused.block.lastSpliceRefused == 1);
        CHECK(refused.block.lastSpliceCorrelation < 0.9);
        CHECK(refused.block.notRepeating == 1);
        CHECK(std::abs(static_cast<double>(refused.block.lastSpliceAt - (p.splices[0].at + kSteady))) < 48000.0);

        // Retried about every beat or two, refused each time; LOOP NOT REPEATING and STARVED at the wall to the end, the
        // loop itself still confirmed.
        for (std::size_t i = first + 1; i < p.statuses.size(); ++i)
        {
            INFO("piece ending at " << p.ends[i]);
            const auto added = p.statuses[i].block.refusals - p.statuses[i - 1].block.refusals;
            CHECK(added <= 3);
            CHECK(p.statuses[i].block.splices == 1);
            CHECK(p.statuses[i].block.notRepeating == 1);
        }
        const DeckStatus& last = p.statuses.back();
        const double retries = static_cast<double>(last.block.refusals - 1);
        const double seconds = static_cast<double>(total - refused.block.lastSpliceAt) / kFs;
        INFO(last.block.refusals << " refusals over the last " << seconds << " s");
        CHECK(retries >= seconds / (2.0 * kBeat / kFs) - 1.0);
        CHECK(last.block.engineState == static_cast<int>(EngineState::Starved));
        CHECK(last.block.bank == 0.0);
        CHECK(last.block.playedRate == 1.0);
        CHECK(last.block.loopStatus == kConfirmed);
        CHECK(last.block.wallViolations == 0);
        CHECK(last.block.seeks == 0);
        checkNoAllocations(host);
        CHECK(host.release());
        host.unload();
        CHECK(host.errors().empty());
        CHECK(host.juceAssertions() == 0);
    }

    SECTION("a pattern switch drops the loop with its cause, and the new loop's next wrap re-primes it")
    {
        // The 4-bar loop until a splice has moved the head; then, 2 beats into the third pass, the loop points change to
        // 2 bars with the position kept, and the audio follows the 2-bar pattern.
        const auto before = Transport(kFs).tempo(kBpm).loop(0.0, kLoopBeats).play(0);
        const std::int64_t at = 1366 * 512; // 699,392: 1.998 beats into the third pass
        const double ppq = before.ppqAt(at);
        REQUIRE(ppq > 1.0);
        REQUIRE(ppq < 7.0);
        const auto after = Transport(kFs).tempo(kBpm).loop(0.0, 8.0).play(0).seek(at, ppq);
        const Periodic a = periodic(kLambda, 525);
        // The 2-bar pattern's audio, periodic in Lambda / 2 from where its position was 0.
        const Periodic b = periodic(kLambda / 2.0, 526, static_cast<double>(at) - ppq * kBeat);
        const Audio audio = [a, b, at](std::int64_t n) {
            return static_cast<float>(n < at ? a.at(static_cast<double>(n)) : b.at(static_cast<double>(n)));
        };
        const std::int64_t total = 2200 * 512;
        const std::int64_t settled = at + 4096; // the head is back at the wall by then

        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        const Channel channel(host);
        start(host, channel);
        Played p;
        play(host, channel, before, inputOf(audio), true, 0, at, {}, p);
        REQUIRE(p.splices.size() == 1);
        CHECK(p.statuses.back().block.engineState == static_cast<int>(EngineState::Loop));
        play(host, channel, after, inputOf(audio), true, at, total, {settled}, p);
        host.idle(std::chrono::milliseconds(150));
        INFO("the Deck's states: " << describe(transitions(host)));

        // The switch: PRIMING with the cause, the head back at the wall, no seek.
        const DeckStatus& switched = statusAt(p, settled);
        CHECK(switched.block.engineState == static_cast<int>(EngineState::Priming));
        CHECK(switched.block.loopCause == kHostLoopChanged);
        CHECK(switched.block.seeks == 0);
        CHECK(switched.block.bank == 0.0);
        // The new loop: its next wrap re-primes it, and it splices again.
        REQUIRE(p.splices.size() == 2);
        CHECK(p.splices[1].at > at);
        checkSplices(p, 0.999);
        CHECK(firstNotDelayed(p, audio, settled, p.splices[1].at) == -1);
        const DeckStatus& last = p.statuses.back();
        CHECK(last.block.engineState == static_cast<int>(EngineState::Loop));
        CHECK(last.block.loopBeats == 8.0);
        CHECK(last.block.loopSource == kHostPoints);
        CHECK(last.block.loopStatus == kConfirmed);
        finish(host, last);
    }
}
