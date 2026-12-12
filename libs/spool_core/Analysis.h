#pragma once

#include "spool_core/KeyMath.h"

#include <array>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// Whole-file key analysis and the tempo helpers for a dropped file (DESIGN 9.3, 9.4, 9.6, 9.7; PLAN T3.06).
//
// Key (9.3), written from the papers as the research prototyped it (key.py):
//   1. mix to mono;
//   2. a short-time spectrum: Hann window of 8192 points, hop 2048, at 44.1 or 48 kHz (16384 / 4096 at 88.2 or
//      96 kHz; stftSetupFor() for other rates);
//   3. spectral peaks between 55 and 2000 Hz, within 60 dB of the frame's maximum, their frequency refined by a
//      parabola through the three bins around each peak, on the magnitude raised to kInterpolationPower;
//   4. the tuning offset from the same peaks (9.4, batch form): the circular mean of their cents, weighted by
//      magnitude, with its resultant length as the confidence;
//   5. chroma: each peak's magnitude goes to its pitch class relative to the estimated reference, weighted by
//      cos^2 of its distance from the class's centre; one 12-bin vector for the whole file;
//   6. Pearson correlation with the 24 rotations of a key profile: Faraldo's EDM profile by default, bgate, or
//      Krumhansl-Kessler as the "general" choice;
//   7. the best two keys, and the margin between their correlations as the confidence.
// The tuning is applied to the chroma, and shown, only when its confidence is at least 0.5 and it is beyond 10 c;
// otherwise d0 = 0 ("440 (assumed)").
//
// Threads (6.11, 9.7). Nothing here is for the audio thread: the analysis runs on a worker, which owns its own
// KeyAnalyzer. A KeyAnalyzer allocates its tables when it is made and its pitch histogram is a fixed size, so its
// memory does not grow with the length of what it is given.
//
// The tempo helpers (9.6, items 1 to 4) are suggestions for naming a print; the user confirms them.

namespace spool::analysis
{
    // ---- 9.3 step 2: the short-time spectrum ----

    struct StftSetup
    {
        int fftSize = 8192;
        int hop = 2048;
    };

    // The smallest power of two of at least fs / 6 Hz, and a quarter of it as the hop: 8192 / 2048 at 44.1 and
    // 48 kHz, 16384 / 4096 at 88.2 and 96 kHz, 32768 / 8192 at 176.4 and 192 kHz, so those rates all get 5.4 to
    // 5.9 Hz per bin (any rate gets 3 to 6). A rate that is not finite or not above 0 is taken as 48 kHz.
    [[nodiscard]] StftSetup stftSetupFor(double sampleRate) noexcept;

    // A real FFT of a power-of-two size (at least 4), through a complex FFT of half the size. The tables are
    // made once; transform() allocates nothing.
    class RealFft
    {
    public:
        explicit RealFft(int size);

        [[nodiscard]] int size() const noexcept { return size_; }

        // The bins 0 .. size / 2 of the DFT of `input` (size() samples): X[k] = sum x[n] e^(-2 pi j k n / N).
        void transform(const double* input, std::complex<double>* bins) noexcept;

    private:
        int size_ = 0;
        int half_ = 0;
        std::vector<std::complex<double>> twiddle_;   // e^(-2 pi j k / half), k < half / 2
        std::vector<std::complex<double>> unpack_;    // e^(-2 pi j k / size), k <= half
        std::vector<int> reversed_;                   // bit reversal of 0 .. half - 1
        std::vector<std::complex<double>> work_;
    };

    // ---- 9.3 step 3: spectral peaks ----

    inline constexpr double kPeakLowHz = 55.0;
    inline constexpr double kPeakHighHz = 2000.0;
    inline constexpr double kPeakRangeDb = 60.0;    // within this of the frame's largest bin (the whole spectrum)
    inline constexpr double kPeakFloorDb = -100.0;  // and above this, where a full-scale sine reads 0 dB

    // The parabola through the three bins around a peak is fitted to |X|^p. With the Hann window p = 0.2308 makes
    // the main lobe nearly a parabola, so a sine's frequency comes out within 0.03 c at 110 Hz (Werner and
    // Germain, 2016), where the parabola on the log magnitude (key.py) is up to 1.6 c off at 48 kHz.
    inline constexpr double kInterpolationPower = 0.2308;

