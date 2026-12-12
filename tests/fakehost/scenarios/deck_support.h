#pragma once

// Support for the Deck's fake-host scenarios (DESIGN 13.4, Spool Deck; PLAN T1.09).
//
// The scenarios drive the built Deck through raw VST3 calls, as FL does, and see inside it through the test channel
// that development builds put on the component (plugins/deck/TestChannel.h): the window's actions (mode, Return, a
// typed speed, settings) and the window's snapshot (the corridor state, the lag, the render detectors, the notes).
//
// The fake host runs faster than real time unless a run is paced, and the Deck rightly takes 2 s of audio at 1.5x or
// faster for a render (6.8.4, detector 3). In the MASTER role a render plays the plain delayed input, so scenarios that
// test TAPE itself over a fast run put the Deck in the EFFECT role, where a render plays what TAPE plays (with no
// lookahead the two are the same sample for sample). The render scenarios (deck_10, deck_11) use the MASTER role.

#include "Scenario.h"

#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include "../../../plugins/deck/TestChannel.h"

#include "spool_testaudio/Levels.h"
#include "spool_testaudio/Signals.h"

#include <catch2/catch_test_macros.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

namespace deckscenario
{
    using namespace spool::fakehost;
    using spool::deck::DeckStatus;
    using spool::deck::EngineState;
    using spool::deck::RenderDetector;
    using spool::deck::TestCommand;

    inline constexpr int kLatency = 66;  // L_D (DESIGN 6.6.1, 6.13)
    inline constexpr double kFs = 48000.0;
    using Channels = std::vector<std::vector<float>>;

    // A fallback only: the fake host's main() already sets SPOOL_LOG_DIR before any plugin loads (to <out>\logs for a
    // run by hand, unless it names an absolute folder already, as ctest's does), so this changes nothing in the three
    // programs. It keeps a scenario that some other main() runs from logging to %LOCALAPPDATA%: when SPOOL_LOG_DIR is
    // unset, the Deck's log goes to <out>/<program>/<scenario>/logs.
    inline void useLogFolder(std::string_view scenario)
    {
        wchar_t existing[8];
        if (GetEnvironmentVariableW(L"SPOOL_LOG_DIR", existing, 8) > 0)
            return;
        const auto folder = scenario::outputDir(scenario) / "logs";
        std::filesystem::create_directories(folder);
        SetEnvironmentVariableW(L"SPOOL_LOG_DIR", folder.c_str());
    }

    // The Deck's test channel, for the window's actions and its status. Message thread only, as the window's calls.
    //
    // The interface is asked for at each call and released straight after, so no reference to the plugin's object
    // outlives the plugin module (a host must release what it holds before it unloads a module).
    class Channel
    {
    public:
        explicit Channel(FakeHost& host) : host_(host)
        {
            INFO("the Deck answers the test channel only in development builds (SPOOL_TEST_FEATURES)");
            const Reference channel(host_);
            REQUIRE(channel.get() != nullptr);
        }

        Channel(const Channel&) = delete;
        Channel& operator=(const Channel&) = delete;

        [[nodiscard]] DeckStatus status() const
        {
            DeckStatus s;
            REQUIRE(tryStatus(s));
            return s;
        }

        void command(TestCommand command, double value = 0.0) const
        {
            REQUIRE(tryCommand(command, value));
        }

        // Stored settings as the window changes them, e.g. R"({"exportRole":"EFFECT"})".
        void settings(const std::string& json) const
        {
            REQUIRE(trySettings(json));
        }

        // For calls made on the message thread inside a run (no Catch2 there): false on any failure.
        bool tryCommand(TestCommand command, double value = 0.0) const noexcept
        {
            const Reference channel(host_);
            return channel.get() != nullptr
                   && channel.get()->command(static_cast<Steinberg::int32>(command), value) == Steinberg::kResultOk;
        }

        bool trySettings(const std::string& json) const noexcept
        {
            const Reference channel(host_);
            return channel.get() != nullptr && channel.get()->applySettings(json.c_str()) == Steinberg::kResultOk;
        }

        bool tryStatus(DeckStatus& s) const noexcept
        {
            s = DeckStatus{};
            const Reference channel(host_);
            return channel.get() != nullptr && channel.get()->getStatus(&s) == Steinberg::kResultOk;
        }

        // TAPE needs its ring, built on the Deck's worker after TAPE is chosen (6.6.1). Waits until it is offered, so
        // a run's first block adopts it and every run starts the same way.
        bool waitForRing(FakeHost& host, std::uint64_t rings = 1, std::chrono::milliseconds timeout = std::chrono::seconds(20)) const
        {
            const auto deadline = std::chrono::steady_clock::now() + timeout;
            while (std::chrono::steady_clock::now() < deadline)
            {
                if (status().ringsBuilt >= rings)
                    return true;
                host.idle(std::chrono::milliseconds(5));
            }
            return false;
        }

