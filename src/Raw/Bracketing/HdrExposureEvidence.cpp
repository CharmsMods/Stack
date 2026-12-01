#include "HdrColorFusion.h"
#include <algorithm>
#include <cmath>

namespace Raw::Bracketing {
namespace {
double Ramp(double low,double high,double value) {
    const double t=std::clamp((value-low)/(high-low),0.,1.);
    return t*t*(3.-2.*t);
}

// A distributed sample of the camera-linear green overview describes how
// much of this capture sits near its measured noise floor. Never compare
// display luminance or rank short captures by their own noisy pixel value.
double NoiseLimitedFraction(const PreparedSource& source) {
    if(!source.original)return -1;
    const auto& preview=*source.original;
    if(!preview.width||!preview.height||
       preview.rgb.size()/3!=std::size_t(preview.width)*preview.height)return -1;
    const auto& a=source.noise.sites[std::size_t(Mfd::CfaSite::Green0)];
    const auto& b=source.noise.sites[std::size_t(Mfd::CfaSite::Green1)];
    const double shot=.5*(a.shotScale+b.shotScale);
    const double offset=.5*(a.offsetVariance+b.offsetVariance+
        (a.quantizationIncluded?0.:a.quantizationVariance)+(b.quantizationIncluded?0.:b.quantizationVariance));
    const unsigned columns=std::min(32u,preview.width),rows=std::min(32u,preview.height);
    double limited=0;unsigned valid=0;
    for(unsigned j=0;j<rows;++j)for(unsigned i=0;i<columns;++i) {
        const auto y=(std::uint64_t(2*j+1)*preview.height)/(2*rows);
        const auto x=(std::uint64_t(2*i+1)*preview.width)/(2*columns);
        const double green=preview.rgb[3*(y*preview.width+x)+1];
        if(!std::isfinite(green))continue;
        const double light=std::max(0.,green);
        const double variance=shot*light+offset;
        if(!(variance>0)||!std::isfinite(variance))continue;
        limited+=1.-Ramp(16.,144.,light*light/variance);
        ++valid;
    }
    return valid?limited/valid:-1.;
}
}

HdrExposureSet MeasureHdrExposureSet(const PreparedDataset& data,std::size_t groups) {
    HdrExposureSet result;
    result.groups.resize(groups);
    if(groups<2||groups>64)return result;
    std::array<bool,64> unknown{};
    for(const auto& source:data.sources)if(source.enabled&&source.group<groups) {
        if(!source.exposureCalibrated||!(source.scale>0)||!std::isfinite(source.scale)) {
            unknown[source.group]=true;continue;
        }
        const double exposure=1./source.scale;
        auto& range=result.groups[source.group];
        if(!range.minimum||exposure<range.minimum)range.minimum=exposure;
        range.maximum=std::max(range.maximum,exposure);
    }
    for(std::size_t g=0;g<groups;++g) {
        if(unknown[g])result.groups[g]={};
        if(result.groups[g].minimum>0)result.byMinimum.push_back(g);
    }
    result.byMaximum=result.byMinimum;
    std::sort(result.byMinimum.begin(),result.byMinimum.end(),[&](auto a,auto b) {
        return result.groups[a].minimum>result.groups[b].minimum;
    });
    std::sort(result.byMaximum.begin(),result.byMaximum.end(),[&](auto a,auto b) {
        return result.groups[a].maximum>result.groups[b].maximum;
    });
    if(result.byMinimum.empty())return result;
    // One full stop of separation is needed across the entire groups. This
    // keeps equal exposure bursts and overlapping, user-defined groups intact.
    result.hasSeparatedExposures=result.groups[result.byMinimum.front()].minimum>=
        2.*result.groups[result.byMaximum.back()].maximum;
    if(!result.hasSeparatedExposures)return result;
    unsigned count=0;
    for(const auto& source:data.sources)if(source.enabled) {
        const double fraction=NoiseLimitedFraction(source);
        if(fraction>=0){result.noiseLimitedFraction+=fraction;++count;}
    }
    if(count)result.noiseLimitedFraction/=count;
    return result;
}

void ApplyHdrExposureEvidence(const std::vector<Observation>* samples,unsigned sites,const HdrExposureSet& exposures,
    const std::array<double,64>& headroom,const std::array<double,64>& precision,
    std::array<double,64>& weights) {
    // Descending exposure order makes each brighter group enter the comparison
    // once. No per-pixel allocation or pairwise loop over captures.
    const auto groups=exposures.groups.size();
    double total=0;
    for(std::size_t g=0;g<groups;++g)total+=precision[g]*headroom[g];
    std::array<double,4> radiance{},variance{};
    double brighterPrecision=0;
    std::size_t next=0;
    for(const auto g:exposures.byMaximum) {
        if(!(precision[g]*headroom[g]>0))continue;
        const double minimumWitness=2.*exposures.groups[g].maximum;
        while(next<exposures.byMinimum.size()) {
            const auto w=exposures.byMinimum[next];
            if(exposures.groups[w].minimum<minimumWitness)break;
            ++next;
            // A darker group already rejected by cleaner measurements must
            // not become a witness against a still shorter exposure.
            const double amount=weights[w]*headroom[w]*Ramp(.5,.95,headroom[w]);
            if(!(amount>0))continue;
            brighterPrecision+=amount;
            for(unsigned s=0;s<sites;++s) {
                radiance[s]+=amount*samples[s][w].value;
                // Preserve correlated calibration/registration uncertainty in
                // this comparison; a group of agreeing images is not exact.
                variance[s]+=amount*samples[s][w].variance;
            }
        }
        if(!(brighterPrecision>precision[g]))continue;
        const double dominance=1.-Ramp(.25,1.,precision[g]/brighterPrecision);
        const double relativePool=std::max(0.,total-brighterPrecision)/brighterPrecision;
        // Weak short exposures can collectively add meaningful precision.
        // Only discard compatible shadow data when their combined precision
        // gain is small; residual disagreement is an independent reason.
        const double smallGain=1.-Ramp(.06,.24,relativePool);
        double energy=0,worstResidual=0;
        for(unsigned s=0;s<sites;++s) {
            const auto& donor=samples[s][g];
            const double pilot=radiance[s]/brighterPrecision;
            const double signal=std::max(0.,pilot);
            energy+=signal*signal;
            const double delta=donor.value-pilot;
            worstResidual=std::max(worstResidual,delta*delta/
                std::max(1e-12,donor.variance+variance[s]/brighterPrecision));
        }
        const double snrSquared=energy*precision[g]/sites;
        const double lowSnr=4.+2.*exposures.noiseLimitedFraction;
        const double highSnr=2.*lowSnr;
        const double weakShadow=smallGain*(1.-Ramp(lowSnr*lowSnr,highSnr*highSnr,snrSquared));
        // Two clean exposures can disagree through subject motion or blur in
        // the longer capture. Residual alone cannot assign that error to the
        // shorter capture. Leave high-SNR cases to the spatial evidence.
        const double inconsistent=Ramp(9.,36.,worstResidual)*
            (1.-Ramp(highSnr*highSnr,9.*highSnr*highSnr,snrSquared));
        weights[g]*=1.-dominance*std::max(weakShadow,inconsistent);
    }
}
}
