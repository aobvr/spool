#include "spool_testaudio/Align.h"

#include "spool_testaudio/Fft.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <stdexcept>

namespace spool::testaudio
{
    namespace
    {
        constexpr double kTwoPi = 2.0 * std::numbers::pi;

        // A lag this close to a whole number is that number.
        constexpr double kSnap = 1e-9;

        // Step 3's window (Align.h). Every test frame it reads, for every lag it tries, lies at least
        // kEdgeMargin frames inside the test. It tries lags up to kWalkLimit + 1 frames from the
        // whole-sample peak. Each taper is kTaperFraction of the interior. An interior shorter than
        // kMinInterior frames is refined on the full correlation instead, and so is one whose
        // windowed reference holds less than kMinInteriorEnergy of the reference's energy (-60 dB):
        // the material is at the edges, and the interior holds only silence or a noise floor.
        constexpr std::ptrdiff_t kEdgeMargin = 64;
        constexpr std::ptrdiff_t kWalkLimit = 32;
        constexpr std::ptrdiff_t kMinInterior = 256;
        constexpr double kTaperFraction = 0.25;
        constexpr double kMinInteriorEnergy = 1e-6;

        // A value and its first two derivatives.
        struct Derivatives
        {
            double value = 0.0;
            double first = 0.0;
            double second = 0.0;
        };

        // The window of step 3, over reference frames t: 0 up to `begin`, rising to 1 over the next
        // `taper` frames, 1 until `taper` frames before `end`, then falling to 0 at `end`. The tapers
        // are the smootherstep s(u) = 6u^5 - 15u^4 + 10u^3, so the window and its first two
        // derivatives are continuous. taper is at most half of end - begin: the tapers never overlap.
        struct Window
        {
            double begin = 0.0;
            double end = 0.0;
            double taper = 1.0;

            [[nodiscard]] static double smootherstep(double u) noexcept
            {
                return u * u * u * (u * (6.0 * u - 15.0) + 10.0);
            }

            [[nodiscard]] double gain(double t) const noexcept
            {
                if (!(t > begin && t < end))
                    return 0.0;
                const double edge = std::min(t - begin, end - t);
                return edge >= taper ? 1.0 : smootherstep(edge / taper);
            }

            [[nodiscard]] Derivatives at(double t) const noexcept
            {
                Derivatives w;
                if (!(t > begin && t < end))
                    return w;
                const double fromStart = t - begin;
                const double toEnd = end - t;
                if (fromStart >= taper && toEnd >= taper)
                {
                    w.value = 1.0;
                    return w;
                }
                const bool rising = fromStart < taper;
                const double u = (rising ? fromStart : toEnd) / taper;
                w.value = smootherstep(u);
                const double slope = 30.0 * u * u * (u - 1.0) * (u - 1.0) / taper;
                w.first = rising ? slope : -slope;
                w.second = 60.0 * u * (u * (2.0 * u - 3.0) + 1.0) / (taper * taper);
                return w;
            }
        };

        // The cross-spectrum C[k] = sum over channels of conj(X[k]) Y[k], k = 0 .. size / 2, where X
        // and Y are the size-point transforms of a reference and a test channel, zero-padded; with a
        // window, X is the transform of the reference multiplied by it. Each pair shares one complex
        // transform (reference in the real part, test in the imaginary). The inverse of C is
        // r[m] = sum_n reference[n] test[n + m], lag m at index m mod size.
        void crossSpectrum(std::span<const std::span<const double>> reference,
                           std::span<const std::span<const double>> test, const FftPlan& plan,
                           const Window* window, std::vector<Complex>& work, std::vector<Complex>& c)
        {
            const std::size_t size = plan.size();
            c.assign(size / 2 + 1, Complex(0.0, 0.0));
            for (std::size_t ch = 0; ch < reference.size(); ++ch)
            {
                std::fill(work.begin(), work.end(), Complex(0.0, 0.0));
                for (std::size_t i = 0; i < reference[ch].size(); ++i)
                {
                    const double gain = window != nullptr ? window->gain(static_cast<double>(i)) : 1.0;
                    work[i] = Complex(reference[ch][i] * gain, 0.0);
                }
                for (std::size_t i = 0; i < test[ch].size(); ++i)
                    work[i] = Complex(work[i].real(), test[ch][i]);
                plan.forward(work.data());
                for (std::size_t k = 0; k <= size / 2; ++k)
                {
                    const Complex zk = work[k];
                    const Complex zm = std::conj(work[(size - k) & (size - 1)]);
                    const Complex x = 0.5 * (zk + zm);                 // FFT(reference)[k]
                    const Complex y = Complex(0.0, -0.5) * (zk - zm);  // FFT(test)[k]
                    c[k] += std::conj(x) * y;
                }
            }
        }

