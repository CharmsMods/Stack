#include "Raw/Bracketing/HdrColorFusion.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void Check(bool ok,const char* message) {if(!ok)throw std::runtime_error(message);}
void CheckCompletion(unsigned phase,unsigned reference,double gauge,bool donor,bool boundary) {
    using namespace Raw::Bracketing;
    BracketingRecipe recipe;recipe.groups.resize(2);
    ColorObservations samples;std::array<Pixel,4> pixels{};
    const double measured[4]={.5,1.,1.,.8};
    for(unsigned s=0;s<4;++s) {
        const unsigned c=(s+phase)%4;const bool missing=c==1||c==2;
        samples[s].resize(2);auto& ref=samples[s][reference];
        ref.finite=true;ref.exposure=1;ref.fallback=gauge*measured[c];
        ref.value=gauge*(missing?(boundary?1.3:1.25):measured[c]);
        ref.fallbackClipped=ref.clipped=missing;
        ref.clippedReference=missing?(boundary?ClippedReference::EstimatedColor:
            ClippedReference::NeutralCompletion):ClippedReference::None;
        if(!missing) {
            auto& p=pixels[s];p.valid=true;p.value=ref.value;p.support=2;
            p.measurementVariance=gauge*gauge*.001;p.actual[reference]=1;
        }
        if(donor) {
            auto& alt=samples[s][1-reference];alt.finite=true;alt.localRejected=true;
            alt.exposure=.25;alt.fallback=gauge*(missing?1.4:measured[c]);
        }
    }
    const auto before=pixels;
    Check(RecoverClippedBayerFallback(samples,recipe,pixels),"Missing clipped color was not handled");
    for(unsigned s=0;s<4;++s) {
        const unsigned c=(s+phase)%4;const bool missing=c==1||c==2;
        const auto& p=pixels[s];
        if(!missing) {
            Check(p.valid&&p.value==before[s].value&&p.support==before[s].support&&
                p.measurementVariance==before[s].measurementVariance&&p.actual==before[s].actual,
                "Highlight completion changed measured color or its evidence");
        } else {
            const double expected=boundary?1.3:donor?1.4:1.25;
            Check(std::abs(p.value/gauge-expected)<1e-12,"Incorrect highlight completion priority");
            Check(!p.valid&&p.support==0&&p.fallback&&p.fallbackReason==MeasurementFallbackReason::HighlightFallback,
                "Estimated highlight acquired measurement support");
            Check(p.clipped==(!boundary&&!donor),"Unresolved color lost its clipping marker");
            Check(p.actual[donor&&!boundary?1-reference:reference]==1,"Incorrect completion provenance");
            Check(p.value>=samples[s][reference].fallback,"Completion contradicted saturation bound");
        }
    }
}
void CheckDonorContinuity() {
    using namespace Raw::Bracketing;
    double previous=0;
    for(int step=0;step<=240;++step) {
        BracketingRecipe recipe;recipe.groups.resize(2);
        ColorObservations samples;std::array<Pixel,4> pixels{};
        for(unsigned site=0;site<4;++site) {
            samples[site].resize(2);
            auto& ref=samples[site][0];auto& donor=samples[site][1];
            ref.finite=true;ref.exposure=1;ref.fallback=site<2?.5:1.;
            ref.value=site<2?.5:1.25;
            donor.finite=true;donor.exposure=.25;donor.fallback=site<2?.5:1.5;
            if(site<2) {pixels[site].valid=true;pixels[site].value=.5;pixels[site].support=1;}
            else {ref.fallbackClipped=ref.clipped=true;ref.clippedReference=ClippedReference::NeutralCompletion;}
        }
        // Cross the old hard donor color gate with two disagreeing anchors.
        samples[0][1].fallback+=step*.001;
        Check(RecoverClippedBayerFallback(samples,recipe,pixels),"Donor fade failed");
        Check(pixels[0].value==.5 && pixels[1].value==.5,"Donor fade changed measured channels");
        Check(!pixels[2].valid && pixels[2].support==0 && pixels[2].value>=1.,"Donor fade fabricated support or violated a bound");
        Check(std::abs(pixels[2].actual[0]+pixels[2].actual[1]-1.)<1e-12,"Blended provenance is not normalized");
        if(step)Check(std::abs(previous-pixels[2].value)<.01,"Donor acceptance produced a hard color edge");
        previous=pixels[2].value;
    }
}

