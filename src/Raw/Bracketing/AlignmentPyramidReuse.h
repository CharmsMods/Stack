#pragma once
#include "BurstAlignment.h"

namespace Raw::Bracketing {
// One preparation, after noise calibration and before depth/fusion. Prepared
// tiles, sensor geometry and measured noise are immutable over this interval.
// Pair exposure gains and motion change, but neither is baked into a pyramid.
class AlignmentPyramidReuse {
public:
    using Pyramid = std::shared_ptr<const Mfd::CfaPlanePyramid>;
    AlignmentPyramidReuse(const PreparedDataset& data,std::uint64_t limit);
    AlignmentPyramidReuse(const AlignmentPyramidReuse&)=delete;
    AlignmentPyramidReuse& operator=(const AlignmentPyramidReuse&)=delete;
    bool Load(std::size_t source,const Mfd::Parameters&,const std::function<bool()>&,
        Pyramid&,std::string&,bool cohortAnchor=false);
    void CountHandoff() { ++handoffs_; }
    void Constrain(std::uint64_t limit);
    void Finish(std::vector<std::string>& diagnostics);
private:
    struct Entry {
        Pyramid pyramid;
        std::array<double,5> kernel{};
        std::uint64_t bytes=0;
        unsigned priority=0;
    };
    const PreparedDataset& data_;
    std::uint64_t limit_=0,resident_=0,peak_=0;
    std::size_t hits_=0,builds_=0,handoffs_=0;
    std::map<std::size_t,Entry> entries_;
};
}
