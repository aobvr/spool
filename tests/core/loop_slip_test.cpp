// Loop slip with checked splices (T3.02; DESIGN 4.2, 6.6.3, 6.6.4, 6.6.5, 7.4, 13.3 "Loop slip", 13.4 #5), on the hosts
// of loop_slip_support.h and on FL 26.2's measured transport (loop_test_support.h; fl-26.2.md M4, M20):
//   - an exactly periodic loop equals the periodic reference below -90 dB across splices at 15/14, 14/15, 1.12, 2 and
//     0.5, both walls;
//   - with passes on whole samples (FL), the correlation-tuned jump beats the fixed jump by at least 10 dB; the parabolic
//     peak finds a period between whole samples;
//   - a loop that does not repeat is refused (LOOP NOT REPEATING): STARVED at the near wall, a resync at the far wall;
//     passes that correlate at 0.85 are refused and at 0.95 spliced; a wrong typed length (Live's Session view) too;
//   - the check is over the crossfade's own audio (from the wall at 1.00x, over the audio just before the place), and
//     silence one loop apart is a match;
//   - splices fall 96 s apart at 15/14 for 4 bars, each in the last beat before the wall, and the audio is never more
//     than about a loop old;
//   - splices land in the quietest 20 ms window of the last beat;
//   - the gains follow the correlation;
//   - PRIMING with its reasons, LOOP, the rise to the ratio after a splice from the wall, a pattern switch and a seek
//     that re-prime with their causes; Re-prime; slip off for a pass after the tempo moves;
//   - behind a latent slot the early wrap is no seek and the splice comes from the audio and Lambda;
//   - a backward jump without loop points is a provisional loop, and a seek once the audio refutes it;
//   - a confirmed loop used from its decision's sample, identical output whatever the blocks, and no allocation.

#include "loop_slip_support.h"

#include "spool_core/CorridorEngine.h"
#include "spool_core/Fix.h"
#include "spool_core/LoopTracker.h"
#include "spool_core/SincReader.h"
#include "spool_core/SincTable.h"
#include "spool_core/Units.h"

#include "spool_testaudio/Signals.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

using namespace spool;
using namespace spool::test::slip;
using spool::test::loop::Block;
using spool::test::loop::generate;
using spool::test::loop::Run;
using spool::test::loop::Song;

namespace
{
    constexpr std::int64_t kX = 960;     // a splice's crossfade at 48 kHz (20 ms)
    constexpr std::int64_t kT = 2400;    // the sag, and the rise after a splice from the wall (50 ms)
    constexpr std::int64_t kLead = 1200; // max(kX + 64, kT / 2): the near wall's latest splice start, in output samples

    double cents(double ratio)
    {
        return units::centsFromRatio(ratio);
    }

    // The bank at the near wall's latest splice start for the ratio r: enough for the crossfade and the sag, and for
    // the head's own 20 ms after the place to be recorded when it starts, so the check is over the crossfade itself.
    double latestBank(double r)
    {
        const double source = std::ceil(r * static_cast<double>(kX)) + 1.0;
        return std::max((r - 1.0) * static_cast<double>(kLead), source + 2.0 - CorridorEngine::kLatency);
    }

    bool sameBits(float a, float b)
    {
        return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
    }

    // The first sample in [from, to) at which the output differs from the input delayed by L_D, or -1.
    std::int64_t firstOffThru(const Result& r, const std::vector<float>& input, std::int64_t from, std::int64_t to)
    {
        for (std::int64_t n = std::max<std::int64_t>(from, CorridorEngine::kLatency); n < to; ++n)
        {
            const float x = input[static_cast<std::size_t>(n - CorridorEngine::kLatency)];
            if (!sameBits(r.left[static_cast<std::size_t>(n)], x) || !sameBits(r.right[static_cast<std::size_t>(n)], x))
                return n;
        }
        return -1;
    }

    // The input of a host as a vector, a little longer than the run.
    template <typename AudioFn>
    std::vector<float> inputOf(AudioFn&& audio, std::int64_t frames)
    {
        std::vector<float> out(static_cast<std::size_t>(frames));
        for (std::int64_t n = 0; n < frames; ++n)
            out[static_cast<std::size_t>(n)] = audio(n);
        return out;
    }

    // Uniform noise in [-amplitude, amplitude) from a hash of (a, b): deterministic, and different for every pair.
    float hashNoise(std::uint64_t a, std::uint64_t b, double amplitude)
    {
        std::uint64_t state = a * 0x9E3779B97F4A7C15ull ^ (b + 0x632BE59BD9B4E019ull);
        return static_cast<float>(amplitude * (2.0 * testaudio::nextUniform(state) - 1.0));
    }

    // Each pass starts with the same loud clip for `head` samples and continues with noise of its own, fading from
    // 0.2 to 0.05 over the pass: the tracker's check after the wrap matches, and the quietest windows, where splices go,
    // lie at the ends of passes, far from the part that repeats.
    struct PartlyRepeating
    {
        LoopHost host;
        std::vector<float> clip;
        std::int64_t head;

        PartlyRepeating(const LoopHost& h, std::int64_t headSamples) : host(h), head(headSamples)
        {
            clip = testaudio::toFloat(testaudio::whiteNoise(static_cast<std::size_t>(headSamples), 0.5, 41));
        }

        float operator()(std::int64_t w) const
        {
            const std::int64_t k = host.passOf(w);
            const std::int64_t offset = w - host.passStart(k);
            if (offset < head)
                return clip[static_cast<std::size_t>(offset)];
            const double fade = static_cast<double>(offset - head) / (host.lambda() - static_cast<double>(head));
            return hashNoise(static_cast<std::uint64_t>(k), static_cast<std::uint64_t>(offset), 0.2 - 0.15 * fade);
        }
    };

    // Noise with a 25 ms dip 40 dB down at the same place in every beat of the pass.
    struct DippedClip
    {
        static constexpr std::int64_t kDipAt = 6000;
        static constexpr std::int64_t kDip = 1200;
        LoopHost host;
        std::vector<float> clip;

        explicit DippedClip(const LoopHost& h) : host(h)
        {
            clip = testaudio::toFloat(
                testaudio::whiteNoise(static_cast<std::size_t>(std::ceil(h.lambda())) + 8, 0.25, 43));
            for (int j = 0; j * h.beat() < h.lambda(); ++j)
            {
                const auto beatStart = static_cast<std::int64_t>(std::floor(j * h.beat()));
                for (std::int64_t n = beatStart + kDipAt; n < beatStart + kDipAt + kDip; ++n)
                    if (n < static_cast<std::int64_t>(clip.size()))
                        clip[static_cast<std::size_t>(n)] *= 0.01f;
            }
        }

        float operator()(std::int64_t w) const
        {
            return clip[static_cast<std::size_t>(w - host.passStart(host.passOf(w)))];
        }

        // Where a sample falls in its beat, counted from the beat's first whole sample.
        std::int64_t inBeat(std::int64_t w) const
        {
            const std::int64_t offset = w - host.passStart(host.passOf(w));
            const auto j = static_cast<std::int64_t>(std::floor(static_cast<double>(offset) / host.beat()));
            return offset - static_cast<std::int64_t>(std::floor(static_cast<double>(j) * host.beat()));
        }
    };

    // A loud clip repeated every pass, with a 20,000-sample gap of each pass's own quiet noise rising from 0.005 to 0.05.
    struct Gapped
    {
        static constexpr std::int64_t kGap = 2'000;
        static constexpr std::int64_t kGapEnd = 22'000;
        LoopHost host;
        std::vector<float> clip;

        explicit Gapped(const LoopHost& h) : host(h)
        {
            clip = testaudio::toFloat(
                testaudio::whiteNoise(static_cast<std::size_t>(std::ceil(h.lambda())) + 8, 0.5, 45));
        }

