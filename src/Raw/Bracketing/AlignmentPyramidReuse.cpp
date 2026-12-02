#include "AlignmentPyramidReuse.h"
#include <algorithm>

namespace Raw::Bracketing {
namespace {
std::uint64_t AllocationBytes(const Mfd::CfaPlanePyramid& p) {
    // Include the map node, shared allocation and allocator overhead in
    // addition to the actual vector capacities of this particular pyramid.
    std::uint64_t bytes=sizeof(p)+512+p.contractId.capacity();
    for(const auto& plane:p.planes) {
        bytes+=plane.capacity()*sizeof(Mfd::CfaPyramidLevel)+64;
        for(const auto& level:plane)bytes+=256+
            (level.signal.capacity()+level.variance.capacity())*sizeof(double)+
            level.validMask.capacity()+level.clippedMask.capacity();
    }
    return bytes;
}
}
AlignmentPyramidReuse::AlignmentPyramidReuse(const PreparedDataset& data,std::uint64_t limit)
    :data_(data) {
#ifdef STACK_BURST_PRODUCT
    limit_=limit;
#endif
}
bool AlignmentPyramidReuse::Load(std::size_t source,const Mfd::Parameters& parameters,
    const std::function<bool()>& cancel,Pyramid& output,std::string& error,bool cohortAnchor) {
    output.reset();
    if(cancel&&cancel()){error="Canceled";return false;}
    const auto& reg=parameters.registration;
    auto it=entries_.find(source);
    if(it!=entries_.end()) {
        auto& e=it->second;
        if(e.pyramid->levelCount>=reg.pyramidLevels&&
            (reg.pyramidLevels==1||e.kernel==reg.pyramidKernel)) {
            output=e.pyramid;++hits_;return true;
        }
        resident_-=e.bytes;entries_.erase(it);
    }
    auto fresh=std::make_shared<Mfd::CfaPlanePyramid>();
    if(!BuildCapturePyramid(data_.sources[source],data_,parameters,cancel,*fresh,error))return false;
    output=fresh;++builds_;
    if(!limit_)return true;
    const auto bytes=AllocationBytes(*fresh);
    if(bytes>limit_)return true;
    const unsigned priority=source==data_.origin?2u:cohortAnchor?1u:0u;
    while(bytes>limit_-resident_) {
        const auto victim=std::min_element(entries_.begin(),entries_.end(),
            [](const auto& a,const auto& b){return a.second.priority<b.second.priority;});
        if(victim==entries_.end()||victim->second.priority>=priority)return true;
        resident_-=victim->second.bytes;entries_.erase(victim);
    }
    try { entries_.emplace(source,Entry{output,reg.pyramidKernel,bytes,priority}); }
    catch(const std::bad_alloc&) { return true; } // The required active pair already exists.
    resident_+=bytes;peak_=std::max(peak_,resident_);
    return true;
}
void AlignmentPyramidReuse::Constrain(std::uint64_t limit) {
    limit_=std::min(limit_,limit);
    if(resident_>limit_) {entries_.clear();resident_=0;}
}
void AlignmentPyramidReuse::Finish(std::vector<std::string>& diagnostics) {
    entries_.clear();resident_=0;
#ifdef STACK_BURST_PRODUCT
    if(builds_)diagnostics.push_back("Alignment pyramids: built "+std::to_string(builds_)+
        ", reused "+std::to_string(hits_+handoffs_)+", including "+std::to_string(handoffs_)+
        " direct cohort handoffs, peak retained "+std::to_string(peak_)+" bytes.");
#endif
}
}
