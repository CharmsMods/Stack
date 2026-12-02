#include "OutputInternal.h"
#include <algorithm>
#include <cmath>

namespace Stack::BurstEngine::Output::Internal {
namespace {
// Separable box means. Center and boundary samples use the actual support;
// the column pass walks contiguous rows and the sum never accumulates in float.
void Blur(const std::vector<float>& src,std::vector<float>& dst,std::vector<float>& work,
          unsigned w,unsigned h,unsigned radius,const Request& request) {
    dst.resize(src.size());work.resize(src.size());
    for(unsigned y=0;y<h;++y) {
        if(!(y%64))CheckCanceled(request);
        const auto start=std::size_t(y)*w;
        double sum=0;
        for(unsigned x=0;x<=std::min(w-1,radius);++x)sum+=src[start+x];
        for(unsigned x=0;x<w;++x) {
            const unsigned left=x>radius?x-radius:0,right=std::min(w-1,x+radius);
            work[start+x]=float(sum/(right-left+1));
            if(x>=radius)sum-=src[start+left];
            if(right+1<w)sum+=src[start+right+1];
        }
    }
    std::vector<double> sum(w);
    for(unsigned y=0;y<=std::min(h-1,radius);++y)
        for(unsigned x=0;x<w;++x)sum[x]+=work[std::size_t(y)*w+x];
    for(unsigned y=0;y<h;++y) {
        if(!(y%64))CheckCanceled(request);
        const unsigned top=y>radius?y-radius:0,bottom=std::min(h-1,y+radius);
        const float scale=1.f/float(bottom-top+1);
        for(unsigned x=0;x<w;++x) {
            dst[std::size_t(y)*w+x]=float(sum[x])*scale;
            if(y>=radius)sum[x]-=work[std::size_t(top)*w+x];
            if(bottom+1<h)sum[x]+=work[std::size_t(bottom+1)*w+x];
        }
    }
}
}
void PrepareLookNeighborhoods(LookScene& s,const Request& request) {
    const auto n=s.rgb.size();
    std::vector<float> source(n),work;
    std::array<std::uint64_t,512> histogram{};
    for(std::size_t i=0;i<n;++i) {
        const auto& p=s.rgb[i];
        source[i]=std::max(0.f,.2627f*p[0]+.6780f*p[1]+.0593f*p[2]);
        // A deterministic subsample is sufficient to initialize controls. It
        // avoids another full-size image or a sort on every slider change.
        if((i%17)==0)++histogram[std::min(511u,unsigned(LookSceneX(source[i])*512))];
    }
    const auto percentile=[&](double fraction) {
        const auto goal=std::max<std::uint64_t>(1,std::uint64_t(std::ceil(((n+16)/17)*fraction)));
        std::uint64_t cumulative=0;
        for(unsigned b=0;b<histogram.size();++b)
            if((cumulative+=histogram[b])>=goal)return LookMinEv+(b+.5f)*(LookMaxEv-LookMinEv)/512;
        return LookMaxEv;
    };
    s.darkEv=percentile(.005);s.lowerToneEv=percentile(.125);s.brightEv=percentile(.999);
    const unsigned span=std::max(s.width,s.height);
    Blur(source,s.nearLuma,work,s.width,s.height,std::max(1u,span/2400),request);
    // A second, much wider neighborhood supplies the regional brightness anchor.
    Blur(source,s.broadLuma,work,s.width,s.height,std::max(3u,span/60),request);
    if(std::none_of(s.evidence.begin(),s.evidence.end(),[](auto e){return e.halo>0;}))return;
    for(std::size_t i=0;i<n;++i)source[i]=s.evidence[i].halo;
    std::vector<float> feather;
    Blur(source,feather,work,s.width,s.height,std::max(1u,span/1300),request);
    for(std::size_t i=0;i<n;++i)
        s.evidence[i].featheredHalo=std::min(feather[i],2*s.evidence[i].halo);
}
}
