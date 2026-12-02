#include "Look.h"
#include "Hdr/Color.h"
#include <algorithm>
#include <cmath>

namespace Stack::BurstEngine {
namespace {
using Rgb=std::array<float,3>;
constexpr float Grey=.18f;
float Clamp01(float v){return std::clamp(v,0.f,1.f);}
float Smooth(float lo,float hi,float x) {
    const float t=Clamp01((x-lo)/(hi-lo));
    return t*t*(3.f-2.f*t);
}
float Luma(const Rgb& v){return .2627f*v[0]+.6780f*v[1]+.0593f*v[2];}
bool ProtectsHighlights(const LookSettings& s) {
    return s.kind==LookKind::ProtectHighlights && s.whitePoint>=LookMaxEv-.001f;
}
// Limit how much of the brightness separation between two surfaces the lift
// can spend. The taper meets the unaffected midtones with a continuous slope.
float ShadowLiftStops(float requested,float distance) {
    if(requested==0 || distance<=0)return 0;
    const float reach=distance<1.f?.5f*distance*distance:distance-.5f;
    return requested*std::tanh(.65f*reach/std::abs(requested));
}
template<std::size_t N>
float Lookup(const std::array<float,N>& table,float x) {
    const float index=Clamp01(x)*float(N-1);
    const auto i=std::min(std::size_t(index),N-2);
    return table[i]+(table[i+1]-table[i])*(index-float(i));
}
}
float LookRenderer::Response(const LookSettings& s,float sceneX,float excessEv) const {
    const float x=EvaluateLookCurve(s.toneCurve,sceneX);
    const float ev=LookMinEv+x*(LookMaxEv-LookMinEv)+excessEv;
    const float head=target_==LookTarget::Hdr?Hdr::MasterHeadroom:1.f;
    const float black=s.autoBlack?0.f:Grey*std::exp2(s.blackPoint);
    float white=Grey*std::exp2(s.whitePoint);
    const bool protect=ProtectsHighlights(s);
    if(protect)white=std::max(1.1f*scene_.peak,1.5f);
    const float autoGain=s.sceneTone?scene_.toneKey.Gain(ev,s.kind):1.f;
    float y;
    if(s.smartShadowLift) {
        y=std::max(0.f,Grey*std::exp2(ev)-black)*autoGain;
        if(s.shadowLift!=0) {
            const float distance=shadowEndEv_-(ev+std::log2(autoGain));
            const float extra=ShadowLiftStops(s.shadowLift-shadowLiftAtShade_,distance-shadowSpan_);
            y*=std::exp2(shadowLiftAtShade_*Smooth(0,shadowSpan_,distance)+extra);
        }
    } else {
        const float reach=-3.5f+4*s.shadowRange;
        const float lift=s.shadowLift*Smooth(s.blackPoint,s.blackPoint+.8f,ev)*(1-Smooth(-5.f,reach,ev));
        y=std::max(0.f,Grey*std::exp2(ev+lift)-black)*autoGain;
    }
    const float whiteRange=std::max(1.e-6f,white-black),pivot=std::min(.18f,.35f*whiteRange);
    float mapped=y;
    if(y>pivot) {
        const float width=std::max(1.e-6f,whiteRange-pivot);
        const float shoulder=(.25f+2.2f*(1-s.highlightCompression))*(.55f+1.5f*s.highlightRollOff);
        const float u=(y-pivot)/(head-pivot),end=width/(head-pivot);
        const float curve=u/(1+shoulder*u),curveEnd=end/(1+shoulder*end);
        // Log distance preserves useful separation even for an extreme lamp
        // several stops above the graph's usual editing range.
        if(protect) {
            const float distance=std::log1p(u);
            const float rollOff=(.55f+.9f*s.highlightCompression)*(.7f+.6f*s.highlightRollOff);
            mapped=pivot+(head-pivot)*distance/(distance+rollOff);
        } else {
            mapped=pivot+(head-pivot)*curve/curveEnd;
        }
    }
    const float normalized=Clamp01(mapped/head)*(protect?.995f:1.f);
    return normalized;
}
float LookSceneX(float luma) {
    return Clamp01((std::log2(std::max(luma,1.e-12f)/Grey)-LookMinEv)/(LookMaxEv-LookMinEv));
}
LookSettings SceneDefaultLook(LookKind kind,const LookScene& scene) {
    auto s=DefaultLook(kind);
    s.shadowRange=Clamp01((scene.lowerToneEv+2.f+3.5f)/4.f);
    if(kind==LookKind::Natural) {
        s.blackPoint=std::clamp(scene.darkEv-2.f,LookMinEv,-5.f);
        s.whitePoint=std::clamp(scene.brightEv+.5f,2.f,10.f);
    }
    return s;
}
LookRenderer::LookRenderer(const LookScene& scene,const LookSettings& settings,LookTarget target)
    :scene_(scene),settings_(settings),target_(target),
     regionScaleX_(scene.width?float(scene.regionWidth)/scene.width:0),
     regionScaleY_(scene.height?float(scene.regionHeight)/scene.height:0) {
    NormalizeLook(settings_);
    if(settings_.smartShadowLift && settings_.shadowLift!=0) {
        const auto meteredEv=[&](float ev) {
            return settings_.sceneTone?ev+std::log2(scene.toneKey.Gain(ev,settings_.kind)):ev;
        };
        shadowEndEv_=meteredEv(-1.35f+3.f*settings_.shadowRange);
        // Move the measured shade as a group. Give the transition to the
        // midtones enough room to stay ordered, even at maximum slider travel.
        shadowSpan_=std::max(1.5f,shadowEndEv_-meteredEv(scene.toneKey.shadeEv-1.f));
        const float room=.62f*shadowSpan_;
        shadowLiftAtShade_=room*std::tanh(settings_.shadowLift/room);
    }
    PrepareToneIntentGains(settings_.toneIntent,intentGain_.data(),Samples);
    auto unlifted=settings_;
    unlifted.shadowLift=0;
    unlifted.sceneTone=false;
    preserveShadowContrast_=settings_.smartShadowLift &&
        (settings_.shadowLift>0 || (settings_.sceneTone && scene.toneKey.exposure+scene.toneKey.shadeLift>0));
    for(unsigned i=0;i<Samples;++i) {
        const float x=float(i)/float(Samples-1),ev=LookMinEv+x*(LookMaxEv-LookMinEv);
        response_[i]=Response(settings_,x);
        if(preserveShadowContrast_)
            unlifted_[i]=Response(unlifted,x);
        finish_[i]=EvaluateLookCurve(target==LookTarget::Hdr?settings_.hdrCurve:settings_.sdrCurve,x);
        retention_[i]=settings_.colorCurve.empty()?1.f:EvaluateLookCurve(settings_.colorCurve,x);
        // Diffuse cloud faces and pale paint already fall in Highlights about
        // a stop above scene middle gray. Reserve a soft overlap with midtones.
        const float shadows=1-Smooth(-3.f,-.8f,ev),highlights=Smooth(-.65f,1.5f,ev);
        const std::array<float,4> weights{1,shadows,1-shadows-highlights,highlights};
        for(unsigned r=0;r<4;++r) {
            if(!r){broad_[i]=0;fine_[i]=0;}
            broad_[i]+=weights[r]*settings_.detail[r].broadContrast;
            fine_[i]+=weights[r]*settings_.detail[r].fineTexture;
        }
    }
}
LookScene::HighlightRegion LookRenderer::Region(unsigned x,unsigned y) const {
    if(scene_.highlightRegions.empty())return {};
    const unsigned w=scene_.regionWidth,h=scene_.regionHeight;
    const float px=std::clamp((float(x)+.5f)*regionScaleX_-.5f,0.f,float(w-1));
    const float py=std::clamp((float(y)+.5f)*regionScaleY_-.5f,0.f,float(h-1));
    const unsigned ix=unsigned(px),iy=unsigned(py),jx=std::min(ix+1,w-1),jy=std::min(iy+1,h-1);
    const auto& a=scene_.highlightRegions[iy*w+ix];
    const auto& b=scene_.highlightRegions[iy*w+jx];
    const auto& c=scene_.highlightRegions[jy*w+ix];
    const auto& d=scene_.highlightRegions[jy*w+jx];
    const float tx=px-ix,ty=py-iy;
    const auto interpolate=[&](float av,float bv,float cv,float dv) {
        return (av+tx*(bv-av))*(1-ty)+(cv+tx*(dv-cv))*ty;
    };
    return {interpolate(a.extent,b.extent,c.extent,d.extent),
            interpolate(a.core,b.core,c.core,d.core),
            interpolate(a.support,b.support,c.support,d.support)};
}
LookSample LookRenderer::Pixel(unsigned x,unsigned y) const {
    const auto i=std::size_t(y)*scene_.width+x;
    const auto& rgb=scene_.rgb[i];
    const float luminance=std::max(0.f,Luma(rgb));
    const float sceneX=LookSceneX(luminance);
    const auto evidence=scene_.evidence[i];
    const float nearY=scene_.nearLuma[i],broadY=scene_.broadLuma[i];
    const float broad=Lookup(broad_,sceneX),fine=Lookup(fine_,sceneX);
    // Bands carry signed deviations around the smooth regional luminance. A noisy
    // area keeps its base lift even when low confidence suppresses its fine gain.
    float fineWeight=fine>=0?fine*evidence.confidence:
        std::max(-1.f,fine*(1.65f-.85f*evidence.confidence));
    const float ev=LookMinEv+sceneX*(LookMaxEv-LookMinEv);
    const float shadow=1-Smooth(-5.f,-3.5f+4*settings_.shadowRange,ev);
    const float uncertain=settings_.smartShadowLift?.65f*(1-Smooth(.10f,.55f,evidence.confidence)):1-evidence.confidence;
    fineWeight=std::max(-1.f,fineWeight-std::min(1.f,std::max(0.f,settings_.shadowLift))*shadow*uncertain);
    // Limit band excursions near high-contrast boundaries. A lamp next to a
    // dark surface must not project its mean brightness onto that surface.
    const float bound=.5f*(luminance+1.e-5f);
    const float shape=std::clamp(nearY-broadY,-bound,bound);
    const float texture=std::clamp(luminance-nearY,-bound,bound);
    const float broadGain=std::clamp(broad,-1.f,1.f);
    float adjusted=luminance+(broadGain>0?2.4f*broadGain:broadGain)*shape+fineWeight*texture;
    if(settings_.autoBlack)
        adjusted*=scene_.toneKey.RetainedLight(x,y,luminance,evidence.confidence);
    const float halo=settings_.haloReduction;
    const float residual=std::min(1.f,halo*2)*evidence.halo*.7f+
        std::max(0.f,2*halo-1)*(.3f*evidence.halo+.2f*evidence.featheredHalo);
    adjusted*=1-std::clamp(residual,0.f,.95f);
    const auto region=Region(x,y);
    const float match=1-Smooth(.08f,.84f,std::abs(region.extent-settings_.highlightRegionSize));
    const float bright=Smooth(.15f,.9f,luminance);
    const float influence=bright*region.support*match;
    adjusted*=std::exp2(-influence*settings_.highlightCompression*(.12f+.48f*evidence.confidence));
    if(!settings_.toneIntent.empty())adjusted*=Lookup(intentGain_,sceneX);
    const float adjustedX=LookSceneX(adjusted);
    float tone=Lookup(response_,adjustedX);
    constexpr float graphFloor=Grey/4096.f;
    constexpr float graphCeiling=Grey*4096.f;
    if(settings_.autoBlack && adjusted<graphFloor && settings_.toneCurve.empty())
        tone=adjusted>0?Response(settings_,0,std::log2(adjusted/graphFloor)):0;
    else if(adjusted>graphCeiling && settings_.toneCurve.empty())
        tone=Response(settings_,1,std::log2(adjusted/graphCeiling));
    if(preserveShadowContrast_ && adjusted>=graphFloor && evidence.confidence>.20f) {
        const float original=Lookup(unlifted_,adjustedX);
        if(tone>original && original>0 && tone<1) {
            // Recover the measured separation that the lift spent within a surface.
            // Reject a neighborhood that crosses a strong brightness boundary.
            const auto sameSurface=[&](float guide) {
                const float delta=guide-luminance;
                return delta*(1-Smooth(.18f,.65f,std::abs(delta)/std::max({guide,luminance,1.e-9f})));
            };
            const float regionalY=scene_.toneKey.ShadowGuide(x,y,luminance);
            const float base=luminance+.75f*sameSurface(regionalY)+.20f*sameSurface(broadY)+.05f*sameSurface(nearY);
            const float baseX=LookSceneX(adjusted*base/std::max(luminance,1.e-9f));
            const float before=Lookup(unlifted_,baseX),after=Lookup(response_,baseX);
            if(before>0) {
                const float wanted=after*(original/before-1);
                const float missing=wanted-(tone-after);
                if(wanted*missing>0)
                    tone=Clamp01(tone+std::clamp(missing,-.28f*tone,.28f*tone)*Smooth(.20f,.68f,evidence.confidence));
            }
        }
    }
    // Moving the core control outward advances from the deepest parts of the
    // connected bright region. It never changes which component is selected.
    const float size=settings_.whiteCoreSize;
    if(size>0) {
        const float interior=Smooth(.90f-size,1.10f-size,region.core);
        tone+=(1-tone)*influence*interior*Smooth(0,.16f,size);
    }
    const float height=Lookup(finish_,tone);
    const float head=target_==LookTarget::Hdr?Hdr::MasterHeadroom:1.f;
    const float outputY=height*head;
    auto out=target_==LookTarget::Hdr?rgb:Hdr::To709(rgb);
    const float gain=luminance>1.e-10f?outputY/luminance:0.f;
    const bool protect=ProtectsHighlights(settings_);
    // Reserve enough space for rounding to an 8-bit SDR code. Deliberate
    // white in a finishing curve or a core still reaches the actual endpoint.
    const float ceiling=protect?head*(.995f+.005f*Smooth(.95f,1.f,height)):head;
    float limit=std::numeric_limits<float>::infinity();
    for(auto& v:out) {
        v=v*gain-outputY;
        if(v>0)limit=std::min(limit,(ceiling-outputY)/v);
        if(v<0)limit=std::min(limit,-outputY/v);
    }
    const float requested=Lookup(retention_,sceneX);
    float chroma=std::min(requested,limit);
    if(protect && limit>0 && requested>.85f*limit) {
        // A single scale about luminance preserves hue and brightness. At
        // the knee the slope is one; more source chroma still differentiates
        // saturated edges instead of pinning a channel to the gamut boundary.
        const float knee=.85f*limit,span=limit-knee,excess=requested-knee;
        chroma=knee+span*(excess/(span+excess));
    }
    for(auto& v:out)v=outputY+chroma*v;
    if(target_==LookTarget::Hdr)out=Hdr::To709(out);
    return {out,sceneX,height};
}
}
