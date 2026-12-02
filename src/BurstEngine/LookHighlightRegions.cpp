#include "Look.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace Stack::BurstEngine {
namespace {
constexpr unsigned MaxSide=384;

struct Component {
    unsigned area=0;
    unsigned deepest=1;
    float extent=0;
};
// Use four-neighbor connectivity so a single corner contact cannot join lamps.
void Label(const std::vector<float>& guide,float threshold,unsigned w,unsigned h,
           std::vector<unsigned>& label,std::vector<Component>& components) {
    std::fill(label.begin(),label.end(),0);
    components.assign(1,{});
    std::vector<unsigned> queue;
    for(unsigned i=0;i<guide.size();++i) {
        if(label[i] || guide[i]<=threshold) continue;
        const auto id=unsigned(components.size());
        queue.assign(1,i);
        label[i]=id;
        for(std::size_t q=0;q<queue.size();++q) {
            const unsigned p=queue[q], x=p%w;
            const auto visit=[&](unsigned n) {
                if(!label[n] && guide[n]>threshold) {
                    label[n]=id;
                    queue.push_back(n);
                }
            };
            if(x) visit(p-1);
            if(x+1<w) visit(p+1);
            if(p>=w) visit(p-w);
            if(p+w<w*h) visit(p+w);
        }
        Component c;
        c.area=unsigned(queue.size());
        // Equivalent circular diameter relative to the long side. One to
        // approximately 128 guide samples covers a pin light through a cloud bank.
        const float diameter=2*std::sqrt(c.area/3.14159265f)*MaxSide/std::max(w,h);
        c.extent=std::clamp(std::log2(std::max(1.f,diameter))/7.f,0.f,1.f);
        components.push_back(c);
    }
}
void Distance(const std::vector<unsigned>& label,unsigned w,unsigned h,std::vector<unsigned>& d,
              std::vector<Component>& components) {
    for(unsigned y=0;y<h;++y) for(unsigned x=0;x<w;++x) {
        const auto i=y*w+x;
        d[i]=label[i]?1+std::min(x?d[i-1]:0u,y?d[i-w]:0u):0;
    }
    for(unsigned y=h;y-->0;) for(unsigned x=w;x-->0;) {
        const auto i=y*w+x;
        if(!label[i]) continue;
        d[i]=std::min(d[i],1+std::min(x+1<w?d[i+1]:0u,y+1<h?d[i+w]:0u));
        auto& c=components[label[i]];
        c.deepest=std::max(c.deepest,d[i]);
    }
}
}

void PrepareLookHighlightRegions(LookScene& scene,const std::function<bool()>& shouldCancel) {
    if(!scene.width || !scene.height || scene.rgb.size()!=std::size_t(scene.width)*scene.height)
        throw std::runtime_error("No merged scene is available for highlight analysis.");
    const auto cancel=[&] {
        if(shouldCancel && shouldCancel()) throw std::runtime_error("Highlight analysis canceled.");
    };
    const double scale=std::min(1.,double(MaxSide)/std::max(scene.width,scene.height));
    const unsigned w=std::max(1u,unsigned(std::lround(scene.width*scale)));
    const unsigned h=std::max(1u,unsigned(std::lround(scene.height*scale)));
    scene.regionWidth=w;
    scene.regionHeight=h;
    scene.highlightRegions.assign(std::size_t(w)*h,{});
    std::vector<float> guide(w*h);
    for(unsigned y=0;y<h;++y) {
        if(y%16==0) cancel();
        const unsigned y0=unsigned(std::uint64_t(y)*scene.height/h);
        const unsigned y1=unsigned(std::uint64_t(y+1)*scene.height/h);
        for(unsigned x=0;x<w;++x) {
            const unsigned x0=unsigned(std::uint64_t(x)*scene.width/w);
            const unsigned x1=unsigned(std::uint64_t(x+1)*scene.width/w);
            double sum=0;
            float peak=0;
            for(unsigned sy=y0;sy<y1;++sy) for(unsigned sx=x0;sx<x1;++sx) {
                const auto& c=scene.rgb[std::size_t(sy)*scene.width+sx];
                const float luma=std::max(0.f,.2627f*c[0]+.6780f*c[1]+.0593f*c[2]);
                sum+=luma;
                peak=std::max(peak,luma);
            }
            const float mean=float(sum/((y1-y0)*(x1-x0)));
            guide[y*w+x]=mean+.25f*(peak-mean);
        }
    }
    // Keep both the broad glow and the inner isophotes. Hard-threshold
    // component decisions fade in over the following exposure stop.
    const float first=.18f*std::exp2(std::clamp(scene.brightEv-3.f,-1.f,1.f));
    const float last=*std::max_element(guide.begin(),guide.end());
    std::vector<unsigned> label(w*h),depth(w*h);
    std::vector<Component> components;
    for(float threshold=first;threshold<last;threshold*=2.f) {
        cancel();
        Label(guide,threshold,w,h,label,components);
        Distance(label,w,h,depth,components);
        for(std::size_t i=0;i<label.size();++i) {
            if(!label[i]) continue;
            const auto& c=components[label[i]];
            const float weight=std::min(1.f,std::log2(guide[i]/threshold));
            const float core=(float(depth[i])-.5f)/(float(c.deepest)-.5f);
            auto& region=scene.highlightRegions[i];
            region.extent+=weight*c.extent;
            region.core+=weight*core;
            region.support+=weight;
        }
    }
    for(auto& region:scene.highlightRegions) {
        if(region.support<=0) continue;
        region.extent/=region.support;
        region.core/=region.support;
        region.support=std::min(1.f,region.support);
    }
}
}
