#pragma once

// Window functions, symmetric (the first and last samples mirror each other), as numpy's.

#include <cstddef>
#include <vector>

namespace spool::testaudio
{
    // 0.5 - 0.5 cos(2 pi n / (m - 1)), n = 0 .. m - 1 (numpy.hanning). {1} for m = 1.
    [[nodiscard]] std::vector<double> windowHann(std::size_t m);

    // I0(beta sqrt(1 - v^2)) / I0(beta) with v = 2 n / (m - 1) - 1 (numpy.kaiser). {1} for m = 1.
    // Its highest sidelobe is about 0.22 beta / sinh(beta) of the peak: -155 dB at beta 20, -196 dB
    // at 25. The main lobe reaches sqrt(beta^2 + pi^2) / pi bins each side (8.0 at beta 25).
    [[nodiscard]] std::vector<double> windowKaiser(std::size_t m, double beta);

    // The 4-term Blackman-Harris window (sidelobes at -92 dB):
    // 0.35875 - 0.48829 cos(x) + 0.14128 cos(2x) - 0.01168 cos(3x), x = 2 pi n / (m - 1).
    [[nodiscard]] std::vector<double> windowBlackmanHarris(std::size_t m);
}