    struct Peak
    {
        double hz = 0.0;
        double magnitude = 0.0;  // linear: a full-scale sine reads 1
    };

    // One frame's spectrum and peaks. The constructor allocates; peaks() allocates only to grow `out`.
    class SpectrumAnalyser
    {
    public:
        explicit SpectrumAnalyser(double sampleRate);

        [[nodiscard]] double sampleRate() const noexcept { return rate_; }
        [[nodiscard]] int fftSize() const noexcept { return setup_.fftSize; }
        [[nodiscard]] int hop() const noexcept { return setup_.hop; }

        // `frame` holds fftSize() samples. `out` is cleared, then given the frame's peaks in ascending frequency.
        void peaks(const float* frame, std::vector<Peak>& out);

        // The last frame's magnitudes, bins 0 .. fftSize() / 2, scaled as Peak::magnitude.
        [[nodiscard]] std::span<const double> magnitudes() const noexcept { return magnitude_; }

    private:
        double rate_ = 48000.0;
        StftSetup setup_;
        RealFft fft_;
        std::vector<double> window_;
        std::vector<double> windowed_;
        std::vector<std::complex<double>> bins_;
        std::vector<double> magnitude_;
        int lowBin_ = 1;   // the bins examined: their neighbours exist, and the band's edges are inside them
        int highBin_ = 1;
    };

    // ---- 9.4: the tuning offset, batch form ----

    inline constexpr double kTuningMinConfidence = 0.5;
    inline constexpr double kTuningMinCents = 10.0;

    struct Tuning
    {
        double cents = 0.0;        // d0 = 100 / (2 pi) * arg(z), in [-50, +50): arg is in (-pi, pi], so +50 is -50
        double confidence = 0.0;   // |z|, 0 .. 1
        bool applied = false;      // confidence >= 0.5 and |d0| > 10 c: the chroma uses it and the window shows it

        // d0 where it is applied, else 0 (9.4).
        [[nodiscard]] double appliedCents() const noexcept { return applied ? cents : 0.0; }
    };

    // c_i = 1200 log2(f_i / 440), z = sum(a_i e^(2 pi j c_i / 100)) / sum(a_i). Normalised by sum(a_i), so neither
    // the offset nor its confidence depends on the level.
    class TuningAccumulator
    {
    public:
        void add(const Peak& peak) noexcept;
        void add(std::span<const Peak> peaks) noexcept;

        [[nodiscard]] Tuning tuning() const noexcept;
        [[nodiscard]] double weight() const noexcept { return sum_; }

    private:
        double re_ = 0.0;
        double im_ = 0.0;
        double sum_ = 0.0;
    };

    [[nodiscard]] Tuning estimateTuning(std::span<const Peak> peaks) noexcept;

    // ---- 9.3 step 5: chroma ----

    using Chroma = std::array<double, 12>;  // index = pitch class, C = 0 .. B = 11

    // Each peak's magnitude goes to its nearest pitch class relative to A4 = 440 * 2^(referenceCents / 1200),
    // weighted by cos^2(pi d), where d (|d| <= 0.5) is its distance in semitones from that class's centre.
    [[nodiscard]] Chroma chromaOf(std::span<const Peak> peaks, double referenceCents) noexcept;

    // The whole-file form: the peaks' magnitudes binned by pitch class at 0.1 c, so the chroma can be made at the
    // end with the tuning found from all of them, in constant memory (96 kB) whatever the length. The binning moves
    // a peak by at most 0.05 c.
    class PitchHistogram
    {
    public:
        static constexpr int kBinsPerCent = 10;
        static constexpr int kBins = 1200 * kBinsPerCent;

        PitchHistogram();

        void add(const Peak& peak) noexcept;
        void clear() noexcept;
        [[nodiscard]] Chroma chroma(double referenceCents) const noexcept;
        [[nodiscard]] double total() const noexcept { return total_; }

    private:
        std::vector<double> bins_;  // bin b holds cents above C (A4 = 440) in [b, b + 1) / kBinsPerCent
        double total_ = 0.0;
    };

    // ---- 9.3 step 6: key profiles ----

    enum class Profile : unsigned char
    {
        Edma,              // Faraldo 2016, learned from an EDM corpus (the default)
        Bgate,             // Faraldo 2017, Essentia's default: the median EDM profile with the weakest degrees zeroed
        KrumhanslKessler,  // the "general" choice
    };

