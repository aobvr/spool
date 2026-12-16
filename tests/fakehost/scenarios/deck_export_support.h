#pragma once

// Support for the Deck's export-print scenarios (DESIGN 6.8.3, 13.4 #10 to #12; PLAN T3.05): deck_10, deck_11 and
// deck_12 arm the print, render, and check the sidecar the Deck writes.
//
//   - ExportPlace: the scenario's own settings file (SPOOL_TEST_SETTINGS, read by development builds instead of the
//     user's settings.json, with the format already answered) and its print folder, both in the scenario's out folder.
//     Make it before loading the Deck: the processor reads the variable when it is made.
//   - presentationLatency(): the host's IAudioPresentationLatency call for the main input, as FL makes it before each
//     render (the head trim's source 1, FL 26.2 M7).
//   - flRender(): a transport as FL sends a render behind a latent plugin (M7, M20): L - 429 samples stopped at PPQ 0,
//     then playing from two ticks (429 samples) before the song's start, which comes at sample L.
//   - againstExact(): a print against the exact band-limited signal it is the resample of.

#include "deck_support.h"

#include "pluginterfaces/vst/ivstaudioprocessor.h"

#include "spool_testaudio/Wav.h"

#include <fstream>

namespace deckscenario
{
    // The scenario's settings file and print folder; SPOOL_TEST_SETTINGS names the file while this lives.
    class ExportPlace
    {
    public:
        explicit ExportPlace(std::string_view scenario, const char* format = "float32")
            : dir(spool::fakehost::scenario::outputDir(scenario)), prints(dir / "prints"), settingsFile(dir / "settings.json")
        {
            std::error_code ec;
            std::filesystem::remove_all(prints, ec);
            std::ofstream(settingsFile, std::ios::binary | std::ios::trunc) << "{\"printFormat\":\"" << format << "\",\"printOvers\":\"trim\"}";
            spool::fakehost::scenario::setEnvironment("SPOOL_TEST_SETTINGS", settingsFile);
        }

        ~ExportPlace()
        {
            spool::fakehost::scenario::setEnvironment("SPOOL_TEST_SETTINGS", std::nullopt);
        }

        ExportPlace(const ExportPlace&) = delete;
        ExportPlace& operator=(const ExportPlace&) = delete;

        // The Deck's settings for an armed print to this folder, under `project`.
        [[nodiscard]] std::string armedSettings(const std::string& project, bool armed = true) const
        {
            std::string folder = utf8(prints);
            std::string escaped;
            for (const char c : folder)
                escaped += c == '\\' ? std::string("\\\\") : std::string(1, c);
            return "{\"printArmed\":" + std::string(armed ? "true" : "false") + ",\"projectName\":\"" + project
                   + "\",\"printFolder\":\"" + escaped + "\",\"exportRole\":\"MASTER\"}";
        }

        // Every file in <prints>\<project>, sorted.
        [[nodiscard]] std::vector<std::filesystem::path> files(const std::string& project) const
        {
            std::vector<std::filesystem::path> found;
            std::error_code ec;
            for (const auto& entry : std::filesystem::directory_iterator(prints / project, ec))
                if (entry.is_regular_file())
                    found.push_back(entry.path());
            std::sort(found.begin(), found.end());
            return found;
        }

        static std::string utf8(const std::filesystem::path& path)
        {
            const auto text = path.u8string();
            return std::string(reinterpret_cast<const char*>(text.data()), text.size());
        }

        const std::filesystem::path dir;
        const std::filesystem::path prints;
        const std::filesystem::path settingsFile;
    };

    // The host tells the Deck the main input's presentation latency (VST3 IAudioPresentationLatency), as FL does on its
    // main thread before every render (M7). False when the Deck does not offer the interface.
    inline bool presentationLatency(FakeHost& host, std::uint32_t samples, Steinberg::Vst::BusDirection direction = Steinberg::Vst::kInput)
    {
        void* object = nullptr;
        if (host.component() == nullptr
            || host.component()->queryInterface(Steinberg::Vst::IAudioPresentationLatency_iid, &object) != Steinberg::kResultOk
            || object == nullptr)
            return false;
        auto* latency = static_cast<Steinberg::Vst::IAudioPresentationLatency*>(object);
        const bool ok = latency->setAudioPresentationLatencySamples(direction, 0, samples) == Steinberg::kResultOk;
        latency->release();
        return ok;
    }

    // FL's render behind a latent plugin of L samples (L >= 429): stopped at PPQ 0, then playing two ticks early.
    inline Transport flRender(std::int64_t latency, double bpm = 140.0)
    {
        const double early = 429.0 * bpm / 60.0 / kFs;
        return Transport(kFs).tempo(bpm).seek(latency - 429, -early).play(latency - 429);
    }

    // Waits (pumping the message thread, where the Deck's timer runs) until the export print is no longer being
    // captured or written; returns the last status.
    inline DeckStatus waitForExport(FakeHost& host, const Channel& channel, std::chrono::seconds timeout = std::chrono::seconds(120))
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        DeckStatus s = channel.status();
        while (std::chrono::steady_clock::now() < deadline)
        {
            s = channel.status();
            const auto status = static_cast<spool::deck::ExportPrintStatus>(s.exportStatus);
            if (status != spool::deck::ExportPrintStatus::None && status != spool::deck::ExportPrintStatus::Capturing)
                return s;
            host.idle(std::chrono::milliseconds(20));
        }
        return s;
    }

    struct PrintCheck
    {
        spool::testaudio::Residual residual;
        std::size_t frames = 0;
        bool headerComplete = false;
    };

    // A print against the exact signal it should be: frame m is the input's band-limited signal at source position
    // head + m * rate.
    inline PrintCheck againstExact(const std::filesystem::path& file, const Partials& input, double rate, std::int64_t head)
    {
        PrintCheck check;
        const auto wav = spool::testaudio::readWav(file);
        check.headerComplete = wav.headerComplete;
        check.frames = wav.audio.frames();
        std::vector<spool::testaudio::Residual> channels;
        for (int c = 0; c < static_cast<int>(wav.audio.channelCount()); ++c)
        {
            std::vector<double> ideal(check.frames);
            for (std::size_t m = 0; m < check.frames; ++m)
                ideal[m] = input.at(c, static_cast<double>(head) + static_cast<double>(m) * rate);
            channels.push_back(spool::testaudio::residual(ideal, wav.audio.channels[static_cast<std::size_t>(c)]));
        }
        check.residual = spool::testaudio::combineResiduals(channels);
        return check;
    }

    // ceil(N / rate) as the Deck's print computes it (6.8.1), for N source frames.
    inline std::int64_t printFrames(std::int64_t sourceFrames, double rate)
    {
        const double q = static_cast<double>(sourceFrames) / rate;
        const double whole = std::floor(q);
        return static_cast<std::int64_t>(q - whole <= std::ldexp(1.0, -20) ? whole : whole + 1.0);
    }
}
