#include "spool_core/Analysis.h"

#include "spool_core/CharConv.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>

namespace spool::analysis
{
    namespace
    {
        constexpr double kPi = std::numbers::pi;
        constexpr double kTwoPi = 2.0 * std::numbers::pi;

        // A tuning offset this close below +50 c is +50 c within rounding, and reads -50 (9.4).
        constexpr double kHalfSemitoneGuard = 1e-9;

        // Equal tempos for the suggestions: equal at three decimals.
        constexpr double kSameTempo = 0.0005;

        bool finitePositive(double x) noexcept
        {
            return std::isfinite(x) && x > 0.0;
        }

        bool inTempoRange(double bpm) noexcept
        {
            return std::isfinite(bpm) && bpm >= kMinTempo && bpm <= kMaxTempo;
        }

        std::optional<double> tempoIfInRange(double bpm) noexcept
        {
            if (inTempoRange(bpm))
                return bpm;
            return std::nullopt;
        }

        // ---- bytes ----

        std::uint32_t le32(const std::uint8_t* p) noexcept
        {
            return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) | (static_cast<std::uint32_t>(p[2]) << 16)
                 | (static_cast<std::uint32_t>(p[3]) << 24);
        }

        std::uint32_t be32(const std::uint8_t* p) noexcept
        {
            return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) | (static_cast<std::uint32_t>(p[2]) << 8)
                 | static_cast<std::uint32_t>(p[3]);
        }

        std::uint32_t be24(const std::uint8_t* p) noexcept
        {
            return (static_cast<std::uint32_t>(p[0]) << 16) | (static_cast<std::uint32_t>(p[1]) << 8) | static_cast<std::uint32_t>(p[2]);
        }

        std::uint32_t synchsafe(const std::uint8_t* p) noexcept
        {
            return (static_cast<std::uint32_t>(p[0] & 0x7F) << 21) | (static_cast<std::uint32_t>(p[1] & 0x7F) << 14)
                 | (static_cast<std::uint32_t>(p[2] & 0x7F) << 7) | static_cast<std::uint32_t>(p[3] & 0x7F);
        }

        bool startsWith(std::span<const std::uint8_t> bytes, std::string_view text) noexcept
        {
            return bytes.size() >= text.size() && std::memcmp(bytes.data(), text.data(), text.size()) == 0;
        }

        char lower(char c) noexcept
        {
            return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        }

        bool equalsIgnoringCase(std::string_view a, std::string_view b) noexcept
        {
            if (a.size() != b.size())
                return false;
            for (std::size_t i = 0; i < a.size(); ++i)
                if (lower(a[i]) != lower(b[i]))
                    return false;
            return true;
        }

        // A whole string that is a decimal number (spaces around it allowed): the tempo, if it is in range.
        std::optional<double> tempoFromText(std::string_view text)
        {
            while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
                text.remove_prefix(1);
            while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
                text.remove_suffix(1);
            if (text.empty())
                return std::nullopt;
            double value = 0.0;
            const auto [end, error] = spool::fromChars(text.data(), text.data() + text.size(), value, std::chars_format::fixed);
            if (error != std::errc{} || end != text.data() + text.size())
                return std::nullopt;
            return tempoIfInRange(value);
        }

        // An ID3v2 text frame's payload (its encoding byte first) as ASCII up to the first terminator; characters
        // beyond ASCII end the text (a tempo is plain digits).
        std::string id3Text(std::span<const std::uint8_t> payload)
        {
            std::string text;
            if (payload.empty())
                return text;
            const std::uint8_t encoding = payload[0];
            payload = payload.subspan(1);
            if (encoding == 0 || encoding == 3)
            {
                for (const std::uint8_t b : payload)
                {
                    if (b == 0 || b >= 0x80)
                        break;
                    text.push_back(static_cast<char>(b));
                }
                return text;
            }
            if (encoding == 1 || encoding == 2)
            {
                bool bigEndian = encoding == 2;
                if (encoding == 1)
                {
                    if (payload.size() < 2)
                        return text;
                    if (payload[0] == 0xFE && payload[1] == 0xFF)
                        bigEndian = true;
                    else if (!(payload[0] == 0xFF && payload[1] == 0xFE))
                        return text;
                    payload = payload.subspan(2);
                }
                for (std::size_t i = 0; i + 1 < payload.size(); i += 2)
                {
                    const unsigned hi = bigEndian ? payload[i] : payload[i + 1];
                    const unsigned lo = bigEndian ? payload[i + 1] : payload[i];
                    const unsigned unit = (hi << 8) | lo;
                    if (unit == 0 || unit >= 0x80)
                        break;
                    text.push_back(static_cast<char>(unit));
                }
            }
            return text;
        }

        // A FLAC VORBIS_COMMENT block's payload: BPM= or TEMPO=, the first one that holds a tempo.
        std::optional<double> vorbisCommentTempo(std::span<const std::uint8_t> block)
        {
            if (block.size() < 8)
                return std::nullopt;
            std::size_t at = 0;
            const std::uint32_t vendor = le32(block.data());
            at += 4;
            if (vendor > block.size() - at)
                return std::nullopt;
            at += vendor;
            if (block.size() - at < 4)
                return std::nullopt;
            const std::uint32_t count = le32(block.data() + at);
            at += 4;
            for (std::uint32_t i = 0; i < count; ++i)
            {
                if (block.size() - at < 4)
                    return std::nullopt;
                const std::uint32_t length = le32(block.data() + at);
                at += 4;
                if (length > block.size() - at)
                    return std::nullopt;
                const std::string_view comment(reinterpret_cast<const char*>(block.data() + at), length);
                at += length;
                const auto equals = comment.find('=');
                if (equals == std::string_view::npos)
                    continue;
                const std::string_view name = comment.substr(0, equals);
                if (equalsIgnoringCase(name, "BPM") || equalsIgnoringCase(name, "TEMPO"))
                    if (const auto tempo = tempoFromText(comment.substr(equals + 1)))
                        return tempo;
            }
            return std::nullopt;
        }

        // ---- file reading ----

        struct Reader
        {
            std::ifstream in;
            std::uint64_t size = 0;

            explicit Reader(const std::filesystem::path& file)
            {
                std::error_code ec;
                const auto bytes = std::filesystem::file_size(file, ec);
                if (ec)
                    return;
                size = bytes;
                in.open(file, std::ios::binary);
            }

            [[nodiscard]] bool ok() const { return static_cast<bool>(in); }

            // `count` bytes at `offset`, fewer at the end of the file; empty when nothing could be read.
            std::vector<std::uint8_t> read(std::uint64_t offset, std::uint64_t count)
            {
                std::vector<std::uint8_t> bytes;
                if (offset >= size)
                    return bytes;
                count = std::min(count, size - offset);
                in.clear();
                in.seekg(static_cast<std::streamoff>(offset));
                if (!in)
                    return bytes;
                bytes.resize(static_cast<std::size_t>(count));
                in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(count));
                bytes.resize(static_cast<std::size_t>(std::max<std::streamsize>(0, in.gcount())));
                return bytes;
            }
        };

        // WAV: chunks with little-endian sizes, each padded to an even size. The acid chunk wins over an ID3 tag.
        std::optional<double> wavTempo(Reader& reader)
        {
            std::optional<double> id3;
            std::uint64_t at = 12;
            for (int chunks = 0; chunks < 4096 && at + 8 <= reader.size; ++chunks)
            {
                const auto header = reader.read(at, 8);
                if (header.size() < 8)
                    break;
                const std::string_view id(reinterpret_cast<const char*>(header.data()), 4);
                const std::uint64_t size = le32(header.data() + 4);
                const std::uint64_t body = at + 8;
                if (size > reader.size - body)
                    break;  // runs past the end of the file
                if (id == "acid")
                {
                    if (const auto tempo = acidChunkTempo(reader.read(body, std::min<std::uint64_t>(size, 64))))
                        return tempo;
                }
                else if ((id == "id3 " || id == "ID3 ") && !id3)
                {
                    id3 = id3Tempo(reader.read(body, std::min<std::uint64_t>(size, kMaxMetadataBytes)));
                }
                at = body + size + (size & 1u);
            }
            return id3;
        }

        // AIFF and AIFC: chunks with big-endian sizes, padded to an even size; the ID3 chunk.
        std::optional<double> aiffTempo(Reader& reader)
        {
            std::uint64_t at = 12;
            for (int chunks = 0; chunks < 4096 && at + 8 <= reader.size; ++chunks)
            {
                const auto header = reader.read(at, 8);
                if (header.size() < 8)
                    break;
                const std::string_view id(reinterpret_cast<const char*>(header.data()), 4);
                const std::uint64_t size = be32(header.data() + 4);
                const std::uint64_t body = at + 8;
                if (size > reader.size - body)
                    break;
                if (id == "ID3 " || id == "id3 ")
                    return id3Tempo(reader.read(body, std::min<std::uint64_t>(size, kMaxMetadataBytes)));
                at = body + size + (size & 1u);
            }
            return std::nullopt;
        }

        // FLAC: metadata blocks after "fLaC", each with a one-byte type (bit 7: the last) and a 24-bit size.
        std::optional<double> flacFileTempo(Reader& reader)
        {
            std::uint64_t at = 4;
            for (int blocks = 0; blocks < 256 && at + 4 <= reader.size; ++blocks)
            {
                const auto header = reader.read(at, 4);
                if (header.size() < 4)
                    break;
                const bool last = (header[0] & 0x80) != 0;
                const int type = header[0] & 0x7F;
                const std::uint64_t size = be24(header.data() + 1);
                const std::uint64_t body = at + 4;
                if (size > reader.size - body)
                    break;
                if (type == 4)
                    return vorbisCommentTempo(reader.read(body, size));
                if (last)
                    break;
                at = body + size;
            }
            return std::nullopt;
        }
    }

    // ---- 9.3 step 2 ----

    StftSetup stftSetupFor(double sampleRate) noexcept
    {
        const double fs = finitePositive(sampleRate) ? sampleRate : 48000.0;
        int size = 4;
        while (size < fs / 6.0 && size < (1 << 20))
            size *= 2;
        return {size, size / 4};
    }

    RealFft::RealFft(int size)
    {
        if (size < 4 || !std::has_single_bit(static_cast<unsigned>(size)))
            throw std::invalid_argument("RealFft: the size must be a power of two of at least 4");
        size_ = size;
        half_ = size / 2;
        twiddle_.resize(static_cast<std::size_t>(half_ / 2));
        for (int k = 0; k < half_ / 2; ++k)
            twiddle_[static_cast<std::size_t>(k)] = std::polar(1.0, -kTwoPi * k / half_);
        unpack_.resize(static_cast<std::size_t>(half_ + 1));
        for (int k = 0; k <= half_; ++k)
            unpack_[static_cast<std::size_t>(k)] = std::polar(1.0, -kTwoPi * k / size_);
        reversed_.resize(static_cast<std::size_t>(half_));
        const int bits = std::countr_zero(static_cast<unsigned>(half_));
        for (int i = 0; i < half_; ++i)
        {
            int r = 0;
            for (int b = 0; b < bits; ++b)
                r |= ((i >> b) & 1) << (bits - 1 - b);
            reversed_[static_cast<std::size_t>(i)] = r;
        }
        work_.resize(static_cast<std::size_t>(half_));
    }

    void RealFft::transform(const double* input, std::complex<double>* bins) noexcept
    {
        // z[n] = x[2n] + j x[2n + 1], in bit-reversed order, then an iterative radix-2 FFT of size N / 2.
        for (int n = 0; n < half_; ++n)
            work_[static_cast<std::size_t>(reversed_[static_cast<std::size_t>(n)])] = {input[2 * n], input[2 * n + 1]};
        for (int length = 2; length <= half_; length <<= 1)
        {
            const int step = half_ / length;
            const int halfLength = length / 2;
            for (int start = 0; start < half_; start += length)
                for (int j = 0; j < halfLength; ++j)
                {
                    auto& a = work_[static_cast<std::size_t>(start + j)];
                    auto& b = work_[static_cast<std::size_t>(start + j + halfLength)];
                    const std::complex<double> v = b * twiddle_[static_cast<std::size_t>(j * step)];
                    b = a - v;
                    a += v;
                }
        }
        // The even and odd halves: E[k] = (Z[k] + Z*[M - k]) / 2, O[k] = (Z[k] - Z*[M - k]) / 2j, X[k] = E + W^k O.
        for (int k = 0; k <= half_; ++k)
        {
            const std::complex<double> z = work_[static_cast<std::size_t>(k % half_)];
            const std::complex<double> zc = std::conj(work_[static_cast<std::size_t>((half_ - k) % half_)]);
            const std::complex<double> even = 0.5 * (z + zc);
            const std::complex<double> odd = std::complex<double>(0.0, -0.5) * (z - zc);
            bins[k] = even + unpack_[static_cast<std::size_t>(k)] * odd;
        }
    }

    // ---- 9.3 step 3 ----

    SpectrumAnalyser::SpectrumAnalyser(double sampleRate)
        : rate_(finitePositive(sampleRate) ? sampleRate : 48000.0), setup_(stftSetupFor(rate_)), fft_(setup_.fftSize)
    {
        const int n = setup_.fftSize;
        window_.resize(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i)
            window_[static_cast<std::size_t>(i)] = 0.5 - 0.5 * std::cos(kTwoPi * i / n);  // periodic Hann
        windowed_.resize(static_cast<std::size_t>(n));
        bins_.resize(static_cast<std::size_t>(n / 2 + 1));
        magnitude_.resize(static_cast<std::size_t>(n / 2 + 1));
        lowBin_ = std::max(1, static_cast<int>(std::floor(kPeakLowHz * n / rate_)));
        highBin_ = std::min(n / 2 - 1, static_cast<int>(std::ceil(kPeakHighHz * n / rate_)));
    }

    void SpectrumAnalyser::peaks(const float* frame, std::vector<Peak>& out)
    {
        out.clear();
        const int n = setup_.fftSize;
        for (int i = 0; i < n; ++i)
            windowed_[static_cast<std::size_t>(i)] = static_cast<double>(frame[i]) * window_[static_cast<std::size_t>(i)];
        fft_.transform(windowed_.data(), bins_.data());

        // A full-scale sine on a bin centre reads 1: the Hann window's coherent gain is 1/2, and the one-sided
        // spectrum halves the amplitude again.
        const double scale = 4.0 / n;
        double largest = 0.0;
        for (std::size_t k = 0; k < magnitude_.size(); ++k)
        {
            magnitude_[k] = std::abs(bins_[k]) * scale;
            largest = std::max(largest, magnitude_[k]);
        }
        if (!(largest > 0.0))
            return;

        const double threshold = std::max(largest * std::pow(10.0, -kPeakRangeDb / 20.0), std::pow(10.0, kPeakFloorDb / 20.0));
        for (int k = lowBin_; k <= highBin_; ++k)
        {
            const double m = magnitude_[static_cast<std::size_t>(k)];
            const double left = magnitude_[static_cast<std::size_t>(k - 1)];
            const double right = magnitude_[static_cast<std::size_t>(k + 1)];
            if (!(m > threshold && m > left && m >= right))
                continue;
            const double a = std::pow(left, kInterpolationPower);
            const double b = std::pow(m, kInterpolationPower);
            const double c = std::pow(right, kInterpolationPower);
            const double curve = a - 2.0 * b + c;  // below 0 at a strict maximum
            const double d = curve < 0.0 ? 0.5 * (a - c) / curve : 0.0;
            const double hz = (k + d) * rate_ / n;
            if (hz < kPeakLowHz || hz > kPeakHighHz)
                continue;
            const double top = std::max(0.0, b - 0.25 * (a - c) * d);
            out.push_back({hz, std::pow(top, 1.0 / kInterpolationPower)});
        }
    }

    // ---- 9.4 ----

    void TuningAccumulator::add(const Peak& peak) noexcept
    {
        if (!finitePositive(peak.hz) || !finitePositive(peak.magnitude))
            return;
        const double semitones = 12.0 * std::log2(peak.hz / 440.0);  // c / 100
        const double angle = kTwoPi * (semitones - std::floor(semitones));
        re_ += peak.magnitude * std::cos(angle);
        im_ += peak.magnitude * std::sin(angle);
        sum_ += peak.magnitude;
    }

    void TuningAccumulator::add(std::span<const Peak> peaks) noexcept
    {
        for (const Peak& p : peaks)
            add(p);
    }

    Tuning TuningAccumulator::tuning() const noexcept
    {
        Tuning t;
        if (!(sum_ > 0.0))
            return t;
        double cents = 100.0 / kTwoPi * std::atan2(im_, re_);  // (-50, +50]
        if (cents >= 50.0 - kHalfSemitoneGuard)
            cents = std::max(-50.0, cents - 100.0);
        t.cents = cents;
        t.confidence = std::min(1.0, std::hypot(re_, im_) / sum_);
        t.applied = t.confidence >= kTuningMinConfidence && std::abs(t.cents) > kTuningMinCents;
        return t;
    }

    Tuning estimateTuning(std::span<const Peak> peaks) noexcept
    {
        TuningAccumulator accumulator;
        accumulator.add(peaks);
        return accumulator.tuning();
    }

    // ---- 9.3 step 5 ----

    namespace
    {
        // A pitch s in semitones above C (any octave) into its class and cos^2 weight.
        void addToChroma(Chroma& chroma, double semitonesAboveC, double weight) noexcept
        {
            const double nearest = std::floor(semitonesAboveC + 0.5);
            const double d = semitonesAboveC - nearest;
            const double c = std::cos(kPi * d);
            int pc = static_cast<int>(std::fmod(nearest, 12.0));
            if (pc < 0)
                pc += 12;
            chroma[static_cast<std::size_t>(pc)] += weight * c * c;
        }
    }

    Chroma chromaOf(std::span<const Peak> peaks, double referenceCents) noexcept
    {
        Chroma chroma{};
        for (const Peak& p : peaks)
        {
            if (!finitePositive(p.hz) || !finitePositive(p.magnitude))
                continue;
            // MIDI 69 is A4, so semitones above C0 = 12 log2(f / 440) + 69 - reference / 100.
            addToChroma(chroma, 12.0 * std::log2(p.hz / 440.0) + 69.0 - referenceCents / 100.0, p.magnitude);
        }
        return chroma;
    }

    PitchHistogram::PitchHistogram() : bins_(static_cast<std::size_t>(kBins), 0.0) {}

    void PitchHistogram::add(const Peak& peak) noexcept
    {
        if (!finitePositive(peak.hz) || !finitePositive(peak.magnitude))
            return;
        // Cents above C with A4 = 440 (A is 900 c above C), folded into one octave.
        double cents = std::fmod(1200.0 * std::log2(peak.hz / 440.0) + 900.0, 1200.0);
        if (cents < 0.0)
            cents += 1200.0;
        const int bin = std::clamp(static_cast<int>(cents * kBinsPerCent), 0, kBins - 1);
        bins_[static_cast<std::size_t>(bin)] += peak.magnitude;
        total_ += peak.magnitude;
    }

    void PitchHistogram::clear() noexcept
    {
        std::fill(bins_.begin(), bins_.end(), 0.0);
        total_ = 0.0;
    }

    Chroma PitchHistogram::chroma(double referenceCents) const noexcept
    {
        Chroma chroma{};
        for (int b = 0; b < kBins; ++b)
        {
            const double weight = bins_[static_cast<std::size_t>(b)];
            if (weight == 0.0)
                continue;
            const double centre = (b + 0.5) / kBinsPerCent;
            addToChroma(chroma, (centre - referenceCents) / 100.0, weight);
        }
        return chroma;
    }

    // ---- 9.3 step 6 ----

    const ProfileValues& profileValues(Profile profile) noexcept
    {
        // [R-dsp 4.2]: major then minor, tonic first.
        static const ProfileValues edma{
            {1.00, 0.29, 0.50, 0.40, 0.60, 0.56, 0.32, 0.80, 0.31, 0.45, 0.42, 0.39},
            {1.00, 0.31, 0.44, 0.58, 0.33, 0.49, 0.29, 0.78, 0.43, 0.29, 0.53, 0.32},
        };
        static const ProfileValues bgate{
            {1.00, 0.0, 0.42, 0.0, 0.53, 0.37, 0.0, 0.77, 0.0, 0.38, 0.21, 0.30},
            {1.00, 0.0, 0.36, 0.39, 0.0, 0.38, 0.0, 0.74, 0.27, 0.0, 0.42, 0.23},
        };
        static const ProfileValues krumhansl{
            {6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88},
            {6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17},
        };
        switch (profile)
        {
        case Profile::Bgate:
            return bgate;
        case Profile::KrumhanslKessler:
            return krumhansl;
        case Profile::Edma:
        default:
            return edma;
        }
    }

    std::string_view profileName(Profile profile) noexcept
    {
        switch (profile)
        {
        case Profile::Bgate:
            return "bgate";
        case Profile::KrumhanslKessler:
            return "Krumhansl";
        case Profile::Edma:
        default:
            return "EDMA";
        }
    }

    double pearson(std::span<const double> a, std::span<const double> b) noexcept
    {
        if (a.size() != b.size() || a.size() < 2)
            return 0.0;
        const double n = static_cast<double>(a.size());
        double meanA = 0.0;
        double meanB = 0.0;
        for (std::size_t i = 0; i < a.size(); ++i)
        {
            meanA += a[i];
            meanB += b[i];
        }
        meanA /= n;
        meanB /= n;
        double ab = 0.0;
        double aa = 0.0;
        double bb = 0.0;
        for (std::size_t i = 0; i < a.size(); ++i)
        {
            const double x = a[i] - meanA;
            const double y = b[i] - meanB;
            ab += x * y;
            aa += x * x;
            bb += y * y;
        }
        if (!(aa > 0.0) || !(bb > 0.0))
            return 0.0;
        return ab / std::sqrt(aa * bb);
    }

    std::array<KeyScore, 24> scoreKeys(const Chroma& chroma, Profile profile) noexcept
    {
        const ProfileValues& values = profileValues(profile);
        std::array<KeyScore, 24> scores{};
        std::size_t i = 0;
        for (int tonic = 0; tonic < 12; ++tonic)
            for (const keys::Mode mode : {keys::Mode::Major, keys::Mode::Minor})
            {
                const auto& p = mode == keys::Mode::Major ? values.major : values.minor;
                std::array<double, 12> rotated{};
                for (int pc = 0; pc < 12; ++pc)
                    rotated[static_cast<std::size_t>(pc)] = p[static_cast<std::size_t>((pc - tonic + 12) % 12)];
                scores[i++] = {keys::Key{tonic, mode}, pearson(chroma, rotated)};
            }
        std::stable_sort(scores.begin(), scores.end(), [](const KeyScore& x, const KeyScore& y) { return x.correlation > y.correlation; });
        return scores;
    }

    // ---- the analyzer ----

    KeyAnalyzer::KeyAnalyzer(double sampleRate, Profile profile)
        : spectrum_(sampleRate), profile_(profile), frame_(static_cast<std::size_t>(spectrum_.fftSize()), 0.0f)
    {
        framePeaks_.reserve(256);
    }

    void KeyAnalyzer::push(std::span<const float> mono)
    {
        pushed_ += static_cast<std::int64_t>(mono.size());
        const std::size_t size = frame_.size();
        const auto hop = static_cast<std::size_t>(spectrum_.hop());
        std::size_t at = 0;
        while (at < mono.size())
        {
            const std::size_t take = std::min(size - filled_, mono.size() - at);
            std::copy_n(mono.data() + at, take, frame_.data() + filled_);
            filled_ += take;
            at += take;
            if (filled_ == size)
            {
                analyseFrame();
                std::copy(frame_.begin() + static_cast<std::ptrdiff_t>(hop), frame_.end(), frame_.begin());
                filled_ = size - hop;
            }
        }
    }

    void mixToMono(const float* const* channels, int numChannels, std::size_t frames, float* out) noexcept
    {
        const int count = channels != nullptr ? std::max(0, numChannels) : 0;
        for (std::size_t i = 0; i < frames; ++i)
        {
            float sum = 0.0f;
            for (int c = 0; c < count; ++c)
                if (channels[c] != nullptr)
                    sum += channels[c][i];
            out[i] = count == 2 ? sum * 0.5f : (count > 0 ? sum / static_cast<float>(count) : 0.0f);
        }
    }

    void KeyAnalyzer::push(const float* const* channels, int numChannels, std::size_t frames)
    {
        constexpr std::size_t kPiece = 8192;
        mono_.resize(std::min(frames, kPiece));
        const int count = channels != nullptr ? std::max(0, numChannels) : 0;
        std::vector<const float*> at(static_cast<std::size_t>(count));
        for (std::size_t start = 0; start < frames; start += kPiece)
        {
            const std::size_t n = std::min(kPiece, frames - start);
            for (int c = 0; c < count; ++c)
                at[static_cast<std::size_t>(c)] = channels[c] != nullptr ? channels[c] + start : nullptr;
            mixToMono(at.data(), count, n, mono_.data());
            push(std::span<const float>(mono_.data(), n));
        }
    }

    void KeyAnalyzer::analyseFrame()
    {
        spectrum_.peaks(frame_.data(), framePeaks_);
        ++frames_;
        peaks_ += static_cast<std::int64_t>(framePeaks_.size());
        for (const Peak& p : framePeaks_)
        {
            tuning_.add(p);
            histogram_.add(p);
        }
    }

    KeyResult KeyAnalyzer::result() const
    {
        return resultFor(profile_);
    }

    KeyResult KeyAnalyzer::resultFor(Profile profile) const
    {
        KeyResult r;
        r.profile = profile;
        r.seconds = static_cast<double>(pushed_) / spectrum_.sampleRate();
        r.frames = frames_;
        r.peaks = peaks_;
        r.tuning = tuning_.tuning();

        Chroma chroma = histogram_.chroma(r.tuning.appliedCents());
        double sum = 0.0;
        for (const double v : chroma)
            sum += v;
        if (!(sum > 0.0))
            return r;
        for (double& v : chroma)
            v /= sum;
        r.chroma = chroma;

        const auto [lowest, highest] = std::minmax_element(chroma.begin(), chroma.end());
        if (peaks_ == 0 || !(*highest > *lowest))
            return r;
        const auto scores = scoreKeys(chroma, profile);
        r.best = scores[0];
        r.second = scores[1];
        r.margin = scores[0].correlation - scores[1].correlation;
        r.valid = std::isfinite(r.best.correlation);
        return r;
    }

    KeyResult analyseKey(std::span<const float> mono, double sampleRate, Profile profile)
    {
        KeyAnalyzer analyzer(sampleRate, profile);
        analyzer.push(mono);
        return analyzer.result();
    }

    SourceKey removeVarispeed(keys::Key detected, double tuningCents, double appliedCents) noexcept
    {
        const double total = tuningCents - appliedCents;
        const int n = keys::nearestSemitone(total);
        return {keys::transpose(detected, n), total - 100.0 * n};
    }

    // ---- 9.6 ----

    std::optional<double> acidChunkTempo(std::span<const std::uint8_t> chunk) noexcept
    {
        if (chunk.size() < 24)
            return std::nullopt;
        const std::uint32_t flags = le32(chunk.data());
        if ((flags & 0x01u) != 0)
            return std::nullopt;  // a one-shot has no loop tempo
        const float tempo = std::bit_cast<float>(le32(chunk.data() + 20));
        return tempoIfInRange(static_cast<double>(tempo));
    }

    std::optional<double> id3Tempo(std::span<const std::uint8_t> tag)
    {
        if (tag.size() < 10 || !startsWith(tag, "ID3"))
            return std::nullopt;
        const int version = tag[3];
        const std::uint8_t flags = tag[5];
        if (version < 2 || version > 4)
            return std::nullopt;
        const std::size_t declared = synchsafe(tag.data() + 6);
        std::span<const std::uint8_t> body = tag.subspan(10, std::min(declared, tag.size() - 10));

        // 2.2 and 2.3 unsynchronise the whole tag (0xFF 0x00 for every 0xFF that could look like a frame sync).
        std::vector<std::uint8_t> restored;
        if (version < 4 && (flags & 0x80) != 0)
        {
            restored.reserve(body.size());
            for (std::size_t i = 0; i < body.size(); ++i)
            {
                restored.push_back(body[i]);
                if (body[i] == 0xFF && i + 1 < body.size() && body[i + 1] == 0x00)
                    ++i;
            }
            body = restored;
        }

        std::size_t at = 0;
        if (version >= 3 && (flags & 0x40) != 0)
        {
            // The extended header: 2.3's size leaves out its own four bytes; 2.4's is synchsafe and includes them.
            if (body.size() < 4)
                return std::nullopt;
            at = version == 3 ? 4 + std::size_t{be32(body.data())} : std::size_t{synchsafe(body.data())};
        }
        if (version == 2 && (flags & 0x40) != 0)
            return std::nullopt;  // 2.2's compression: no scheme was ever defined

        const std::size_t headerSize = version == 2 ? 6 : 10;
        const std::string_view wanted = version == 2 ? "TBP" : "TBPM";
        while (at + headerSize <= body.size())
        {
            if (body[at] == 0)
                break;  // padding
            const std::string_view id(reinterpret_cast<const char*>(body.data() + at), version == 2 ? 3 : 4);
            std::size_t size = 0;
            std::uint16_t frameFlags = 0;
            if (version == 2)
                size = be24(body.data() + at + 3);
            else
            {
                size = version == 3 ? be32(body.data() + at + 4) : synchsafe(body.data() + at + 4);
                frameFlags = static_cast<std::uint16_t>((body[at + 8] << 8) | body[at + 9]);
            }
            at += headerSize;
            if (size > body.size() - at)
                return std::nullopt;  // cut short
            if (id == wanted)
            {
                std::span<const std::uint8_t> payload = body.subspan(at, size);
                // Compressed or encrypted frames are not read (2.3: 0x0080, 0x0040; 2.4: 0x0008, 0x0004). 2.4's data
                // length indicator (0x0001) puts four bytes before the text.
                if ((version == 3 && (frameFlags & 0x00C0) != 0) || (version == 4 && (frameFlags & 0x000C) != 0))
                    return std::nullopt;
                if (version == 4 && (frameFlags & 0x0001) != 0)
                {
                    if (payload.size() < 4)
                        return std::nullopt;
                    payload = payload.subspan(4);
                }
                return tempoFromText(id3Text(payload));
            }
            at += size;
        }
        return std::nullopt;
    }

    std::optional<double> flacTempo(std::span<const std::uint8_t> head)
    {
        if (!startsWith(head, "fLaC"))
            return std::nullopt;
        std::size_t at = 4;
        while (at + 4 <= head.size())
        {
            const bool last = (head[at] & 0x80) != 0;
            const int type = head[at] & 0x7F;
            const std::size_t size = be24(head.data() + at + 1);
            at += 4;
            if (size > head.size() - at)
                return std::nullopt;
            if (type == 4)
                return vorbisCommentTempo(head.subspan(at, size));
            if (last)
                break;
            at += size;
        }
        return std::nullopt;
    }

    std::optional<double> tempoMetadata(const std::filesystem::path& file)
    {
        Reader reader(file);
        if (!reader.ok() || reader.size < 4)
            return std::nullopt;
        const auto head = reader.read(0, 12);
        const std::span<const std::uint8_t> h(head);
        if (h.size() >= 12 && (startsWith(h, "RIFF") || startsWith(h, "RF64")) && std::memcmp(head.data() + 8, "WAVE", 4) == 0)
            return wavTempo(reader);
        if (h.size() >= 12 && startsWith(h, "FORM") && (std::memcmp(head.data() + 8, "AIFF", 4) == 0 || std::memcmp(head.data() + 8, "AIFC", 4) == 0))
            return aiffTempo(reader);
        if (startsWith(h, "fLaC"))
            return flacFileTempo(reader);
        if (h.size() >= 10 && startsWith(h, "ID3"))
        {
            const std::uint64_t size = 10 + std::uint64_t{synchsafe(head.data() + 6)};
            return id3Tempo(reader.read(0, std::min<std::uint64_t>(size, kMaxMetadataBytes)));
        }
        return std::nullopt;
    }

    std::optional<double> fileNameTempo(std::string_view utf8Name)
    {
        std::string s(utf8Name);
        for (char& c : s)
            c = lower(c);
        const auto isDigit = [](char c) { return c >= '0' && c <= '9'; };
        const auto isSeparator = [](char c) { return c == ' ' || c == '_' || c == '-'; };
        const auto bpmAt = [&s](std::size_t at) { return at <= s.size() && s.compare(at, 3, "bpm") == 0; };

        std::size_t i = 0;
        while (i < s.size())
        {
            if (!isDigit(s[i]))
            {
                ++i;
                continue;
            }
            // A whole number token: digits, then at most one "." with digits after it.
            const std::size_t start = i;
            while (i < s.size() && isDigit(s[i]))
                ++i;
            if (i + 1 < s.size() && s[i] == '.' && isDigit(s[i + 1]))
            {
                ++i;
                while (i < s.size() && isDigit(s[i]))
                    ++i;
            }
            const std::size_t end = i;

            const bool followed = bpmAt(end) || (end < s.size() && isSeparator(s[end]) && bpmAt(end + 1));
            const bool preceded = (start >= 3 && s.compare(start - 3, 3, "bpm") == 0)
                               || (start >= 4 && isSeparator(s[start - 1]) && s.compare(start - 4, 3, "bpm") == 0);
            if (followed || preceded)
            {
                double value = 0.0;
                const auto [ptr, error] = spool::fromChars(s.data() + start, s.data() + end, value, std::chars_format::fixed);
                if (error == std::errc{} && ptr == s.data() + end && inTempoRange(value))
                    return value;
            }
        }
        return std::nullopt;
    }

    std::vector<LoopTempo> loopTempos(std::int64_t frames, double sampleRate, double minBpm, double maxBpm, int beatsPerBar,
                                      int maxBars)
    {
        std::vector<LoopTempo> found;
        if (frames <= 0 || !finitePositive(sampleRate) || !(minBpm <= maxBpm) || beatsPerBar < 1 || maxBars < 1)
            return found;
        for (int bars = 1; bars <= maxBars; ++bars)
        {
            const int beats = bars * beatsPerBar;
            const double bpm = static_cast<double>(beats) * 60.0 * sampleRate / static_cast<double>(frames);
            if (bpm >= minBpm && bpm <= maxBpm)
                found.push_back({bars, beats, bpm});
        }
        std::stable_partition(found.begin(), found.end(),
                              [](const LoopTempo& t) { return std::has_single_bit(static_cast<unsigned>(t.bars)); });
        return found;
    }

    std::optional<double> halfTempo(double bpm) noexcept
    {
        if (!finitePositive(bpm))
            return std::nullopt;
        return tempoIfInRange(bpm / 2.0);
    }

    std::optional<double> doubleTempo(double bpm) noexcept
    {
        if (!finitePositive(bpm))
            return std::nullopt;
        return tempoIfInRange(bpm * 2.0);
    }

    std::vector<TempoSuggestion> tempoSuggestions(std::optional<double> deckBpm, std::optional<double> metadataBpm,
                                                  std::optional<double> fileNameBpm, std::span<const LoopTempo> loop)
    {
        std::vector<TempoSuggestion> out;
        const auto add = [&out](double bpm, unsigned source, int bars) {
            if (!inTempoRange(bpm))
                return;
            for (TempoSuggestion& s : out)
                if (std::abs(s.bpm - bpm) < kSameTempo)
                {
                    s.sources |= source;
                    if (source == kFromLoop && s.bars == 0)
                        s.bars = bars;
                    return;
                }
            out.push_back({bpm, source, source == kFromLoop ? bars : 0});
        };
        if (deckBpm)
            add(*deckBpm, kFromDeck, 0);
        if (metadataBpm)
            add(*metadataBpm, kFromMetadata, 0);
        if (fileNameBpm)
            add(*fileNameBpm, kFromFileName, 0);
        for (const LoopTempo& t : loop)
            add(t.bpm, kFromLoop, t.bars);
        return out;
    }
}
