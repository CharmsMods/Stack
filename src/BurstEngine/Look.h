#pragma once
#include "Raw/RawImageData.h"
#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <vector>

namespace Stack::BurstEngine {
enum class LookKind { Natural, ProtectHighlights };
enum class LookTarget { Sdr, Hdr };
enum class LookRange { All, Shadows, Midtones, Highlights };
struct LookPoint { float x=0, y=0, slope=std::numeric_limits<float>::quiet_NaN(); };
using LookCurve = std::vector<LookPoint>;
struct LookDetail { float broadContrast=0, fineTexture=0; }; // -1 to +1
struct LookSettings {
    LookKind kind=LookKind::Natural;
    bool sceneTone=true,autoBlack=true,smartShadowLift=true;
    float blackPoint=-12, whitePoint=5; // input stops relative to middle gray
    float shadowLift=0, shadowRange=.5f; // stops, reach 0..1
    float highlightCompression=.5f, highlightRollOff=.5f;
    float highlightRegionSize=.5f, whiteCoreSize=0, haloReduction=.5f; // 0..1
    std::array<LookDetail,4> detail{}; // LookRange order, adjustments accumulate
    // Shared and finish curves use normalized brightness coordinates [0,1].
    // Empty means identity. Color uses the same normalized scene axis, y = retention.
    LookCurve toneCurve, sdrCurve, hdrCurve, colorCurve;
    LookCurve toneIntent;
};
LookSettings DefaultLook(LookKind);
void NormalizeLook(LookSettings&);
float EvaluateLookCurve(const LookCurve&,float x);
std::size_t InsertLookPoint(LookCurve&,float x);
void MoveLookPoint(LookCurve&,std::size_t index,float x,float y);
inline constexpr float ToneIntentStops=3.f;
float EvaluateToneIntent(const LookCurve&,float sceneX);
void PrepareToneIntentGains(const LookCurve&,float* gains,std::size_t count);
LookCurve NeutralToneIntent(float darkX,float brightX);
void MoveToneIntentPoint(LookCurve&,std::size_t index,float x,float normalizedLift);
inline constexpr float LookMinEv=-12.f, LookMaxEv=12.f;
float LookSceneX(float linearLuma);

// Shaded surfaces and broad lights are measured in scene stops from middle gray.
// The optional evidence grid identifies dark areas with weak spatial support.
struct LookToneKey {
    float shadeEv=-3, lightEv=1, exposure=0, shadeLift=0;
    unsigned width=0,height=0;
    float scaleX=0,scaleY=0;
    std::vector<float> weakSignal, shadowGuide;
    float Gain(float ev,LookKind) const;
    float ShadowGuide(unsigned x,unsigned y,float luminance) const;
    float RetainedLight(unsigned x,unsigned y,float luminance,float confidence) const;
};

// Upright linear Rec.2020 image and measured evidence, prepared once from a merge.
struct LookScene {
    Raw::RawMetadata metadata;
    unsigned width=0,height=0;
    std::vector<std::array<float,3>> rgb;
    struct Evidence { float confidence=1, halo=0, featheredHalo=0; };
    std::vector<Evidence> evidence;
    std::vector<float> nearLuma,broadLuma;
    float peak=1;
    float darkEv=-9, lowerToneEv=-3, brightEv=4.5f;
    LookToneKey toneKey;
    struct HighlightRegion { float extent=0, core=0, support=0; };
    unsigned regionWidth=0,regionHeight=0;
    std::vector<HighlightRegion> highlightRegions;
};
void MeasureLookToneKey(LookScene&);
void PrepareLookHighlightRegions(LookScene&,const std::function<bool()>& shouldCancel={});
LookSettings SceneDefaultLook(LookKind,const LookScene&);
struct LookSample {
    std::array<float,3> rgb{}; // linear Rec.709, diffuse white = 1, extended for HDR
    float sceneX=0, renderedY=0; // normalized coordinates for hover
};
// Prepare curve tables once per settings/target revision, then reuse on the preview or all export rows.
class LookRenderer {
public:
    LookRenderer(const LookScene&,const LookSettings&,LookTarget);
    LookSample Pixel(unsigned x,unsigned y) const;
private:
    const LookScene& scene_;
    LookSettings settings_;
    LookTarget target_;
    float regionScaleX_,regionScaleY_;
    static constexpr unsigned Samples=4097;
    std::array<float,Samples> response_,finish_,retention_,broad_,fine_,intentGain_;
    bool preserveShadowContrast_=false;
    float shadowEndEv_=0,shadowSpan_=1,shadowLiftAtShade_=0;
    std::array<float,Samples> unlifted_;
    float Response(const LookSettings&,float sceneX,float excessEv=0) const;
    LookScene::HighlightRegion Region(unsigned x,unsigned y) const;
};
}
