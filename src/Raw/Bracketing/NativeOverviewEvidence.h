#pragma once
#include "ProcessingInternal.h"

namespace Raw::Bracketing {
// Fixed-origin and alternate pyramids must share native Bayer geometry.
bool MeasureNativeOverviewExposure(const ProcessingRequest&,const PreparedSource& origin,PreparedSource& source,
    const Mfd::CfaPlanePyramid& reference,const Mfd::CfaPlanePyramid& alternate,
    std::vector<std::string>& diagnostics);
}
