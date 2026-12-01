#include "ClippedHighlightColor.h"
#include "CaptureCorrespondence.h"
#include "HighlightShoulderBrightness.h"
#include "PreparedTileSampler.h"
#include <map>
#include <utility>

namespace Raw::Bracketing::Highlight {
namespace {
struct BoundaryQuery {
    std::size_t first;
    unsigned x,y;
    double alignment;
};

// Only the two green sites measure the same colour. Equalizing their inferred
// ratios prevents a bright boundary's Bayer phase from turning into texture.
void CompleteCell(const std::vector<std::size_t>& activeGroups,std::vector<std::vector<Observation>>& groups,
    std::size_t reference,ClippingEvidence evidence,unsigned width,const BoundaryQuery& q,const Color& neutral,
    const std::array<unsigned,2>& greens,const Color& luma,double shoulder,Color hue,const Color& spread,double confidence) {
    Color floor{},anchor{};
    std::array<bool,4> missing{};
    double neutralBrightness=0,relativeSpread=0;
    for(unsigned s=0;s<4;++s) {
        const auto i=q.first+(s/2)*width+s%2;
        missing[s]=groups[reference][i].clippedReference==ClippedReference::LowerBound;
        if(missing[s])floor[s]=groups[reference][i].fallback;
        double best=-1;
        for(const auto g:activeGroups) {
            const auto& o=groups[g][i];
            if(missing[s])floor[s]=std::max(floor[s],double(o.confirmedClipFloor));
            else if(o.finite && !o.clipped && o.support>0) {
                const double quality=o.headroom/std::max(1e-12,o.variance);
                if(quality>best){anchor[s]=o.value;best=quality;}
            }
        }
        neutralBrightness=std::max(neutralBrightness,(missing[s]?floor[s]:anchor[s])/neutral[s]);
        if(hue[s]>0)relativeSpread=std::max(relativeSpread,spread[s]/hue[s]);
    }
    confidence*=q.alignment*(1-HighlightFade((relativeSpread-.04)/.16));
    // Without an anchor, arbitrarily saturated hue would imply unbounded
    // radiance. Limit extrapolation to one stop above the neutral completion.
    Color estimate{};
    if(confidence>0) {
        hue[greens[0]]=hue[greens[1]]=.5*(hue[greens[0]]+hue[greens[1]]);
        double cross=0,squared=0,lower=0;
        for(unsigned s=0;s<4;++s) {
            if(missing[s])lower=std::max(lower,floor[s]/hue[s]);
            else {cross+=anchor[s]*hue[s];squared+=hue[s]*hue[s];}
        }
        const double scale=squared>0?std::max(0.,cross/squared):lower;
        double mismatch=0;
        for(unsigned s=0;s<4;++s) {
            const double predicted=scale*hue[s],observed=missing[s]?floor[s]:anchor[s];
            const double residual=missing[s]?std::max(0.,observed-predicted):std::abs(observed-predicted);
            mismatch=std::max(mismatch,residual/std::max(1e-12,std::max(predicted,observed)));
            estimate[s]=std::max(floor[s],predicted);
        }
        confidence*=1-HighlightFade((mismatch-.04)/.16);
        // Bound the entire colour with one interpolation fraction.
        for(unsigned s=0;s<4;++s)if(missing[s]) {
            const double base=neutralBrightness*neutral[s];
            if(estimate[s]>2*base)confidence=std::min(confidence,base/(estimate[s]-base));
        }
    }
    Color completed{};
    for(unsigned s=0;s<4;++s)if(missing[s]) {
        const double base=neutralBrightness*neutral[s];
        completed[s]=std::max(floor[s],base+confidence*(estimate[s]-base));
    }
    if(shoulder>0&&std::all_of(missing.begin(),missing.end(),[](bool value){return value;})) {
        double brightness=0;
        for(unsigned s=0;s<4;++s)brightness+=luma[s]*completed[s];
        if(brightness>0) {
            const double lift=std::max(1.,std::min(4*neutralBrightness,shoulder)/brightness);
            for(auto& v:completed)v*=lift;
        }
    }
    for(unsigned s=0;s<4;++s)if(missing[s]) {
        auto& out=groups[reference][q.first+(s/2)*width+s%2];
        out.value=completed[s];
        out.clippedReference=evidence==ClippingEvidence::EntireBracket?
            ClippedReference::BracketCompletion:ClippedReference::EstimatedColor;
    }
}
}

bool MarkBracketClipping(const std::vector<std::size_t>& activeGroups,std::vector<std::vector<Observation>>& groups,
    std::size_t owner,std::size_t first,unsigned width) {
    // Most cells are fully measured. Inspect the other groups only if at least
    // one site in the shortest group is both unsupported and certified clipped.
    bool candidate=false;
    for(unsigned s=0;s<4;++s) {
        const auto& o=groups[owner][first+(s/2)*width+s%2];
        if(o.support<=0&&o.confirmedClipFloor>0){candidate=true;break;}
    }
    if(!candidate)return false;
    unsigned missing=0;
    for(unsigned s=0;s<4;++s) {
        const auto i=first+(s/2)*width+s%2;
        if(groups[owner][i].support>0)continue;
        bool supported=false,allClipped=true;
        for(const auto g:activeGroups) {
            const auto& o=groups[g][i];
            if(o.finite&&!o.clipped&&o.support>0){supported=true;break;}
            allClipped&=o.confirmedClipFloor>0;
        }
        if(supported)continue;
        if(!allClipped)return false;
        missing|=1u<<s;
    }
    for(unsigned s=0;s<4;++s)if(missing&(1u<<s)) {
        auto& o=groups[owner][first+(s/2)*width+s%2];
        o.fallback=o.confirmedClipFloor;
        o.finite=o.clipped=o.fallbackClipped=true;
        o.clippedReference=ClippedReference::LowerBound;
    }
    return missing!=0;
}

bool CompleteHighlights(const ProcessingRequest& request,const PreparedDataset& data,
    const Mfd::PreparedRawTile& origin,std::vector<std::vector<Observation>>& groups,
    std::size_t boundarySource,ClippingEvidence evidence,const std::vector<std::size_t>& activeGroups,
    const Color& neutral,const std::vector<std::size_t>& cells,std::string& error) {
    const auto& reference=data.sources[data.origin];
    const auto& src=data.sources[boundarySource];
    Mfd::CfaLayout layout;
    if(!Mfd::CfaLayout::TryCreate(reference.frame.activeCfaPattern,layout))return true;
    std::array<unsigned,2> greens{};
    Color luma{};
    double neutralLuma=0;
    constexpr double rec709[]{.2126,.7152,.0722};
    unsigned greenCount=0;
    for(unsigned s=0;s<4;++s) {
        const auto site=layout.SiteAt(s%2,s/2);
        const unsigned c=site==Mfd::CfaSite::Red?0:site==Mfd::CfaSite::Blue?2:1;
        if(c==1)greens[greenCount++]=s;
        for(unsigned row=0;row<3;++row)
            luma[s]+=rec709[row]*reference.metadata.cameraToSrgb[3*row+c];
        luma[s]*=(c==1?.5:1.)/neutral[s];
        neutralLuma+=luma[s]*neutral[s];
    }
    const bool hasLuma=std::all_of(luma.begin(),luma.end(),[](double v){return std::isfinite(v);})
        &&std::isfinite(neutralLuma)&&neutralLuma>.1;
    if(hasLuma)for(auto& v:luma)v/=neutralLuma;
    const bool inferColor=request.recipe.clippedHighlights==ClippedHighlightMode::EstimateColor;
    // White keeps a short chromatic transition at the boundary. Colour can
    // propagate farther when the measured boundary has a consistent hue.
    // A longer reference can clip its first channel far outside the white
    // core. Search its full neighbourhood for colour, even for a short,
    // low-amplitude smooth-white transition.
    const int radius=inferColor||evidence==ClippingEvidence::ReferenceOnly?kBoundaryRadius:4;
    constexpr unsigned blockSide=128; // raw pixels, even for every Bayer phase
    using Block=std::pair<unsigned,unsigned>;
    std::map<Block,std::vector<BoundaryQuery>> batches;
    auto last=batches.end();
    for(const auto first:cells) {
        const unsigned x=unsigned(origin.originX+first%origin.extent.width);
        const unsigned y=unsigned(origin.originY+first/origin.extent.width);
        BoundaryQuery q{first,x,y,1};
        if(boundarySource!=data.origin) {
            q.alignment=0;
            const auto m=EvaluateNativeCorrespondence(src,{x+.5,y+.5},nullptr);
            if(m.confidence>0 && m.sourceRaw.x>=0 && m.sourceRaw.y>=0 &&
               m.sourceRaw.x<double(src.frame.activeExtent.width) && m.sourceRaw.y<double(src.frame.activeExtent.height) &&
               !src.Excluded(x+.5,y+.5)) {
                q.x=unsigned(m.sourceRaw.x);q.y=unsigned(m.sourceRaw.y);
                q.alignment=HighlightFade((m.confidence-.15)/.70);
            }
        }
        if(q.alignment<=0) {
            CompleteCell(activeGroups,groups,src.group,evidence,origin.extent.width,q,neutral,greens,luma,0,{},{},0);
            continue;
        }
        const Block block{q.y/blockSide,q.x/blockSide};
        if(last==batches.end()||last->first!=block)last=batches.try_emplace(block).first;
        last->second.push_back(q);
    }
    PreparedTileSampler sampler(data.OpenTileCache());
    for(const auto& [block,queries]:batches) {
        if(request.shouldCancel&&request.shouldCancel()){error="Canceled";return false;}
        const auto& [blockY,blockX]=block;
        const bool needsShoulder=hasLuma&&src.reviewExclusions.empty()&&std::any_of(queries.begin(),queries.end(),
            [&](const BoundaryQuery& q) {
                for(unsigned s=0;s<4;++s)
                    if(groups[src.group][q.first+(s/2)*origin.extent.width+s%2].clippedReference!=ClippedReference::LowerBound)return false;
                return true;
            });
        const int apron=needsShoulder?kBoundaryRadius+ShoulderBrightness::reach+ShoulderBrightness::smoothing+1:radius;
        const auto left=std::max(0,int(blockX*blockSide)-2*apron);
        const auto top=std::max(0,int(blockY*blockSide)-2*apron);
        const auto right=std::min(int(src.frame.activeExtent.width),int((blockX+1)*blockSide)+2*apron);
        const auto bottom=std::min(int(src.frame.activeExtent.height),int((blockY+1)*blockSide)+2*apron);
        Mfd::PreparedRawTile region;
        if(!sampler.ReadRegion(src.frame,left,top,right-left,bottom-top,region,&error))return false;
        const BoundaryColors colors(region);
        std::optional<ShoulderBrightness> shoulders;
        if(needsShoulder&&colors.HasSamples())shoulders.emplace(region,colors,neutral,luma,src.scale);
        for(const auto& q:queries) {
            Color hue{},spread{};double confidence=0;
            const int x=(q.x-left)/2,y=(q.y-top)/2;
            if(colors.HasSamples() && colors.Estimate(x,y,hue,spread,confidence,radius)) {
                // Smooth-white leaves a short shoulder into the neutral core.
                if(!inferColor)confidence*=.5;
            } else confidence=0;
            const double shoulder=shoulders?shoulders->At(x,y)*q.alignment:0;
            CompleteCell(activeGroups,groups,src.group,evidence,origin.extent.width,q,neutral,greens,luma,shoulder,hue,spread,confidence);
        }
    }
    return true;
}
} // namespace Raw::Bracketing::Highlight
