#include "TemporalGpu.h"
#include "TemporalGpuShaders.h"
#include "TemporalSourceInput.h"
#include "PreparedRegion.h"
#include "Renderer/GLHelpers.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <limits>
#include <utility>

#ifndef GL_BUFFER_UPDATE_BARRIER_BIT
#define GL_BUFFER_UPDATE_BARRIER_BIT 0x00000200
#endif
#ifndef GL_SHADER_STORAGE_BUFFER_BINDING
#define GL_SHADER_STORAGE_BUFFER_BINDING 0x90D3
#endif
#ifndef GL_MAX_SHADER_STORAGE_BLOCK_SIZE
#define GL_MAX_SHADER_STORAGE_BLOCK_SIZE 0x90DE
#endif
namespace Raw::Bracketing {
namespace {
using TemporalInput::Mapping;
using TemporalInput::Tap;
struct GpuObservation {
    double value,variance,headroom,support,fallback,exposure,measurement,uncertainty;
    std::uint32_t flags;
    float confirmedClipFloor;
};
struct Parameters {std::array<double,24> values{};std::uint32_t failed=0,padding=0;};
static_assert(sizeof(Tap)==16&&sizeof(Mapping)==80&&sizeof(GpuObservation)==72&&sizeof(Parameters)==200);
constexpr std::size_t accumulatorBytes=176;
constexpr int startGroup=1,finishGroup=2,radiancePilot=4;
using FusionClock=std::chrono::steady_clock;
double Elapsed(FusionClock::time_point start){return std::chrono::duration<double>(FusionClock::now()-start).count();}
struct FusionTiming {
    double combine=0,admission=0,prepare=0,glCall=0,glOwner=0,upload=0,readback=0,unpack=0;
    void Add(const FusionTiming& t){
        combine+=t.combine;admission+=t.admission;prepare+=t.prepare;glCall+=t.glCall;
        glOwner+=t.glOwner;upload+=t.upload;readback+=t.readback;unpack+=t.unpack;
    }
};
struct Bindings {
    GLint program=0,buffer=0;std::array<GLint,6> indexed{};
    Bindings(){glGetIntegerv(GL_CURRENT_PROGRAM,&program);glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&buffer);
        for(unsigned i=0;i<indexed.size();++i)glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,i,&indexed[i]);}
    ~Bindings(){for(unsigned i=0;i<indexed.size();++i)glBindBufferBase(GL_SHADER_STORAGE_BUFFER,i,indexed[i]);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,buffer);glUseProgram(program);}
};
bool Check(std::string& error){auto code=glGetError();if(code==GL_NO_ERROR)return true;
    error="Capture combining GPU operation failed (OpenGL "+std::to_string(code)+").";return false;}
