#pragma once
#include "Raw/MultiFrameDenoise/GlobalRegistration.h"
#include <opencv2/features2d.hpp>
#include <optional>

namespace Raw::Bracketing {
struct CapturePreview;

// A single fixed-origin reference is shared across failed phase registrations.
// The match can initialize bidirectional RAW search, never supply pixel support.
class OverviewRegistration {
public:
    std::optional<Mfd::AffineModel> Match(const CapturePreview& reference,const CapturePreview& alternate,
        unsigned stride,Mfd::RawCoordinate center,unsigned& heldInliers,unsigned& heldTotal,bool& heldSpread);
private:
    struct Features {std::vector<cv::KeyPoint> points;cv::Mat descriptors;};
    Features Detect(const CapturePreview& preview) const;
    cv::Ptr<cv::SIFT> detector;
    Features referenceFeatures;
};
}
