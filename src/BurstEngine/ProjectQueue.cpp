#include "ProjectQueue.h"
#include "BatchInternal.h"
#include "QueueCapacity.h"
#include "SingleImageBatch.h"
#include "Raw/MultiFrameDenoise/MemoryPolicy.h"
#include "Raw/RawGalleryInputPolicy.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <iterator>
#include <mutex>
#include <optional>
#include <thread>

namespace Stack::BurstEngine {
namespace {
using Clock=std::chrono::steady_clock;
using QueueCapacity::MiB;
constexpr unsigned MaxLanes=2;

struct Job {
    ProjectTask task;
    BatchExecutionResources resources;
    std::optional<SingleImageInspection> singleImage;
    std::vector<std::filesystem::path> saved;
    std::vector<std::uint64_t> workerBudgets;
    std::uint64_t minimumBudget=0,graphicsReservation=0;
    unsigned cpuReservation=0;
    double lastFraction=0;
    Clock::time_point lastProgress{};
    Clock::time_point nextAttempt{};
    bool soloRetry=false,exclusiveInFlight=false,graphicsRetry=false,graphicsDenoise=false;
    std::string lastWait,admissionError;
    explicit Job(ProjectTask value):task(std::move(value)) {}
};
bool IsCanceled(const Job& job) {return job.task.cancel->load(std::memory_order_relaxed);}

bool FitsMaximumBudget(std::uint64_t required) {
    return required<=QueueCapacity::MaximumHostBytes(Raw::Mfd::QueryPhysicalMemorySnapshot());
}

std::uint64_t ChooseWorkerPool(Job& job,std::uint64_t available,unsigned cpuWorkers) {
    if(job.workerBudgets.empty()){
        const unsigned hardware=std::max(1u,std::thread::hardware_concurrency());
        const auto cpuLimit=std::max(1u,(hardware-1)/MaxLanes);
        const auto preferred=Raw::Bracketing::ResolveBracketingWorkerCount(QueueCapacity::MaxJobBytes,cpuLimit);
        const auto& set=job.task.plan->bursts.front();
        job.workerBudgets.reserve(preferred);
        for(unsigned workers=1;workers<=preferred;++workers){
            const auto bytes=EstimateBatchReservation(set,job.task.options,workers);
            const auto floor=job.task.options.aiAlignment ? 2048*MiB : 512*MiB;
            job.workerBudgets.push_back(std::max(floor,bytes));
        }
    }
    // Per-worker storage increases the estimate monotonically. Pick the
    // largest pool that fits headroom after all active reservations. Return
    // the single-worker requirement even if a concurrent merge must wait.
    const auto firstTooLarge=std::upper_bound(job.workerBudgets.begin(),job.workerBudgets.end(),available);
    const auto count=static_cast<std::uint32_t>(firstTooLarge-job.workerBudgets.begin());
    job.resources.workerLimit=std::max(1u,std::min(cpuWorkers,count));
    return job.workerBudgets[job.resources.workerLimit-1];
}

SelectionResult Analyze(const Job& job,const std::function<void(std::size_t,std::size_t,const std::string&)>& progress) {
    SelectionRequest request;request.shouldCancel=[&]{return IsCanceled(job);};request.reportProgress=progress;
    request.intent=job.task.intent;
    if(request.intent==SelectionIntent::MergeAsOne){
        request.paths=job.task.paths;
        return AnalyzeSelection(request);
    }
    std::vector<SelectionDiagnostic> issues;
    for(const auto& path:job.task.paths){
        if(IsCanceled(job))break;
        std::error_code ec;
        if(!std::filesystem::is_directory(path,ec)){request.paths.push_back(path);continue;}
        const auto start=request.paths.size();
        std::filesystem::directory_iterator entry(path,ec),end;
        for(;!ec&&entry!=end;entry.increment(ec)){
            if(IsCanceled(job))break;
            std::error_code fileError;
            if(RawWorkspace::IsGalleryRawPath(entry->path())&&entry->is_regular_file(fileError))request.paths.push_back(entry->path());
        }
        if(ec)issues.push_back({path,SelectionIssue::Unreadable,ec.message(),{}});
        else if(start==request.paths.size())issues.push_back({path,SelectionIssue::Unsupported,"No supported RAW files in this folder",{}});
    }
    auto result=AnalyzeSelection(request);
    result.skipped.insert(result.skipped.end(),std::make_move_iterator(issues.begin()),std::make_move_iterator(issues.end()));
    return result;
}
}

class ProjectQueue::Impl {
public:
    explicit Impl(HANDLE event):event_(event) {
        try {for(auto& lane:lanes_)lane=std::thread([this]{RunLane();});}
        catch(...){Stop();throw;}
    }
    ~Impl(){Stop();}
    void Submit(ProjectTask task) {
        auto job=std::make_shared<Job>(std::move(task));
        {std::lock_guard lock(mutex_);pending_.push_back(std::move(job));}
        condition_.notify_all();
    }
    void Wake(){
        std::lock_guard lock(mutex_);
        for(auto it=pending_.begin();it!=pending_.end();){
            const auto& job=**it;
            if(!IsCanceled(job)){++it;continue;}
            ProjectUpdate end;end.id=job.task.id;end.reviewOnly=job.task.options.reviewOnly;
            if(job.task.plan||job.task.denoiseRecipe){
                end.batch=std::make_unique<BatchResult>();end.batch->canceled=true;end.batch->outputs=job.saved;
                if(!job.resources.resumeLookManifest.empty())end.batch->lookProjects.push_back(job.resources.resumeLookManifest);
            }else {end.selection=std::make_unique<SelectionResult>();end.selection->canceled=true;}
            Post(std::move(end));it=pending_.erase(it);
        }
        condition_.notify_all();
    }
    std::vector<ProjectUpdate> Drain(){
        std::vector<ProjectUpdate> out;
        std::lock_guard lock(mailMutex_);out.swap(mail_);return out;
    }
private:
    void Stop(){
        {std::lock_guard lock(mutex_);stopping_=true;
            for(const auto& job:running_)job->task.cancel->store(true,std::memory_order_relaxed);
            pending_.clear();}
        condition_.notify_all();
        for(auto& lane:lanes_)if(lane.joinable())lane.join();
    }
    void Post(ProjectUpdate update){
        std::lock_guard lock(mailMutex_);
        // Each job has one producer. Coalesce progress while preserving every
        // terminal result and its order, including when the window is hidden.
        auto it=std::find_if(mail_.rbegin(),mail_.rend(),[&](const auto& old){return old.id==update.id;});
        if(it!=mail_.rend() && !it->selection && !it->batch && it->partialOutputs.empty() &&
           it->lookManifest.empty() && it->retryDetail.empty())*it=std::move(update);
        else mail_.push_back(std::move(update));
        SetEvent(event_);
    }
    void Status(Job& job,WindowPhase phase,std::string detail,double fraction=0,bool throttle=false,
        const std::filesystem::path& savedPath={},const std::filesystem::path& manifest={}){
        // Processor callbacks can arrive on several native workers.
        std::lock_guard lock(progressMutex_);
        const auto now=Clock::now();
        if(throttle&&savedPath.empty()&&manifest.empty()&&now-job.lastProgress<std::chrono::milliseconds(60))return;
        job.lastProgress=now;
        if(throttle)fraction=std::max(fraction,job.lastFraction);
        job.lastFraction=fraction;
        ProjectUpdate update;update.id=job.task.id;update.phase=phase;update.detail=std::move(detail);update.fraction=fraction;
        if(job.singleImage){update.coverWidth=job.singleImage->width;update.coverHeight=job.singleImage->height;}
        if(!savedPath.empty()) update.partialOutputs.push_back(savedPath);
        update.lookManifest=manifest;
        Post(std::move(update));
    }
    void WaitStatus(Job& job,WindowPhase phase,const std::string& detail){
        if(job.lastWait==detail)return;
        job.lastWait=detail;
        Status(job,phase,detail);
    }
    void WaitBudget(Job& job,const char* activity,std::uint64_t required,std::uint64_t available){
        // Bucket displayed headroom so background fluctuations don't wake the
        // renderer. Admission itself always uses exact current bytes.
        const auto usableMiB=(available/MiB/64)*64;
        const auto neededMiB=required/MiB+(required%MiB!=0);
        const auto usable=usableMiB?"about "+std::to_string(usableMiB):available?"under 64":"0";
        WaitStatus(job,WindowPhase::WaitingForMemory,std::string(activity)+" needs "+
            std::to_string(neededMiB)+" MiB ("+usable+" MiB usable)");
    }
    std::shared_ptr<Job> Take(){
        std::unique_lock lock(mutex_);
        while(!stopping_){
            if(pending_.empty()){condition_.wait(lock);continue;}
            const auto memory=Raw::Mfd::QueryPhysicalMemorySnapshot();
            std::uint64_t reserved=0,graphicsReserved=0;
            unsigned cpuReserved=0;
            bool exclusive=false,denoiseLaneInUse=false,deviceDenoise=false;
            for(const auto& active:running_){
                reserved+=active->resources.memoryBudgetBytes;
                graphicsReserved+=active->graphicsReservation;
                cpuReserved+=active->cpuReservation;
                exclusive|=active->exclusiveInFlight;
                denoiseLaneInUse|=bool(active->task.denoiseRecipe);
                deviceDenoise|=active->graphicsDenoise;
            }
            const auto available=QueueCapacity::HostBytes(memory,reserved);
            const auto maximum=QueueCapacity::MaximumHostBytes(memory);
            const auto cpu=cpu_.Sample();
            const auto laneLimit=std::max(1u,(cpu.processors-1)/MaxLanes);
            const auto cpuWorkers=std::min(laneLimit,cpu.AvailableWorkers(cpuReserved));
            bool refreshGraphics=false;
            for(auto it=pending_.begin();it!=pending_.end();++it){
                auto job=*it;
                if(IsCanceled(*job)){
                    pending_.erase(it);running_.push_back(job);return job;
                }
                const bool merge=bool(job->task.plan);
                const bool inspection=bool(job->task.denoiseRecipe) && !job->singleImage;
                job->graphicsDenoise=job->singleImage && job->singleImage->usesDirectMl;
                // Original selection analysis, including optional discovery,
                // inspects one capture at a time before dimensions are known.
                std::uint64_t need=inspection ? 64*MiB : 512*MiB;
                if(merge)need=ChooseWorkerPool(*job,available,cpuWorkers);
                else if(job->singleImage)need=job->singleImage->requiredBytes;
                const auto minimum=std::max(job->minimumBudget,merge ? job->workerBudgets.front() : need);
                if(minimum>maximum){
                    job->admissionError="The estimated minimum processing memory is "+std::to_string(minimum/MiB)+
                        " MiB. This system can budget at most "+std::to_string(maximum/MiB)+" MiB for one job.";
                    pending_.erase(it);running_.push_back(job);return job;
                }
                if(available<minimum){
                    if (!memory.valid || !memory.commitLimitKnown)
                        WaitStatus(*job,WindowPhase::WaitingForMemory,"Waiting for Windows memory information");
                    else WaitBudget(*job,merge?"Merge":job->singleImage?"Denoise":"Reading captures",minimum,available);
                    continue;
                }
                if(exclusive){
                    WaitStatus(*job,WindowPhase::Queued,"Queued behind a processing retry");
                    continue;
                }
                if(job->soloRetry && !running_.empty()){
                    WaitStatus(*job,WindowPhase::Queued,"Retry queued until other jobs finish");
                    continue;
                }
                if(job->task.denoiseRecipe&&denoiseLaneInUse)continue;
                if(Clock::now()<job->nextAttempt)continue;
                if(!cpuWorkers){
                    WaitStatus(*job,WindowPhase::Queued,cpu.sampling ? "Checking available CPU time" : "Queued for available CPU time");
                    continue;
                }
                const auto reservation=job->soloRetry ? available : std::max(need,minimum);
                job->graphicsReservation=0;
                if((merge && deviceDenoise) || (job->graphicsDenoise && graphicsReserved)){
                    WaitStatus(*job,WindowPhase::Queued,"Queued for the graphics processor");
                    continue;
                }
                if(merge){
                    if(Clock::now()-graphicsSampled_>std::chrono::milliseconds(750)){
                        refreshGraphics=!readingGraphics_;
                        if(refreshGraphics)break;
                        continue;
                    }
                    const auto gpu=QueueCapacity::Graphics(graphics_,reservation,graphicsReserved);
                    if(!gpu.fits){
                        WaitStatus(*job,WindowPhase::Queued,graphics_.queryAvailable ?
                            "Queued for graphics memory" : "Queued for the active graphics job");
                        continue;
                    }
                    job->graphicsReservation=gpu.reservation;
                }
                job->cpuReservation=merge ? job->resources.workerLimit : 1;
                job->resources.memoryBudgetBytes=reservation;
                job->resources.minimumMemoryBytes=merge ? minimum : 0;
                job->exclusiveInFlight=job->soloRetry;
                job->resources.folders=job->task.folders;
                pending_.erase(it);running_.push_back(job);job->lastWait.clear();return job;
            }
            if(refreshGraphics){
                // Device creation or an in-flight GL dispatch can take time.
                // Submit, cancel and shutdown retain access to the queue lock.
                readingGraphics_=true;
                lock.unlock();
                Raw::RawGpuMemoryBudgetInput sample;
                try {sample=BatchInternal::QueryProcessingGpuMemory();} catch(const std::exception&) {}
                lock.lock();
                graphics_=sample;graphicsSampled_=Clock::now();readingGraphics_=false;
                condition_.notify_all();
                continue; // Check pending identities, reservations and RAM again.
            }
            // Only blocked queues poll host headroom. Submission, cancellation,
            // another lane retiring, and application shutdown wake immediately.
            condition_.wait_for(lock,cpu.sampling ? std::chrono::milliseconds(200) : std::chrono::milliseconds(2000));
        }
        return {};
    }
    bool Retry(Job& job,BatchResult& result){
        if(result.canceled||IsCanceled(job)||result.failures.empty())return false;
        if(job.singleImage&&!result.outputs.empty())return false;
        if(!std::all_of(result.failures.begin(),result.failures.end(),[](const auto& f){return f.waitingForMemory;}))return false;
        job.minimumBudget=0;
        bool graphicsFailure=false;
        for(const auto& failure:result.failures){
            if(failure.preflightPressure){
                job.minimumBudget=std::max(job.minimumBudget,failure.requiredBudget);
                continue;
            }
            auto attempted=failure.attemptedBudget?failure.attemptedBudget:job.resources.memoryBudgetBytes;
            // An exclusive retry must increase the offered allowance, even
            // when headroom fell between admission and per-set preflight.
            if(job.soloRetry)attempted=std::max(attempted,job.resources.memoryBudgetBytes);
            const auto increase=std::max<std::uint64_t>(64*MiB,attempted/8);
            // Test a graphics allocation failure once in an exclusive slot.
            // The CUDA worker can report OOM under its host commit cap and
            // supplies an increased floor. A preceding CPU preflight retry
            // did not test the GPU. DirectML and GL only need exclusive admission.
            if(failure.graphicsMemory&&job.graphicsRetry)return false;
            graphicsFailure|=failure.graphicsMemory;
            const auto needed=failure.graphicsMemory?std::max(512*MiB,failure.requiredBudget):
                (failure.requiredBudget>attempted?failure.requiredBudget:attempted+increase);
            job.minimumBudget=std::max(job.minimumBudget,needed);
        }
        if(!FitsMaximumBudget(job.minimumBudget))return false;
        job.graphicsRetry|=graphicsFailure;
        if(!result.lookProjects.empty()){
            job.resources.resumeLookManifest=result.lookProjects.front();
            job.resources.outputFolder=job.resources.resumeLookManifest.parent_path().parent_path();
        }
        for(std::size_t i=0;i<result.outputs.size();++i){
            const auto& path=result.outputs[i];
            job.saved.push_back(path);
            auto& formats=job.task.options.formats;
            formats.erase(std::remove_if(formats.begin(),formats.end(),[&](const auto format){
                return i<result.writtenFormats.size()?format==result.writtenFormats[i]:path.extension()==TextPath(Output::Extension(format));
            }),formats.end());
        }
        if(!job.saved.empty())job.resources.outputFolder=job.saved.front().parent_path();
        job.soloRetry=true;job.nextAttempt=Clock::now()+std::chrono::seconds(2);
        ProjectUpdate pending;pending.id=job.task.id;pending.phase=WindowPhase::WaitingForMemory;
        pending.detail="Checking memory for retry";pending.retryDetail=result.failures.front().message;
        pending.partialOutputs=result.outputs;
        Post(std::move(pending));
        return true;
    }
    bool Execute(Job& job){
        ProjectUpdate end;end.id=job.task.id;end.reviewOnly=job.task.options.reviewOnly;
        if(!job.task.plan&&!job.task.denoiseRecipe){
            auto result=std::make_unique<SelectionResult>();
            try{
                if(!IsCanceled(job)){
                    if(!job.admissionError.empty())throw std::runtime_error(job.admissionError);
                    Status(job,WindowPhase::Analyzing,job.task.intent==SelectionIntent::MergeAsOne?
                        "Checking selected captures":"Identifying capture sets");
                    *result=Analyze(job,[&](auto done,auto total,const std::string& detail){
                        Status(job,WindowPhase::Analyzing,detail,total?double(done)/total:0,true);
                    });
                }
            }catch(const std::exception& e){result->error=e.what();}
            result->canceled|=IsCanceled(job);end.selection=std::move(result);
        }else{
            auto result=std::make_unique<BatchResult>();
            try{
                if(!IsCanceled(job)){
                    if(!job.admissionError.empty())throw std::runtime_error(job.admissionError);
                    if(job.task.denoiseRecipe&&!job.singleImage){
                        Status(job,WindowPhase::Analyzing,"Reading RAW dimensions");
                        job.singleImage=InspectSingleImage(job.task.paths.at(0),*job.task.denoiseRecipe);
                        if(!FitsMaximumBudget(job.singleImage->requiredBytes))
                            throw std::runtime_error("The image and denoising model need "+
                                std::to_string(job.singleImage->requiredBytes/MiB)+" MiB, exceeding this system's processing budget.");
                        // Return to admission with the actual dimensions. No
                        // full RAW decode or model allocation has happened yet.
                        Status(job,WindowPhase::Queued,"Denoise queued");
                        return true;
                    }
                    Status(job,WindowPhase::Processing,job.singleImage?"Starting denoise":job.task.options.reviewOnly?"Preparing review":"Starting merge");
                    const auto canceled=[&]{return IsCanceled(job);};
                    const auto progress=[&](const BatchProgress& p){Status(job,WindowPhase::Processing,p.detail,p.fraction,true,p.savedPath,p.lookManifest);};
                    *result=job.singleImage
                        ? RunSingleImageBatch(*job.singleImage,*job.task.denoiseRecipe,job.task.options,canceled,progress,job.resources)
                        : RunBatch(*job.task.plan,job.task.options,canceled,progress,job.resources);
                }else result->canceled=true;
                if(Retry(job,*result))return true;
            }catch(const std::exception& e){
                if(IsCanceled(job))result->canceled=true;
                else result->failures.push_back({job.task.denoiseRecipe?"Denoise":"Merge",e.what()});
            }
            if(job.singleImage){end.coverWidth=job.singleImage->width;end.coverHeight=job.singleImage->height;}
            if(result->lookProjects.empty()&&!job.resources.resumeLookManifest.empty())
                result->lookProjects.push_back(job.resources.resumeLookManifest);
            result->outputs.insert(result->outputs.begin(),job.saved.begin(),job.saved.end());end.batch=std::move(result);
        }
        Post(std::move(end));return false;
    }
    void RunLane(){
        while(auto job=Take()){
            const bool retry=Execute(*job);
            {std::lock_guard lock(mutex_);
                running_.erase(std::find(running_.begin(),running_.end(),job));
                if(retry&&!stopping_){
                    // Finish the first inspected RAW before reading headers for
                    // the rest of a large selection. Actual retries yield their place.
                    if(job->singleImage&&!job->soloRetry)pending_.push_front(std::move(job));
                    else pending_.push_back(std::move(job));
                }}
            condition_.notify_all();
        }
    }
    HANDLE event_;
    QueueCapacity::CpuMonitor cpu_;
    Raw::RawGpuMemoryBudgetInput graphics_;
    Clock::time_point graphicsSampled_{};
    bool readingGraphics_=false;
    std::mutex mutex_,mailMutex_,progressMutex_;
    std::condition_variable condition_;
    std::deque<std::shared_ptr<Job>> pending_;
    std::vector<std::shared_ptr<Job>> running_;
    std::vector<ProjectUpdate> mail_;
    bool stopping_=false;
    std::array<std::thread,MaxLanes> lanes_;
};

ProjectQueue::ProjectQueue(HANDLE event):impl_(std::make_unique<Impl>(event)){}
ProjectQueue::~ProjectQueue()=default;
void ProjectQueue::Submit(ProjectTask task){impl_->Submit(std::move(task));}
void ProjectQueue::Wake(){impl_->Wake();}
std::vector<ProjectUpdate> ProjectQueue::Drain(){return impl_->Drain();}
} // namespace Stack::BurstEngine