bool Canceled(const ProcessingRequest& r){return r.shouldCancel&&r.shouldCancel();}
Parameters SourceParameters(const PreparedSource& s){
    Parameters p;
    for(unsigned c=0;c<4;++c){const auto& n=s.noise.sites[c];
        p.values[c*4]=n.shotScale;p.values[c*4+1]=n.offsetVariance;
        p.values[c*4+2]=n.residualModelTau0;p.values[c*4+3]=n.residualModelTau1;
        p.values[20+c]=s.frame.calibration.usableSpanByCfaSite[c];}
    p.values[16]=s.scale;p.values[17]=s.scaleVariance;p.values[18]=s.detailPreference;return p;
}
bool ValidSource(const PreparedSource& s){
    if(s.noise.quality==Mfd::NoiseModelQuality::Unavailable||s.noise.preparedFrameCacheKey!=s.frame.cacheKey||
        !std::isfinite(s.scale)||s.scale<=0||!std::isfinite(s.scaleVariance)||s.scaleVariance<0)return false;
    for(unsigned c=0;c<4;++c)if(!Mfd::ValidateSiteNoiseProfile(s.noise.sites[c])||!s.noise.sites[c].quantizationIncluded||
        !std::isfinite(s.frame.calibration.usableSpanByCfaSite[c])||s.frame.calibration.usableSpanByCfaSite[c]<=0)return false;
    return true;
}
// Copy rows directly from immutable prepared tiles. Source samples are neither
// filtered nor converted; the only padding is outside the physical sensor.
bool ValidOutput(const GpuObservation& p){
    // Unsupported/clipped fallbacks retain a negative measurement sentinel.
    // FALLBACK_REJECTED (32) is valid transient provenance, stripped by Unpack.
    // Finite inputs alone do not guarantee finite GPU arithmetic or readback.
    return std::isfinite(p.value)&&std::isfinite(p.variance)&&p.variance>=0&&
        std::isfinite(p.support)&&p.support>=0&&std::isfinite(p.measurement)&&
        (p.support<=0||p.measurement>=0)&&std::isfinite(p.uncertainty)&&p.uncertainty>=0&&
        std::isfinite(p.headroom)&&p.headroom>=0&&p.headroom<=1&&
        std::isfinite(p.fallback)&&std::isfinite(p.exposure)&&p.exposure>=0&&(p.flags&~63u)==0&&
        std::isfinite(p.confirmedClipFloor)&&p.confirmedClipFloor>=0;
}
Observation Unpack(const GpuObservation& p){
    Observation o;o.value=p.value;o.variance=p.variance;o.headroom=p.headroom;o.support=p.support;
    o.fallback=p.fallback;o.exposure=p.exposure;o.measurementVariance=p.measurement;o.uncertaintyVariance=p.uncertainty;
    o.finite=(p.flags&1)!=0;o.clipped=(p.flags&2)!=0;o.localRejected=(p.flags&4)!=0;
    o.fixedReference=(p.flags&8)!=0;o.fallbackClipped=(p.flags&16)!=0;
    o.confirmedClipFloor=p.confirmedClipFloor;return o;
}
}
class TemporalGpu::Impl {
public:
    explicit Impl(const ProcessingRequest& request):execute(request.executeOpenGlTask){
        budget=std::min<std::uint64_t>(512ull*1024*1024,request.memoryBudgetBytes/4);
        if(!request.preferGpuCombining){reason="GPU capture combining is required but disabled by the processing request.";return;}
        if(!execute){reason="GPU capture combining is required, but the compute context is unavailable.";return;}
        std::string error;
        try {available=execute([&](std::string& e){
            if(!glDispatchCompute||!glGetBufferSubData||!glBindBufferBase||!glMemoryBarrier){e="OpenGL compute is unavailable.";return false;}
            Bindings restore;GLint limit=0;glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE,&limit);blockLimit=std::max(0,limit);
            const char* kernels[]={TemporalShaders::Prepare,TemporalShaders::Sample.c_str(),TemporalShaders::Accumulate.c_str(),
                TemporalShaders::Finish,TemporalShaders::SampleAccumulate.c_str(),TemporalShaders::ResolvePilot};
            const char* uniforms[]={"target","region","sensor","sites","aligned","reference","useBands","localGuide","groupIndex","groupCount","initializeGuide","predictedHeadroom","fusionPass"};
            for(unsigned i=0;i<programs.size();++i){const std::string shader=std::string(TemporalShaders::Common)+kernels[i];
                programs[i]=GLHelpers::CreateComputeProgram(shader.c_str());if(!programs[i]){e="Capture combining shader could not compile.";return false;}
                for(unsigned j=0;j<uniformLocations[i].size();++j)uniformLocations[i][j]=glGetUniformLocation(programs[i],uniforms[j]);}
            return Check(e);
        },error);}catch(const std::exception& e){error=e.what();}
        catch(...){error="GPU capture combining initialization failed with an unknown error.";}
        if(!available)reason=error.empty()?"GPU capture combining is unavailable.":error;
    }
    struct Workspace {
        std::array<GLuint,6> buffers{};
        std::array<std::size_t,6> sizes{};
        std::uint64_t reserved=0;
    };
    bool Retire(Workspace work,std::string& error){
        if(!work.reserved)return true;
        bool ok=true;
        if(std::any_of(work.buffers.begin(),work.buffers.end(),[](GLuint b){return b!=0;})){
            try{ok=execute([&](std::string& e){Bindings restore;
                glDeleteBuffers(GLsizei(work.buffers.size()),work.buffers.data());return Check(e);},error);}
            catch(const std::exception& e){ok=false;error=e.what();}
            catch(...){ok=false;error="Unknown GPU workspace cleanup error.";}
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            if(ok)resident-=work.reserved;
            else {
                // Unknown deletion outcome must not create fictitious capacity.
                if(poolError.empty())poolError="GPU workspace cleanup failed: "+
                    (error.empty()?std::string("context executor refused cleanup."):error);
                error=poolError;
            }
        }
        wake.notify_all();return ok;
    }
    bool Release(Workspace& work,bool reusable,std::string& error){
        Workspace retiring=std::exchange(work,Workspace{});
        {
            std::lock_guard<std::mutex> lock(mutex);
            if(reusable&&operations>0&&poolError.empty()&&!idle.reserved){
                idle=std::move(retiring);wake.notify_all();return true;
            }
        }
        return Retire(std::move(retiring),error);
    }
    bool Acquire(Workspace& work,const std::array<std::size_t,6>& sizes,
        const ProcessingRequest& request,std::uint64_t limit,std::string& error){
        std::uint64_t required=0;for(auto bytes:sizes)required+=bytes;
        for(;;){
            if(Canceled(request)){error="Canceled";return false;}
            Workspace retiring;
            {
                std::unique_lock<std::mutex> lock(mutex);
                if(!poolError.empty()){error=poolError;return false;}
                if(operations>0&&idle.reserved&&resident<=limit&&
                    std::equal(sizes.begin(),sizes.end(),idle.sizes.begin(),std::less_equal<std::size_t>{})){
                    work=std::exchange(idle,Workspace{});++reuses;return true;
                }
                // A different-sized idle lease must never pin admission capacity.
                if(idle.reserved)retiring=std::exchange(idle,Workspace{});
                else if(resident+required<=limit){
                    work.sizes=sizes;work.reserved=required;
                    resident+=required;peak=std::max(peak,resident);return true;
                }else {wake.wait_for(lock,std::chrono::milliseconds(20));continue;}
            }
            if(!Retire(std::move(retiring),error))return false;
        }
    }
    void BeginOperation(){std::lock_guard<std::mutex> lock(mutex);++operations;}
    bool EndOperation(std::string& error){
        Workspace retiring;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if(--operations==0)retiring=std::exchange(idle,Workspace{});
        }
        const bool retired=Retire(std::move(retiring),error);
        std::lock_guard<std::mutex> lock(mutex);
        if(!poolError.empty()){error=poolError;return false;}
        return retired;
    }
    ~Impl(){
        std::string ignored;
        try{Retire(std::exchange(idle,Workspace{}),ignored);}catch(...){}
        if(!execute)return;
        try{execute([&](std::string&){for(auto p:programs)if(p)glDeleteProgram(p);return true;},ignored);}catch(...){}
    }
    struct Tile : Workspace {
        Impl& owner;const ProcessingRequest& request;
        FusionTiming timing;
        Tile(Impl& o,const ProcessingRequest& r):owner(o),request(r){}
        ~Tile(){std::string ignored;try{owner.Release(*this,false,ignored);}catch(...) {}}
        bool Finish(std::string& error){return owner.Release(*this,true,error);}
        bool Run(const Raw::OpenGlTask& task,std::string& error){
            if(Canceled(request)){error="Canceled";return false;}
            const auto start=FusionClock::now();
            const bool ok=owner.execute([&](std::string& e){
                const auto entered=FusionClock::now();bool success;
                {Bindings restore;success=task(e)&&Check(e);}
                timing.glOwner+=Elapsed(entered);return success;
            },error);
            timing.glCall+=Elapsed(start);
            if(!ok&&error.empty())error="GPU capture combining did not complete.";
            return ok;
        }
        void Allocate(unsigned slot,std::size_t bytes){glBindBuffer(GL_SHADER_STORAGE_BUFFER,buffers[slot]);
            glBufferData(GL_SHADER_STORAGE_BUFFER,GLsizeiptr(bytes),nullptr,GL_DYNAMIC_DRAW);}
        void Upload(unsigned slot,std::size_t bytes,const void* data){const auto start=FusionClock::now();
            glBindBuffer(GL_SHADER_STORAGE_BUFFER,buffers[slot]);glBufferSubData(GL_SHADER_STORAGE_BUFFER,0,GLsizeiptr(bytes),data);
            timing.upload+=Elapsed(start);}
        void Read(unsigned slot,std::size_t offset,std::size_t bytes,void* data){
            const auto start=FusionClock::now();glBindBuffer(GL_SHADER_STORAGE_BUFFER,buffers[slot]);
            glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,GLintptr(offset),GLsizeiptr(bytes),data);timing.readback+=Elapsed(start);}
        void Bind(){for(unsigned i=0;i<buffers.size();++i)glBindBufferBase(GL_SHADER_STORAGE_BUFFER,i,buffers[i]);}
        void Dispatch(unsigned programIndex,int left,int top,int width,int height,const PreparedDataset& data,
            int sx,int sy,int sw,int sh,const PreparedSource& source,bool aligned,bool bands,bool local,
            bool initializeGuide=true,bool predictedHeadroom=false,int fusionPass=0){
            const auto program=owner.programs[programIndex];const auto& locations=owner.uniformLocations[programIndex];
            Bind();glUseProgram(program);
            glUniform4i(locations[0],left,top,width,height);
            glUniform4i(locations[1],sx,sy,sw,sh);
            glUniform2i(locations[2],data.width,data.height);
            Mfd::CfaLayout layout;Mfd::CfaLayout::TryCreate(source.frame.activeCfaPattern,layout);
            glUniform4i(locations[3],int(layout.SiteAt(0,0)),int(layout.SiteAt(1,0)),int(layout.SiteAt(0,1)),int(layout.SiteAt(1,1)));
            glUniform1i(locations[4],aligned);glUniform1i(locations[5],&source==&data.sources[data.origin]);
            glUniform1i(locations[6],bands);glUniform1i(locations[7],local);
            glUniform1i(locations[8],0);glUniform1i(locations[9],1);glUniform1i(locations[10],initializeGuide);
            glUniform1i(locations[11],predictedHeadroom);
            glUniform1i(locations[12],fusionPass);
            glDispatchCompute((width*height+63)/64,1,1);glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT|GL_BUFFER_UPDATE_BARRIER_BIT);
        }
        bool Status(std::string& e){std::uint32_t failure=0;Read(5,192,4,&failure);
            if(failure){e=(failure&2u)?"A GPU capture observation produced an invalid shared radiance pilot.":
                "A GPU capture sample exceeded its uploaded region.";return false;}return true;}
    };
    bool Combine(const ProcessingRequest& request,const PreparedDataset& data,const Mfd::PreparedRawTile& origin,
        bool detailFusion,std::vector<std::vector<Observation>>& groups,std::string& error){
        const auto fail=[&](const std::string& why){
            error=why.empty()?"GPU capture combining failed.":why;return false;};
        if(Canceled(request))return fail("Canceled");
        if(!available)return fail(reason);
        if(!request.preferGpuCombining)return fail("GPU capture combining is required but disabled by the processing request.");
        for(const auto& s:data.sources)if(s.enabled&&!ValidSource(s))
            return fail("GPU capture combining cannot use a source with invalid or unsupported noise, exposure, or calibration data.");
        if(!origin.extent.width||!origin.extent.height||origin.originX>data.width||origin.originY>data.height||
            origin.extent.width>data.width-origin.originX||origin.extent.height>data.height-origin.originY||
            data.width>unsigned(std::numeric_limits<int>::max()-16)||data.height>unsigned(std::numeric_limits<int>::max()-16))
            return fail("GPU capture combining received an invalid reference region.");
        const int left=int(origin.originX),top=int(origin.originY),width=int(origin.extent.width),height=int(origin.extent.height);
        const auto originCount=std::size_t(width)*height;
        if(origin.normalizedMosaic.size()!=originCount||origin.comparisonGain.size()!=originCount||origin.sampleFlags.size()!=originCount)
            return fail("GPU capture combining received incomplete reference samples.");
        const auto count=std::size_t(width)*height,maxSource=std::size_t(width+16)*(height+16)*4;
        const auto required=count*(sizeof(Mapping)+32+sizeof(GpuObservation)+accumulatorBytes)+maxSource*sizeof(Tap)+sizeof(Parameters);
        const auto admissionLimit=std::min(budget,request.memoryBudgetBytes/4);
        if(required>admissionLimit||count*accumulatorBytes>blockLimit||maxSource*sizeof(Tap)>blockLimit)
            return fail("GPU capture combining tile exceeds the available workspace or device buffer limit.");
        Tile tile(*this,request);
        const auto started=FusionClock::now();
        const std::array<std::size_t,6> sizes={maxSource*sizeof(Tap),count*sizeof(Mapping),
            count*32,count*sizeof(GpuObservation),count*accumulatorBytes,sizeof(Parameters)};
        if(!Acquire(tile,sizes,request,admissionLimit,error))return false;
        tile.timing.admission=Elapsed(started);
        std::string gpuError;
        if(!tile.buffers[0]){
            if(!tile.Run([&](std::string&){glGenBuffers(GLsizei(tile.buffers.size()),tile.buffers.data());
                for(unsigned slot=0;slot<sizes.size();++slot)tile.Allocate(slot,sizes[slot]);
                return true;},gpuError)){
                if(Canceled(request)){error="Canceled";return false;}return fail(gpuError);}
            std::lock_guard<std::mutex> lock(mutex);++allocations;
        }
        const auto& reference=data.sources[data.origin];std::vector<Tap> referenceTaps;
        // Non-local Prepare samples only target-bounded pilot taps. Only
        // its local scene-gradient stencil needs the four-pixel halo.
        const bool localGuide=request.recipe.alignmentMode==AlignmentMode::AutomaticLocal;
        const int guideHalo=localGuide?4:0;
        if(!TemporalInput::Region(reference,data,left-guideHalo,top-guideHalo,width+2*guideHalo,height+2*guideHalo,
            request,referenceTaps,error,&origin))return false;
        TemporalInput::SourceTile working;
        std::map<const PreparedSource*,TemporalInput::SourceTile> retained;
        std::uint64_t reusedInputs=0;
        std::vector<GpuObservation> output(count);
        // Publish only after every group and final cancellation check succeed.
        std::vector<std::vector<Observation>> pendingGroups(request.recipe.groups.size());
        const auto referenceParameters=SourceParameters(reference);
        const bool refinePilot=std::count_if(data.sources.begin(),data.sources.end(),
            [](const auto& source){return source.enabled;})>1;
        auto allowance=refinePilot?TemporalInput::ReuseAllowance(request,data):0;
        const auto passes=pendingGroups.size()+(refinePilot?1u:0u);
        for(std::size_t pass=0;pass<passes;++pass){
            const bool preliminary=refinePilot&&pass==0;
            const auto g=preliminary?0:pass-(refinePilot?1u:0u);
            const bool bands=!preliminary&&detailFusion&&std::any_of(data.sources.begin(),data.sources.end(),
                [&](const auto& s){return s.enabled&&s.group==g&&s.detailPreference<.999;});
            const auto members=std::count_if(data.sources.begin(),data.sources.end(),
                [&](const auto& s){return s.enabled&&s.group==g;});
            const bool directGroup=!preliminary&&!bands&&members>0;
            // A preliminary all-source pass replaces the reference-only noise
            // pilot with admitted radiance. Group resets preserve that shared
            // estimate and the original scene gradients. A single contributor
            // keeps its established seed instead of weighting its own noise.
            if((pass==0||bands)&&!tile.Run([&](std::string& e){if(pass==0)tile.Upload(0,referenceTaps.size()*sizeof(Tap),referenceTaps.data());
                tile.Upload(5,sizeof(Parameters),&referenceParameters);
                tile.Dispatch(0,left,top,width,height,data,left-guideHalo,top-guideHalo,width+2*guideHalo,height+2*guideHalo,
                    reference,false,false,localGuide,pass==0);
                // Later groups only clear sums; Prepare cannot sample or set
                // failed when initializeGuide is false. Avoid a blocking flag
                // readback here. The final Status still checks every Sample.
                return pass>0||tile.Status(e);},gpuError))break;
            // The guide now resides in its SSBO and later groups reuse it.
            // Release the CPU-only staging copy before loading source regions.
            if(pass==0)std::vector<Tap>().swap(referenceTaps);
            if(!preliminary&&members==0){
                if(Canceled(request)){error="Canceled";return false;}
                // No contributor can change a finished empty accumulator.
                // Value initialization produces the same unsupported observation.
                pendingGroups[g].resize(count);
                continue;
            }
            std::size_t ordinal=0;
            for(const auto& source:data.sources){
                if(!source.enabled||(!preliminary&&source.group!=g))continue;
                if(Canceled(request)){error="Canceled";return false;}
                const bool aligned=source.alignmentDiagnostic.model!=CaptureAlignment::Model::Identity||
                    (&source!=&reference&&source.alignmentDiagnostic.localApplied);
                auto found=retained.find(&source);
                if(found==retained.end()) {
                    const auto start=FusionClock::now();
                    if(!TemporalInput::Prepare(request,data,source,origin,aligned,maxSource,working,error))return false;
                    tile.timing.prepare+=Elapsed(start);
                }
                const auto& input=found==retained.end()?working:found->second;
                const auto sx=input.x,sy=input.y,sw=input.width,sh=input.height;
                const bool exclusions=!source.reviewExclusions.empty();
                auto parameters=SourceParameters(source);
                if(exclusions)parameters.values[19]=1;
                ++ordinal;
                const int fusionPass=preliminary?radiancePilot:directGroup?
                    ((ordinal==1?startGroup:0)|(ordinal==std::size_t(members)?finishGroup:0)):0;
                if(!tile.Run([&](std::string&){tile.Upload(0,input.taps.size()*sizeof(Tap),input.taps.data());
                    if(aligned||exclusions)tile.Upload(1,count*sizeof(Mapping),input.mapping.data());tile.Upload(5,192,&parameters);
                    if(bands){
                        tile.Dispatch(1,left,top,width,height,data,sx,sy,sw,sh,source,aligned,true,false,false,refinePilot);
                        tile.Dispatch(2,left,top,width,height,data,sx,sy,sw,sh,source,aligned,true,false);
                    }else tile.Dispatch(4,left,top,width,height,data,sx,sy,sw,sh,source,aligned,false,false,false,
                        refinePilot&&!preliminary,fusionPass);
                    return true;},gpuError))break;
                if(found!=retained.end()) {
                    ++reusedInputs;
                    retained.erase(found);
                } else if(preliminary&&(&source!=&reference||aligned)) {
                    // Entries are consumed once by their own exposure group.
                    const auto bytes=working.Bytes()+128; // map node and allocator overhead
                    if(bytes<=allowance) {
                        retained.emplace(&source,std::move(working));
                        allowance-=bytes;
                    }
                }
            }
            if(!gpuError.empty())break;
            if(preliminary){
                if(!tile.Run([&](std::string& e){
                    tile.Dispatch(5,left,top,width,height,data,0,0,1,1,reference,false,false,false,false);
                    return tile.Status(e);},gpuError))break;
                continue;
            }
            if(!tile.Run([&](std::string& e){if(!directGroup)tile.Dispatch(3,left,top,width,height,data,0,0,1,1,reference,false,bands,false);
                tile.Read(3,0,count*sizeof(GpuObservation),output.data());return tile.Status(e);},gpuError))break;
            const auto unpackStart=FusionClock::now();
            auto& group=pendingGroups[g];group.resize(count);
            for(std::size_t i=0;i<count;++i){
                if(!ValidOutput(output[i]))return fail("GPU capture combining produced an invalid or non-finite observation in group "+
                    std::to_string(g+1)+" at ("+std::to_string(left+i%width)+", "+std::to_string(top+i/width)+").");
                group[i]=Unpack(output[i]);
            }
            tile.timing.unpack+=Elapsed(unpackStart);
        }
        if(Canceled(request)){error="Canceled";return false;}
        if(!gpuError.empty())return fail(gpuError);
        if(!tile.Finish(error))return false;
        if(Canceled(request)){error="Canceled";return false;}
        tile.timing.combine=Elapsed(started);
        {std::lock_guard<std::mutex> lock(mutex);++gpuTiles;sourceInputReuses+=reusedInputs;timing.Add(tile.timing);}
        groups.swap(pendingGroups);
        return true;
    }
    void Report(BracketingAnalysis& analysis)const{
        std::lock_guard<std::mutex> lock(mutex);
        auto& stages=analysis.stageSeconds;
        stages["fusion_combine_worker_seconds"]=timing.combine;
        stages["fusion_workspace_admission_worker_seconds"]=timing.admission;
        stages["fusion_source_prepare_worker_seconds"]=timing.prepare;
        stages["fusion_gl_queue_and_handoff_worker_seconds"]=timing.glCall-timing.glOwner;
        stages["fusion_gl_context_seconds"]=timing.glOwner;
        stages["fusion_gl_upload_seconds"]=timing.upload;
        stages["fusion_gl_readback_seconds"]=timing.readback;
        stages["fusion_unpack_worker_seconds"]=timing.unpack;
        analysis.diagnostics.push_back("Capture combining: "+std::to_string(gpuTiles)+" GPU tiles; GPU-only double-precision resampling, uncertainty and temporal/detail fusion; GPU peak reservation "+std::to_string(peak/(1024*1024))+" MiB; current reservation "+std::to_string(resident/(1024*1024))+
            " MiB; workspace allocations "+std::to_string(allocations)+", reuses "+std::to_string(reuses)+"."+
            " Reused prepared source regions between passes "+std::to_string(sourceInputReuses)+" times."+
            " Multi-capture estimates use a shared radiance pilot before final noise and headroom weighting."+
            (reason.empty()?"":" "+reason));
    }
    Raw::OpenGlTaskExecutor execute;std::array<GLuint,6> programs{};
    std::array<std::array<GLint,13>,6> uniformLocations{};bool available=false;
    std::uint64_t budget=0,blockLimit=0,resident=0,peak=0,gpuTiles=0;
    Workspace idle;std::size_t operations=0;
    FusionTiming timing;
    std::uint64_t allocations=0,reuses=0,sourceInputReuses=0;
    mutable std::mutex mutex;std::condition_variable wake;std::string reason,poolError;
};
TemporalGpu::TemporalGpu(const ProcessingRequest& r):impl_(std::make_unique<Impl>(r)){}
TemporalGpu::~TemporalGpu()=default;
TemporalGpu::Operation::Operation(TemporalGpu& owner):owner_(&owner){owner_->impl_->BeginOperation();}
TemporalGpu::Operation::~Operation(){std::string ignored;try{Finish(ignored);}catch(...) {}}
bool TemporalGpu::Operation::Finish(std::string& error){
    if(!owner_)return true;
    auto* owner=std::exchange(owner_,nullptr);return owner->impl_->EndOperation(error);
}
TemporalGpu::WorkspaceStats TemporalGpu::Workspaces()const{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return {impl_->resident,impl_->peak,impl_->allocations,impl_->reuses,impl_->operations,impl_->idle.reserved!=0};
}
bool TemporalGpu::Available()const{std::string error;return Ready(error);}
bool TemporalGpu::Ready(std::string& error)const{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if(!impl_->poolError.empty()){error=impl_->poolError;return false;}
    if(impl_->available)return true;
    error=impl_->reason.empty()?"GPU capture combining is unavailable.":impl_->reason;
    return false;
}
bool TemporalGpu::Combine(const ProcessingRequest& r,const PreparedDataset& d,const Mfd::PreparedRawTile& t,
    bool detail,std::vector<std::vector<Observation>>& groups,std::string& e){
    try{
        if(impl_->Combine(r,d,t,detail,groups,e))return true;
        if(e.empty())e="GPU capture combining failed while reading prepared source data.";
    }
    catch(const std::exception& failure){e="GPU capture combining failed: "+std::string(failure.what());}
    catch(...){e="GPU capture combining failed with an unknown error.";}
    return false;
}
void TemporalGpu::Report(BracketingAnalysis& a)const{impl_->Report(a);}
}