        float operator()(std::int64_t w) const
        {
            const std::int64_t k = host.passOf(w);
            const std::int64_t offset = w - host.passStart(k);
            if (offset < kGap || offset >= kGapEnd)
                return clip[static_cast<std::size_t>(offset)];
            const double rise = static_cast<double>(offset - kGap) / static_cast<double>(kGapEnd - kGap);
            return hashNoise(static_cast<std::uint64_t>(k), static_cast<std::uint64_t>(offset), 0.005 + 0.045 * rise);
        }

        std::int64_t offsetOf(std::int64_t w) const
        {
            return w - host.passStart(host.passOf(w));
        }
    };

    // Each pass starts with 200 ms of a loud clip, the same every pass, so the tracker's check after the wrap confirms
    // the loop; the rest is the clip at half that level mixed with noise of the pass's own, sqrt(1 - m^2) and m, so that
    // consecutive passes correlate at 1 - m^2 there, where the quieter windows (and the splices) are.
    struct Mixed
    {
        static constexpr std::int64_t kHead = 9'600;
        LoopHost host;
        double m;
        std::vector<float> clip;

        Mixed(const LoopHost& h, double correlation) : host(h), m(std::sqrt(1.0 - correlation))
        {
            clip = testaudio::toFloat(
                testaudio::whiteNoise(static_cast<std::size_t>(std::ceil(h.lambda())) + 8, 0.25, 47));
        }

        float operator()(std::int64_t w) const
        {
            const std::int64_t k = host.passOf(w);
            const std::int64_t offset = w - host.passStart(k);
            const double x = clip[static_cast<std::size_t>(offset)];
            if (offset < kHead)
                return static_cast<float>(2.0 * x);
            const double fresh = hashNoise(static_cast<std::uint64_t>(k), static_cast<std::uint64_t>(offset), 0.25);
            return static_cast<float>(std::sqrt(1.0 - m * m) * x + m * fresh);
        }
    };

    // The pass offsets a splice joins on a split host: A's pass start minus B's.
    std::int64_t passOffset(const LoopHost& host, const Splice& s)
    {
        const std::int64_t a = s.from.i;
        const auto whole = static_cast<std::int64_t>(std::llround(std::abs(s.jump)));
        const std::int64_t b = s.jump < 0.0 ? a - whole : a + whole;
        const std::int64_t older = std::min(a, b);
        const std::int64_t newer = std::max(a, b);
        return host.passStart(host.passOf(newer)) - host.passStart(host.passOf(older));
    }

    // Whether [from, from + span] of a split host lies inside one pass.
    bool insideOnePass(const LoopHost& host, std::int64_t from, std::int64_t span)
    {
        return host.passOf(from) == host.passOf(from + span);
    }

    // The same for a generated run: no pass of the Deck's audio starts in (from, from + span].
    bool insidePass(const Run& run, std::int64_t from, std::int64_t span)
    {
        for (const std::int64_t w : run.audioWrapsAt)
            if (w > from && w <= from + span)
                return false;
        return true;
    }
}

TEST_CASE("LoopSlip: PRIMING and LOOP have their names", "[t302][loopslip]")
{
    CHECK(std::string(toString(CorridorState::Priming)) == "PRIMING");
    CHECK(std::string(toString(CorridorState::Loop)) == "LOOP");
}

TEST_CASE("LoopSlip: the splice gains follow the correlation from linear at 1 to equal power at 0", "[t302][loopslip]")
{
    // 7.4: ga^2 + gb^2 + 2 c ga gb = 1 along the fade; linear when c = 1, equal power when c = 0.
    constexpr std::int64_t length = 960;
    for (const double c : {0.0, 0.25, 0.5, 0.9, 0.95, 0.999, 1.0})
    {
        INFO("c = " << c);
        double worst = 0.0;
        std::size_t notMonotonic = 0;
        CorridorEngine::Gains previous = CorridorEngine::spliceGains(0, length, c);
        CHECK(previous.in == 0.0);
        CHECK(previous.out == 1.0);
        for (std::int64_t k = 0; k <= length + 8; ++k)
        {
            const CorridorEngine::Gains g = CorridorEngine::spliceGains(k, length, c);
            worst = std::max(worst, std::abs(g.out * g.out + g.in * g.in + 2.0 * c * g.out * g.in - 1.0));
            if (g.in < previous.in || g.out > previous.out)
                ++notMonotonic;
            previous = g;
        }
        CHECK(worst < 1e-12);
        CHECK(notMonotonic == 0);
        const CorridorEngine::Gains end = CorridorEngine::spliceGains(length, length, c);
        CHECK(end.in == 1.0);
        CHECK(end.out == 0.0);
    }
    for (std::int64_t k = 0; k <= length; ++k)
    {
        const double t = static_cast<double>(k) / static_cast<double>(length);
        const CorridorEngine::Gains linear = CorridorEngine::spliceGains(k, length, 1.0);
        CHECK(std::abs(linear.in - t) < 1e-15);
        CHECK(std::abs(linear.out - (1.0 - t)) < 1e-15);
        const CorridorEngine::Gains power = CorridorEngine::spliceGains(k, length, 0.0);
        CHECK(std::abs(power.in * power.in + power.out * power.out - 1.0) < 1e-15);
        // c outside 0 .. 1 (or not a number) is clamped.
        const CorridorEngine::Gains above = CorridorEngine::spliceGains(k, length, 1.5);
        const CorridorEngine::Gains below = CorridorEngine::spliceGains(k, length, -0.2);
        const CorridorEngine::Gains nan = CorridorEngine::spliceGains(k, length, std::nan(""));
        CHECK(above.in == linear.in);
        CHECK(below.in == power.in);
        CHECK(nan.in == power.in);
    }
    // The midpoint: 0.5 / sqrt(0.5 + 0.5 c) each.
    const CorridorEngine::Gains mid = CorridorEngine::spliceGains(length / 2, length, 0.9);
    CHECK(std::abs(mid.in - 0.5 / std::sqrt(0.95)) < 1e-15);
    CHECK(std::abs(mid.out - 0.5 / std::sqrt(0.95)) < 1e-15);
}

