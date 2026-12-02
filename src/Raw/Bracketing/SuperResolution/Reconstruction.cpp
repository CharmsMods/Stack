#include "Storage/ScratchBudget.h"
#include "../HdrColorFusion.h"
#include "../HdrEdgeEvidence.h"
#include "../CaptureCorrespondence.h"
#include "Reconstruction.h"
#include "../PresentationEvidence.h"
#include "Preparation.h"
#include "Memory.h"
#include "AdaptiveResolution.h"
#include "AdaptiveMerge.h"
#include "Raw/RawProcessingMath.h"
#include "Raw/SceneColorGuide.h"
#include "NodeMath/Uuid.h"
#include "NodeMath/ContractTypes.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>

namespace Raw::Bracketing {
namespace {
struct GpuSession {
    const ProcessingRequest& request;
    Sr::GpuKernel kernel;
    bool verified=false;
    explicit GpuSession(const ProcessingRequest& r):request(r){}
    ~GpuSession(){if(request.executeOpenGlTask){std::string e;try {
        request.executeOpenGlTask([&](std::string&){kernel.Release();return true;},e);
    }catch(...) { /* Context teardown must not terminate failure unwinding. */ }}}
    bool Call(const Raw::OpenGlTask& task,const char* stage,std::string& error) {
        if(request.shouldCancel&&request.shouldCancel()) {
            error="Canceled";return false;
        }
        if(!request.executeOpenGlTask) {
            error="Super-resolution requires an available GPU compute context; CPU execution is not supported.";
            return false;
        }
        std::string failure;
        try {
            if(request.executeOpenGlTask(task,failure))return true;
        }catch(const std::exception& exception) {
            failure=exception.what();
        }catch(...) {
            failure="Unknown GPU executor failure.";
        }
        if(request.shouldCancel&&request.shouldCancel()) {
            error="Canceled";return false;
        }
        error=std::string("Super-resolution GPU ")+stage+" failed"+
            (failure.empty()?std::string("."):std::string(": ")+failure);
        return false;
    }
};
constexpr unsigned kGpuVerificationProbes=17;
bool FiniteGpuProbe(const Sr::ChannelResult& channel) {
    return std::isfinite(channel.value)&&std::isfinite(channel.support)&&
        std::isfinite(channel.variance)&&std::isfinite(channel.uncertainty);
}
bool VerifyGpuProbes(const Sr::Tile& tile,
    const std::array<std::size_t,kGpuVerificationProbes>& indices,
    const std::array<Sr::PixelAccumulator,kGpuVerificationProbes>& expected,
    bool accumulated,bool& verified,std::string& error) {
    // An empty group only verifies buffer initialization, not GPU accumulation.
    if(verified||!accumulated)return true;
    for(unsigned i=0;i<kGpuVerificationProbes;++i) {
        const auto actual=Sr::ResolveChannels(tile.pixels[indices[i]]);
        const auto reference=Sr::ResolveChannels(expected[i]);
        for(unsigned c=0;c<3;++c) {
            const auto& a=actual[c];const auto& b=reference[c];
            if(a.valid!=b.valid||!FiniteGpuProbe(a)||!FiniteGpuProbe(b)||
               std::abs(a.value-b.value)>2e-5f*std::max(1.f,std::abs(b.value))||
               std::abs(a.support-b.support)>1e-3f*std::max(1.f,b.support)) {
                error="Super-resolution GPU verification failed: reconstructed samples differ from scalar reference probes or contain nonfinite statistics.";
                return false;
            }
        }
    }
    verified=true;
    return true;
}
// A missing reconstructed color uses the nearest temporal CFA measurement of
// that color, including its actual group weights and clipping reason. Avoid a
// demosaic fallback whose neighboring contributions cannot be accounted for.
struct NativeFallback {
    Mfd::PreparedRawTile tile;
    std::vector<std::vector<Observation>> groups;
    ColorObservations values;
    Pixel Read(const ProcessingRequest& request,const PreparedDataset& data,
        unsigned x,unsigned y,unsigned channel,const std::vector<double>& shares,std::string& error) {
        Mfd::CfaLayout layout;Mfd::CfaLayout::TryCreate(data.sources[data.origin].frame.activeCfaPattern,layout);
        unsigned selectedX=x,selectedY=y,best=10;
        for(unsigned s=0;s<4;++s) {
            const auto site=layout.SiteAt(s%2,s/2);
            const unsigned color=site==Mfd::CfaSite::Red?0:site==Mfd::CfaSite::Blue?2:1;
            const unsigned xx=(x&~1u)+s%2,yy=(y&~1u)+s/2;
            const unsigned distance=unsigned(std::abs(int(xx)-int(x))+std::abs(int(yy)-int(y)));
            if(color==channel&&distance<best){selectedX=xx;selectedY=yy;best=distance;}
        }
        const unsigned side=data.sources[data.origin].frame.tileRawPixels;
        if(groups.empty()||selectedX<tile.originX||selectedY<tile.originY||
           selectedX>=tile.originX+tile.extent.width||selectedY>=tile.originY+tile.extent.height) {
            if(!ReadGroups(request,data,selectedX/side,selectedY/side,groups,tile,error))return {};
        }
        const auto p=std::size_t((selectedY&~1u)-tile.originY)*tile.extent.width+(selectedX&~1u)-tile.originX;
        GatherColorCell(groups,p,tile.extent.width,values);
        auto blended=BlendColor(values,shares,request.recipe,4,&data.hdrExposures)[(selectedY%2)*2+selectedX%2];
        blended.fallback=true;
        if(blended.fallbackReason==MeasurementFallbackReason::None)blended.fallbackReason=MeasurementFallbackReason::AutomaticValidInput;
        return blended;
    }
};
bool RunGroup(const ProcessingRequest& request,const BracketingAnalysis& analysis,std::size_t group,
    Sr::Tile& tile,PreparedTileSampler& sampler,GpuSession& gpu,std::string& error) {
    const auto& data=*analysis.prepared;
    const auto observe=[&] {try {
        if(!request.evidenceStream||tile.pixels.empty())return;
        ProcessingEvidence e;e.caption="Measured reconstruction kernels";
        const auto step=std::max<std::size_t>(1,tile.pixels.size()/24);
        for(std::size_t i=0;i<tile.pixels.size()&&e.kernels.size()<24;i+=step) {
            const auto& k=tile.pixels[i].kernel;const float det=k.x*k.z-k.y*k.y;
            if(det<=1e-12f)continue;
            e.kernels.push_back({(tile.originX+float(i%tile.width)*tile.step)/data.width,
                (tile.originY+float(i/tile.width)*tile.step)/data.height,
                k.z/det/(float(data.width)*data.width),-k.y/det/(float(data.width)*data.height),
                k.x/det/(float(data.height)*data.height)});
        }
        e.metrics={{"Sampling step","sensor px",tile.step},{"Group","",double(group+1)}};
        request.evidenceStream->Details(e);
        }catch(...) { /* Observation must not change reconstruction. */ }
    };
    if(!gpu.Call([&](std::string& e){return gpu.kernel.Begin(tile,e);},"initialization",error))return false;
    constexpr unsigned probes=kGpuVerificationProbes;
    std::array<std::size_t,probes> indices{};std::array<Sr::PixelAccumulator,probes> expected{};
    for(unsigned i=0;i<probes;++i){indices[i]=i*(tile.pixels.size()-1)/(probes-1);expected[i]=tile.pixels[indices[i]];}
    Sr::FrameRegion frame;
    bool accumulated=false;
    for(const auto& source:data.sources)if(source.enabled&&source.group==group) {
        if(!Sr::BuildFrameRegion(analysis,source,tile,sampler,frame,request.shouldCancel,error))return false;
        // The scalar probes verify the GPU result; they never supply output
        // pixels or provide a CPU reconstruction path after a GPU failure.
        if(!gpu.verified)for(unsigned i=0;i<probes;++i)
            Sr::AccumulatePixel(tile,frame,unsigned(indices[i]%tile.width),unsigned(indices[i]/tile.width),expected[i]);
        if(!gpu.Call([&](std::string& e){return gpu.kernel.Add(tile,frame,e);},"accumulation",error))return false;
        accumulated=true;
    }
    if(!gpu.Call([&](std::string& e){return gpu.kernel.Read(tile,e);},"readback",error))return false;
    if(!VerifyGpuProbes(tile,indices,expected,accumulated,gpu.verified,error))return false;
    if(request.shouldCancel&&request.shouldCancel()){error="Canceled";return false;}
    observe();return true;
}
}
bool ReconstructSuperResolution(const ProcessingRequest& request,BracketingResult& result,
    BracketingAnalysis& analysis,std::string& error) {
    const bool adaptive=request.recipe.reconstruction==ReconstructionMode::Adaptive;
    if(!adaptive&&request.recipe.reconstruction!=ReconstructionMode::SuperResolution1x&&
       request.recipe.reconstruction!=ReconstructionMode::SuperResolution2x)return true;
    if(!result.raw||!result.analysis||!result.analysis->prepared){error="Super-resolution requires prepared captures.";return false;}
    if(request.shouldCancel&&request.shouldCancel()){error="Canceled";return false;}
    if(!request.executeOpenGlTask) {
        error="Super-resolution requires an available GPU compute context; CPU execution is not supported.";
        return false;
    }
    const auto start=std::chrono::steady_clock::now();
    const auto& data=*result.analysis->prepared;const auto& native=*result.raw;
    const auto enabled=std::count_if(data.sources.begin(),data.sources.end(),[](const auto& s){return s.enabled;});
    if(adaptive&&enabled<2)return true; // Keep the native result and its single-capture explanation.
    double scale=request.recipe.reconstruction==ReconstructionMode::SuperResolution2x?2.:1.;
    std::string autoDecision;
    if(adaptive) {
        Sr::ScaleEvidence measured;
        if(analysis.resolutionDecision)measured=*analysis.resolutionDecision;
        else {
            if(request.reportProgress)request.reportProgress(.90,"Checking recoverable detail against original captures");
            if(!Sr::MeasureResolution(request,*result.analysis,measured,error))return false;
            analysis.stageSeconds["adaptive_resolution_evidence"]=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
        }
        autoDecision=measured.Summary();
        analysis.diagnostics.push_back(autoDecision);
        scale=measured.scale;
        if(!measured.reconstruct){result.message=autoDecision;return true;}
    }
    if(data.width*scale>std::numeric_limits<int>::max()||data.height*scale>std::numeric_limits<int>::max()){
        error="Super-resolution dimensions exceed the supported image extent.";return false;
    }
    const unsigned width=unsigned(std::lround(data.width*scale)),height=unsigned(std::lround(data.height*scale));
    const auto groups=request.recipe.groups.size();
    const std::uint64_t pixels=std::uint64_t(width)*height;
    if(pixels>std::numeric_limits<std::size_t>::max()/28) {
        error="Super-resolution dimensions exceed the addressable output size.";return false;
    }
    // Keep the bounded temporal cells for interactive contribution edits.
    // Completed inspection still uses reconstructed RGB and evaluated weights.
    // Float RGB, per-pixel evidence, the retained native result, and bounded
    // CPU/GPU tiles are all live during reconstruction.
    std::uint64_t analysisBytes=result.analysis->guideEv.capacity()*sizeof(float);
    if(native.sceneColorGuide)analysisBytes+=native.sceneColorGuide->ResidentBytes();
    for(const auto& source:data.sources) {
        if(source.original)analysisBytes+=source.original->rgb.capacity()*sizeof(float)+source.original->clipped.capacity();
        if(source.refinedMotion)analysisBytes+=source.refinedMotion->cells.capacity()*sizeof(MotionCorrection);
        if(source.localMotion)analysisBytes+=source.localMotion->nodes.capacity()*sizeof(Mfd::MotionNode);
        if(source.reliability)for(const auto& t:source.reliability->tiles)
            analysisBytes+=t.uint16Values.capacity()*2+t.floatValues.capacity()*4+t.rejectionBits.capacity()*2;
        if(source.alignmentInspection)analysisBytes+=source.alignmentInspection->confidence.capacity()*4+source.alignmentInspection->rejectionBits.capacity()*2;
    }
    const auto& p=result.preview;
    analysisBytes+=(p.resultRgb.capacity()+p.sourceRgb.capacity()+p.contributions.capacity()+p.requested.capacity()+p.guideEv.capacity())*4+p.diagnostics.capacity();
    analysisBytes+=p.samples.capacity()*sizeof(Preview::Sample);
    const auto sourceTile=data.sources[data.origin].frame.tileRawPixels;
    const auto fallbackBytes=std::uint64_t(sourceTile)*sourceTile*(groups*(sizeof(Observation)+32)+80);
    Sr::MemoryRequirements requirements;
    const bool depthSupport=std::any_of(data.sources.begin(),data.sources.end(),
        [&](const PreparedSource& source){return &source!=&data.sources[data.origin]&&HasCaptureDepthSupport(source);});
    requirements.residentBytes=std::uint64_t(data.width)*data.height*20+analysisBytes+
        data.spatialGuide.cells.capacity()*sizeof(data.spatialGuide.cells.front());
    requirements.outputBytes=pixels*(28+(request.retainLookEvidence&&!data.hdrEdges.empty()));
    requirements.workingBytes=fallbackBytes+128ull*1024*1024+24+(depthSupport?24:0)+
        result.analysis->guideEv.capacity()*sizeof(float)+p.guideEv.size()*sizeof(unsigned);
    requirements.sourceTileBytes=std::uint64_t(sourceTile)*sourceTile*9;
    requirements.preferredCacheTiles=data.sources.size()*4+4;
    // The cropped native reliability mask is no larger than a production
    // output tile (1x/2x, minimum side32). Include CPU/GPU copies and tail padding.
    requirements.bytesPerOutputTilePixel=groups*(3*sizeof(Sr::ChannelResult)+(adaptive?sizeof(Sr::PixelAccumulator):0))+3*(sizeof(Sr::PixelAccumulator)+sizeof(float))+groups*4+8+
        (depthSupport?8:0); // CPU/GPU copies of the conditional per-output depth veto
    const auto edgeMargin=data.hdrEdges.empty()?0u:unsigned(std::lround(HdrEdges::radius*scale));
    requirements.outputTileMargin=edgeMargin;
    requirements.outputWidth=width;requirements.outputHeight=height;
    const auto memoryPlan=Sr::PlanMemory(requirements,request.memoryBudgetBytes,
        request.automaticMemoryBudget,Mfd::QueryPhysicalMemorySnapshot());
    if(!memoryPlan.fits){error=memoryPlan.message;return false;}
    const unsigned tileSide=memoryPlan.tileSide;
    const auto cacheCount=memoryPlan.cacheTiles;
    auto raw=std::make_shared<RawImageData>();raw->metadata=native.metadata;
    raw->sceneColorGuide=native.sceneColorGuide;
    auto& metadata=raw->metadata;
    metadata.rawWidth=metadata.visibleWidth=width;metadata.rawHeight=metadata.visibleHeight=height;
    metadata.pixelLayout=RawPixelLayout::LinearRgb;metadata.mosaiced=false;metadata.cfaPattern=CfaPattern::Unknown;
    metadata.linearChannels=3;metadata.linearSampleFormat=RawSampleFormat::Float32;
    metadata.dngActiveArea={0,0,int(height),int(width)};
    metadata.dngGainMaps.clear();metadata.dngGainMapCount=0;
    metadata.dngLinearizationTable.clear();metadata.dngBlackLevelValues.clear();
    metadata.dngBlackLevelDeltaH.clear();metadata.dngBlackLevelDeltaV.clear();
    metadata.blackLevel=0;metadata.perChannelBlack={0,0,0,0};metadata.whiteLevel=1;
    raw->reconstructedCameraRgb=true;
    raw->contentIdentity=result.identity;raw->contentIdentityHash=native.contentIdentityHash;
    metadata.sourceByteSize=pixels*3*sizeof(float);
    raw->linearFloatBuffer.resize(std::size_t(pixels)*3);
    auto halo=request.retainLookEvidence&&!data.hdrEdges.empty()?std::make_shared<std::vector<std::uint8_t>>(pixels):nullptr;
    auto variance=std::make_shared<std::vector<float>>(pixels);
    auto uncertainty=std::make_shared<std::vector<float>>(pixels);
    auto support=std::make_shared<std::vector<float>>(pixels);
    auto validity=std::make_shared<std::vector<std::uint8_t>>(pixels);
    auto clipping=std::make_shared<std::vector<std::uint8_t>>(pixels);
    auto rejection=std::make_shared<std::vector<std::uint8_t>>(pixels);
    auto fallback=std::make_shared<std::vector<std::uint8_t>>(pixels);
    auto inspection=std::make_shared<BracketingResult::ReconstructionInspection>();
    inspection->directory=data.directory/("sr-"+Stack::NodeMath::GenerateCanonicalUuid());
    inspection->scale=scale;inspection->tilePixels=tileSide;inspection->sensorWidth=data.width;inspection->sensorHeight=data.height;inspection->groups=unsigned(groups);
    inspection->recipe=request.recipe;
    std::filesystem::create_directories(inspection->directory);
    const float diversity=Sr::SamplingDiversity(data);const bool diverse=diversity>=3;
    // The planner bounded both the source cache and output tile before any
    // full-resolution allocation. Keep neighboring sensor tiles across tiles.
    GpuSession gpu(request);PreparedTileSampler sampler(data.OpenTileCache(),cacheCount);NativeFallback nativeFallback;
    auto fallbackRequest=request;
    ResolveGroupReconstruction(fallbackRequest.recipe,false);
    Preview preview=std::move(result.preview);
    std::vector<unsigned> previewCounts(preview.guideEv.size());
    std::fill(preview.resultRgb.begin(),preview.resultRgb.end(),0.f);
    std::fill(preview.contributions.begin(),preview.contributions.end(),0.f);
    std::fill(preview.diagnostics.begin(),preview.diagnostics.end(),0);
    std::vector<std::vector<std::array<Sr::ChannelResult,3>>> groupResults(groups);
    std::vector<std::vector<Sr::PixelAccumulator>> groupMoments(adaptive?groups:0);
    std::vector<float> actual;std::vector<double> shares;ColorObservations observations;
    for(auto& site:observations)site.resize(groups);
    result.invalidSamples=result.fallbackSamples=result.unrecoverableSamples=0;
    if(request.evidenceStream)request.evidenceStream->Begin(request,ProcessingStage::Reconstruction,width,height,raw->metadata);
    for(unsigned top=0;top<height;top+=tileSide)for(unsigned left=0;left<width;left+=tileSide) {
        if(request.shouldCancel&&request.shouldCancel()){error="Canceled";return false;}
        const auto tw=std::min(tileSide,width-left),th=std::min(tileSide,height-top);const auto count=std::size_t(tw)*th;
        const unsigned startX=left-std::min(left,edgeMargin),startY=top-std::min(top,edgeMargin);
        const unsigned workWidth=left+tw-startX+std::min(width-left-tw,edgeMargin);
        const unsigned workHeight=top+th-startY+std::min(height-top-th,edgeMargin);
        const auto workCount=std::size_t(workWidth)*workHeight;
        Sr::Tile tile;
        for(std::size_t g=0;g<groups;++g) {
            if(!adaptive||g==0)tile=Sr::MakeTile(startX,startY,workWidth,workHeight,scale,*result.analysis,g,adaptive);
            else {
                tile.pixels=std::move(groupMoments[g]);
                tile.pixels.assign(workCount,{});
                for(std::size_t i=0;i<workCount;++i) {
                    tile.pixels[i].kernel=groupMoments[0][i].kernel;
                    tile.pixels[i].broadKernel=groupMoments[0][i].broadKernel;
                }
            }
            if(!RunGroup(request,*result.analysis,g,tile,sampler,gpu,error))return false;
            groupResults[g].resize(workCount);
            for(std::size_t p=0;p<workCount;++p)
                groupResults[g][p]=Sr::ResolveChannels(tile.pixels[p],adaptive?0.f:tile.samplingConfidence[p]);
            if(adaptive)groupMoments[g]=std::move(tile.pixels);
        }
        actual.assign(count*groups,0.f);
        const auto readEdgeColor=[&](unsigned g,int x,int y){
            HdrEdges::Color measured;
            const auto& rgb=groupResults[g][std::size_t(y)*workWidth+x];
            for(unsigned c=0;c<3;++c) {
                if(!rgb[c].valid||rgb[c].support<=0)return HdrEdges::Color{};
                measured.rgb[c]=rgb[c].value;
                measured.variance=std::max(measured.variance,double(rgb[c].variance)+rgb[c].uncertainty);
            }
            // The SR kernels already exclude saturated taps and taper their
            // neighbors before publishing positive per-color support.
            measured.measured=measured.usableDonor=true;
            return measured;
        };
        const int nearStep=int(std::lround(2*scale));
        for(unsigned y=0;y<th;++y)for(unsigned x=0;x<tw;++x) {
            const int workX=int(left-startX+x),workY=int(top-startY+y);
            const auto p=std::size_t(workY)*workWidth+workX;
            const auto core=std::size_t(y)*tw+x,index=std::size_t(top+y)*width+left+x;
            const unsigned sx=std::min(data.width-1,unsigned((left+x+.5)/scale)),sy=std::min(data.height-1,unsigned((top+y+.5)/scale));
            const auto nativeIndex=std::size_t(sy)*data.width+sx;
            if(!request.recipe.automatic||groups==1) {
                const float ev=result.analysis->guideEv[(sy/2)*(data.width/2)+sx/2];
                Evaluate(request.recipe.automatic?result.analysis->suggestion:request.recipe.knots,ev,shares);
            }
            bool valid=true,didFallback=false,clipped=false;float minSupport=float(enabled),maxVariance=0,maxUncertainty=0;
            auto reason=MeasurementFallbackReason::None;
            for(unsigned c=0;c<3;++c) {
                for(std::size_t g=0;g<groups;++g) {
                    const auto& channel=groupResults[g][p][c];auto& o=observations[c][g];o={};
                    o.value=channel.value;o.measurementVariance=channel.variance;o.uncertaintyVariance=channel.uncertainty;
                    o.variance=o.measurementVariance+o.uncertaintyVariance;
                    o.support=channel.valid?channel.support:0;o.headroom=1;o.finite=channel.valid;
                }
            }
            std::array<double,64> edgeRisk;
            bool withRisk=false;
            if(edgeMargin)HdrEdges::Measure(data.hdrEdges,workX,workY,int(workWidth),int(workHeight),
                nearStep,int(edgeMargin),readEdgeColor,[&](unsigned g,double risk,double longer,double shorter){
                    if(adaptive) {
                        if(!withRisk)edgeRisk.fill(0);
                        edgeRisk[g]=risk;
                    }
                    withRisk=true;
                    for(unsigned c=0;c<3;++c) {
                        HdrEdges::AddRisk(observations[c][g],risk);
                        if(halo)observations[c][g].lookHaloFraction=HdrEdges::GlowFraction(risk,longer,shorter);
                    }
                });
            auto color=BlendColor(observations,shares,request.recipe,3,&data.hdrExposures);
            if(adaptive)Sr::ResolveAdaptiveGroups(groupMoments,p,tile.samplingConfidence[p],color,withRisk?&edgeRisk:nullptr);
            if(halo)(*halo)[index]=RemainingLookHalo(observations,color,3);
            for(unsigned c=0;c<3;++c) {
                auto blended=color[c];
                if(!blended.valid) {
                    blended=nativeFallback.Read(fallbackRequest,data,sx,sy,c,shares,error);
                    if(!error.empty())return false;
                }
                valid&=blended.valid;clipped|=blended.clipped;didFallback|=blended.fallback;
                // A finite unclipped display fallback ranks below clipping or
                // missing data, regardless of its persisted numeric ID.
                const auto rank=[](MeasurementFallbackReason r) {
                    return r==MeasurementFallbackReason::UnclippedExposure?1u:unsigned(r);
                };
                if(rank(blended.fallbackReason)>rank(reason))reason=blended.fallbackReason;
                minSupport=std::min(minSupport,float(blended.support));maxVariance=std::max(maxVariance,float(blended.measurementVariance));
                maxUncertainty=std::max(maxUncertainty,float(blended.uncertaintyVariance));
                raw->linearFloatBuffer[index*3+c]=std::isfinite(blended.value)?float(blended.value):0;
                for(std::size_t g=0;g<groups;++g)actual[core*groups+g]+=float(blended.actual[g]/3);
            }
            (*variance)[index]=maxVariance;(*support)[index]=minSupport;(*validity)[index]=valid;
            (*uncertainty)[index]=maxUncertainty;
            (*clipping)[index]=clipped;
            (*rejection)[index]=(*native.multiFrameMeasurementSidecars->localRejection)[nativeIndex];
            (*fallback)[index]=std::uint8_t(reason);
            result.invalidSamples+=!valid&&!clipped;result.fallbackSamples+=didFallback;result.unrecoverableSamples+=clipped;
            // Area reduction of the evaluated output, including its actual
            // contributions. Never run a different lower-quality merge.
            const unsigned stride=unsigned(preview.sensorStepX);
            {
                const auto q=std::size_t(sy/stride)*preview.width+sx/stride;
                if(q<preview.guideEv.size()) {
                    ++previewCounts[q];
                    for(unsigned c=0;c<3;++c)preview.resultRgb[q*3+c]+=raw->linearFloatBuffer[index*3+c];
                    for(std::size_t g=0;g<groups;++g)preview.contributions[q*groups+g]+=actual[core*groups+g];
                    preview.diagnostics[q]|=(didFallback?Preview::Fallback:0)|(!valid&&!clipped?Preview::Invalid:0)|(clipped?Preview::Unrecoverable:0)|
                        (reason==MeasurementFallbackReason::ShortestExposure?Preview::ShortestExposure:0)|
                        (reason==MeasurementFallbackReason::FixedReference?Preview::FixedReference:0);
                }
            }
        }
        if(request.evidenceStream)request.evidenceStream->Tile(request,ProcessingStage::Reconstruction,left,top,tw,th,[&](unsigned x,unsigned y) {
            PresentationSample s;const auto index=std::size_t(y)*width+x;
            s.rgb={raw->linearFloatBuffer[index*3],raw->linearFloatBuffer[index*3+1],raw->linearFloatBuffer[index*3+2]};
            const auto group=PresentationGroup(request);
            s.first=actual[(std::size_t(y-top)*tw+x-left)*groups+group];
            const auto sx=std::min(data.width-1,unsigned((x+.5)/scale)),sy=std::min(data.height-1,unsigned((y+.5)/scale));
            const auto ev=result.analysis->guideEv[(sy/2)*(data.width/2)+sx/2];
            s.second=float(Evaluate(request.recipe.automatic?result.analysis->suggestion:request.recipe.knots,ev)[group]);
            s.known=(*validity)[index]!=0;return s;
        });
        Stack::Storage::ScratchBudget::Output file(inspection->directory/(std::to_string(left/tileSide)+"-"+std::to_string(top/tileSide)+".bin"),std::ios::binary);
        file.write(reinterpret_cast<const char*>(actual.data()),std::streamsize(actual.size()*sizeof(float)));
        if(!file){error="Could not write super-resolution inspection data.";return false;}
        inspection->checksums[{left/tileSide,top/tileSide}]=Stack::NodeMath::Sha256ContentIdentity(
            std::vector<std::string_view>{std::string_view(reinterpret_cast<const char*>(actual.data()),actual.size()*sizeof(float))});
        ReportPresentation(request,ProcessingStage::Reconstruction,std::uint64_t(top)*width+std::uint64_t(left+tw)*th,pixels,{},std::to_string(width)+" x "+std::to_string(height));
        if(request.reportProgress)request.reportProgress(.90+.10*double(std::uint64_t(top)*width+std::uint64_t(left+tw)*th)/pixels,"Reconstructing super-resolution "+std::to_string(scale)+"x");
    }
    if(request.evidenceStream)request.evidenceStream->Flush(request);
    for(std::size_t q=0;q<previewCounts.size();++q)if(previewCounts[q]) {
        for(unsigned c=0;c<3;++c)preview.resultRgb[q*3+c]/=previewCounts[q];
        for(std::size_t g=0;g<groups;++g)preview.contributions[q*groups+g]/=previewCounts[q];
    }
    auto evidence=std::make_shared<RawImageData::MultiFrameMeasurementSidecars>();
    evidence->variance=variance;evidence->effectiveSupport=support;evidence->validity=validity;evidence->clipping=clipping;
    evidence->fusionUncertaintyVariance=uncertainty;
    evidence->localRejection=rejection;evidence->fallbackReason=fallback;
    evidence->originalFrameIds=native.multiFrameMeasurementSidecars->originalFrameIds;evidence->evidenceIdentitySha256=metadata.sourceContentSha256;
    raw->multiFrameMeasurementSidecars=evidence;
    analysis.estimatedPeakResidentBytes=std::max(analysis.estimatedPeakResidentBytes,memoryPlan.peakBytes);
    analysis.diagnostics.push_back(memoryPlan.message);
    analysis.stageSeconds["super_resolution"]=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
    analysis.diagnostics.push_back("Super-resolution "+std::to_string(scale)+"x / GPU verified against scalar probes / measured Bayer phase bins "+std::to_string(diversity)+" of 16.");
    if(!diverse)analysis.diagnostics.push_back("Limited sampling diversity. Additional resolved detail is limited.");
    result.lookHaloFraction=std::move(halo);
    result.raw=raw;result.preview=std::move(preview);result.reconstructionInspection=inspection;
    result.message=(adaptive?autoDecision:"Super-resolution "+std::to_string(int(scale))+"x ready.")+
        " "+std::to_string(width)+" x "+std::to_string(height)+".";
    return true;
}
}
