#include "OutputInternal.h"
#include "Raw/Bracketing/OutputSource.h"
#include "Raw/Demosaic/FloatDemosaic.h"
#include "Raw/RawColorTransform.h"
#include "Raw/RawProcessingMath.h"
#include <algorithm>
#include <cmath>
#include <ppl.h>

namespace Stack::BurstEngine::Output {
namespace {
using Rgb=std::array<float,3>;
struct SensorMaps {
    const std::vector<float> *variance=nullptr,*uncertainty=nullptr;
    const std::vector<std::uint8_t> *validity=nullptr,*rejection=nullptr;
    template<class T> static const std::vector<T>* Get(const std::shared_ptr<const std::vector<T>>& p,std::size_t n) {
        if(p&&p->size()!=n)throw std::runtime_error("Burst measurement dimensions do not match the master.");
        return p.get();
    }
    SensorMaps(const Raw::RawImageData& raw,std::size_t n) {
        const auto& maps=raw.multiFrameMeasurementSidecars;
        if(!maps)return;
        variance=Get(maps->variance,n);uncertainty=Get(maps->fusionUncertaintyVariance,n);
        validity=Get(maps->validity,n);rejection=Get(maps->localRejection,n);
    }
    float Confidence(std::size_t i,float signal) const {
        if(validity&&!(*validity)[i])return 0;
        const float signal2=signal*signal+1.e-12f;
        const float noise=variance?std::max(0.f,(*variance)[i]):signal2*.005f;
        const float risk=uncertainty?std::max(0.f,(*uncertainty)[i]):0;
        const float reliability=signal2/(signal2+16.f*noise+12.f*risk);
        return rejection&&(*rejection)[i]?reliability*.7f:reliability;
    }
};
std::size_t Upright(unsigned x,unsigned y,unsigned w,unsigned h,int orientation) {
    switch(orientation) {
    case 2:return std::size_t(y)*w+w-1-x;
    case 3:return std::size_t(h-1-y)*w+w-1-x;
    case 4:return std::size_t(h-1-y)*w+x;
    case 5:return std::size_t(x)*h+y;
    case 6:return std::size_t(x)*h+h-1-y;
    case 7:return std::size_t(w-1-x)*h+h-1-y;
    case 8:return std::size_t(w-1-x)*h+y;
    default:return std::size_t(y)*w+x;
    }
}
float SampleGrid(const std::vector<float>& grid,unsigned w,unsigned h,float x,float y) {
    x=std::clamp(x,0.f,float(w-1));y=std::clamp(y,0.f,float(h-1));
    const unsigned ix=unsigned(x),iy=unsigned(y),jx=std::min(ix+1,w-1),jy=std::min(iy+1,h-1);
    const float tx=x-ix,ty=y-iy;
    const auto row=[&](unsigned r){return (1-tx)*grid[std::size_t(r)*w+ix]+tx*grid[std::size_t(r)*w+jx];};
    return (1-ty)*row(iy)+ty*row(jy);
}
}
LookScene PrepareLookScene(const Raw::Bracketing::BracketingResult& result,unsigned maxDimension,const Request& request,
                           bool calibratedMosaic,const std::vector<float>* referenceGains) {
    using namespace Raw::Bracketing;
    if(result.status!=BracketingResult::Status::Completed||!result.raw||result.panorama)
        throw std::runtime_error("Look rendering requires a completed burst.");
    Internal::Progress(request,0,"Opening merged scene");
    const auto& raw=*result.raw;
    const auto& m=raw.metadata;
    if(m.rawWidth<2||m.rawHeight<2)throw std::runtime_error("Invalid Burst master dimensions.");
    const unsigned width=m.rawWidth,height=m.rawHeight;
    const auto n=std::size_t(width)*height;
    if(!raw.reconstructedCameraRgb&&referenceGains&&(referenceGains->size()!=n||calibratedMosaic))
        throw std::runtime_error("The Burst reference gain plane does not match the uncalibrated master.");
    if(!m.hasCameraMatrix&&!(m.isDng&&(m.hasDngColorMatrix1||m.hasDngColorMatrix2||m.hasDngForwardMatrix1||m.hasDngForwardMatrix2)))
        throw std::runtime_error("No camera color calibration is available for this master.");
    if(raw.reconstructedCameraRgb?raw.linearFloatBuffer.size()!=n*3:(!raw.normalizedMosaicBuffer||raw.normalizedMosaicBuffer->size()!=n))
        throw std::runtime_error("The saved Burst master is incomplete.");
    Raw::RawDevelopSettings dev;
    dev.whiteBalanceMode=Raw::WhiteBalanceMode::AsShot;dev.workingSpace=Raw::RawWorkingSpace::LinearRec2020D65;
    const Rgb wb=Raw::ResolveRawWhiteBalance(m,dev);
    auto matrix=Raw::BuildRawCameraToWorkingTransform(m,dev,true);
    const float exposure=std::exp2(request.exposureStops+(m.hasDngBaselineExposure?m.dngBaselineExposure:0.f));
    if(!std::isfinite(exposure))throw std::runtime_error("Invalid Burst exposure calibration.");
    const auto scale=maxDimension?std::min(1.,double(maxDimension)/std::max(width,height)):1.;
    const unsigned w=std::max(1u,unsigned(std::lround(width*scale))),h=std::max(1u,unsigned(std::lround(height*scale)));
    const bool wideCells=width/w>=2&&height/h>=2;
    const bool demosaic=!raw.reconstructedCameraRgb&&!wideCells;
    const auto scenePixels=std::uint64_t(w)*h;
    const bool needsCalibrationBuffer=!raw.reconstructedCameraRgb&&!calibratedMosaic&&!referenceGains;
    const auto budget=std::max(scenePixels*44u+(needsCalibrationBuffer?n*4ull:0ull),
                               (demosaic?44ull*n:0ull));
    if(request.memoryBudgetBytes&&budget>request.memoryBudgetBytes)
        throw std::runtime_error("The available memory budget is too small to develop this Burst master.");
    std::vector<float> calibrated;
    const auto* cfa=raw.normalizedMosaicBuffer.get();
    if(!raw.reconstructedCameraRgb&&!calibratedMosaic&&!referenceGains) {
        calibrated=BuildOutputMosaic(result,request.shouldCancel);
        cfa=&calibrated;
    }
    const auto* rgb=&raw.linearFloatBuffer;
    std::vector<float> reconstructed;
    if(demosaic) {
        if(cfa!=&calibrated)calibrated=*cfa;
        if(referenceGains)for(std::size_t i=0;i<n;++i) {
            const float gain=(*referenceGains)[i];
            if(!std::isfinite(gain)||gain<=0)throw std::runtime_error("Invalid reference calibration.");
            calibrated[i]*=gain;
        }
        std::string error;
        Internal::Progress(request,.05,"Developing full-resolution camera color");
        if(!Raw::Processing::ApplyWhiteBalanceToCfaMosaic(m,wb,calibrated,&error)||
           !Raw::Demosaic::Reconstruct(calibrated,width,height,m.cfaPattern,Raw::DemosaicMethod::DcbEnhanced,reconstructed,error,request.shouldCancel))
            throw std::runtime_error(error);
        std::vector<float>().swap(calibrated);rgb=&reconstructed;cfa=nullptr;
    } else {
        for(unsigned i=0;i<9;++i)matrix[i]*=wb[i%3];
    }
    for(float value:matrix)if(!std::isfinite(value))throw std::runtime_error("Invalid Burst color calibration.");
    std::array<int,4> channel{};
    const auto area=Raw::Processing::ResolveActiveArea(m);
    for(unsigned k=0;k<4;++k)channel[k]=std::clamp(Raw::Processing::CfaColorAt(m,area,k%2,k/2),0,2);
    const auto* halo=result.lookHaloFraction.get();
    if(halo&&halo->size()!=n)throw std::runtime_error("The Burst highlight evidence has invalid dimensions.");
    const auto boundedHalo=Internal::PreviewHaloEvidence(result.preview,request);
    const Raw::DepthMask* blackMask=nullptr;
    std::shared_ptr<const Raw::DepthMask::Bytes> blackPixels;
    if(raw.reconstructionDepth) for(const auto& mask:raw.reconstructionDepth->masks) {
        if(mask.id==ReviewBlackMaskId && mask.width>0 && mask.height>0) {
            blackMask=&mask;
            blackPixels=mask.Read();
            break;
        }
    }
    const auto& preview=result.preview;
    const float sensorWidth=preview.metadata.visibleWidth>0?float(preview.metadata.visibleWidth):float(width);
    const float sensorHeight=preview.metadata.visibleHeight>0?float(preview.metadata.visibleHeight):float(height);
    const SensorMaps maps(raw,n);
    LookScene scene;scene.metadata=m;
    const bool turned=m.orientation>=5&&m.orientation<=8;
    scene.width=turned?h:w;scene.height=turned?w:h;
    scene.rgb.resize(scenePixels);scene.evidence.resize(scenePixels);
    std::vector<float> peakByRow(h);
    // Read calibrated linear measurements in sensor order. A bounded preview
    // averages complete Bayer footprints; native export uses Enhanced DCB.
    for(unsigned rowStart=0;rowStart<h;rowStart+=32) {
        Internal::Progress(request,.12+.7*rowStart/h,"Preparing measured scene and detail");
        concurrency::parallel_for(rowStart,std::min(h,rowStart+32),[&](unsigned y) {
            const unsigned y0=unsigned(std::uint64_t(y)*height/h),y1=unsigned(std::uint64_t(y+1)*height/h);
            float rowPeak=0;
            for(unsigned x=0;x<w;++x) {
                const unsigned x0=unsigned(std::uint64_t(x)*width/w),x1=unsigned(std::uint64_t(x+1)*width/w);
                Rgb camera{};std::array<unsigned,3> counts{};
                float confidence=0,residual=0;
                for(unsigned sy=y0;sy<y1;++sy)for(unsigned sx=x0;sx<x1;++sx) {
                    const auto i=std::size_t(sy)*width+sx;
                    float signal;
                    if(cfa&&!raw.reconstructedCameraRgb) {
                        const auto c=channel[2*(sy%2)+sx%2];
                        const float gain=referenceGains?(*referenceGains)[i]:1.f;
                        if(!std::isfinite(gain)||gain<=0)throw std::runtime_error("Invalid reference calibration.");
                        camera[c]+=(*cfa)[i]*gain;++counts[c];
                        signal=(*raw.normalizedMosaicBuffer)[i];
                    } else {
                        for(unsigned c=0;c<3;++c)camera[c]+=(*rgb)[i*3+c];
                        signal=raw.reconstructedCameraRgb?((*rgb)[3*i]+2*(*rgb)[3*i+1]+(*rgb)[3*i+2])*.25f:(*raw.normalizedMosaicBuffer)[i];
                    }
                    confidence+=maps.Confidence(i,signal);
                    if(halo)residual+=(*halo)[i]*(1.f/255);
                }
                const unsigned samples=(x1-x0)*(y1-y0);
                const float inv=1.f/float(samples);
                for(unsigned c=0;c<3;++c)camera[c]*=cfa&&!raw.reconstructedCameraRgb?1.f/std::max(1u,counts[c]):inv;
                const auto o=Upright(x,y,w,h,m.orientation);
                auto& out=scene.rgb[o];
                const float gain=blackMask&&blackPixels ? exposure*Internal::ReviewBlackGain(*blackMask,*blackPixels,
                    (.5f*(x0+x1))/width,(.5f*(y0+y1))/height) : exposure;
                for(unsigned c=0;c<3;++c)out[c]=gain*(matrix[c*3]*camera[0]+matrix[c*3+1]*camera[1]+matrix[c*3+2]*camera[2]);
                rowPeak=std::max(rowPeak,.2627f*out[0]+.6780f*out[1]+.0593f*out[2]);
                auto& e=scene.evidence[o]; e.confidence=confidence*inv;e.halo=residual*inv;
                if(!boundedHalo.empty()) {
                    const float sensorX=.5f*(x0+x1)*sensorWidth/width-.5f;
                    const float sensorY=.5f*(y0+y1)*sensorHeight/height-.5f;
                    const float px=float((sensorX-preview.sensorOriginX)/preview.sensorStepX);
                    const float py=float((sensorY-preview.sensorOriginY)/preview.sensorStepY);
                    e.halo=std::max(e.halo,SampleGrid(boundedHalo,preview.width,preview.height,px,py));
                }
            }
            peakByRow[y]=rowPeak;
        });
    }
    std::vector<float>().swap(reconstructed);std::vector<float>().swap(calibrated);
    scene.peak=std::max(.01f,*std::max_element(peakByRow.begin(),peakByRow.end()));
    MeasureLookToneKey(scene);
    Internal::Progress(request,.86,"Preparing regional contrast");
    Internal::PrepareLookNeighborhoods(scene,request);
    Internal::Progress(request,.96,"Measuring bright regions and their cores");
    PrepareLookHighlightRegions(scene,request.shouldCancel);
    Internal::Progress(request,1,"Look scene ready");
    return scene;
}
}