    private:
        // One queryInterface and its release.
        class Reference
        {
        public:
            explicit Reference(FakeHost& host) noexcept
            {
                void* object = nullptr;
                if (host.component() != nullptr
                    && host.component()->queryInterface(spool::deck::kDeckTestChannelIid, &object) == Steinberg::kResultOk)
                    channel_ = static_cast<spool::deck::IDeckTestChannel*>(object);
            }

            ~Reference()
            {
                if (channel_ != nullptr)
                    channel_->release();
            }

            Reference(const Reference&) = delete;
            Reference& operator=(const Reference&) = delete;

            [[nodiscard]] spool::deck::IDeckTestChannel* get() const noexcept { return channel_; }

        private:
            spool::deck::IDeckTestChannel* channel_ = nullptr;
        };

        FakeHost& host_;
    };

    // ---- the speed parameter (DESIGN 6.14) ----

    // The taper exactly as spool::taper computes it, so a scenario knows the cents the Deck makes of a value.
    inline double centsFromNormalised(double x)
    {
        constexpr double k = 5.3;
        constexpr double range = 2400.0;
        if (std::isnan(x))
            return 0.0;
        if (x <= 0.0)
            return -range;
        if (x >= 1.0)
            return range;
        return range * (std::sinh(k * (2.0 * x - 1.0)) / std::sinh(k));
    }

