#include "HdrEdgeEvidence.h"
#include "ProcessingInternal.h"

namespace Raw::Bracketing::HdrEdges {
Plan MakePlan(const PreparedDataset& data) {
    Plan plan;
    const auto& ranges=data.hdrExposures.groups;
    for(unsigned i=0;i<ranges.size();++i) {
        if(!(ranges[i].minimum>0))continue;
        Pairing pair{i,ranges[i].minimum,{}};
        for(unsigned j=0;j<ranges.size();++j) {
            // Mixed-exposure groups must have disjoint measured ranges. A
            // half-stop gap avoids interpreting calibration jitter as a bracket.
            if(ranges[j].minimum>0 && ranges[j].maximum*1.41421356237<=pair.minimumExposure)
                pair.shorter.push_back(j);
        }
        std::stable_sort(pair.shorter.begin(),pair.shorter.end(),[&](unsigned a,unsigned b){
            return ranges[a].minimum>ranges[b].minimum;
        });
        if(!pair.shorter.empty())plan.push_back(std::move(pair));
    }
    std::stable_sort(plan.begin(),plan.end(),[](const Pairing& a,const Pairing& b){
        return a.minimumExposure>b.minimumExposure;
    });
    return plan;
}

void AddRisk(Observation& o,double risk) {
    o.uncertaintyVariance+=risk;
    o.variance+=risk;
}

double Excess(const Color& longer,const Color& shorter) {
    const double scale=std::max({1e-8,longer.Peak(),shorter.Peak()});
    const double variance=longer.variance+shorter.variance,relative=.025*scale;
    double distanceSquared=0;
    for(unsigned c=0;c<3;++c) {
        const double delta=longer.rgb[c]-shorter.rgb[c];
        distanceSquared+=delta*delta;
    }
    // The norm bounds both the luminance excess and each component of the
    // projected chroma residual. Skip the root and projection on agreement.
    if(distanceSquared<=12.25*variance+relative*relative)return 0;
    const double tolerance=3.5*std::sqrt(variance)+relative;
    const double lightDifference=longer.Light()-shorter.Light();
    double residual=std::max(0.,lightDifference);
    if(shorter.Peak()>tolerance) {
        // Project onto the shorter exposure's measured color. This isolates
        // a change of hue without amplifying noise in a weak color channel.
        double dot=0,norm=0;
        for(unsigned c=0;c<3;++c) {
            dot+=longer.rgb[c]*shorter.rgb[c];
            norm+=shorter.rgb[c]*shorter.rgb[c];
        }
        const double ratio=dot/norm;
        for(unsigned c=0;c<3;++c)residual=std::max(residual,std::abs(longer.rgb[c]-ratio*shorter.rgb[c]));
    }
    return residual-tolerance;
}

double DirectionRisk(const Color& donor,const Color& outside,const Color& donorOutside,
    const Color& donorInside,double exposure,double excess) {
    const double low=donorOutside.Light(),high=donorInside.Light(),range=high-low;
    const double noise=std::sqrt(donor.variance+donorOutside.variance+donorInside.variance);
    const double gradientFloor=4*noise+.08*std::max(0.,high);
    if(range<=gradientFloor||donor.Light()<low-2*noise||donor.Light()>high+2*noise)return 0;
    // Use the shorter capture to locate a hot interior even if the longer
    // capture lost a channel there. The common comparison-gain domain makes
    // this a brightness gate, not a declaration that a sensor site clipped.
    const double hot=std::clamp((donorInside.Peak()*exposure-.40)/.30,0.,1.);
    if(hot<=0)return 0;
    double backgroundError=0;
    for(unsigned c=0;c<3;++c)
        backgroundError=std::max(backgroundError,std::abs(outside.rgb[c]-donorOutside.rgb[c]));
    const double backgroundTolerance=3.5*std::sqrt(outside.variance+donorOutside.variance)+
        .025*std::max({1e-8,outside.Peak(),donorOutside.Peak()});
    if(backgroundError>=backgroundTolerance)return 0;
    excess-=backgroundError;
    if(excess<=0)return 0;
    const double edge=std::clamp((range-gradientFloor)/std::max(range*.25,1e-12),0.,1.);
    const double agreement=std::clamp(2*(1-backgroundError/backgroundTolerance),0.,1.);
    const double bias=excess*edge*agreement*hot;
    return bias*bias;
}

bool MeasureBayer(const Plan& plan,const std::array<unsigned,4>& channels,
    const std::vector<std::vector<Observation>>& expanded,unsigned width,unsigned height,
    unsigned offsetX,unsigned offsetY,unsigned coreWidth,unsigned coreHeight,
    std::vector<std::vector<Observation>>& output,const std::function<bool()>& canceled,bool retainGlow) {
    const std::array<std::size_t,4> offsets={0,1,width,width+1};
    const auto read=[&](unsigned group,int x,int y) {
        Color result;
        const auto* first=expanded[group].data()+std::size_t(2*y)*width+2*x;
        double safety=1;
        for(unsigned s=0;s<4;++s) {
            const auto& o=first[offsets[s]];
            if(!o.finite||o.support<=0||o.clipped||o.headroom<=0||
                (o.localRejected&&!o.fixedReference&&o.support<1.8))return Color{};
            const unsigned c=channels[s];
            result.rgb[c]+=(c==1?.5:1.)*o.value;
            // A maximum bounds even perfectly correlated green samples.
            result.variance=std::max(result.variance,o.variance);
            safety=std::min(safety,o.headroom);
        }
        result.measured=true;result.usableDonor=safety>=.5;
        return result;
    };
    for(unsigned y=0;y+1<coreHeight;y+=2) {
        if(canceled&&canceled())return false;
        for(unsigned x=0;x+1<coreWidth;x+=2) {
            Measure(plan,int((offsetX+x)/2),int((offsetY+y)/2),int(width/2),int(height/2),1,radius/2,read,
                [&](unsigned group,double risk,double longer,double shorter){
                    auto* o=output[group].data()+std::size_t(y)*coreWidth+x;
                    const auto fraction=retainGlow?GlowFraction(risk,longer,shorter):std::uint8_t(0);
                    for(auto i:{0u,1u,coreWidth,coreWidth+1}) {
                        AddRisk(o[i],risk);
                        o[i].lookHaloFraction=fraction;
                    }
                });
        }
    }
    return true;
}
}