        // r[m] for every lag, from the cross-spectrum: the inverse of the Hermitian full spectrum.
        void correlation(const std::vector<Complex>& c, const FftPlan& plan, std::vector<Complex>& work)
        {
            const std::size_t size = plan.size();
            const std::size_t half = size / 2;
            work[0] = Complex(c[0].real(), 0.0);
            for (std::size_t k = 1; k < half; ++k)
            {
                work[k] = c[k];
                work[size - k] = std::conj(c[k]);
            }
            if (half > 0)
                work[half] = Complex(c[half].real(), 0.0);
            plan.inverseUnscaled(work.data());
        }

        // exp(2 pi i k tau / size), where tau = whole + fraction. The whole part of k tau is reduced
        // modulo size in integers first, so the phase stays exact for lags of millions of frames.
        Complex phasor(std::size_t k, std::int64_t whole, double fraction, std::size_t size)
        {
            const auto n = static_cast<std::int64_t>(size);
            std::int64_t cycles = (static_cast<std::int64_t>(k) % n) * (whole % n) % n;
            if (cycles < 0)
                cycles += n;
            const double turns =
                (static_cast<double>(cycles) + static_cast<double>(k) * fraction) / static_cast<double>(size);
            const double phase = kTwoPi * (turns - std::round(turns));
            return {std::cos(phase), std::sin(phase)};
        }

        // R(tau) and its first two derivatives, R being the band-limited (trigonometric)
        // interpolation of r, up to the common factor 1 / size:
        //   R(tau) = C[0] + 2 sum_{k=1}^{size/2-1} Re(C[k] e^{i w_k tau}) + C[size/2] cos(pi tau),
        //   w_k = 2 pi k / size.
        // e^{i w_k tau} is advanced by rotation and recomputed exactly every 256 bins; each block of
        // 256 bins is summed on its own before it is added, which keeps the rounding small.
        Derivatives correlationAt(const std::vector<Complex>& c, std::size_t size, double tau)
        {
            const std::size_t half = size / 2;
            const double unit = kTwoPi / static_cast<double>(size);
            const double whole = std::floor(tau);
            const auto tauWhole = static_cast<std::int64_t>(whole);
            const double tauFraction = tau - whole;
            const Complex rotation = phasor(1, tauWhole, tauFraction, size);
            Derivatives r;
            r.value = c[0].real();
            constexpr std::size_t kBlock = 256;
            for (std::size_t start = 1; start < half; start += kBlock)
            {
                const std::size_t stop = std::min(half, start + kBlock);
                Complex e = phasor(start, tauWhole, tauFraction, size);
                Derivatives block;
                for (std::size_t k = start; k < stop; ++k)
                {
                    if (k != start)
                        e *= rotation;
                    const double w = unit * static_cast<double>(k);
                    const Complex v = c[k] * e;
                    block.value += v.real();
                    block.first -= w * v.imag();
                    block.second -= w * w * v.real();
                }
                r.value += 2.0 * block.value;
                r.first += 2.0 * block.first;
                r.second += 2.0 * block.second;
            }
            if (half > 0)
            {
                // cos(pi tau) and sin(pi tau) from the fraction, with the sign of the whole part.
                const double nyquist = c[half].real();
                const double pi = std::numbers::pi;
                const double sign = tauWhole % 2 == 0 ? 1.0 : -1.0;
                const double cosine = sign * std::cos(pi * tauFraction);
                const double sine = sign * std::sin(pi * tauFraction);
                r.value += nyquist * cosine;
                r.first -= pi * nyquist * sine;
                r.second -= pi * pi * nyquist * cosine;
            }
            return r;
        }

