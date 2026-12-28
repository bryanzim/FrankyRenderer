#pragma once

// Shared bounds for the COM settings and the direct backend API.

#include <cmath>

template <class Settings> [[nodiscard]] bool ValidHdrTuning(const Settings& s)
{
    auto range{[](const float v, const float low, const float high)
               { return std::isfinite(v) && (v >= low) && (v <= high); }};
    return range(s.kneeAdaptation, 0, 1) && range(s.splineContrast, 0, 1.5f) && std::isfinite(s.kneeMinimum) &&
           (s.kneeMinimum > 0) && (s.kneeMinimum < .5f) && std::isfinite(s.kneeMaximum) && (s.kneeMaximum > .5f) &&
           (s.kneeMaximum < 1) && range(s.blackCutoff, 0, 100) && range(s.perceptualStrength, 0, 1) &&
           range(s.softclipKnee, 0, 1);
}
