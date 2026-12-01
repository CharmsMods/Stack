#pragma once
#include <cstddef>
#include <vector>

namespace Raw::Bracketing {
struct PreparedDataset;
struct HdrExposureRange {
    double minimum=0,maximum=0;
};
struct HdrExposureSet {
    // Bounds include every enabled capture in its group, in calibrated sensor
    // exposure relative to the fixed origin. Zero means unknown or absent.
    std::vector<HdrExposureRange> groups;
    std::vector<std::size_t> byMinimum,byMaximum;
    double noiseLimitedFraction=0;
    bool hasSeparatedExposures=false;
};
HdrExposureSet MeasureHdrExposureSet(const PreparedDataset&,std::size_t groups);
}