    inline constexpr Profile kDefaultProfile = Profile::Edma;
    inline constexpr std::array<Profile, 3> kProfiles{Profile::Edma, Profile::Bgate, Profile::KrumhanslKessler};

    // Major then minor, tonic first: the values listed in [R-dsp 4.2] (two decimals for Faraldo's).
    struct ProfileValues
    {
        std::array<double, 12> major;
        std::array<double, 12> minor;
    };

    [[nodiscard]] const ProfileValues& profileValues(Profile profile) noexcept;
    [[nodiscard]] std::string_view profileName(Profile profile) noexcept;  // "EDMA", "bgate", "Krumhansl"

    // Pearson's r; 0 when either side has no variance or the sizes differ.
    [[nodiscard]] double pearson(std::span<const double> a, std::span<const double> b) noexcept;

    struct KeyScore
    {
        keys::Key key;
        double correlation = 0.0;
    };

    // The chroma against the 24 rotations, best first. Ties keep the order C maj, C min, Db maj, Db min, ...
    [[nodiscard]] std::array<KeyScore, 24> scoreKeys(const Chroma& chroma, Profile profile) noexcept;

    // ---- 9.3 step 7: the result ----

    struct KeyResult
    {
        bool valid = false;           // the audio held pitched material with some contrast between pitch classes
        Profile profile = kDefaultProfile;
        KeyScore best;
        KeyScore second;
        double margin = 0.0;          // best - second: the confidence (9.3 step 7)
        Tuning tuning;
        Chroma chroma{};              // with the applied tuning, scaled to a sum of 1 (all 0 when there were no peaks)
        double seconds = 0.0;         // the audio given
        std::int64_t frames = 0;      // spectrum frames analysed
        std::int64_t peaks = 0;       // peaks found in them
    };

    // 9.3 step 1: the channels' mean into `out` (frames samples), exactly (l + r) / 2 for two channels. A null
    // channel pointer counts as silence; no channels give silence.
    void mixToMono(const float* const* channels, int numChannels, std::size_t frames, float* out) noexcept;

    // The analysis of one stream of audio at one rate, fed in pieces of any size. Only whole frames are analysed:
    // the last fftSize() - hop() samples or fewer wait for more input and are left out of the result.
    class KeyAnalyzer
    {
    public:
        explicit KeyAnalyzer(double sampleRate, Profile profile = kDefaultProfile);

        void push(std::span<const float> mono);
        // Mixes the channels to mono (their mean) first. A null channel pointer counts as silence.
        void push(const float* const* channels, int numChannels, std::size_t frames);

        // What the audio so far gives. The input can go on afterwards.
        [[nodiscard]] KeyResult result() const;
        // The same chroma and tuning scored with another profile.
        [[nodiscard]] KeyResult resultFor(Profile profile) const;

        [[nodiscard]] std::int64_t samplesPushed() const noexcept { return pushed_; }
        [[nodiscard]] double sampleRate() const noexcept { return spectrum_.sampleRate(); }

    private:
        void analyseFrame();

        SpectrumAnalyser spectrum_;
        Profile profile_;
        std::vector<float> frame_;    // the samples waiting for the next frame
        std::size_t filled_ = 0;
        std::vector<float> mono_;     // push()'s mixdown
        std::vector<Peak> framePeaks_;
        TuningAccumulator tuning_;
        PitchHistogram histogram_;
        std::int64_t pushed_ = 0;
        std::int64_t frames_ = 0;
        std::int64_t peaks_ = 0;
    };

    // A whole mono signal at once.
    [[nodiscard]] KeyResult analyseKey(std::span<const float> mono, double sampleRate, Profile profile = kDefaultProfile);

    // 9.3, last paragraph: audio that was varispeeded upstream (with "FL is at the new tempo" the Deck's input is
    // the result) carries the source's key moved by `appliedCents` (1200 log2(Bh / Bo)). The source's key and
    // tuning are the detected ones with it removed: total = d0 - appliedCents, moved by its nearest semitone, with
    // the residual in [-50, +50) as the source's tuning.
    struct SourceKey
    {
        keys::Key key;
        double tuningCents = 0.0;
    };

    [[nodiscard]] SourceKey removeVarispeed(keys::Key detected, double tuningCents, double appliedCents) noexcept;