    inline double normalisedFromCents(double cents)
    {
        constexpr double k = 5.3;
        constexpr double range = 2400.0;
        if (std::isnan(cents))
            return 0.5;
        if (cents <= -range)
            return 0.0;
        if (cents >= range)
            return 1.0;
        const double x = (std::asinh(cents / range * std::sinh(k)) / k + 1.0) * 0.5;
        return x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);
    }

    // The speed the Deck uses for a host's automation value: JUCE hands the parameter a float.
    inline double centsOfAutomation(double normalised)
    {
        return centsFromNormalised(static_cast<double>(static_cast<float>(normalised)));
    }

    // r = 2^(c / 1200), as spool::units::ratioFromCents.
    inline double ratioFromCents(double cents)
    {
        return std::exp2(cents / 1200.0);
    }

    inline std::uint32_t parameterId(const FakeHost& host, std::string_view title)
    {
        const auto info = host.findParameter(title);
        REQUIRE(info.has_value());
        return info->id;
    }

    // ---- signals ----

    // A sum of partials up to 16 kHz under a long raised-cosine gate after `lead` samples of silence, per channel: a
    // band-limited signal whose exact value is known at any position, so a resample can be checked against it.
    struct Partials
    {
        std::vector<spool::testaudio::Partial> parts[2];
        spool::testaudio::Gate gate;
        double lead = 4800.0;
        double sampleRate = kFs;

        [[nodiscard]] double at(int channel, double position) const
        {
            const double t = position - lead;
            const double gain = spool::testaudio::gateGain(gate, t);
            if (gain == 0.0)
                return 0.0;
            double sum = 0.0;
            for (const auto& p : parts[channel])
            {
                const double cycles = p.hz * t / sampleRate;
                sum += p.amplitude * std::sin(2.0 * std::numbers::pi * (cycles - std::floor(cycles)) + p.phaseRadians);
            }
            return gain * sum;
        }
    };

    inline Partials makePartials(double lengthFrames, double rms, std::uint64_t seed, double lead = 4800.0)
    {
        Partials s;
        s.parts[0] = spool::testaudio::randomPartials(8, 100.0, 16000.0, rms, seed);
        s.parts[1] = spool::testaudio::randomPartials(8, 100.0, 16000.0, rms, seed + 1);
        s.gate = {lengthFrames - 2.0 * lead, 2400.0, 2400.0};
        s.lead = lead;
        return s;
    }

    inline InputSource input(const Partials& s)
    {
        return InputSource::generator([s](std::int64_t first, std::int32_t count, std::int32_t channel, float* out) {
            for (std::int32_t i = 0; i < count; ++i)
                out[i] = static_cast<float>(s.at(channel > 0 ? 1 : 0, static_cast<double>(first + i)));
        });
    }

    // Uniform noise in [-amplitude, amplitude) as float, per channel (splitmix64).
    inline Channels noise(std::size_t frames, double amplitude, std::uint64_t seed, int channels = 2)
    {
        Channels out(static_cast<std::size_t>(channels), std::vector<float>(frames));
        for (int c = 0; c < channels; ++c)
        {
            const auto x = spool::testaudio::whiteNoise(frames, amplitude, seed + static_cast<std::uint64_t>(c));
            for (std::size_t n = 0; n < frames; ++n)
                out[static_cast<std::size_t>(c)][n] = static_cast<float>(x[n]);
        }
        return out;
    }

    // A sine per channel as float (right a fifth up), for checks of steps and crossfades.
    inline Channels sines(std::size_t frames, double hz, double amplitude)
    {
        Channels out(2, std::vector<float>(frames));
        for (std::size_t n = 0; n < frames; ++n)
        {
            out[0][n] = static_cast<float>(amplitude * std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(n) / kFs));
            out[1][n] = static_cast<float>(amplitude * std::sin(2.0 * std::numbers::pi * 1.5 * hz * static_cast<double>(n) / kFs));
        }
        return out;
    }

    // ---- checks ----

    // The first output sample (in [begin, end)) that differs, bit for bit, from the input delayed by `delay` (zero
    // before the input starts), or -1. A mono output is checked against the first input channel.
    inline std::int64_t firstDelayMismatch(const std::vector<std::vector<float>>& output, const Channels& in,
                                           std::int64_t delay, std::size_t begin = 0,
                                           std::size_t end = std::numeric_limits<std::size_t>::max())
    {
        for (std::size_t c = 0; c < output.size(); ++c)
        {
            const auto& out = output[c];
            const auto& x = in[std::min(c, in.size() - 1)];
            const std::size_t last = std::min(end, out.size());
            for (std::size_t n = begin; n < last; ++n)
            {
                const std::int64_t source = static_cast<std::int64_t>(n) - delay;
                const float expected = source >= 0 && source < static_cast<std::int64_t>(x.size()) ? x[static_cast<std::size_t>(source)] : 0.0f;
                if (std::memcmp(&out[n], &expected, sizeof(float)) != 0)
                    return static_cast<std::int64_t>(n);
            }
        }
        return -1;
    }

    // The first sample where two outputs differ bit for bit, or -1 (a length difference counts at the shorter end).
    inline std::int64_t firstDifference(const std::vector<std::vector<float>>& a, const std::vector<std::vector<float>>& b)
    {
        if (a.size() != b.size())
            return 0;
        for (std::size_t c = 0; c < a.size(); ++c)
        {
            const std::size_t n = std::min(a[c].size(), b[c].size());
            for (std::size_t i = 0; i < n; ++i)
                if (std::memcmp(&a[c][i], &b[c][i], sizeof(float)) != 0)
                    return static_cast<std::int64_t>(i);
            if (a[c].size() != b[c].size())
                return static_cast<std::int64_t>(n);
        }
        return -1;
    }

    inline double maxAbs(const std::vector<std::vector<float>>& output, std::size_t begin, std::size_t end)
    {
        double peak = 0.0;
        for (const auto& channel : output)
            for (std::size_t n = begin; n < std::min(end, channel.size()); ++n)
                peak = std::max(peak, static_cast<double>(std::abs(channel[n])));
        return peak;
    }

    // The largest sample-to-sample step over [begin, end).
    inline double maxStep(const std::vector<std::vector<float>>& output, std::size_t begin, std::size_t end)
    {
        double step = 0.0;
        for (const auto& channel : output)
            for (std::size_t n = std::max<std::size_t>(begin, 1); n < std::min(end, channel.size()); ++n)
                step = std::max(step, std::abs(static_cast<double>(channel[n]) - static_cast<double>(channel[n - 1])));
        return step;
    }

    // 13.4 #17: nothing allocated inside process(). Development builds count operator new calls on the audio thread from
    // the module's load (AllocationCounter.h), so at a scenario's end the count covers every block the Deck processed.
    inline void checkNoAllocations(FakeHost& host)
    {
        const Channel channel(host);
        const DeckStatus s = channel.status();
        CHECK(s.allocationCounter == 1);
        CHECK(s.block.allocations == 0);
    }

    // Whether any of the host's debug lines (the Deck's log goes there too) contains `text`.
    inline bool logged(const FakeHost& host, std::string_view text)
    {
        for (const auto& line : host.debugOutput())
            if (line.text.find(text) != std::string::npos)
                return true;
        return false;
    }

    // A plan's audio blocks re-cut so that each change sample starts a block and the 64 samples before it are exactly
    // one block. Knots sit at block starts and the speed between two knots is interpolated (DESIGN 7.3), so a speed
    // that changes at s ramps from the knot before s: the same ramp in every partition only if every partition has
    // the same block before s. That is 7.3's one inherent block dependence; elsewhere the cuts are the plan's own.
    // Flush calls are not kept.
    inline BlockPlan withChangeBlocks(const BlockPlan& plan, std::initializer_list<std::int64_t> changes)
    {
        std::vector<std::int64_t> edges{0};
        for (const auto size : plan.audioBlockSizes())
            edges.push_back(edges.back() + static_cast<std::int64_t>(size));
        const std::int64_t total = edges.back();
        for (const auto s : changes)
        {
            std::erase_if(edges, [s](std::int64_t e) { return e > s - 64 && e < s; });
            edges.push_back(std::max<std::int64_t>(0, s - 64));
            edges.push_back(s);
        }
        std::sort(edges.begin(), edges.end());
        edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
        std::vector<std::size_t> sizes;
        for (std::size_t i = 1; i < edges.size(); ++i)
            if (edges[i] <= total && edges[i] > edges[i - 1])
                sizes.push_back(static_cast<std::size_t>(edges[i] - edges[i - 1]));
        return BlockPlan::fromSizes(sizes);
    }
}