        // The maximum of R within (lo, hi), where R'(lo) > 0 > R'(hi): Newton steps, falling back to
        // bisection whenever a step would leave the bracket. Step 3 on the full correlation, used
        // when the interior is too short for the window.
        double refineFull(const std::vector<Complex>& c, std::size_t size, double start, double lo, double hi,
                          int& steps)
        {
            double tau = std::clamp(start, lo, hi);
            for (steps = 1; steps <= 60; ++steps)
            {
                const Derivatives s = correlationAt(c, size, tau);
                if (s.first > 0.0)
                    lo = tau;
                else
                    hi = tau;
                double next = s.second < 0.0 ? tau - s.first / s.second : 0.5 * (lo + hi);
                if (!(next > lo && next < hi))
                    next = 0.5 * (lo + hi);
                const bool done = std::abs(next - tau) < 1e-12 || hi - lo < 1e-12;
                tau = next;
                if (done)
                    break;
            }
            return tau;
        }

        // G(tau) = R(tau) / sqrt(P(tau)) on the window: R from the windowed cross-spectrum, and
        // P(tau) = sum_m w(m - tau) e[m], e[m] the test's energy at frame m over all channels, which
        // is sum_n w(n) test(n + tau)^2 with the window moved instead of the band-limited test.
        class Objective
        {
        public:
            struct Point
            {
                bool valid = false;
                double value = 0.0;     // G
                double slope = 0.0;     // G' sqrt(P): the sign of G'
                double curvature = 0.0; // G'' sqrt(P): slope / curvature is the Newton step
            };

            Objective(const std::vector<Complex>& c, std::size_t size, std::span<const std::span<const double>> test,
                      const Window& window)
                : c_(c), size_(size), test_(test), window_(window)
            {
            }

            [[nodiscard]] Point at(double tau) const
            {
                const Derivatives r = correlationAt(c_, size_, tau);
                const Derivatives p = energy(tau);
                Point point;
                if (!(p.value > 0.0))
                    return point;
                const double q1 = p.first / p.value;
                const double q2 = p.second / p.value;
                point.valid = true;
                point.value = r.value / std::sqrt(p.value);
                point.slope = r.first - 0.5 * r.value * q1;
                point.curvature = r.second - r.first * q1 + 0.75 * r.value * q1 * q1 - 0.5 * r.value * q2;
                return point;
            }

        private:
            // P(tau), P'(tau) = -sum w'(m - tau) e[m] and P''(tau) = sum w''(m - tau) e[m].
            [[nodiscard]] Derivatives energy(double tau) const
            {
                const auto frames = static_cast<std::ptrdiff_t>(test_.front().size());
                const auto from = static_cast<std::ptrdiff_t>(std::floor(window_.begin + tau));
                const auto to = static_cast<std::ptrdiff_t>(std::ceil(window_.end + tau));
                const std::ptrdiff_t first = std::max<std::ptrdiff_t>(0, from);
                const std::ptrdiff_t last = std::min<std::ptrdiff_t>(frames - 1, to);
                Derivatives p;
                for (std::ptrdiff_t m = first; m <= last; ++m)
                {
                    const Derivatives w = window_.at(static_cast<double>(m) - tau);
                    if (w.value == 0.0)
                        continue;
                    double e = 0.0;
                    for (const auto& channel : test_)
                    {
                        const double v = channel[static_cast<std::size_t>(m)];
                        e += v * v;
                    }
                    p.value += w.value * e;
                    p.first -= w.first * e;
                    p.second += w.second * e;
                }
                return p;
            }

            const std::vector<Complex>& c_;
            std::size_t size_;
            std::span<const std::span<const double>> test_;
            Window window_;
        };

