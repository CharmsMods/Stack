#include "HdrColorFusion.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace Raw::Bracketing {
void GatherColorCell(const std::vector<std::vector<Observation>>& groups,
    std::size_t topLeft,std::size_t rowStride,ColorObservations& samples) {
    for(unsigned site=0;site<4;++site) {
        samples[site].resize(groups.size());
        const auto index=topLeft+(site/2)*rowStride+site%2;
        for(std::size_t g=0;g<groups.size();++g)samples[site][g]=groups[g][index];
    }
}

std::array<Pixel,4> BlendColor(const ColorObservations& samples,const std::vector<double>& requested,
    const BracketingRecipe& recipe,unsigned sites,const HdrExposureSet* exposures) {
    std::array<Pixel,4> result;
    const auto groups=recipe.groups.size();
    if(sites<1||sites>4||groups>64||(!requested.empty()&&requested.size()!=groups))return result;
    for(unsigned s=0;s<sites;++s)if(samples[s].size()!=groups)return result;
    // Equal-exposure bursts keep their existing measurement arithmetic. Only
    // a marked, unsupported clipped site needs the native color fallback.
    if(groups<2) {
        for(unsigned s=0;s<sites;++s)result[s]=Blend(samples[s],requested,recipe);
        if(groups==1&&sites==4&&std::any_of(result.begin(),result.end(),[](const Pixel& p){return !p.valid;}))
            RecoverClippedBayerFallback(samples,recipe,result);
        return result;
    }
    std::array<double,64> headroom{};
    std::array<double,64> weights{};
    std::array<double,64> precision{};
    bool completeSupport=false;
    const bool automatic=requested.empty()||recipe.automatic;
    const bool separated=exposures&&exposures->hasSeparatedExposures&&exposures->groups.size()==groups;
    for(std::size_t g=0;g<groups;++g) {
        if(!recipe.groups[g].enabled)continue;
        double safety=1,variance=0;bool complete=true;
        for(unsigned s=0;s<sites;++s) {
            const auto& v=samples[s][g];
            if(!(v.support>0)||!v.finite||v.clipped||!std::isfinite(v.value)||
                !std::isfinite(v.variance)||v.variance<0||!std::isfinite(v.headroom)) {
                safety=0;complete=false;break;
            }
            safety=std::min(safety,std::clamp(v.headroom,0.0,1.0));
            variance+=std::max(1e-12,v.variance)/sites;
        }
        headroom[g]=safety;
        completeSupport|=complete;
        // Trace precision minimizes the sum of channel errors subject to one
        // shared exposure weight. Model/alignment risk belongs in this decision,
        // but Blend still propagates sensor and model variances separately.
        precision[g]=complete?1/std::max(1e-12,variance):0;
        weights[g]=automatic?precision[g]:(complete?requested[g]:0);
    }
    if(!completeSupport) {
        // Different exposures can supply different unclipped colors. Never
        // invent clipping or discard these recoverable measurements merely
        // because no single exposure contains a complete usable color cell.
        for(unsigned s=0;s<sites;++s) {
            // A partial highlight may still have several measured reds or
            // blues. Apply the same shadow rule to each recoverable site.
            unsigned usable=0;
            if(automatic&&separated)for(std::size_t g=0;g<groups;++g) {
                const auto& o=samples[s][g];
                const bool healthy=recipe.groups[g].enabled&&o.finite&&!o.clipped&&o.support>0&&
                    std::isfinite(o.value)&&std::isfinite(o.variance)&&o.variance>=0&&std::isfinite(o.headroom);
                precision[g]=healthy?1./std::max(1e-12,o.variance):0.;
                headroom[g]=healthy?std::clamp(o.headroom,0.,1.):0.;
                weights[g]=precision[g];
                usable+=weights[g]*headroom[g]>0;
            }
            if(usable>=2) {
                ApplyHdrExposureEvidence(samples.data()+s,1,*exposures,headroom,precision,weights);
                result[s]=BlendWithWeights(samples[s],weights.data(),groups,recipe,&headroom);
            } else {
                result[s]=BlendWithWeights(samples[s],automatic?nullptr:requested.data(),
                    automatic?0:requested.size(),recipe);
            }
        }
        // For native clipped sites, keep every accepted color and respect the
        // reference-coordinate bounds on the missing ones. Other incomplete
        // cells use the established single-capture fallback. A rejected
        // alternative alone must never disqualify an accepted observation.
        if(std::any_of(result.begin(),result.begin()+sites,[](const Pixel& p){return !p.valid;})) {
            if(sites==4&&RecoverClippedBayerFallback(samples,recipe,result))return result;
            // Away from the fixed reference, a missing channel can still be
            // known to clip in every available exposure. Preserve measured
            // sites and leave only the unsupported ones at their bounds.
            bool onlyClipping=true;
            for(unsigned s=0;s<sites&&onlyClipping;++s)if(!result[s].valid)
                for(std::size_t g=0;g<groups;++g)if(recipe.groups[g].enabled) {
                    const auto& v=samples[s][g];
                    onlyClipping&=v.finite&&v.fallbackClipped&&!v.localRejected;
                }
            if(onlyClipping&&std::any_of(result.begin(),result.begin()+sites,
                [](const Pixel& p){return p.valid;}))return result;
            std::size_t selected=groups;double exposure=0;unsigned selectedSupport=0;
            bool selectedClipped=true;
            for(std::size_t g=0;g<groups;++g) {
                if(!recipe.groups[g].enabled)continue;
                bool usable=true,clipped=false;double longest=0;unsigned support=0;
                for(unsigned s=0;s<sites;++s) {
                    const auto& v=samples[s][g];
                    usable&=v.finite&&std::isfinite(v.fallback);
                    clipped|=v.fallbackClipped;
                    longest=std::max(longest,v.exposure);
                    support+=v.support>0;
                }
                const bool preferred=clipped?longest<exposure:
                    (support>selectedSupport||(support==selectedSupport&&longest>exposure));
                if(usable&&(selected==groups||(selectedClipped&&!clipped)||
                    (selectedClipped==clipped&&preferred))) {
                    selected=g;exposure=longest;selectedClipped=clipped;selectedSupport=support;
                }
            }
            if(selected<groups)for(unsigned s=0;s<sites;++s) {
                const auto& v=samples[s][selected];auto& p=result[s];
                const bool rejected=p.localRejected;p={};
                // Keep all colors on the selected fallback capture. Mixing a
                // group's accepted mean with that capture's missing channels
                // recreates the same edge mismatch within an exposure group.
                // When every exposure clips, retain the shortest capture's
                // color relationship and report the lost channel. Combining
                // its red/blue with a longer exposure's capped green invents
                // magenta even though no complete highlight is recoverable.
                p.value=v.fallback;p.clipped=v.fallbackClipped;
                p.actual[selected]=1;p.fallback=true;p.localRejected=rejected;
                p.fallbackReason=selectedClipped?MeasurementFallbackReason::ShortestExposure:
                    MeasurementFallbackReason::UnclippedExposure;
            }
        }
        return result;
    }
    if(automatic&&separated)
        ApplyHdrExposureEvidence(samples.data(),sites,*exposures,headroom,precision,weights);
    double total=0;
    for(std::size_t g=0;g<groups;++g)total+=weights[g]*headroom[g];
    const bool fallback=total<=1e-20;
    if(fallback) {
        // Authored sources may all be clipped. Choose among complete usable
        // colors before falling back to independently assembled channels.
        weights=precision;
        if(!automatic&&separated)
            ApplyHdrExposureEvidence(samples.data(),sites,*exposures,headroom,precision,weights);
        total=0;
        for(std::size_t g=0;g<groups;++g)total+=weights[g]*headroom[g];
        // All complete measurements can be valid yet inside the headroom
        // taper's zero band. Keep their shared colour weights instead of
        // independently choosing an exposure for each colour at that boundary.
        if(total<=1e-20)for(std::size_t g=0;g<groups;++g)
            headroom[g]=precision[g]>0?1.:0.;
    }
    for(unsigned s=0;s<sites;++s) {
        result[s]=BlendWithWeights(samples[s],weights.data(),groups,recipe,&headroom);
        if(fallback) {
            result[s].fallback=true;
            if(result[s].fallbackReason==MeasurementFallbackReason::None)
                result[s].fallbackReason=MeasurementFallbackReason::AutomaticValidInput;
        }
    }
    return result;
}
}

namespace Raw::Bracketing {
std::uint8_t RemainingLookHalo(const ColorObservations& samples,const std::array<Pixel,4>& blend,unsigned sites) {
    double light=0, excess=0;
    for(unsigned c=0;c<sites;++c) {
        light+=std::max(0.,blend[c].value);
        if(!blend[c].valid)continue;
        for(std::size_t g=0;g<samples[c].size();++g) {
            const auto& sample=samples[c][g];
            if(sample.lookHaloFraction)excess+=blend[c].actual[g]*std::max(0.,sample.value)*sample.lookHaloFraction;
        }
    }
    return light>0 ? static_cast<std::uint8_t>(std::clamp(std::lround(excess/light),0L,255L)) : 0;
}
}
