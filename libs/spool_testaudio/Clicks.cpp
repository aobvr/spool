#include "spool_testaudio/Clicks.h"

#include "spool_testaudio/Filters.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace spool::testaudio
{
    std::vector<Click> detectClicks(const Samples& x, double sampleRate, const ClickOptions& options)
    {
        const double stopHz = options.highpassHz - options.transitionHz;
        if (!(sampleRate > 0.0) || !(options.highpassHz < 0.5 * sampleRate) || !(stopHz > 0.0))
            throw std::invalid_argument("detectClicks: the high-pass must fit between 0 and Nyquist");

        const FirFilter highpass = designHighpass(sampleRate, stopHz, options.highpassHz, options.attenuationDb);
        const std::vector<double> y = applyFilter(highpass, x);

        // Only outputs whose filter reach lies inside the signal count: the zeros assumed beyond its
        // ends would otherwise make an edge look like a click. The step at n also uses y[n - 1].
        const std::size_t half = highpass.halfLength();
        const Range range = clipRange(options.begin, options.end, x.size());
        const std::size_t first = std::max(range.begin, half + 1);
        const std::size_t last = x.size() > half ? std::min(range.end, x.size() - half) : 0;

        const double threshold = dbToAmplitude(options.thresholdDb);
        const auto mergeFrames = std::max(static_cast<std::size_t>(std::llround(options.mergeMs * sampleRate / 1000.0)),
                                          highpass.taps.size());

        std::vector<Click> clicks;
        for (std::size_t n = first; n < last; ++n)
        {
            const double step = std::abs(y[n] - y[n - 1]);
            if (!(step >= threshold))
                continue;
            if (!clicks.empty() && n - clicks.back().last <= mergeFrames)
            {
                Click& click = clicks.back();
                click.last = n;
                if (step > click.step)
                {
                    click.step = step;
                    click.index = n;
                }
            }
            else
            {
                clicks.push_back({n, step, n, n});
            }
        }
        return clicks;
    }
}