        // Step 3 on the window. From the whole-sample peak `start`, walk to the whole sample where G
        // is largest (at most kWalkLimit frames, within [lo, hi]); bracket its maximum by the sign of
        // G' within a sample; then safeguarded Newton steps. nullopt if no bracket is found.
        std::optional<double> refineWindowed(const Objective& g, std::ptrdiff_t start, std::ptrdiff_t lo,
                                             std::ptrdiff_t hi, int& steps)
        {
            steps = 0;
            std::ptrdiff_t centre = start;
            Objective::Point here = g.at(static_cast<double>(centre));
            if (!here.valid)
                return std::nullopt;

            // The walk: the direction in which G rises, then on while it keeps rising.
            for (const std::ptrdiff_t direction : {std::ptrdiff_t{1}, std::ptrdiff_t{-1}})
            {
                bool moved = false;
                while (std::abs(centre + direction - start) <= kWalkLimit && centre + direction >= lo
                       && centre + direction <= hi)
                {
                    const Objective::Point next = g.at(static_cast<double>(centre + direction));
                    if (!(next.valid && next.value > here.value))
                        break;
                    centre += direction;
                    here = next;
                    moved = true;
                }
                if (moved)
                    break;
            }

            // The bracket: centre on one side, and on the side G' points to, the farthest of
            // 1, 1/2, 1/4, ... sample(s) away where G' has turned.
            if (here.slope == 0.0)
                return static_cast<double>(centre);
            const double side = here.slope > 0.0 ? 1.0 : -1.0;
            std::optional<double> other;
            for (double reach = 1.0; reach > 1e-3; reach *= 0.5)
            {
                const double tau = static_cast<double>(centre) + side * reach;
                const Objective::Point there = g.at(tau);
                if (there.valid && there.slope * side < 0.0)
                {
                    other = tau;
                    break;
                }
            }
            if (!other)
                return std::nullopt;
            double lower = side > 0.0 ? static_cast<double>(centre) : *other;
            double upper = side > 0.0 ? *other : static_cast<double>(centre);

            // Newton steps on G', bisection whenever a step would leave the bracket.
            double tau = static_cast<double>(centre);
            Objective::Point point = here;
            for (steps = 1; steps <= 60; ++steps)
            {
                if (point.slope > 0.0)
                    lower = tau;
                else if (point.slope < 0.0)
                    upper = tau;
                else
                    break;
                const bool concave = point.curvature < 0.0;
                const double newton = concave ? tau - point.slope / point.curvature : tau;
                if (concave && std::abs(newton - tau) < 1e-12)
                {
                    tau = std::clamp(newton, lower, upper);
                    break;
                }
                const double next = concave && newton > lower && newton < upper ? newton : 0.5 * (lower + upper);
                if (upper - lower < 1e-12 || next == tau)
                {
                    tau = next;
                    break;
                }
                tau = next;
                point = g.at(tau);
                if (!point.valid)
                    return std::nullopt;
            }
            steps = std::min(steps, 60);
            return tau;
        }
    }

    std::string_view alignModeName(AlignMode mode) noexcept
    {
        switch (mode)
        {
        case AlignMode::None: return "none";
        case AlignMode::Integer: return "integer";
        case AlignMode::Subsample: return "subsample";
        }
        return "unknown";
    }

    std::optional<AlignMode> parseAlignMode(std::string_view name) noexcept
    {
        for (auto mode : {AlignMode::None, AlignMode::Integer, AlignMode::Subsample})
            if (alignModeName(mode) == name)
                return mode;
        return std::nullopt;
    }

    Alignment align(const Samples& reference, const Samples& test, const AlignOptions& options)
    {
        const std::span<const double> r[1] = {reference.span()};
        const std::span<const double> t[1] = {test.span()};
        return alignChannels(r, t, options);
    }

