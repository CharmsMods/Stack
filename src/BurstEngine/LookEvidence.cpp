#include "OutputInternal.h"
#include "Raw/Bracketing/HdrEdgeEvidence.h"
#include "Raw/RawProcessingMath.h"
#include <numeric>

namespace Stack::BurstEngine::Output::Internal {
std::vector<float> PreviewHaloEvidence(const Raw::Bracketing::Preview& p,const Request& request) {
    using namespace Raw::Bracketing::HdrEdges;
    const auto n=std::size_t(p.width)*p.height;
    if(!n||p.samples.size()%(4*n)||p.resultRgb.size()!=3*n)return {};
    const auto groups=p.samples.size()/(4*n);
    if(groups<2||p.contributions.size()!=n*groups)return {};
    std::vector<double> exposure(groups),upper(groups);
    std::fill(exposure.begin(),exposure.end(),std::numeric_limits<double>::infinity());
    for(std::size_t i=0;i<p.samples.size();++i) {
        const auto& s=p.samples[i];
        if(s.finite&&s.exposure>0) {
            const auto g=i%groups;
            exposure[g]=std::min(exposure[g],double(s.exposure));upper[g]=std::max(upper[g],double(s.exposure));
        }
    }
    Plan plan;
    for(unsigned i=0;i<groups;++i) {
        if(!std::isfinite(exposure[i]))continue;
        Pairing pair{i,exposure[i],{}};
        for(unsigned j=0;j<groups;++j)
            if(upper[j]>0&&upper[j]*1.41421356<=exposure[i])pair.shorter.push_back(j);
        std::sort(pair.shorter.begin(),pair.shorter.end(),[&](auto a,auto b){return upper[a]>upper[b];});
        if(!pair.shorter.empty())plan.push_back(std::move(pair));
    }
    if(plan.empty())return {};
    std::array<int,4> channel{};
    for(unsigned k=0;k<4;++k) {
        channel[k]=Raw::Processing::CfaColorAt(p.metadata,{},k%2,k/2);
        if(channel[k]<0||channel[k]>2)return {};
    }
    const auto measurement=[&](unsigned group,int x,int y) {
        Color c;
        float margin=1;
        const auto start=(std::size_t(y)*p.width+x)*4*groups+group;
        for(unsigned k=0;k<4;++k) {
            const auto& s=p.samples[start+k*groups];
            if(!s.finite||s.support<=0||s.clipped||s.headroom<=0||
                (s.localRejected&&!s.fixedReference&&s.support<1.8f))return Color{};
            c.rgb[channel[k]]+=(channel[k]==1?.5:1.)*s.value;
            c.variance=std::max(double(s.variance),c.variance);margin=std::min(margin,s.headroom);
        }
        c.measured=true;c.usableDonor=margin>=.5f;
        return c;
    };
    std::vector<Color> native(n*groups),pooled(n*groups);
    const auto index=[&](unsigned g,int x,int y){return (std::size_t(y)*p.width+x)*groups+g;};
    for(unsigned y=0;y<p.height;++y) {
        if(y%16==0)CheckCanceled(request);
        for(unsigned x=0;x<p.width;++x)for(unsigned g=0;g<groups;++g)
            native[index(g,x,y)]=measurement(g,x,y);
    }
    // Pool consistent measurements of the same surface. Independent noise
    // falls with support; disagreement in the patch stays in the variance.
    for(unsigned y=1;y+1<p.height;++y) {
        if(y%16==0)CheckCanceled(request);
        for(unsigned x=1;x+1<p.width;++x)for(unsigned g=0;g<groups;++g) {
            const auto i=index(g,x,y);
            const auto& center=native[i];
            if(!center.measured)continue;
            Color sum;
            unsigned count=0;
            double scatter=0,variance=0;
            for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx) {
                const auto& s=native[index(g,int(x)+dx,int(y)+dy)];
                const double delta=s.Light()-center.Light();
                if(!s.measured||center.usableDonor!=s.usableDonor||
                    std::abs(delta)>.12*std::max(center.Light(),s.Light())+3*std::sqrt(s.variance+center.variance))
                    continue;
                for(unsigned c=0;c<3;++c)sum.rgb[c]+=s.rgb[c];
                ++count;variance+=s.variance;scatter+=delta*delta;
            }
            if(count<4)continue;
            for(auto& channel:sum.rgb)channel/=count;
            sum.variance=(variance+scatter)/(count*count)+.15*center.variance;
            sum.measured=true;sum.usableDonor=center.usableDonor;
            pooled[i]=sum;
        }
    }
    std::vector<float> evidence(n);
    for(unsigned y=0;y<p.height;++y) {
        if(!(y%16))CheckCanceled(request);
        for(unsigned x=0;x<p.width;++x) {
            const auto i=std::size_t(y)*p.width+x;
            const float* rgb=&p.resultRgb[i*3];
            const double merged=(rgb[0]+2*rgb[1]+rgb[2])*.25;
            if(merged<=0)continue;
            const auto measure=[&](const std::vector<Color>& samples,int nearStep,int farStep) {
                const auto read=[&](unsigned g,int px,int py){return samples[index(g,px,py)];};
                Measure(plan,x,y,p.width,p.height,nearStep,farStep,read,
                    [&](unsigned longer,double risk,double longerLight,double shorterLight) {
                        const double share=std::clamp<double>(p.contributions[i*groups+longer],0,1);
                        const double measured=std::min(std::sqrt(risk),longerLight-shorterLight);
                        // Bound by the actual contribution from the affected
                        // longer exposure and by the residual in the merged result.
                        const double residual=std::min(measured*share,merged-shorterLight);
                        if(residual>0)evidence[i]=std::max(evidence[i],float(std::clamp(residual/merged,0.,1.)));
                    });
            };
            measure(native,1,2);
            measure(pooled,3,6);
        }
    }
    return std::any_of(evidence.begin(),evidence.end(),[](float value){return value>0;})?
        std::move(evidence):std::vector<float>{};
}
}
