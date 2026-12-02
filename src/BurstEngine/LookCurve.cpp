#include "Look.h"
#include <algorithm>
#include <cmath>

namespace Stack::BurstEngine {
namespace {
float Unit(float x) { return std::clamp(x,0.f,1.f); }
void CleanCurve(LookCurve& curve) {
    curve.erase(std::remove_if(curve.begin(),curve.end(),[](const LookPoint& p){
        return !std::isfinite(p.x)||!std::isfinite(p.y);
    }),curve.end());
    for(auto& p:curve){p.x=Unit(p.x);p.y=Unit(p.y);}
    std::stable_sort(curve.begin(),curve.end(),[](const auto& a,const auto& b){return a.x<b.x;});
    curve.erase(std::unique(curve.begin(),curve.end(),[](const auto& a,const auto& b){return a.x==b.x;}),curve.end());
}
float Secant(const LookCurve& c,std::size_t left) {
    return (c[left+1].y-c[left].y)/std::max(1.e-8f,c[left+1].x-c[left].x);
}
float Tangent(const LookCurve& c,std::size_t i) {
    if(std::isfinite(c[i].slope))return c[i].slope;
    if(i==0 || i+1==c.size())return 0;
    const float m0=Secant(c,i-1),m1=Secant(c,i);
    if(m0*m1<=0)return 0;
    const float d0=c[i].x-c[i-1].x,d1=c[i+1].x-c[i].x;
    return 3*(d0+d1)/((2*d1+d0)/m0+(d1+2*d0)/m1);
}
struct Position { float y, slope; };
Position Sample(const LookCurve& c,float x) {
    if(c.empty())return {Unit(x),1};
    if(x<=c.front().x)return {c.front().y,0};
    if(x>=c.back().x)return {c.back().y,0};
    const auto right=std::upper_bound(c.begin(),c.end(),x,[](float v,const auto& p){return v<p.x;});
    const auto i=std::size_t(right-c.begin()-1);
    const auto &a=c[i],&b=c[i+1];
    const float dx=b.x-a.x,t=(x-a.x)/dx;
    const float m0=Tangent(c,i)*dx,m1=Tangent(c,i+1)*dx;
    const float quadratic=3*(b.y-a.y)-2*m0-m1,cubic=2*(a.y-b.y)+m0+m1;
    const auto limits=std::minmax(a.y,b.y);
    return {std::clamp(a.y+t*(m0+t*(quadratic+t*cubic)),limits.first,limits.second),
        (m0+t*(2*quadratic+3*t*cubic))/dx};
}
}
LookSettings DefaultLook(LookKind kind) {
    LookSettings s;
    s.kind=kind;
    s.shadowLift=kind==LookKind::ProtectHighlights?.2f:0.f;
    s.highlightCompression=kind==LookKind::ProtectHighlights?.8f:.45f;
    s.whitePoint=kind==LookKind::ProtectHighlights?LookMaxEv:5.f;
    s.colorCurve={{(3.5f-LookMinEv)/(LookMaxEv-LookMinEv),1.f},
                  {(6.f-LookMinEv)/(LookMaxEv-LookMinEv),kind==LookKind::ProtectHighlights?.85f:.45f}};
    return s;
}
void NormalizeLook(LookSettings& s) {
    const auto defaults=DefaultLook(s.kind);
    const auto clamp=[](float value,float lo,float hi,float fallback){return std::clamp(std::isfinite(value)?value:fallback,lo,hi);};
    s.blackPoint=clamp(s.blackPoint,LookMinEv,1.f,defaults.blackPoint);
    s.whitePoint=clamp(s.whitePoint,s.blackPoint+.25f,LookMaxEv,defaults.whitePoint);
    s.shadowLift=clamp(s.shadowLift,-5.f,5.f,0);
    for(auto m:{&LookSettings::shadowRange,&LookSettings::highlightCompression,&LookSettings::highlightRollOff,
                &LookSettings::highlightRegionSize,&LookSettings::whiteCoreSize,&LookSettings::haloReduction})
        s.*m=clamp(s.*m,0,1,defaults.*m);
    for(auto& d:s.detail){d.broadContrast=clamp(d.broadContrast,-1,1,0);d.fineTexture=clamp(d.fineTexture,-1,1,0);}
    for(auto* curve:{&s.toneCurve,&s.toneIntent,&s.colorCurve,&s.sdrCurve,&s.hdrCurve})CleanCurve(*curve);
}
float EvaluateLookCurve(const LookCurve& c,float x){return Sample(c,x).y;}
float EvaluateToneIntent(const LookCurve& c,float x) {
    return c.empty()?0.f:(Sample(c,x).y-.5f)*(2*ToneIntentStops);
}
void PrepareToneIntentGains(const LookCurve& c,float* gains,std::size_t count) {
    if(count==0)return;
    if(c.empty() || std::all_of(c.begin(),c.end(),[](const LookPoint& p){return p.y==.5f;})) {
        std::fill_n(gains,count,1.f);
        return;
    }
    const float last=float(std::max<std::size_t>(count-1,1));
    // Fit nondecreasing scene EVs within each edited range. Removing a small
    // positive slope first reserves some separation even for conflicting
    // requests. Untouched tones are fixed boundaries of the fit.
    constexpr float minimumSlope=.08f;
    const float step=(1.f-minimumSlope)*(LookMaxEv-LookMinEv)/last;
    double previous=-std::numeric_limits<double>::infinity();
    bool needsFit=false;
    for(std::size_t i=0;i<count;++i) {
        gains[i]=EvaluateToneIntent(c,float(i)/last);
        const double level=double(i)*step+gains[i];
        needsFit|=level<previous;
        previous=level;
    }
    if(!needsFit) {
        for(std::size_t i=0;i<count;++i)gains[i]=std::exp2(gains[i]);
        return;
    }
    struct Block { std::size_t first,count; double mean; };
    std::vector<Block> blocks;
    for(std::size_t i=0;i<count;) {
        if(gains[i]==0.f) {gains[i++]=1.f;continue;}
        const auto begin=i;
        while(i<count && gains[i]!=0.f)++i;
        const float lo=begin?float(begin-1)*step:-std::numeric_limits<float>::infinity();
        const float hi=i<count?float(i)*step:std::numeric_limits<float>::infinity();
        blocks.clear();
        for(auto j=begin;j<i;++j) {
            Block current{j,1,double(j)*step+gains[j]};
            while(!blocks.empty() && blocks.back().mean>current.mean) {
                const auto left=blocks.back();blocks.pop_back();
                current.mean=(left.mean*left.count+current.mean*current.count)/(left.count+current.count);
                current.first=left.first;current.count+=left.count;
            }
            blocks.push_back(current);
        }
        for(const auto& block:blocks) {
            const double level=std::clamp(block.mean,double(lo),double(hi));
            for(auto j=block.first;j<block.first+block.count;++j)
                gains[j]=std::exp2(float(level-double(j)*step));
        }
    }
}
LookCurve NeutralToneIntent(float darkX,float brightX) {
    LookCurve anchors;
    for(unsigned i=0;i<=4;++i)anchors.push_back({darkX+(brightX-darkX)*(float(i)/4),.5f,0});
    return anchors;
}
std::size_t InsertLookPoint(LookCurve& c,float x) {
    if(c.empty())c={{0,0,1},{1,1,1}};
    x=Unit(x);
    auto it=std::lower_bound(c.begin(),c.end(),x,[](const auto& p,float v){return p.x<v;});
    if(it!=c.end()&&std::abs(it->x-x)<.0001f)return std::size_t(it-c.begin());
    if(it!=c.begin()&&std::abs((it-1)->x-x)<.0001f)return std::size_t(it-c.begin()-1);
    const auto index=std::size_t(it-c.begin());
    const auto split=Sample(c,x);
    // The original Hermite segment is exactly two Hermite segments at the split.
    std::vector<float> slopes(c.size());
    for(std::size_t i=0;i<c.size();++i)slopes[i]=Tangent(c,i);
    for(std::size_t i=0;i<c.size();++i)c[i].slope=slopes[i];
    c.insert(c.begin()+index,{x,split.y,split.slope});
    return index;
}
void MoveLookPoint(LookCurve& c,std::size_t i,float x,float y) {
    if(i>=c.size()||!std::isfinite(x)||!std::isfinite(y))return;
    const float lo=i?std::nextafter(c[i-1].x,1.f):0.f;
    const float hi=i+1<c.size()?std::nextafter(c[i+1].x,0.f):1.f;
    if(lo>hi)return;
    c[i].x=std::clamp(x,lo,hi);c[i].y=Unit(y);
    const auto first=i?i-1:0,last=std::min(c.size()-1,i+1);
    for(auto j=first;j<=last;++j)c[j].slope=std::numeric_limits<float>::quiet_NaN();
}
void MoveToneIntentPoint(LookCurve& c,std::size_t i,float x,float y) {
    if(i>=c.size()||!std::isfinite(x)||!std::isfinite(y))return;
    // Preserve both neighboring tangents so dragging cannot reshape a span
    // on the far side of either neighbor, including one inserted on a slope.
    const float left=i?Tangent(c,i-1):0.f;
    const float right=i+1<c.size()?Tangent(c,i+1):0.f;
    MoveLookPoint(c,i,x,y);
    c[i].slope=0.f;
    if(i)c[i-1].slope=left;
    if(i+1<c.size())c[i+1].slope=right;
}
}