void CheckBracketSaturation() {
    using namespace Raw::Bracketing;
    BracketingRecipe recipe;recipe.groups.resize(2);
    ColorObservations samples;std::array<Pixel,4> pixels{};
    for(unsigned s=0;s<4;++s) {
        samples[s].resize(2);
        auto& owner=samples[s][1];
        owner.finite=true;owner.exposure=1;owner.fallback=1;owner.value=1.4+.1*s;
        if(s==0) {
            pixels[s].value=.8;pixels[s].valid=true;pixels[s].support=2;pixels[s].actual[0]=1;
        } else {
            owner.clipped=owner.fallbackClipped=true;
            owner.clippedReference=ClippedReference::BracketCompletion;
        }
        auto& alternate=samples[s][0];alternate.finite=true;alternate.exposure=.25;
        alternate.fallback=s==0?.8:3.;alternate.localRejected=true;
    }
    Check(RecoverClippedBayerFallback(samples,recipe,pixels),"Bracket saturation was not applied");
    Check(pixels[0].value==.8&&pixels[0].support==2&&pixels[0].actual[0]==1,"A measured anchor was displaced");
    for(unsigned s=1;s<4;++s) {
        const auto& p=pixels[s];
        Check(p.value==samples[s][1].value&&p.actual[1]==1,"A rejected donor repainted a completed highlight");
        Check(p.clipped&&!p.valid&&p.fallback&&p.support==0,"Inferred bracket colour acquired measurement support");
    }
}

void CheckUnobservedCore() {
    using namespace Raw::Bracketing;
    BracketingRecipe recipe;recipe.groups.resize(2);
    ColorObservations samples;
    for(unsigned s=0;s<4;++s) {
        samples[s].resize(2);
        auto& ref=samples[s][0];
        ref.finite=ref.clipped=ref.fallbackClipped=true;
        ref.exposure=1;ref.fallback=1;ref.value=1.4+.1*s;
        ref.clippedReference=ClippedReference::EstimatedColor;
        auto& alternate=samples[s][1];
        alternate.finite=true;alternate.exposure=.25;alternate.fallback=3.;
    }
    for(unsigned scenario=0;scenario<4;++scenario) {
        samples[0][1].localRejected=scenario==0||scenario==3;
        samples[0][1].fallbackClipped=scenario==1;
        if(scenario==3)for(auto& site:samples)site[0].clippedReference=ClippedReference::LowerBound;
        std::array<Pixel,4> pixels{};
        for(auto& p:pixels)p.localRejected=true;
        Check(RecoverClippedBayerFallback(samples,recipe,pixels),"Unobserved core was not handled");
        const unsigned owner=scenario==2?1:0;
        for(unsigned s=0;s<4;++s) {
            const auto& p=pixels[s];
            const double expected=owner?3.:scenario==3?samples[s][0].fallback:samples[s][0].value;
            Check(p.value==expected&&p.actual[owner]==1,
                "Unanchored colour came from an unverified location or an incomplete donor");
            Check(!p.valid&&!p.clipped&&p.support==0&&p.fallback&&p.localRejected,
                "Unobserved colour was reported as measured or proven saturated");
        }
    }
}

}
int main() {
    try {
        for(unsigned phase=0;phase<4;++phase)for(unsigned reference=0;reference<2;++reference)
            for(double gauge:{.125,1.,8.})for(bool donor:{false,true})for(bool boundary:{false,true})
                CheckCompletion(phase,reference,gauge,donor,boundary);
        CheckDonorContinuity();CheckBracketSaturation();CheckUnobservedCore();
        std::cout<<"96 highlight cases, donor continuity, bracket saturation and unobserved core checks passed.\n";
        return 0;
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
