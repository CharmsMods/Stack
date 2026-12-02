#include "ProcessingInternal.h"
#include "ReviewEvidence.h"
#include "PresentationEvidence.h"
#include "Alignment.h"
#include "AlignmentProxy.h"
#include "AlignmentExposureCohorts.h"
#include "LearnedAlignment.h"
#include "CaptureSharpness.h"
#include "BurstAlignment.h"
#include "AlignmentPyramidReuse.h"
#include "LocalDetail.h"
#include "HdrColorFusion.h"
#include "GroupMemory.h"
#include "IntegerCodeSpacing.h"
#include "Depth/Depth.h"
#include "Raw/RawLoader.h"
#include "Panorama/Panorama.h"
#include "Raw/RawCaptureCompatibility.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <unordered_set>

namespace Raw::Bracketing {
bool PrepareSources(const ProcessingRequest& request,PreparedDataset& data,
    std::vector<std::string>& diagnostics,std::string& error) {
    data.directory=request.cacheDirectory;
    data.removeCacheOnRelease=request.removeCacheOnRelease;
    auto cache=data.OpenTileCache();
    std::unordered_set<std::string> identities;
    std::size_t captureTotal=0;
    for(const auto& group:request.recipe.groups)for(const auto& frame:group.frames)
        if((group.enabled&&frame.enabled)||frame.id==request.recipe.originFrameId)++captureTotal;
    const auto preparationStart=std::chrono::steady_clock::now();
    for(std::size_t g=0;g<request.recipe.groups.size();++g) for(const auto& f:request.recipe.groups[g].frames) {
        if(request.shouldCancel&&request.shouldCancel()) {error="Canceled";return false;}
        const bool enabled=f.enabled&&request.recipe.groups[g].enabled;
        if(!enabled&&f.id!=request.recipe.originFrameId) continue;
        const auto source=std::find_if(request.sources.begin(),request.sources.end(),[&](const auto& s){return s.frameId==f.id;});
        if(source==request.sources.end()) {error="Missing source "+f.id;return false;}
        if(!identities.insert(source->sha256).second) {error="Duplicate source content cannot supply independent measurements.";return false;}
        ReportPresentation(request,ProcessingStage::Preparing,data.sources.size(),captureTotal,f.id);
        RawImageData raw;
        if(request.reportProgress) request.reportProgress(.02,"Preparing capture "+std::to_string(data.sources.size()+1));
        // Check metadata before the decoder allocates its full sensor buffers.
        RawMetadata metadata;
        if(!request.decode && RawLoader::LoadMetadata(source->path.u8string(),metadata)) {
            const auto pixels=static_cast<std::uint64_t>(std::max(0,metadata.rawWidth))*std::max(0,metadata.rawHeight);
            if(pixels>request.memoryBudgetBytes/48) {error="The RAW decoder and output exceed the available bracketing memory budget.";return false;}
            if(data.sharedTiles)data.sharedTiles->ReserveAlongside(request.memoryBudgetBytes,pixels*48);
        } else if(data.sharedTiles) {
            // Unknown decoder footprint until the image is open.
            data.sharedTiles->SetLimit(0);
        }
        const bool loaded=request.decode?request.decode(source->path,raw,request.shouldCancel):RawLoader::LoadFile(source->path.u8string(),raw,request.shouldCancel);
        if(!loaded) {error=raw.metadata.error.empty()?"Could not decode a bracket capture.":raw.metadata.error;return false;}
        if(raw.metadata.sourceContentSha256!=source->sha256 || raw.metadata.sourceByteSize!=source->bytes) {
            error="A bracket capture no longer matches its saved content identity.";return false;
        }
        const auto pixels=static_cast<std::uint64_t>(std::max(0,raw.metadata.rawWidth))*std::max(0,raw.metadata.rawHeight);
        if(pixels>request.memoryBudgetBytes/48) {
            error="This dataset exceeds the available bracketing memory budget.";return false;
        }
        if(data.sharedTiles)data.sharedTiles->ReserveAlongside(request.memoryBudgetBytes,pixels*48);
        raw.metadata.orientation = ResolveOrientation(request.recipe, raw.metadata.orientation);
        if(!data.sources.empty()) {
            auto reference=Stack::Project::BuildRawCaptureCompatibilitySummary(data.sources.front().metadata);
            auto candidate=Stack::Project::BuildRawCaptureCompatibilitySummary(raw.metadata);
            if(!Stack::Project::AreHdrCapturesStructurallyCompatible(reference,candidate,&error,&diagnostics)) return false;
        }
        Mfd::PreparationOptions options;options.shouldCancel=request.shouldCancel;
        if(!raw.metadata.isDng&&!raw.rawBuffer.empty())
            options.saturationDnMargin*=IntegerCodeSpacing(raw.rawBuffer);
        const auto bytesPerTilePixel=request.recipe.groups.size()*(sizeof(Observation)+2*sizeof(double))+48;
        // Preparation and group execution must admit the same tile size. The
        // old preparation-only estimate could select 512-pixel tiles that the
        // complete group worker rejected later, despite smaller tiles fitting.
        // Sensor extent is a conservative bound on the prepared active extent.
        const auto reserve=GroupOutputReserveBytes(pixels);
        const auto tileFits=[&] {
            return static_cast<std::uint64_t>(options.tileRawPixels)*options.tileRawPixels*bytesPerTilePixel<=request.memoryBudgetBytes/8&&
                GroupWorkerFits(request.memoryBudgetBytes,reserve,GroupWorkerBytes(
                    request.recipe.groups.size(),options.tileRawPixels,captureTotal,request.memoryBudgetBytes,
                    request.recipe.reconstruction!=ReconstructionMode::NativeDenoise));
        };
        if(data.sources.empty()) {
            while(options.tileRawPixels>64&&!tileFits())options.tileRawPixels/=2;
        } else {
            // Tile readers address all compatible captures on one grid, even
            // when their sensor margins differ outside the active image.
            options.tileRawPixels=data.sources.front().frame.tileRawPixels;
        }
        if(data.sources.empty())diagnostics.push_back("Prepared RAW tile size: "+
            std::to_string(options.tileRawPixels)+" pixels; selected using the full group-worker memory plan.");
        auto prepared=Mfd::PrepareRawFrame(raw,options,*cache);
        if(!prepared.success) {error=prepared.message;return false;}
        PreparedSource s;s.id=f.id;s.group=g;s.enabled=enabled;s.metadata=raw.metadata;s.frame=std::move(prepared.frame);
        // Prepared tiles and copied metadata now own everything needed below.
        // Retire decoded sensor buffers before noise estimation and overview reads.
        raw={};
        Mfd::NoiseResolutionOptions noiseOptions;
        noiseOptions.enableGenericLowConfidence=true;
        // The estimate is synchronous. Abort through the processor's existing
        // exception path instead of turning cancellation into generic fallback.
        noiseOptions.burstEstimate.checkCancellation=[&request] {
            if(request.shouldCancel&&request.shouldCancel())
                throw std::runtime_error("Canceled");
        };
        // The fallback seeds image fitting, independently of descriptive capture tags.
        for(auto& site:noiseOptions.genericLowConfidenceSites) {
            site.shotScale=1e-4;site.offsetVariance=1e-7;
        }
        // On cameras carrying a noise profile, try the same pixel estimate first.
        Mfd::NoiseResolutionResult noise;
        if(s.metadata.hasDngNoiseProfile)
            noise.resolved=Mfd::EstimateNoiseModelFromPreparedFrame(s.frame,*cache,noiseOptions.burstEstimate,noise.model);
        if(!noise.resolved){
            if(s.metadata.hasDngNoiseProfile)noiseOptions.enableBurstEstimate=false;
            noise=Mfd::ResolveNoiseModel(s.metadata,s.frame,cache.get(),noiseOptions);
        }
        if(!noise.resolved) {error="Noise estimation failed for "+f.id+": "+noise.message;return false;}
        s.noise=noise.model;
        // Preserve why image-based estimation could not constrain the model,
        // not just the final fallback label. These are diagnostics only.
        for(const auto& warning:s.noise.diagnostics.warnings)
            if(warning.rfind("Reference burst estimate rejected: ",0)==0)
                diagnostics.push_back(f.id+": "+warning);
        if(s.noise.quality==Mfd::NoiseModelQuality::GenericLowConfidence) {
            // The shared resolver describes MFD's alternate-pool caps, which
            // are not the HDR merger's policy. Do not advertise absent guards.
            auto& warnings=s.noise.diagnostics.warnings;
            warnings.erase(std::remove(warnings.begin(),warnings.end(),
                "Generic noise profile requires strict gates and alternate-weight caps."),warnings.end());
            const std::string warning="Insufficient calibrated/image noise evidence: using an uncalibrated generic prior; noise-weight precision is unverified.";
            warnings.push_back(warning);diagnostics.push_back(f.id+": "+warning);
        }
        diagnostics.push_back(f.id+": "+Mfd::NoiseModelQualityName(s.noise.quality));
        const auto width=static_cast<unsigned>(s.frame.activeExtent.width),height=static_cast<unsigned>(s.frame.activeExtent.height);
        if(data.sources.empty()) {data.width=width;data.height=height;}
        if(width!=data.width||height!=data.height||width%2||height%2) {error="Bracketing requires matching, even-sized Bayer active areas.";return false;}
        if(f.id==request.recipe.originFrameId) data.origin=data.sources.size();
        // Bound all original overview images together, independent of capture count.
        // Disabled inputs have no resident overview. Budget the captures that
        // are actually prepared, including a disabled coordinate reference,
        // so retaining a large source list cannot degrade a selected pair.
        const auto captureCount=std::max<std::size_t>(1,captureTotal);
        unsigned previewStride=2;
        while(static_cast<std::uint64_t>((width+previewStride-1)/previewStride)*((height+previewStride-1)/previewStride)*14*captureCount>8*1024*1024) previewStride+=2;
        previewStride=std::min(previewStride,std::min(width,height));
        AlignmentProxyAccumulator proxy(width,height,previewStride);
        if(static_cast<std::uint64_t>(proxy.width)*proxy.height*14*captureCount>8*1024*1024) {
            error="The capture overviews exceed the bracketing proxy budget.";return false;
        }
        s.original=std::make_shared<CapturePreview>();
        s.proxyStride=previewStride;
        auto& original=*s.original;original.width=proxy.width;original.height=proxy.height;
        Mfd::CfaLayout layout;Mfd::CfaLayout::TryCreate(s.frame.activeCfaPattern,layout);
        std::array<unsigned,4> channelsByOffset{};
        for(unsigned parity=0;parity<channelsByOffset.size();++parity) {
            const auto site=layout.SiteAt(parity%2,parity/2);
            channelsByOffset[parity]=site==Mfd::CfaSite::Red?0:site==Mfd::CfaSite::Blue?2:1;
        }
        for(unsigned ty=0;ty<s.frame.tileRows;++ty) for(unsigned tx=0;tx<s.frame.tileColumns;++tx) {
            if(request.shouldCancel&&request.shouldCancel()) {error="Canceled";return false;}
            std::shared_ptr<const Mfd::PreparedRawTile> lease;
            if(Mfd::ReadPreparedTile(s.frame,*cache,tx,ty,lease,&error)!=Mfd::TileCacheReadStatus::Hit) return false;
            const auto& tile=*lease;
            for(unsigned y=0;y<tile.extent.height;++y) for(unsigned x=0;x<tile.extent.width;++x) {
                const auto gx=tile.originX+x,gy=tile.originY+y;
                const auto sample=y*tile.extent.width+x;
                const unsigned channel=channelsByOffset[(gy%2)*2+gx%2];
                const auto flags=tile.sampleFlags[sample];
                proxy.Add(gx,gy,channel,double(tile.normalizedMosaic[sample])*tile.comparisonGain[sample],
                    Mfd::HasSampleFlag(flags,Mfd::PreparedSampleFlag::Saturated)||Mfd::HasSampleFlag(flags,Mfd::PreparedSampleFlag::ExplicitDecoderClip),
                    Mfd::HasSampleFlag(flags,Mfd::PreparedSampleFlag::Defective)||Mfd::HasSampleFlag(flags,Mfd::PreparedSampleFlag::DecoderRepaired));
            }
        }
        proxy.Finish(original.rgb,original.clipped,&s.calibrationChannelMask);
        if(request.reportPresentation) {
            auto image=std::make_shared<ProcessingThumbnail>();image->frameId=f.id;image->group=static_cast<unsigned>(g);
            const unsigned step=std::max(1u,(std::max(original.width,original.height)+511)/512);
            image->width=(original.width+step-1)/step;image->height=(original.height+step-1)/step;
            image->rgba.resize(static_cast<std::size_t>(image->width)*image->height*4);
            const auto& display=data.sources.empty()?s.metadata:data.sources.front().metadata;
            for(unsigned y=0;y<image->height;++y)for(unsigned x=0;x<image->width;++x) {
                float camera[3];const auto i=(y*step*original.width+x*step)*3;
                for(unsigned c=0;c<3;++c)camera[c]=original.rgb[i+c]*display.cameraWhiteBalance[c]/std::max(1e-6f,display.cameraWhiteBalance[1]);
                const auto q=(y*image->width+x)*4;
                for(unsigned c=0;c<3;++c) {
                    float v=0;for(unsigned k=0;k<3;++k)v+=display.cameraToSrgb[c*3+k]*camera[k];
                    v=std::isfinite(v)?std::max(0.f,v):0;v/=1+v;
                    v=v<=.0031308f?12.92f*v:1.055f*std::pow(v,1.f/2.4f)-.055f;
                    image->rgba[q+c]=static_cast<std::uint8_t>(std::clamp(v,0.f,1.f)*255+.5f);
                }image->rgba[q+3]=255;
            }
            ProcessingProgress event;event.stage=ProcessingStage::Preparing;event.captureId=f.id;
            event.completed=data.sources.size()+1;event.total=captureTotal;event.thumbnail=image;
            event.detail="ISO "+std::to_string(s.metadata.isoSpeed)+"  /  "+std::to_string(s.metadata.exposureTimeSeconds)+" s";
            request.reportPresentation(event);
            s.presentationThumbnail=image;
        }
        data.sources.push_back(std::move(s));
    }
    data.stageSeconds["decode_prepare"]+=std::chrono::duration<double>(std::chrono::steady_clock::now()-preparationStart).count();
    return true;
}
bool Prepare(const ProcessingRequest& submitted,PreparedDataset& data,
    std::vector<std::string>& diagnostics,std::string& error) {
    if(!PrepareSources(submitted,data,diagnostics,error))return false;
    std::uint64_t alignmentBytes=0;
    if(!PreflightBurstRefinement(submitted,data,diagnostics,error,&alignmentBytes))return false;
    auto request=submitted;
    if(data.sharedTiles) {
        const auto auxiliaryBytes=submitted.recipe.aiAlignment?2ull*1024*1024*1024:256ull*1024*1024;
        data.sharedTiles->ReserveAlongside(request.memoryBudgetBytes,std::max<std::uint64_t>(alignmentBytes,auxiliaryBytes));
        data.sharedTiles->SetLimit(data.sharedTiles->Resident());
        request.memoryBudgetBytes-=data.sharedTiles->Limit();
    }
    if(!Align(request,data,diagnostics,error)) return false;
    {
        ProcessingTimer timer(data.stageSeconds,"exposure_calibration");
        ReportPresentation(request,ProcessingStage::Exposure);
        if(!Calibrate(request,data,diagnostics,error,true,true)) return false;
    }
    ReportPresentation(request,ProcessingStage::Noise);
    if(request.reportProgress) request.reportProgress(.09,"Measuring burst noise");
    {
        ProcessingTimer timer(data.stageSeconds,"noise_calibration");
        if(!RefineBurstNoise(request,data,diagnostics,error)) return false;
    }
    // UI groups are editable hints and can be wrong/missing with EXIF. The
    // measured gain spread, not those labels, decides whether HDR needs the
    // post-local joint solve. This tolerance only avoids redundant work; it
    // never admits or rejects exposure evidence.
    const auto hasHdrExposureSpread=[&] {
        double minimumGainEv=0,maximumGainEv=0; // Fixed origin remains the scale gauge, even if disabled.
        for(const auto& source:data.sources) if(source.enabled&&source.exposureCalibrated&&
            std::isfinite(source.scale)&&source.scale>0) {
            const double ev=std::log2(source.scale);
            minimumGainEv=std::min(minimumGainEv,ev);maximumGainEv=std::max(maximumGainEv,ev);
        }
        return maximumGainEv-minimumGainEv>kImageExposureSpanEv;
    };
    const bool refineHdr=request.recipe.alignmentMode==AlignmentMode::AutomaticLocal&&hasHdrExposureSpread();
    auto localRequest=request;
    AlignmentPyramidReuse pyramids(data,request.memoryBudgetBytes-std::min(alignmentBytes,request.memoryBudgetBytes));
    if(request.recipe.aiAlignment&&!LearnedAlignment::Generate(localRequest,data,diagnostics,error))return false;
    if(refineHdr&&request.reportProgress) localRequest.reportProgress=[&](double progress,const std::string& stage) {
        request.reportProgress(.10+.36*std::clamp((progress-.10)/.42,0.,1.),stage);
    };
    if(!AlignLocal(localRequest,data,pyramids,diagnostics,error)) return false;
    const bool unresolvedExposure=std::any_of(data.sources.begin(),data.sources.end(),
        [&](const auto& source){return source.enabled&&!source.exposureCalibrated;});
    // Local registered evidence can reveal a bracket that the initial global
    // estimate did not resolve. Re-evaluate without changing the output gauge.
    const bool localRevealedHdr=request.recipe.alignmentMode==AlignmentMode::AutomaticLocal&&hasHdrExposureSpread();
    if(refineHdr||localRevealedHdr||unresolvedExposure) {
        const auto beforeCount=diagnostics.size();std::vector<double> previousScales,previousVariance;
        for(const auto& source:data.sources) {previousScales.push_back(source.scale);previousVariance.push_back(source.scaleVariance);}
        // Revisit the joint solve once correspondence is known. This step is
        // bounded and retains the earlier solve if local overlap is inadequate.
        // A local retry must not replace an image estimate with a new fallback.
        ReportPresentation(request,ProcessingStage::Exposure);
        if(!Calibrate(request,data,diagnostics,error,unresolvedExposure)) {
            // Never retain an uncalibrated search seed as a fusion scale.
            if(unresolvedExposure)return false;
            if(request.shouldCancel&&request.shouldCancel()) return false;
            diagnostics.resize(beforeCount);error.clear();
            diagnostics.push_back("Local overlap could not connect every exposure; retained the initial exposure estimates and their uncertainty.");
        } else {
            bool changed=false;
            for(std::size_t i=0;i<data.sources.size();++i) {
                const auto& source=data.sources[i];
                // Fusion consumes dimensionless relative gain variance. An
                // absolute gain-variance tolerance hides meaningful changes
                // for captures scaled far below the reference exposure.
                const double relativeVariance=source.scaleVariance/(source.scale*source.scale);
                const double previousRelativeVariance=previousVariance[i]/(previousScales[i]*previousScales[i]);
                changed|=std::abs(std::log2(source.scale/previousScales[i]))>1e-6||
                    !std::isfinite(relativeVariance)||!std::isfinite(previousRelativeVariance)||
                    std::abs(relativeVariance-previousRelativeVariance)>1e-12;
            }
            if(changed) {
                diagnostics.push_back("Updated HDR exposure scales from local correspondence; refreshing confidence without repeating motion search.");
                if(request.reportProgress) localRequest.reportProgress=[&](double progress,const std::string& stage) {
                    request.reportProgress(.46+.06*std::clamp((progress-.10)/.42,0.,1.),"Refreshing HDR alignment confidence");
                };
                ++localRequest.presentationPass;
                if(!AlignLocal(localRequest,data,pyramids,diagnostics,error)) return false;
            } else {
                // Keep the exact calibration paired with the retained map.
                // Sub-threshold solver drift must not leave its stamp stale.
                for(std::size_t i=0;i<data.sources.size();++i) {
                    data.sources[i].scale=previousScales[i];
                    data.sources[i].scaleVariance=previousVariance[i];
                }
            }
        }
    }
    data.hdrExposures=MeasureHdrExposureSet(data,request.recipe.groups.size());
    data.hdrEdges=HdrEdges::MakePlan(data);
    if(!RefineBurstAlignment(request,data,pyramids,diagnostics,error))return false;
    pyramids.Finish(diagnostics);
    std::string depthError;
    bool depthFinished = false;
    try { depthFinished = Depth::Estimate(request,data,diagnostics,depthError); }
    catch (const std::exception& e) { depthError = e.what(); }
    if(!depthFinished) {
        if(request.shouldCancel && request.shouldCancel()){error="Canceled.";return false;}
        auto unavailable=std::make_shared<ReconstructionDepth>();
        unavailable->sensorWidth=data.width;unavailable->sensorHeight=data.height;
        unavailable->message="Depth masks unavailable: "+depthError;
        diagnostics.push_back(unavailable->message);
        data.depth=std::move(unavailable);
    }
    if(!PrepareBurstReview(request,data,error))return false;
    if(request.reviewOnly&&request.preparationOnly)return true;
    return MeasureCaptureSharpness(request,data,diagnostics,error)&&MeasureSpatialGuide(request,data,diagnostics,error);
}
} // namespace Raw::Bracketing