TEST_CASE("LoopSlip: an exactly periodic loop equals the periodic reference below -90 dB across splices", "[t302][loopslip]")
{
    // 13.3 "Loop slip" and 4.2: a host that wraps inside fixed blocks at the exact fractional time, playing harmonics of
    // fs / Lambda (1 bar at 140 BPM, 82,285.714 samples), so jumping exactly one loop changes nothing. A speed-up
    // primes at 1.00x, makes its first splice from the wall and rises to the ratio; from then on every splice is made
    // at the ratio, both voices reading the same music. A slow-down splices forward from the start. The reference is the
    // input read with the same reader where the head would be had it never jumped: its position plus one Lambda per
    // jump back (minus per jump forward).
    struct Case
    {
        double ratio;
        double seconds;
        std::size_t splices;
    };
    for (const Case c : {Case{15.0 / 14.0, 54.0, 3}, Case{14.0 / 15.0, 56.0, 2}, Case{1.12, 34.0, 3},
                         Case{2.0, 9.5, 5}, Case{0.5, 12.0, 3}})
    {
        INFO("ratio " << c.ratio);
        LoopHost host;
        host.split = false;
        host.block = 512;
        host.total = seconds(c.seconds);
        const bool up = c.ratio > 1.0;
        const std::vector<float> audio =
            periodic(static_cast<std::int64_t>(std::max(1.0, c.ratio) * static_cast<double>(host.total)) + 200'000,
                     host.lambda(), 60.0, 16'000.0, 24, 11);
        Options o;
        o.speedCents = cents(c.ratio);
        CorridorEngine engine;
        const Result r = play(engine, host.blocks(), [&](std::int64_t w) { return audio[static_cast<std::size_t>(w)]; }, o);
        CHECK(r.allocations == 0);
        CHECK(r.last.wallViolations == 0);
        CHECK(r.last.seeks == 0);
        CHECK(r.refusedCount() == 0);
        const std::vector<Splice> made = r.made();
        REQUIRE(made.size() >= c.splices);
        const Fix lambda = host.lambdaFix();
        for (const Splice& s : made)
        {
            CHECK(s.correlation >= 0.999999);
            CHECK(std::abs(std::abs(s.jump) - toDouble(lambda)) < 1e-6); // the exact fractional Lambda
            CHECK((s.jump < 0.0) == up);
        }
        if (up)
        {
            CHECK(made.front().rate == 1.0); // the first splice is made from the wall at 1.00x
            CHECK(made.front().bank == 0.0);
        }

        // The steady part: after the first splice's crossfade and rise for a speed-up, after the start for a slow-down.
        const std::int64_t from = up ? made.front().at + kX + kT + 64 : 4096;
        const SincReader reader(SincTable::live());
        const StereoSpan span{audio.data(), audio.data(), static_cast<std::int64_t>(audio.size())};
        std::vector<double> err(static_cast<std::size_t>(host.total), 0.0);
        std::vector<double> ref(static_cast<std::size_t>(host.total), 0.0);
        double errSum = 0.0;
        double refSum = 0.0;
        for (std::size_t b = 1; b < r.after.size(); ++b)
        {
            const After& previous = r.after[b - 1];
            const std::int64_t start = previous.end;
            const std::int64_t end = r.after[b].end;
            if (start < from)
                continue;
            const double rate = r.after[b].status.requestedRate;
            const Fix step = fromDouble(rate);
            Fix p = previous.position;
            for (std::uint64_t k = 0; k < previous.status.splices; ++k)
                p = up ? add(p, lambda) : sub(p, lambda);
            for (std::int64_t m = start; m < end; ++m)
            {
                const double y = reader.read(span, p, rate).left;
                const double e = static_cast<double>(r.left[static_cast<std::size_t>(m)]) - y;
                err[static_cast<std::size_t>(m)] = e * e;
                ref[static_cast<std::size_t>(m)] = y * y;
                errSum += e * e;
                refSum += y * y;
                p = add(p, step);
            }
        }
        REQUIRE(refSum > 0.0);
        const double overall = 10.0 * std::log10(errSum / refSum);
        WARN("ratio " << c.ratio << ": residual against the periodic reference " << overall << " dB over "
                      << made.size() << " splices");
        CHECK(overall < -90.0);
        std::size_t steadySplices = 0;
        for (const Splice& s : made)
        {
            if (s.at < from + 4800)
                continue;
            ++steadySplices;
            double e = 0.0;
            double y = 0.0;
            for (std::int64_t m = s.at - 4800; m < std::min(host.total, s.at + kX + 4800); ++m)
            {
                e += err[static_cast<std::size_t>(m)];
                y += ref[static_cast<std::size_t>(m)];
            }
            const double db = 10.0 * std::log10(e / y);
            WARN("ratio " << c.ratio << ": splice at " << s.at << ", residual " << db << " dB");
            CHECK(db < -90.0);
        }
        CHECK(steadySplices >= c.splices - (up ? 1 : 0));
    }
}

TEST_CASE("LoopSlip: with passes on whole samples the tuned jump beats the fixed jump by at least 10 dB", "[t302][loopslip]")
{
    // 13.3 "Loop slip", 4.2 and FL 26.2 M4: FL restarts a looping clip on the whole sample nearest each pass's exact
    // start, so consecutive passes are whole-sample copies 82,286 or 82,285 samples apart for a 82,285.714-sample bar.
    // The correlation search finds the copy's own offset (c = 1, an exact null between the two voices); the fixed
    // fractional jump reads the copy 0.286 or 0.714 sample off. The residual is that of the two voices over the
    // crossfade, read from the input where the splice joined them.
    for (const double ratio : {2.0, 15.0 / 14.0})
    {
        INFO("ratio " << ratio);
        LoopHost host;
        host.total = seconds(ratio > 1.5 ? 9.5 : 54.0);
        const ClipAudio clip(host, 0.25, 21);
        const std::vector<float> input = inputOf(clip, host.total + 8192);
        Options o;
        o.speedCents = cents(ratio);
        CorridorEngine engine;
        const Result r = play(engine, host.blocks(), clip, o);
        CHECK(r.allocations == 0);
        CHECK(r.refusedCount() == 0);
        const std::vector<Splice> made = r.made();
        REQUIRE(made.size() >= 3);
        std::size_t checked = 0;
        for (const Splice& s : made)
        {
            INFO("splice at " << s.at << ", jump " << s.jump << ", c " << s.correlation);
            const double whole = std::abs(s.jump);
            CHECK(s.correlation >= 0.9);
            // Only where the check and the crossfade stay inside one pass is a whole jump exact all through them.
            if (!insideOnePass(host, s.from.i - kX - 64, 3 * kX + 192))
                continue;
            ++checked;
            CHECK(whole == std::floor(whole));
            CHECK(static_cast<std::int64_t>(whole) == passOffset(host, s));
            CHECK(s.correlation >= 0.999999);
            const Voices tuned = voicesOf(input, s.from, fromInt(static_cast<std::int64_t>(whole)), true, s.rate, kX);
            const Voices fixed = voicesOf(input, s.from, host.lambdaFix(), true, s.rate, kX);
            const double rt = residualDb(tuned.a, tuned.b);
            const double rf = residualDb(fixed.a, fixed.b);
            WARN("ratio " << ratio << ": splice at " << s.at << ", jump " << s.jump << ", c " << s.correlation
                          << ": tuned " << rt << " dB, fixed " << rf << " dB");
            CHECK(rt <= rf - 10.0);
            CHECK(rt < -100.0);
        }
        CHECK(checked >= 2);
    }
}

TEST_CASE("LoopSlip: the parabolic peak finds a period between whole samples", "[t302][loopslip]")
{
    // 6.6.4: the jump moves within +/-2 samples to the best correlation, with a sub-sample parabolic peak. The audio
    // repeats every Lambda + 1.3 samples (82,287.014), between the whole lags 82,287 and 82,288 and far from Lambda;
    // its harmonics stay below 2 kHz, where the correlation's peak is a parabola.
    LoopHost host;
    host.split = false;
    host.block = 512;
    host.total = seconds(9.5);
    const double period = host.lambda() + 1.3;
    const std::vector<float> audio = periodic(host.total + 400'000, period, 60.0, 2000.0, 16, 12);
    Options o;
    o.speedCents = cents(2.0);
    CorridorEngine engine;
    const Result r = play(engine, host.blocks(), [&](std::int64_t w) { return audio[static_cast<std::size_t>(w)]; }, o);
    CHECK(r.refusedCount() == 0);
    const std::vector<Splice> made = r.made();
    REQUIRE(made.size() >= 3);
    for (const Splice& s : made)
    {
        INFO("splice at " << s.at << ", jump " << s.jump << ", c " << s.correlation);
        const double j = std::abs(s.jump);
        CHECK(std::abs(j - period) < 0.02);
        CHECK(j != std::floor(j));
        CHECK(s.correlation >= 0.99999);
        const Voices tuned = voicesOf(audio, s.from, fromDouble(j), true, s.rate, kX);
        const Voices whole = voicesOf(audio, s.from, fromInt(std::llround(period)), true, s.rate, kX);
        const Voices fixed = voicesOf(audio, s.from, host.lambdaFix(), true, s.rate, kX);
        const double rt = residualDb(tuned.a, tuned.b);
        const double rw = residualDb(whole.a, whole.b);
        const double rf = residualDb(fixed.a, fixed.b);
        WARN("splice at " << s.at << ", jump " << s.jump << " for a period of " << period << ": parabolic " << rt
                          << " dB, best whole " << rw << " dB, Lambda " << rf << " dB");
        CHECK(rt < rw - 10.0);
        CHECK(rt < rf - 10.0);
    }
}

TEST_CASE("LoopSlip: a loop that does not repeat is refused", "[t302][loopslip]")
{
    // 6.6.4: with c below 0.9 the splice is refused and the window says LOOP NOT REPEATING; at the near wall that means
    // STARVED, at the far wall a resync. Each pass starts with the same 200 ms, so the tracker's check after the wrap
    // confirms the loop; the rest is quieter noise of each pass's own, where the quietest window always lies.
    LoopHost host;
    host.total = seconds(10.0);
    const PartlyRepeating audio(host, 9600);
    const std::vector<float> input = inputOf(audio, host.total);

    SECTION("at the near wall: STARVED, the input at 1.00x throughout")
    {
        Options o;
        o.speedCents = cents(2.0);
        CorridorEngine engine;
        const Result r = play(engine, host.blocks(), audio, o);
        CHECK(r.made().empty());
        CHECK(r.refusedCount() >= 5);
        for (const Splice& s : r.splices)
            CHECK(s.correlation < 0.5);
        CHECK(r.last.loopStatus == LoopStatus::Confirmed);
        CHECK(r.last.slipReady);
        CHECK(r.last.notRepeating);
        CHECK(r.last.state == CorridorState::Starved);
        CHECK(r.last.splices == 0);
        CHECK(firstOffThru(r, input, 0, host.total) == -1);
        // One try per beat at most.
        for (std::size_t i = 1; i < r.splices.size(); ++i)
            CHECK(r.splices[i].at - r.splices[i - 1].at >= static_cast<std::int64_t>(host.beat()) - 2);
    }
    SECTION("at the far wall: a resync")
    {
        Options o;
        o.speedCents = cents(0.5);
        CorridorEngine engine;
        const Result r = play(engine, host.blocks(), audio, o);
        CHECK(r.made().empty());
        REQUIRE(r.refusedCount() >= 2);
        const Splice& first = r.splices.front();
        CHECK(first.jump > 0.0);
        // The lag had grown past a loop; after the refusal the head is back at rest behind the crossfade.
        const CorridorStatus& before = r.upTo(first.at).status;
        CHECK(before.lag > host.lambda());
        const CorridorStatus& after = r.upTo(first.at + 2048 + 1024).status;
        CHECK(after.lag < 3000.0);
        CHECK(after.notRepeating);
        CHECK(after.state == CorridorState::Loop);
        CHECK(r.last.seeks == 0);
        // A forward splice opens a loop and the search behind rest, far enough back for the new voice's crossfade to be
        // recorded, and comes within the next beat of source, which takes the head 1 / r beats to read.
        const double opening = 82'286.0 + 2.0 + std::max(66.0, std::ceil(0.5 * kX) + 1.0 + 40.0 + 1.0);
        CHECK(r.maxLag <= opening + 0.5 * host.beat() / 0.5 + 2.0);
    }
}

TEST_CASE("LoopSlip: passes that correlate at 0.85 are refused and at 0.95 spliced", "[t302][loopslip]")
{
    // 6.6.4's threshold: a splice whose segments correlate below 0.9 is refused, above it made, with gains from c.
    LoopHost host;
    host.total = seconds(10.0);
    Options o;
    o.speedCents = cents(2.0);

    SECTION("0.85: refused")
    {
        const Mixed audio(host, 0.85);
        CorridorEngine engine;
        const Result r = play(engine, host.blocks(), audio, o);
        CHECK(r.made().empty());
        REQUIRE(r.refusedCount() >= 3);
        for (const Splice& s : r.splices)
        {
            INFO("refused at " << s.at << " with c " << s.correlation);
            CHECK(s.correlation > 0.75);
            CHECK(s.correlation < 0.9);
        }
        CHECK(r.last.loopStatus == LoopStatus::Confirmed);
        CHECK(r.last.notRepeating);
    }
    SECTION("0.95: spliced")
    {
        const Mixed audio(host, 0.95);
        CorridorEngine engine;
        const Result r = play(engine, host.blocks(), audio, o);
        CHECK(r.refusedCount() == 0);
        REQUIRE(r.made().size() >= 3);
        for (const Splice& s : r.made())
        {
            INFO("made at " << s.at << " with c " << s.correlation);
            CHECK(s.correlation >= 0.9);
            CHECK(s.correlation < 0.99);
        }
        CHECK_FALSE(r.last.notRepeating);
    }
}

TEST_CASE("LoopSlip: the check is over the crossfade's own audio and not the audio before it", "[t302][loopslip]")
{
    // 6.6.4: the two segments are compared over the crossfade window. Each pass is a fixed loud clip with a 20,000-sample
    // gap of its own quiet noise from 2,000 samples in, rising from 0.005 to 0.05, so the quietest window of a beat that
    // reaches the gap is at the gap's start or the beat's, right after audio that repeats. At 0.5x the far wall's
    // window opens a little into each pass, so its splices land in the gap. The head's audio through the crossfade is
    // recorded there, so a splice is checked over the gap and refused (a resync), and none is made in it; a check over
    // the 20 ms before the place would pass on the clip and splice unrelated noise.
    LoopHost host;
    host.total = seconds(16.0);
    const Gapped audio(host);
    Options o;
    o.speedCents = cents(0.5);
    CorridorEngine engine;
    const Result r = play(engine, host.blocks(), audio, o);
    const auto span = static_cast<std::int64_t>(std::ceil(0.5 * static_cast<double>(kX))) + 1;
    REQUIRE(r.refusedCount() >= 2);
    CHECK(r.last.seeks == 0);
    for (const Splice& s : r.splices)
    {
        const std::int64_t at = audio.offsetOf(s.from.i);
        const bool inGap = at + span > Gapped::kGap && at < Gapped::kGapEnd;
        INFO("splice at " << s.at << ", " << at << " into its pass, c " << s.correlation << ", refused " << s.refused);
        CHECK(inGap == s.refused);
        if (s.refused)
            CHECK(s.correlation < 0.5);
    }
}

TEST_CASE("LoopSlip: slip waits a whole pass after the tempo moves", "[t302][loopslip]")
{
    // 6.6.4: slip needs a constant tempo across the pass; if the tempo moved inside the last pass, slip is off and the
    // window says so. FL steps an automated tempo on a 0.001 BPM grid (M15); here the host's tempo moves 0.002 BPM once,
    // a block start at 250,000, where a splice would otherwise come within the pass.
    LoopHost host;
    host.total = seconds(9.0);
    const ClipAudio clip(host, 0.25, 27);
    std::vector<Block> blocks = host.blocks();
    std::int64_t change = -1;
    for (Block& b : blocks)
        if (b.w0 >= 250'000)
        {
            change = change < 0 ? b.w0 : change;
            b.host.bpm = 140.002;
        }
    REQUIRE(change > 0);
    Options o;
    o.speedCents = cents(2.0);
    CorridorEngine engine;
    const Result r = play(engine, blocks, clip, o);
    const auto pass = static_cast<std::int64_t>(std::ceil(4.0 * 60.0 * kFs / 140.002));
    const CorridorStatus& moved = r.holding(change).status;
    CHECK_FALSE(moved.loopTempoSteady);
    CHECK_FALSE(moved.slipReady);
    CHECK(moved.loopStatus == LoopStatus::Confirmed);
    bool before = false;
    bool after = false;
    for (const Splice& s : r.made())
    {
        INFO("splice at " << s.at);
        CHECK((s.at < change || s.at >= change + pass));
        before = before || s.at < change;
        after = after || s.at >= change + pass;
    }
    CHECK(before);
    CHECK(after);
    CHECK(r.upTo(change + pass + 2048).status.loopTempoSteady);
}

TEST_CASE("LoopSlip: a typed length the audio does not confirm shows LOOP NOT REPEATING", "[t302][loopslip]")
{
    // Live 12.1's Session view: clip loops are invisible to plugins and the PPQ runs straight on, so the length is
    // typed (6.6.4 source 3). The audio repeats every bar.
    Song song;
    song.ppqWraps = false;
    song.loopPoints = false;
    song.loopEnd = 4.0;
    song.total = 330'000;
    const Run run = generate(song);
    const auto audio = [&](std::int64_t w) { return run.audio[static_cast<std::size_t>(w)]; };
    Options o;
    o.speedCents = cents(2.0);
    o.loop = LoopTracker::Setting::Typed;

    SECTION("one bar: confirmed, and spliced")
    {
        o.typedBars = 1.0;
        CorridorEngine engine;
        const Result r = play(engine, run.blocks, audio, o);
        CHECK(r.last.loopStatus == LoopStatus::Confirmed);
        CHECK(r.last.loopSource == LoopSource::Typed);
        CHECK(r.made().size() >= 2);
        CHECK(r.refusedCount() == 0);
        CHECK(r.last.seeks == 0);
        CHECK(r.last.state == CorridorState::Loop);
    }
    SECTION("five beats: LOOP NOT REPEATING, the input at 1.00x")
    {
        o.typedBars = 1.25;
        CorridorEngine engine;
        const Result r = play(engine, run.blocks, audio, o);
        CHECK(r.last.loopStatus == LoopStatus::NotRepeating);
        CHECK(r.splices.empty());
        CHECK(r.last.state == CorridorState::Starved);
        // A typed length pre-rolls every start (6.6.4, T3.03): silence, then the pre-roll's bank at 2x. Once that is
        // spent, nothing is spliced: the input at 1.00x.
        CHECK(r.last.preRolls == 1);
        REQUIRE(r.last.sags == 1);
        CHECK(firstOffThru(r, run.audio, r.last.sagStartedAt + r.last.sagLength, song.total) == -1);
    }
}

TEST_CASE("LoopSlip: splices fall 96 s apart at 15/14 for 4 bars", "[t302][loopslip]")
{
    // 4.2 and 13.4 #5: a 4-bar loop at 140 BPM is 329,142.857 samples; at 15/14 the bank a splice adds lasts
    // Lambda / (r - 1) = 96 s. FL's passes are whole samples apart (329,143 or 329,142), so the jumps are too, and
    // each splice lands in the last beat before the wall: between the latest start's bank and that plus (r - 1) of a
    // beat. The first splice is made from the wall after the first pass; the rest come every 96 s.
    LoopHost host;
    host.loopBeats = 16.0;
    host.total = seconds(310.0);
    const ClipAudio clip(host, 0.25, 23);
    const double r1 = 15.0 / 14.0;
    Options o;
    o.speedCents = cents(r1);
    o.keepOutput = false;
    o.keepBlocks = false;
    CorridorEngine engine;
    const Result r = play(engine, host.blocks(), clip, o);
    CHECK(r.allocations == 0);
    CHECK(r.refusedCount() == 0);
    CHECK(r.last.seeks == 0);
    const std::vector<Splice> made = r.made();
    REQUIRE(made.size() == 4);
    const double rate = made[1].rate;
    CHECK(std::abs(rate - r1) < 1e-12);
    const double beat = host.beat();
    double sum = 0.0;
    for (std::size_t i = 1; i < made.size(); ++i)
    {
        const Splice& s = made[i];
        INFO("splice " << i << " at " << s.at << ", bank " << s.bank << ", jump " << s.jump);
        CHECK(s.bank >= latestBank(rate) - 1e-6);
        CHECK(s.bank <= latestBank(rate) + (rate - 1.0) * beat / rate + 1.0);
        const double whole = std::abs(s.jump);
        CHECK(whole == std::floor(whole));
        CHECK(std::abs(whole - 329'142.857) < 1.0);
        if (i + 1 < made.size())
        {
            // The bank the jump added, spent at r - 1 a sample, to the next splice's bank.
            const Splice& next = made[i + 1];
            const double delta = static_cast<double>(next.at - s.at);
            CHECK(std::abs(delta * (rate - 1.0) - (s.bank + whole - next.bank)) < 1.0);
            CHECK(std::abs(delta - whole / (rate - 1.0)) <= beat / rate + 64.0);
            sum += delta;
        }
    }
    const double mean = sum / static_cast<double>(made.size() - 2) / kFs;
    WARN("splices at " << made[0].at << ", " << made[1].at << ", " << made[2].at << ", " << made[3].at
                       << ": mean spacing " << mean << " s");
    CHECK(std::abs(mean - 96.0) < 0.25);
    // Never older than a loop and the last beat: d at most L_D + the jump + the splice's own bank.
    CHECK(r.maxLag <= CorridorEngine::kLatency + 329'144.0 + latestBank(rate) + (rate - 1.0) * beat / rate + 2.0);
}

TEST_CASE("LoopSlip: the status names the bar being heard and counts down to the next splice", "[t302][loopslip]")
{
    // 6.6.1 and 8.7: "hearing bar X" is the tag under the read head (CorridorStatus::heard), and the splice timer is
    // nextSpliceIn. A 1-bar loop at 140 sped up to 15/14 on FL's transport: PRIMING at 1.00x through the first pass (the
    // head reads w - 66), the first splice from the wall, then one every Lambda / (r - 1) = 24 s, each jumping the head
    // back by a loop. The heard position is the musical position of the source sample under the head throughout, the
    // splices included; the timer counts the output samples down to each near-wall splice, and once that splice is
    // planned (in the last beat before its latest start) it is exact.
    LoopHost host;
    host.loopBeats = 4.0;
    host.total = seconds(62.0);
    const ClipAudio clip(host, 0.25, 31);
    const double rate = 15.0 / 14.0;
    Options o;
    o.speedCents = cents(rate);
    o.keepOutput = false;
    CorridorEngine engine;
    const Result r = play(engine, host.blocks(), clip, o);
    CHECK(r.allocations == 0);
    const std::vector<Splice> made = r.made();
    REQUIRE(made.size() >= 3);

    // The heard tag: the musical position of the head's source sample, away from the pass starts.
    const double bps = host.beatsPerSample();
    std::size_t checked = 0;
    std::size_t checkedAfterSplice = 0;
    std::size_t checkedFirstPass = 0;
    for (const After& a : r.after)
    {
        const double p = toDouble(a.position);
        const auto whole = static_cast<std::int64_t>(std::floor(p));
        const std::int64_t k = host.passOf(whole);
        if (whole - host.passStart(k) < 64 || host.passStart(k + 1) - whole < 64)
            continue;
        INFO("block ending at " << a.end << ", head at " << p);
        REQUIRE(a.status.heard.known);
        REQUIRE(a.status.heard.hasPpq);
        CHECK(a.status.heard.playing);
        const double truth = (p - static_cast<double>(k) * host.lambda()) * bps;
        CHECK(std::abs(a.status.heard.ppq - truth) < 1e-4);
        ++checked;
        if (a.end > made[1].at + 2048)
            ++checkedAfterSplice;
        if (a.end < host.passStart(1))
        {
            // PRIMING at 1.00x: the head reads w - 66, so it hears the host's PPQ of 66 samples ago.
            CHECK(std::abs(a.status.heard.ppq - static_cast<double>(a.end - CorridorEngine::kLatency) * bps) < 1e-6);
            ++checkedFirstPass;
        }
    }
    CHECK(checked > r.after.size() / 2);
    CHECK(checkedAfterSplice > 500);
    CHECK(checkedFirstPass > 50);

    // The splice timer before each near-wall splice: from 2 s out it never promises an earlier splice than the real one,
    // it falls by the block's length (or more, once the place is chosen) from block to block, and it is exact (within a
    // sample) once the splice is planned.
    for (std::size_t i = 1; i < made.size(); ++i)
    {
        const Splice& s = made[i];
        INFO("splice " << i << " at " << s.at);
        REQUIRE(s.jump < 0.0);
        const After* previous = nullptr;
        std::size_t exact = 0;
        for (const After& a : r.after)
        {
            if (a.end > s.at || a.end <= s.at - seconds(2.0))
                continue;
            INFO("block ending at " << a.end << ": next splice in " << a.status.nextSpliceIn);
            const std::int64_t real = s.at - a.end;
            REQUIRE(a.status.nextSpliceIn >= 0);
            CHECK(a.status.nextSpliceIn >= real - 1);
            if (std::abs(a.status.nextSpliceIn - real) <= 1)
                ++exact;
            if (previous != nullptr)
                CHECK(a.status.nextSpliceIn <= previous->status.nextSpliceIn - (a.end - previous->end) + 1);
            previous = &a;
        }
        CHECK(exact >= 1);
    }
}

TEST_CASE("LoopSlip: a splice lands in the quietest 20 ms of the last beat before the wall", "[t302][loopslip]")
{
    // 6.6.4: every beat of the loop has one 25 ms dip, 40 dB down. The crossfade lasts 20 ms of output, which is r * 20 ms
    // of source: at 2x (40 ms) its window holds the whole dip, at the other ratios it lies inside it. At the near wall
    // the place is found one loop back (the head's own audio is not recorded yet), at the far wall in the head's own
    // audio.
    LoopHost host;
    const DippedClip audio(host);
    for (const double ratio : {2.0, 15.0 / 14.0, 0.5})
    {
        INFO("ratio " << ratio);
        host.total = seconds(ratio == 2.0 ? 9.5 : ratio > 1.0 ? 54.0 : 12.0);
        Options o;
        o.speedCents = cents(ratio);
        CorridorEngine engine;
        const Result r = play(engine, host.blocks(), audio, o);
        const std::vector<Splice> made = r.made();
        REQUIRE(made.size() >= 2);
        for (const Splice& s : made)
        {
            const std::int64_t at = audio.inBeat(s.from.i);
            const auto span = static_cast<std::int64_t>(std::ceil(s.rate * static_cast<double>(kX))) + 1;
            INFO("splice at " << s.at << " starts " << at << " samples into its beat, spanning " << span);
            if (span <= DippedClip::kDip)
            {
                CHECK(at >= DippedClip::kDipAt - 3);
                CHECK(at + span <= DippedClip::kDipAt + DippedClip::kDip + 3);
            }
            else
            {
                CHECK(at <= DippedClip::kDipAt + 3);
                CHECK(at + span >= DippedClip::kDipAt + DippedClip::kDip - 3);
            }
        }
    }
}

TEST_CASE("LoopSlip: PRIMING shows the loop not yet known and LOOP follows the first wrap", "[t302][loopslip]")
{
    // MS3 checklist item 1 and 13.4 #5, at core level on FL's transport: a 2-bar loop, loop points from the first block
    // (M4), a speed-up to 2x. Until the first wrap and its check the input plays at 1.00x (PRIMING, "loop not yet
    // known"). The first splice is made from the wall, both voices at 1.00x on the same whole-sample copies, so the
    // output is the input delayed L_D through its crossfade. Then a pattern switch to 1 bar (the loop points change, the
    // position stays): the loop drops with its cause, the head resyncs, and the next wrap's loop takes over.
    Song song;
    song.loopEnd = 8.0;
    song.switchAt = 360'000;
    song.switchEnd = 4.0;
    song.total = 560'000;
    const Run run = generate(song);
    Options o;
    o.speedCents = cents(2.0);
    CorridorEngine engine;
    const Result r = play(engine, run.blocks, [&](std::int64_t w) { return run.audio[static_cast<std::size_t>(w)]; }, o);
    CHECK(r.allocations == 0);
    CHECK(r.last.seeks == 0);
    CHECK(r.last.wallViolations == 0);

    const CorridorStatus& priming = r.upTo(100'000).status;
    CHECK(priming.state == CorridorState::Priming);
    CHECK(priming.loopStatus == LoopStatus::Seeded);
    CHECK(priming.loopSource == LoopSource::HostPoints);
    CHECK(priming.loopCause == LoopCause::None);
    CHECK(priming.loopBeats == 8.0);
    CHECK(priming.loopFitsRing);
    CHECK_FALSE(priming.slipReady);
    CHECK(priming.primingLeft > 60'000);
    CHECK(priming.primingLeft < 70'000);
    CHECK(firstOffThru(r, run.audio, 0, 100'000) == -1);

    const std::vector<Splice> made = r.made();
    REQUIRE(made.size() >= 3);
    const Splice& first = made.front();
    CHECK(first.at > run.wrapsAt[0]);
    CHECK(first.at < run.wrapsAt[0] + 2 * 20'572);
    CHECK(first.rate == 1.0);
    CHECK(first.bank == 0.0);
    CHECK(first.jump < 0.0);
    CHECK(first.correlation >= 0.999999);
    CHECK(firstOffThru(r, run.audio, 0, first.at + kX) == -1);
    CHECK(r.upTo(first.at + kX + kT + 4096).status.state == CorridorState::Loop);
    // After the fade the rate rises from 1.00x to 2x over T, as the sag falls, rather than stepping.
    std::size_t rising = 0;
    for (const After& a : r.after)
    {
        if (a.end > first.at + kX + 64 && a.end < first.at + kX + kT - 64)
        {
            ++rising;
            CHECK(a.status.playedRate > 1.0);
            CHECK(a.status.playedRate < 2.0);
        }
        if (a.end > first.at + kX + kT + 8 && a.end < first.at + kX + kT + 8192)
            CHECK(a.status.playedRate == 2.0);
    }
    CHECK(rising >= 1);

    // The switch: the loop drops with the cause "pattern changed", the head resyncs to rest, PRIMING again.
    const CorridorStatus& switched = r.holding(song.switchAt).status;
    CHECK(switched.loopCause == LoopCause::HostLoopChanged);
    CHECK(std::string(toString(switched.loopCause)) == "pattern changed");
    CHECK(switched.loopStatus == LoopStatus::Seeded);
    CHECK(switched.loopBeats == 4.0);
    CHECK(switched.crossfading);
    CHECK(switched.lag == 0.0);
    CHECK(switched.state == CorridorState::Priming);
    // The new loop's first wrap and check, then a splice on it.
    bool again = false;
    for (const Splice& s : made)
        again = again || (s.at > song.switchAt && std::abs(std::abs(s.jump) - 82'285.7) < 1.0);
    CHECK(again);
    CHECK(r.last.loopBeats == 4.0);
    CHECK(r.last.loopStatus == LoopStatus::Confirmed);
}

TEST_CASE("LoopSlip: a seek drops the loop and PRIMING gives the cause", "[t302][loopslip]")
{
    Song song;
    song.loopEnd = 4.0;
    song.seeks = {{250'000, 1.0}};
    song.total = 400'000;
    const Run run = generate(song);
    Options o;
    o.speedCents = cents(2.0);
    CorridorEngine engine;
    const Result r = play(engine, run.blocks, [&](std::int64_t w) { return run.audio[static_cast<std::size_t>(w)]; }, o);
    REQUIRE_FALSE(r.made().empty());
    CHECK(r.made().front().at < 250'000);
    CHECK(r.upTo(250'000).status.state == CorridorState::Loop);
    // The jump persists into the next block: a seek, dated at the jump.
    const After* confirming = nullptr;
    for (std::size_t i = 0; i + 1 < r.after.size(); ++i)
        if (r.after[i].end == 250'000)
            confirming = &r.after[i + 2];
    REQUIRE(confirming != nullptr);
    CHECK(confirming->status.seeks == 1);
    CHECK(confirming->status.lastDiscontinuity == 250'000);
    CHECK(confirming->status.loopCause == LoopCause::Seek);
    CHECK(confirming->status.state == CorridorState::Priming);
    CHECK(confirming->status.lag == 0.0);
}

TEST_CASE("LoopSlip: Re-prime flushes and starts over", "[t302][loopslip]")
{
    // 6.6.4 and anti-goal X2: Re-prime flushes the ring and starts loop detection over. The head resyncs to rest behind
    // the fast-attack crossfade (7.4), wD moves to the press, the loop and its memory go, and a splice needs a whole loop
    // recorded after it.
    Song song;
    song.loopEnd = 4.0;
    song.total = 480'000;
    const Run run = generate(song);
    std::int64_t press = -1;
    for (const Block& b : run.blocks)
        if (b.w0 >= 200'000)
        {
            press = b.w0;
            break;
        }
    REQUIRE(press > 0);
    Options o;
    o.speedCents = cents(2.0);
    o.reprimes = {press};
    CorridorEngine engine;
    const Result r = play(engine, run.blocks, [&](std::int64_t w) { return run.audio[static_cast<std::size_t>(w)]; }, o);
    CHECK(r.allocations == 0);
    const std::vector<Splice> made = r.made();
    REQUIRE(made.size() >= 2);
    CHECK(made.front().at < press);
    CHECK(r.upTo(press).status.state == CorridorState::Loop);
    CHECK(r.upTo(press).status.reprimes == 0);

    const CorridorStatus& pressed = r.holding(press).status;
    CHECK(pressed.reprimes == 1);
    CHECK(pressed.lastDiscontinuity == press);
    CHECK(pressed.loopCause == LoopCause::Reprime);
    CHECK(pressed.loopStatus == LoopStatus::Seeded);
    CHECK(pressed.crossfading);
    CHECK(pressed.lag == 0.0);
    CHECK(pressed.state == CorridorState::Priming);
    const std::int64_t needed = 82'286 + CorridorEngine::kSpliceSearch + kX + CorridorEngine::kLatency;
    CHECK(pressed.primingLeft > needed - 2048);
    CHECK(pressed.primingLeft < needed + 64);
    // The next splice reads only audio recorded after the press.
    const Splice* next = nullptr;
    for (const Splice& s : made)
        if (next == nullptr && s.at > press)
            next = &s;
    REQUIRE(next != nullptr);
    CHECK(next->from.i + static_cast<std::int64_t>(next->jump) - kX >= press);
    CHECK(r.last.loopStatus == LoopStatus::Confirmed);
    CHECK(engine.loopTracker().memory().valid);
}

TEST_CASE("LoopSlip: behind a latent slot the early wrap is no seek and the splice comes from the audio", "[t302][loopslip]")
{
    // FL 26.2 M20: behind a plugin of latency L the PPQ wraps L samples before the audio, to the loop start minus L. The
    // MS1 engine took that jump for a seek beyond 10 ms. The tag table knows it for the loop's wrap; the splices take
    // their place from the audio and Lambda, never from the wrap block, so they join the same whole-sample copies as
    // without latency, and never read before the song's audio arrived at L.
    for (const std::int64_t latency : {std::int64_t{1024}, std::int64_t{12'000}})
    {
        for (const double ratio : {2.0, 0.5})
        {
            INFO("L = " << latency << ", ratio " << ratio);
            Song song;
            song.latency = latency;
            song.loopEnd = 4.0;
            song.total = (ratio > 1.0 ? 420'000 : 600'000) + latency;
            const Run run = generate(song);
            REQUIRE(run.wrapsAt.size() >= 3);
            Options o;
            o.speedCents = cents(ratio);
            CorridorEngine engine;
            const Result r = play(engine, run.blocks,
                                  [&](std::int64_t w) { return run.audio[static_cast<std::size_t>(w)]; }, o);
            CHECK(r.last.seeks == 0);
            CHECK(r.refusedCount() == 0);
            const std::vector<Splice> made = r.made();
            REQUIRE(made.size() >= 2);
            for (const Splice& s : made)
            {
                INFO("splice at " << s.at << ", jump " << s.jump << ", c " << s.correlation);
                CHECK(s.correlation >= 0.9);
                const std::int64_t older = s.jump < 0.0 ? s.from.i + static_cast<std::int64_t>(s.jump) : s.from.i;
                CHECK(older - kX >= latency);
                // Where the check and the crossfade stay inside one pass, the copies join exactly.
                if (insidePass(run, s.from.i - kX - 64, 3 * kX + 192) && insidePass(run, older - kX - 64, 3 * kX + 192))
                {
                    CHECK(s.correlation >= 0.999999);
                    CHECK(std::abs(s.jump) == std::floor(std::abs(s.jump)));
                }
            }
            if (ratio < 1.0)
            {
                // The lag runs on through the first wrap: no resync there.
                const CorridorStatus& after = r.holding(run.wrapsAt[0] + 1).status;
                const double expected = 0.5 * static_cast<double>(r.holding(run.wrapsAt[0] + 1).status.written - run.deckStart);
                CHECK(std::abs(after.lag - expected) < 2.0);
            }
        }
    }
}

TEST_CASE("LoopSlip: a backward jump without loop points is a provisional loop and a seek once the audio refutes it", "[t302][loopslip]")
{
    // 6.6.4: a backward jump is a provisional loop and does not resync; it is dropped (resync) when the audio after it
    // does not match the audio one span earlier. Here the user seeks back in a song that does not loop, with no loop
    // points: the head runs on behind until the check refutes the loop, then resyncs with wD at the jump.
    Song song;
    song.looping = false;
    song.loopPoints = false;
    song.freshEachPass = true;
    song.loopEnd = 64.0;
    const std::int64_t jumpAt = 200'000;
    song.seeks = {{jumpAt, 2.0}};
    song.total = 260'000;
    const Run run = generate(song);
    Options o;
    o.speedCents = cents(0.5);
    CorridorEngine engine;
    const Result r = play(engine, run.blocks, [&](std::int64_t w) { return run.audio[static_cast<std::size_t>(w)]; }, o);
    // The jump and the block after it: no seek, the lag runs on.
    const After* jumpBlock = nullptr;
    for (std::size_t i = 0; i + 2 < r.after.size(); ++i)
        if (r.after[i].end == jumpAt)
            jumpBlock = &r.after[i + 2];
    REQUIRE(jumpBlock != nullptr);
    CHECK(jumpBlock->status.seeks == 0);
    CHECK(jumpBlock->status.loopStatus == LoopStatus::Provisional);
    CHECK(jumpBlock->status.loopSource == LoopSource::ObservedWrap);
    CHECK(std::abs(jumpBlock->status.lag - 0.5 * static_cast<double>(jumpBlock->end)) < 2.0);
    // The check 50 ms on refutes it: a seek at the jump, and the resync.
    CHECK(r.last.seeks == 1);
    CHECK(r.last.lastDiscontinuity == jumpAt);
    CHECK(r.last.loopCause == LoopCause::NoMatch);
    const CorridorStatus& resynced = r.upTo(jumpAt + 2400 + 3 + 4096).status;
    CHECK(resynced.seeks == 1);
    CHECK(resynced.lag < 0.5 * 4096.0 + 2048.0);
}

TEST_CASE("LoopSlip: a loop longer than the ring is never spliced", "[t302][loopslip]")
{
    // 6.6.4: Lambda must fit in the ring with a second to spare; a 4-bar loop (6.86 s) does not fit 7.5 s. A speed-up
    // then has no loop to wait for: STARVED, not PRIMING.
    LoopHost host;
    host.loopBeats = 16.0;
    host.total = seconds(16.0);
    const ClipAudio clip(host, 0.25, 25);
    Options o;
    o.speedCents = cents(2.0);
    o.corridorSeconds = 7.5;
    CorridorEngine engine;
    const Result r = play(engine, host.blocks(), clip, o);
    CHECK(r.splices.empty());
    CHECK_FALSE(r.last.loopFitsRing);
    CHECK(r.last.state == CorridorState::Starved);
    CHECK(r.last.loopStatus == LoopStatus::Provisional);
}

TEST_CASE("LoopSlip: silence one loop apart is a match", "[t302][loopslip]")
{
    // A loop with 25 ms of digital silence in every beat: the quietest window is silent, and at 1.12 the crossfade's
    // 21.5 ms of source fits inside it, so both segments are silent. Silence onto silence is a clean splice (as the
    // tracker's rule for silent windows has it, a window below -90 dBFS proves nothing either way): it is made with
    // c = 1, not refused as LOOP NOT REPEATING.
    struct Silenced
    {
        DippedClip dipped;
        float operator()(std::int64_t w) const
        {
            const std::int64_t in = dipped.inBeat(w);
            return in >= DippedClip::kDipAt && in < DippedClip::kDipAt + DippedClip::kDip ? 0.0f : dipped(w);
        }
    };
    LoopHost host;
    host.total = seconds(34.0);
    const Silenced audio{DippedClip(host)};
    Options o;
    o.speedCents = cents(1.12);
    CorridorEngine engine;
    const Result r = play(engine, host.blocks(), audio, o);
    CHECK(r.refusedCount() == 0);
    const std::vector<Splice> made = r.made();
    REQUIRE(made.size() >= 3);
    std::size_t silent = 0;
    for (std::size_t i = 1; i < made.size(); ++i)
    {
        const Splice& s = made[i];
        const std::int64_t at = audio.dipped.inBeat(s.from.i);
        INFO("splice at " << s.at << ", " << at << " into its beat, c " << s.correlation);
        CHECK(at >= DippedClip::kDipAt - 1);
        CHECK(at + 1076 <= DippedClip::kDipAt + DippedClip::kDip + 1);
        CHECK(s.correlation == 1.0);
        // The nearest jump among those that tie: the passes' own offset, round(Lambda) or one sample less.
        CHECK(std::abs(s.jump) == std::floor(std::abs(s.jump)));
        CHECK(std::abs(std::abs(s.jump) - host.lambda()) < 1.0);
        ++silent;
    }
    CHECK(silent >= 2);
}

TEST_CASE("LoopSlip: a confirmed loop is used from the sample its check decided", "[t302][loopslip]")
{
    // 6.6.5's invariant needs every decision at an exact sample. The tracker confirms the first pass of a bar at 140 BPM
    // when its 50 ms check ends, at sample 87,153 (the check starts a loop, the search and 50 ms plus 64 after the start),
    // inside the block [87,040, 88,064). Slip may plan from that sample, not from the block's start: the first splice,
    // made from the wall, is then placed no earlier than the head's position there. The clip is silent from 4,614 to
    // 5,714 samples into each pass, so a plan made 113 samples early would find a quieter window one loop back and
    // splice before the decision.
    struct Hushed
    {
        ClipAudio clip;
        float operator()(std::int64_t w) const
        {
            const std::int64_t offset = w - clip.host.passStart(clip.host.passOf(w));
            return offset >= 4'614 && offset < 5'714 ? 0.0f : clip(w);
        }
    };
    LoopHost host;
    host.total = seconds(3.0);
    const Hushed audio{ClipAudio(host, 0.25, 29)};
    Options o;
    o.speedCents = cents(2.0);
    CorridorEngine engine;
    const Result r = play(engine, host.blocks(), audio, o);
    REQUIRE(engine.loopTracker().decidedAt() == 87'153);
    const std::vector<Splice> made = r.made(); // made() returns a new list: keep it while `first` refers into it
    REQUIRE_FALSE(made.empty());
    const Splice& first = made.front();
    INFO("first splice at " << first.at << ", from " << first.from.i);
    CHECK(first.from.i >= 87'153 - CorridorEngine::kLatency + 1);
    CHECK(first.at >= 87'153);
    // Before the decision's sample slip was not ready; after it, it was.
    CHECK_FALSE(r.upTo(87'040).status.slipReady);
    CHECK(r.holding(87'153).status.slipReady);
}

TEST_CASE("LoopSlip: the output does not depend on the blocks through splices", "[t302][loopslip]")
{
    // 13.4 #2 and 6.6.5's invariant with loop slip running: FL's blocks, the same with 3,000 extra splits, and one-sample
    // blocks give bit-identical output, splices and states, at both walls.
    for (const double ratio : {2.0, 0.5})
    {
        INFO("ratio " << ratio);
        Song song;
        song.loopEnd = 4.0;
        song.total = ratio > 1.0 ? 300'000 : 380'000;
        const Run plain = generate(song);
        Song randomSong = song;
        std::uint64_t state = 9;
        for (int i = 0; i < 3000; ++i)
            randomSong.extraEdges.push_back(
                static_cast<std::int64_t>(testaudio::nextUniform(state) * static_cast<double>(song.total)));
        const Run random = generate(randomSong);
        Song singleSong = song;
        for (std::int64_t w = 1; w < song.total; ++w)
            singleSong.extraEdges.push_back(w);
        const Run single = generate(singleSong);
        REQUIRE(single.blocks.size() == static_cast<std::size_t>(song.total));

        Options o;
        o.speedCents = cents(ratio);
        o.keepBlocks = false;
        std::vector<Result> results;
        for (const Run* run : {&plain, &random, &single})
        {
            CorridorEngine engine;
            results.push_back(play(engine, run->blocks,
                                   [&](std::int64_t w) { return plain.audio[static_cast<std::size_t>(w)]; }, o));
        }
        const Result& first = results.front();
        REQUIRE(first.made().size() >= 2);
        for (std::size_t i = 1; i < results.size(); ++i)
        {
            INFO("partition " << i);
            const Result& other = results[i];
            CHECK(other.allocations == 0);
            REQUIRE(other.splices.size() == first.splices.size());
            for (std::size_t k = 0; k < first.splices.size(); ++k)
            {
                CHECK(other.splices[k].at == first.splices[k].at);
                CHECK(other.splices[k].jump == first.splices[k].jump);
                CHECK(other.splices[k].correlation == first.splices[k].correlation);
                CHECK(other.splices[k].from == first.splices[k].from);
            }
            std::int64_t firstDifference = -1;
            for (std::size_t n = 0; n < first.left.size() && firstDifference < 0; ++n)
                if (!sameBits(first.left[n], other.left[n]) || !sameBits(first.right[n], other.right[n]))
                    firstDifference = static_cast<std::int64_t>(n);
            CHECK(firstDifference == -1);
            CHECK(other.finalPosition == first.finalPosition);
            CHECK(other.last.state == first.last.state);
        }
    }
}