    // ---- 9.6: tempo helpers for a dropped file ----

    inline constexpr double kMinTempo = 20.0;   // the Deck's BPM range (6.14)
    inline constexpr double kMaxTempo = 999.0;

    // Tempo metadata (item 2). The WAV `acid` chunk's payload (24 bytes or more: flags, root note, two unknown
    // fields, beats, metre, then the tempo as a little-endian float at offset 20); nothing for a one-shot (flag
    // bit 0) or a tempo outside 20 .. 999.
    [[nodiscard]] std::optional<double> acidChunkTempo(std::span<const std::uint8_t> chunk) noexcept;

    // An ID3v2 tag (2.2, 2.3 or 2.4) from its "ID3" header on: the TBPM frame (TBP in 2.2) as a number in
    // 20 .. 999. Text in ISO-8859-1, UTF-16 with a byte order mark, UTF-16BE or UTF-8. A tag cut short gives what
    // was read up to the cut.
    [[nodiscard]] std::optional<double> id3Tempo(std::span<const std::uint8_t> tag);

    // A FLAC file's Vorbis comment BPM= (or TEMPO=), from the "fLaC" marker on.
    [[nodiscard]] std::optional<double> flacTempo(std::span<const std::uint8_t> head);

    // The tempo a file declares, read from its head: a WAV's acid chunk or id3 chunk, an AIFF's ID3 chunk, an
    // ID3v2 tag at the start (MP3), or a FLAC's Vorbis comment. Reads chunk headers and seeks past audio; reads at
    // most kMaxMetadataBytes of any one tag. Nothing when there is none or the file cannot be read.
    inline constexpr std::size_t kMaxMetadataBytes = 4u << 20;
    [[nodiscard]] std::optional<double> tempoMetadata(const std::filesystem::path& file);

    // A tempo token in a file name (item 2): a number of 20 .. 999 (decimals allowed) next to "bpm" in any case,
    // with at most one space, "_" or "-" between them: "140bpm", "128 BPM", "Loop_174_bpm", "bpm-120". In a
    // print's own name, "[125-140bpm ...]", it is the print's tempo, 140. The first such token counts.
    [[nodiscard]] std::optional<double> fileNameTempo(std::string_view utf8Name);

    // The exact-loop rule (item 3): BPM = beats * 60 * fs / frames for every whole number of bars from 1 to
    // maxBars whose BPM lies in [minBpm, maxBpm]. Bar counts that are powers of two come first (1, 2, 4, 8, ...),
    // then the others, each in ascending bars.
    inline constexpr double kLoopMinBpm = 88.0;
    inline constexpr double kLoopMaxBpm = 176.0;
    inline constexpr int kLoopMaxBars = 64;

    struct LoopTempo
    {
        int bars = 0;
        int beats = 0;
        double bpm = 0.0;
    };

    [[nodiscard]] std::vector<LoopTempo> loopTempos(std::int64_t frames, double sampleRate, double minBpm = kLoopMinBpm,
                                                    double maxBpm = kLoopMaxBpm, int beatsPerBar = 4,
                                                    int maxBars = kLoopMaxBars);

    // The /2 and x2 buttons (item 4): nothing when the result leaves 20 .. 999.
    [[nodiscard]] std::optional<double> halfTempo(double bpm) noexcept;
    [[nodiscard]] std::optional<double> doubleTempo(double bpm) noexcept;

    // The suggestions in 9.6's order: the Deck's own BPM (item 1), the metadata, the file name, then the exact-loop
    // candidates. Equal tempos (within 0.0005 BPM, so equal at three decimals) are one suggestion with every source.
    enum TempoSource : unsigned
    {
        kFromDeck = 1u,
        kFromMetadata = 2u,
        kFromFileName = 4u,
        kFromLoop = 8u,
    };

    struct TempoSuggestion
    {
        double bpm = 0.0;
        unsigned sources = 0;  // TempoSource bits
        int bars = 0;          // the bars of the exact-loop candidate, when kFromLoop is set
    };

    [[nodiscard]] std::vector<TempoSuggestion> tempoSuggestions(std::optional<double> deckBpm, std::optional<double> metadataBpm,
                                                                std::optional<double> fileNameBpm,
                                                                std::span<const LoopTempo> loop);
}
