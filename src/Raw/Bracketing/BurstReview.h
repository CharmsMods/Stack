#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace Raw::Bracketing {
// Stable semantic mask identity shared by the DNG writer, exporter and editable graph.
inline constexpr const char* ReviewBlackMaskId="038d5d24609e1552415b2662f027ba750e8cf82fce0db6e4daa177e220b35718";
inline constexpr const char* ReviewBlackMaskName="Burst review shadows";
inline constexpr float ReviewBlackExposure=-8.f;
enum class ReviewAction { ReduceSpeckles, PreserveDetail, IgnoreFrame, RenderBlack };
struct ReviewMark {
    float x=.5f,y=.5f; // Normalized reference sensor coordinates before orientation.
    ReviewAction action=ReviewAction::ReduceSpeckles;
    std::string frame;
    bool similar=false, remember=false;
    std::array<float,3> signature{}; // Log brightness, repeatable contrast, inter-frame scatter.
};
struct ReviewCell {
    std::array<float,3> signature{};
    float confidence=0;
    int suggested=-1;
};
struct ReviewFrame {
    std::string id,name;
    std::vector<std::uint8_t> valid;
    std::vector<std::uint8_t> rgb; // Aligned overview in the common inspection exposure.
};
struct BurstReview {
    unsigned width=0,height=0;
    static constexpr unsigned samples=12,overviewScale=6;
    unsigned orientation=1;
    std::string set;
    float gain=1;
    std::vector<std::uint8_t> overview;
    std::vector<ReviewCell> cells;
    std::vector<ReviewFrame> frames;
    std::vector<std::uint8_t> merged;
    unsigned candidate=0;
};
inline float ReviewSimilarity(const std::array<float,3>& a,const std::array<float,3>& b) {
    const float brightness=(a[0]-b[0])/.65f,contrast=(a[1]-b[1])/.16f,scatter=(a[2]-b[2])/.16f;
    return std::max(0.f,1.f-brightness*brightness-contrast*contrast-scatter*scatter);
}
inline float ReviewInfluence(const ReviewMark& mark,float x,float y,const ReviewCell& cell,unsigned w,unsigned h) {
    const float dx=(mark.x-x)*w,dy=(mark.y-y)*h;
    const float local=std::clamp(1.5f-std::sqrt(dx*dx+dy*dy),0.f,1.f);
    return mark.similar&&mark.action!=ReviewAction::IgnoreFrame?
        std::max(local,cell.confidence*ReviewSimilarity(mark.signature,cell.signature)):local;
}
}