    Alignment alignChannels(std::span<const std::span<const double>> reference,
                            std::span<const std::span<const double>> test, const AlignOptions& options)
    {
        Alignment result;
        if (options.mode == AlignMode::None)
            return result;
        if (reference.empty() || reference.size() != test.size())
            throw std::invalid_argument("align: need the same number of channels on both sides, at least one");
        const std::size_t nr = reference.front().size();
        const std::size_t nt = test.front().size();
        for (const auto& ch : reference)
            if (ch.size() != nr)
                throw std::invalid_argument("align: the reference channels have different lengths");
        for (const auto& ch : test)
            if (ch.size() != nt)
                throw std::invalid_argument("align: the test channels have different lengths");
        if (nr == 0 || nt == 0)
            throw std::invalid_argument("align: a signal is empty");
        if (options.maxLag < 0 && options.expectedLag != 0)
            throw std::invalid_argument("align: expectedLag needs maxLag, the half width of the search around it");

        double referenceEnergy = 0.0;
        double testEnergy = 0.0;
        for (const auto& ch : reference)
            for (double v : ch)
                referenceEnergy += v * v;
        for (const auto& ch : test)
            for (double v : ch)
                testEnergy += v * v;
        if (referenceEnergy == 0.0 || testEnergy == 0.0)
            return result; // nothing to align: lag 0, correlation 0

        // 1. The full linear cross-correlation, every lag from -(nr - 1) to nt - 1, with at least one
        // zero between the largest positive and negative lags, so a neighbour of either never wraps.
        const std::size_t size = std::max<std::size_t>(nextPowerOfTwo(nr + nt), 2);
        const FftPlan plan(size);
        std::vector<Complex> work(size);
        std::vector<Complex> c;
        crossSpectrum(reference, test, plan, nullptr, work, c);
        correlation(c, plan, work);
        const double scale = 1.0 / static_cast<double>(size);
        auto r = [&](std::ptrdiff_t m) {
            const auto index = static_cast<std::size_t>(m < 0 ? m + static_cast<std::ptrdiff_t>(size) : m);
            return work[index].real() * scale;
        };

        std::ptrdiff_t lo = -static_cast<std::ptrdiff_t>(nr - 1);
        std::ptrdiff_t hi = static_cast<std::ptrdiff_t>(nt - 1);
        if (options.maxLag >= 0)
        {
            lo = std::max(lo, options.expectedLag - options.maxLag);
            hi = std::min(hi, options.expectedLag + options.maxLag);
        }
        if (lo > hi)
            throw std::invalid_argument("align: the lag range leaves no lag at which the signals overlap");
        std::ptrdiff_t best = lo;
        for (std::ptrdiff_t m = lo; m <= hi; ++m)
            if (r(m) > r(best))
                best = m;
        result.integerLag = best;
        result.correlation = r(best) / std::sqrt(referenceEnergy * testEnergy);

        // 2. The three-point parabola.
        const double left = r(best - 1);
        const double centre = r(best);
        const double right = r(best + 1);
        const double curvature = left - 2.0 * centre + right;
        const double offset = curvature < 0.0 ? std::clamp(0.5 * (left - right) / curvature, -0.5, 0.5) : 0.0;
        result.parabolicLag = static_cast<double>(best) + offset;

        if (options.mode == AlignMode::Integer)
        {
            result.lag = static_cast<double>(best);
            result.refinedLag = result.lag;
            return result;
        }

        // 3a. Newton steps on the band-limited full correlation, inside the whole samples either side
        // (the method before 3b): the answer when 3b cannot be used, for an interior that is too
        // short or (nearly) silent, or a maximum it cannot bracket.
        const auto bestValue = static_cast<double>(best);
        double lag = result.parabolicLag;
        if (correlationAt(c, size, bestValue - 1.0).first > 0.0 && correlationAt(c, size, bestValue + 1.0).first < 0.0)
            lag = refineFull(c, size, result.parabolicLag, bestValue - 1.0, bestValue + 1.0, result.newtonSteps);

        // 3b. The normalised correlation on the tapered interior of the reference: the reference
        // frames whose test frames, for every lag step 3 tries, lie kEdgeMargin inside the test.
        const std::ptrdiff_t reach = kEdgeMargin + kWalkLimit + 1;
        const std::ptrdiff_t first = std::max<std::ptrdiff_t>(0, reach - best);
        const std::ptrdiff_t last =
            std::min<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(nr) - 1, static_cast<std::ptrdiff_t>(nt) - 1 - reach - best);
        const double length = static_cast<double>(last - first);
        const Window window{static_cast<double>(first), static_cast<double>(last), kTaperFraction * length};
        double windowedEnergy = 0.0;
        if (last - first >= kMinInterior)
            for (const auto& ch : reference)
                for (std::ptrdiff_t n = first; n <= last; ++n)
                {
                    const double v = window.gain(static_cast<double>(n)) * ch[static_cast<std::size_t>(n)];
                    windowedEnergy += v * v;
                }
        if (windowedEnergy > kMinInteriorEnergy * referenceEnergy) // long enough, and not (nearly) silent
        {
            crossSpectrum(reference, test, plan, &window, work, c);
            const Objective g(c, size, test, window);
            int steps = 0;
            if (const auto windowed = refineWindowed(g, best, lo, hi, steps))
            {
                lag = *windowed;
                result.newtonSteps = steps;
                result.windowed = true;
            }
        }

        result.refinedLag = lag == 0.0 ? 0.0 : lag; // not -0.0, which a report would print as "-0"
        const double whole = std::round(lag);
        result.lag = std::abs(lag - whole) < kSnap ? whole : lag;
        if (result.lag == 0.0)
            result.lag = 0.0;
        return result;
    }
}
