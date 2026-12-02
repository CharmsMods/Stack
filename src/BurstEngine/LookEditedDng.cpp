#include "LookEditedDng.h"
#include "Hdr/Color.h"
#include <algorithm>
#include <stdexcept>
#include <ppl.h>

namespace Stack::BurstEngine::Output {
Result WriteEditedLookDng(const LookScene& scene,const LookSettings& settings,const Request& operation) {
    try {
        const auto count=std::uint64_t(scene.width)*scene.height;
        if(!count||count!=scene.rgb.size())throw std::runtime_error("The Burst look scene is incomplete.");
        if(count>operation.memoryBudgetBytes/(3*sizeof(float)))throw std::runtime_error("Not enough memory for the edited DNG.");
        std::vector<float> rgb(count*3);
        LookRenderer renderer(scene,settings,LookTarget::Hdr);
        for(unsigned row=0;row<scene.height;row+=32) {
            if(operation.shouldCancel&&operation.shouldCancel())throw std::runtime_error("Canceled.");
            if(operation.reportProgress)operation.reportProgress(.58*row/scene.height,"Rendering edited linear DNG");
            concurrency::parallel_for(row,std::min(row+32,scene.height),[&](unsigned y) {
                auto dst=rgb.begin()+std::size_t(y)*scene.width*3;
                for(unsigned x=0;x<scene.width;++x) {
                    const auto sample=Hdr::To2020(renderer.Pixel(x,y).rgb);
                    dst=std::copy(sample.begin(),sample.end(),dst);
                }
            });
        }
        Raw::RawMetadata m;
        m.isDng=true;m.cameraMake="Stack Burst";m.cameraModel="Rendered Rec.2020";
        m.dngUniqueCameraModel=EditedLookCameraModel;
        m.orientation=1;m.rawWidth=m.visibleWidth=scene.width;m.rawHeight=m.visibleHeight=scene.height;
        m.hasDngColorMatrix1=true;m.dngIlluminant1=21;
        m.dngColorMatrix1={1.7166512f,-.3556708f,-.2533663f,-.6666844f,1.6164812f,.0157685f,.0176399f,-.0427706f,.9421031f};
        // Bradford-adapted linear Rec.2020 to the DNG D50 profile connection space.
        m.hasDngForwardMatrix1=true;
        m.dngForwardMatrix1={.673459f,.165661f,.125100f,.279033f,.675338f,.045628f,-.001931f,.029979f,.797162f};
        const auto& s=scene.metadata;
        m.hasCaptureTimestamp=s.hasCaptureTimestamp;m.captureTimestamp=s.captureTimestamp;
        m.hasExposureTime=s.hasExposureTime;m.exposureTimeSeconds=s.exposureTimeSeconds;
        m.hasApertureFNumber=s.hasApertureFNumber;m.apertureFNumber=s.apertureFNumber;
        m.hasIsoSpeed=s.hasIsoSpeed;m.isoSpeed=s.isoSpeed;
        m.hasFocalLength=s.hasFocalLength;m.focalLengthMm=s.focalLengthMm;m.lensModel=s.lensModel;
        auto request=operation;request.format=Format::Dng;request.exposureStops=0;
        if(operation.reportProgress)request.reportProgress=[&](double f,const std::string& msg){operation.reportProgress(.58+.42*f,msg);};
        return WriteLinearDng(m,scene.width,scene.height,rgb,"Stack Burst edited look, linear Rec.2020 RGB with rendered lighting",request);
    } catch(const std::exception& e) {
        Result failure;failure.message=e.what();
        if(operation.shouldCancel&&operation.shouldCancel())failure.status=Result::Status::Canceled;
        return failure;
    }
}
}
