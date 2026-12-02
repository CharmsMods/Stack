#include "Batch.h"
#include "BatchInternal.h"
#include "LookProjectInternal.h"
#include "GpuContext.h"
#include "Protocol.h"
#include "Raw/MultiFrameDenoise/MemoryPolicy.h"
#include "QueueCapacity.h"
#include "Renderer/GpuMemoryBudget.h"
#include <algorithm>
#include <chrono>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <string_view>

namespace Stack::BurstEngine {
namespace {
GpuContext& BatchGpu() {
    // One GL owner for resource queries and all processing lanes.
    static GpuContext gpu;
    return gpu;
}
}
namespace BatchInternal {
Raw::RawGpuMemoryBudgetInput QueryProcessingGpuMemory() {
    Raw::RawGpuMemoryBudgetInput memory;
    if (auto execute=BatchGpu().Executor()) {
        std::string error;
        execute([&](std::string&) {
            memory=Renderer::QueryGpuMemoryBudget();
            return true;
        },error);
    }
    return memory;
}
namespace {
std::uint64_t CudaRetryBudget(std::string_view message,std::uint64_t attempted) {
    constexpr std::uint64_t MiB=1024ull*1024;
    auto increase=std::max<std::uint64_t>(64*MiB,attempted/8);
    constexpr std::string_view prefix="Tried to allocate ";
    const auto start=message.find(prefix);
    if(start!=std::string_view::npos){
        const auto end=message.data()+message.size();
        double amount=0;
        const auto parsed=std::from_chars(message.data()+start+prefix.size(),end,amount);
        if(parsed.ec==std::errc{}&&std::isfinite(amount)&&amount>0&&parsed.ptr<end&&*parsed.ptr==' '){
            const std::string_view tail(parsed.ptr+1,end-parsed.ptr-1);
            const auto unit=tail.substr(0,tail.find_first_of(". ,\t\r\n"));
            constexpr std::pair<std::string_view,std::uint64_t> units[]={
                {"GiB",1024*MiB},{"MiB",MiB},{"KiB",1024},{"bytes",1},{"byte",1}};
            for(const auto& [name,scale]:units)if(unit==name){
                // The helper is capped at three quarters of the job allowance.
                // A CUDA allocation can also fail under that host cap.
                const double extra=std::ceil(amount*double(scale)*4./3.);
                if(extra>=double(UINT64_MAX))return UINT64_MAX;
                increase=std::max(increase,static_cast<std::uint64_t>(extra));
                break;
            }
        }
    }
    return increase>UINT64_MAX-attempted?UINT64_MAX:attempted+increase;
}
} // namespace

BatchFailure Failure(std::string set,std::string message,std::uint64_t budget) {
    BatchFailure failure{std::move(set),std::move(message)};
    const auto& text=failure.message;
    // RAW admission returns human-readable errors, including its exact estimate
    // when known. Only resource rejections are eligible for a background retry.
    const auto estimate=text.find("needs an estimated ");
    if(estimate!=std::string::npos&&text.find("the current memory budget is ")!=std::string::npos){
        const char* begin=text.data()+estimate+sizeof("needs an estimated ")-1;
        std::uint64_t mib=0;
        if(std::from_chars(begin,text.data()+text.size(),mib).ec==std::errc{}&&mib<=UINT64_MAX/(1024*1024))
            failure.requiredBudget=mib*1024*1024;
        failure.waitingForMemory=true;
    }else if(text.find("AI alignment needs at least 2 GiB of processing memory")!=std::string::npos){
        failure.waitingForMemory=true;failure.preflightPressure=true;failure.requiredBudget=2ull*1024*1024*1024;
    }else if(text.find("AI alignment: CUDA out of memory")!=std::string::npos){
        failure.graphicsMemory=true;
        failure.requiredBudget=CudaRetryBudget(text,budget);
    }else failure.waitingForMemory=text.find("exceed the available bracketing memory budget")!=std::string::npos||
        text.find("exceeds the available bracketing memory budget")!=std::string::npos||
        text.find("exceed the processing memory allowance")!=std::string::npos||
        text.find("exceeds the preparation memory budget")!=std::string::npos||
        text.find("exceeds the available memory budget")!=std::string::npos||
        text.find("Super-resolution needs approximately ")!=std::string::npos||
        text.find("Host memory could not ")!=std::string::npos||
        text.find(" allocation failed.")!=std::string::npos||
        text.find(" pyramid base could not be allocated.")!=std::string::npos||
        text=="The available output memory budget is too small for this image."||
        text=="The available memory budget is too small to develop this Burst master."||
        text=="Less than 512 MiB is safely available for MFD after the operating reserve."||
        text.find("bad allocation")!=std::string::npos||text.find("std::bad_alloc")!=std::string::npos;
    failure.graphicsMemory|=text.find("DirectML out of memory")!=std::string::npos||
        text.find("failed with OpenGL error 1285.")!=std::string::npos||
        text.find("OpenGL could not allocate ")!=std::string::npos||
        text.find("GPU could not allocate ")!=std::string::npos;
    failure.waitingForMemory|=failure.graphicsMemory;
    failure.attemptedBudget=budget;
    return failure;
}
BatchFailure Failure(const std::string& set,const std::exception& error,std::uint64_t budget) {
    auto out=Failure(set,error.what(),budget);
    if(dynamic_cast<const std::bad_alloc*>(&error))out.waitingForMemory=true;
    if(const auto* os=dynamic_cast<const std::system_error*>(&error)){
        const auto code=os->code();
        if(code==std::errc::not_enough_memory || (code.category()==std::system_category()&&
            (code.value()==ERROR_COMMITMENT_LIMIT||code.value()==ERROR_NOT_ENOUGH_MEMORY||code.value()==ERROR_OUTOFMEMORY)))
            out.waitingForMemory=true;
    }
    return out;
}
} // namespace BatchInternal
namespace {
using BatchInternal::Failure;
using BatchInternal::FolderLease;
struct TemporaryWork {
    std::filesystem::path path;
    TemporaryWork() {
        // A user-selected TEMP can already be long before adding source hashes
        // and tile publication suffixes. Keep the private tree in the native
        // wide Windows namespace, including when TEMP is a network share.
        auto root=std::filesystem::absolute(std::filesystem::temp_directory_path()).lexically_normal().native();
        if(root.rfind(LR"(\\?\)",0)!=0 && root.rfind(LR"(\\.\)",0)!=0)
            root=root.rfind(LR"(\\)",0)==0 ? LR"(\\?\UNC\)"+root.substr(2) : LR"(\\?\)"+root;
        path=std::filesystem::path(root)/L"StackBurst"/L"Work"/TextPath(UniqueId());
        if(!std::filesystem::create_directories(path))throw std::runtime_error("Could not reserve temporary burst storage.");
    }
    ~TemporaryWork(){std::error_code error;std::filesystem::remove_all(path,error);}
};
std::filesystem::path NewFolder(const std::filesystem::path& parent) {
    for(unsigned i=0;i<10000;++i){
        auto name=L"Stack Burst"+(i?L" ("+std::to_wstring(i+1)+L")":std::wstring());
        const auto path=parent/name;std::error_code error;
        if(std::filesystem::create_directory(path,error))return path;
        if(error&&error!=std::errc::file_exists)throw std::runtime_error("Could not create the output folder: "+error.message());
    }
    throw std::runtime_error("Could not reserve a new output folder.");
}
}
bool BatchOutputFolders::ParentLess::operator()(const std::filesystem::path& a,const std::filesystem::path& b) const {
    const auto& lhs=a.native();
    const auto& rhs=b.native();
    return CompareStringOrdinal(lhs.c_str(),-1,rhs.c_str(),-1,TRUE)==CSTR_LESS_THAN;
}

std::filesystem::path BatchOutputFolders::Acquire(const std::filesystem::path& parent) {
    std::lock_guard<std::mutex> guard(mutex_);
    auto& entry = folders_[parent];
    if (entry.path.empty() || (!entry.users && !std::filesystem::is_directory(entry.path)))
        entry.path = NewFolder(parent);
    ++entry.users;
    return entry.path;
}

void BatchOutputFolders::Release(const std::filesystem::path& parent) {
    std::lock_guard<std::mutex> guard(mutex_);
    auto it = folders_.find(parent);
    if (it == folders_.end() || --it->second.users) return;
    // A nonempty output directory always survives.
    std::error_code error;
    if (std::filesystem::is_directory(it->second.path, error) &&
        std::filesystem::remove(it->second.path, error)) folders_.erase(it);
}

std::uint64_t EstimateBatchReservation(const SelectedBurst& set, const BatchOptions& options,
    std::uint32_t workers) {
    const auto estimate = Raw::Bracketing::EstimateBracketingPeakResidentBytes(
        set.width, set.height, set.sources.size(), set.recipe.groups.size(), workers,
        set.recipe.alignmentMode == Raw::Bracketing::AlignmentMode::AutomaticLocal);
    // Adaptive reconstruction may allocate a 2x-per-axis RGB output. The
    // engine still makes its exact, tile-aware decision after alignment.
    const auto pixels=std::uint64_t(set.width)*set.height;
    if(options.autoResolution&&pixels>UINT64_MAX/48)return UINT64_MAX;
    const auto adaptive = options.autoResolution ? pixels*48 : 0;
    return estimate > UINT64_MAX - adaptive ? UINT64_MAX : estimate + adaptive;
}

BatchResult RunBatch(const SelectionResult& plan,const BatchOptions& options,
    const std::function<bool()>& shouldCancel,const std::function<void(const BatchProgress&)>& reportProgress,
    const BatchExecutionResources& resources){
    BatchResult batch;
    const auto canceled=[&]{return shouldCancel&&shouldCancel();};
    if(plan.canceled||!plan.error.empty()||plan.bursts.empty()||options.formats.empty()){
        batch.canceled=plan.canceled;batch.failures.push_back({"Selection",plan.error.empty()?"Choose at least one output format and a compatible burst set.":plan.error});return batch;
    }
    try{
        TemporaryWork work;
        // GLFW initialization and teardown are process-wide. Each merge owns
        // its buffers; GPU tasks are dispatched on the same GL owner thread.
        auto& gpu=BatchGpu();
        auto folders = resources.folders ? resources.folders : std::make_shared<BatchOutputFolders>();
        for(std::size_t index=0;index<plan.bursts.size();++index){
            if(canceled()){batch.canceled=true;break;}
            const auto& set=plan.bursts[index];
            const auto publish=[&](double progress,const std::string& detail){if(reportProgress)reportProgress({index+1,plan.bursts.size(),batch.outputs.size(),
                (double(index)+std::clamp(progress,0.0,1.0))/double(plan.bursts.size()),detail});};
            const auto exportResult=[&](const LookProject& project,const Raw::Bracketing::BracketingResult& result,
                const std::filesystem::path& destination,std::uint64_t budget,bool calibrated){
                double fraction=.85;
                Output::Request output;output.shouldCancel=canceled;output.memoryBudgetBytes=budget;output.calibratedMosaic=calibrated;
                output.reportProgress=[&](double f,const std::string& detail){fraction=.85+.15*f;publish(fraction,detail);};
                LookProjectInternal::ExportMerged(project,result,destination,options.formats,false,output,
                    [&](const std::filesystem::path& file,Output::Format format){
                        batch.outputs.push_back(file);batch.writtenFormats.push_back(format);
                        if(reportProgress)reportProgress({index+1,plan.bursts.size(),batch.outputs.size(),
                            (index+fraction)/plan.bursts.size(),"Saved "+PathText(file.filename()),file});
                    });
            };
            std::uint64_t attemptedBudget=resources.memoryBudgetBytes;
            try{
                const auto memory=Raw::Mfd::QueryPhysicalMemorySnapshot();
                auto budget=Raw::Mfd::ResolveMfdProcessingMemoryBudget(
                    double(resources.memoryBudgetBytes)/Raw::Mfd::kMemoryPolicyGibibyte,memory);
                if(resources.memoryBudgetBytes){
                    if(memory.totalPhysicalBytes&&!memory.availablePhysicalBytes)budget.budgetBytes=0;
                    if(memory.commitLimitKnown)budget.budgetBytes=std::min(budget.budgetBytes,memory.availableCommitBytes);
                    if(resources.minimumMemoryBytes)
                        budget.budgetBytes=std::min(budget.budgetBytes,QueueCapacity::HostBytes(memory,0));
                    const auto required=std::max(512*QueueCapacity::MiB,resources.minimumMemoryBytes);
                    if(budget.budgetBytes<required){
                        BatchFailure pressure{set.name,"Available memory changed before the merge could start."};
                        pressure.waitingForMemory=true;pressure.preflightPressure=true;pressure.requiredBudget=required;
                        pressure.attemptedBudget=budget.budgetBytes;
                        batch.failures.push_back(std::move(pressure));continue;
                    }
                }
                attemptedBudget=budget.budgetBytes;
                if(!budget.valid)throw std::runtime_error(budget.message);
                if(!resources.resumeLookManifest.empty()){
                    const auto project=OpenLookProject(resources.resumeLookManifest);
                    batch.lookProjects.push_back(project.manifest);
                    publish(.85,"Reopening the completed merge for export");
                    const auto result=LoadLookMaster(project,canceled);
                    exportResult(project,result,resources.outputFolder,budget.budgetBytes,true);
                    ++batch.completedSets;continue;
                }
                Raw::Bracketing::ProcessingRequest request;request.sources=set.sources;request.recipe=set.recipe;
                request.recipe.aiAlignment=options.aiAlignment;
                request.recipe.smoothing=options.smoothing;
                request.recipe.clippedHighlights=options.clippedHighlights;
                request.preparationOnly=options.reviewOnly;request.reviewOnly=options.reviewOnly;
                request.retainLookEvidence=!options.reviewOnly;
                if(const auto r=options.reviews.find(set.identity);r!=options.reviews.end())request.recipe.reviewMarks=r->second;
                if(options.autoResolution)request.recipe.reconstruction=Raw::Bracketing::ReconstructionMode::Adaptive;
                request.memoryBudgetBytes=budget.budgetBytes;request.automaticMemoryBudget=!resources.memoryBudgetBytes;
                request.workerCount=Raw::Bracketing::ResolveBracketingWorkerCount(budget.budgetBytes,resources.workerLimit);
                if(resources.minimumMemoryBytes && budget.budgetBytes<resources.memoryBudgetBytes)
                    while(request.workerCount>1 && EstimateBatchReservation(set,options,request.workerCount)>budget.budgetBytes)
                        --request.workerCount;
                request.preferGpuCombining=options.preferGpuCombining;
                request.cacheDirectory=work.path/std::to_wstring(index);request.removeCacheOnRelease=true;
                request.shouldCancel=canceled;request.executeOpenGlTask=gpu.Executor();
                // Scalar progress does not enable the costly inspection evidence stream.
                request.reportProgress=[&](double fraction,const std::string& detail){publish(.85*fraction,detail);};
                const auto processStart=std::chrono::steady_clock::now();
                auto result=Raw::Bracketing::Process(request);
                BatchMeasurement measurement;measurement.set=set.name;measurement.setIdentity=set.identity;
                if(result.analysis)measurement.review=result.analysis->review;
                measurement.recipe=request.recipe;
                measurement.sources=request.sources;measurement.memoryBudgetBytes=request.memoryBudgetBytes;
                measurement.requestedWorkers=request.workerCount;measurement.resultIdentity=result.identity;
                measurement.processingSeconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-processStart).count();
                if(result.raw){measurement.width=result.raw->metadata.visibleWidth;measurement.height=result.raw->metadata.visibleHeight;}
                if(measurement.review&&result.raw&&result.raw->multiFrameMeasurementSidecars){
                    const auto& support=result.raw->multiFrameMeasurementSidecars->effectiveSupport;
                    const auto& r=*measurement.review;
                    if(support&&support->size()==std::size_t(measurement.width)*measurement.height){
                        for(unsigned y=0;y<r.height;++y)for(unsigned x=0;x<r.width;++x){
                            const unsigned px=unsigned((x+.5)*measurement.width/r.width),py=unsigned((y+.5)*measurement.height/r.height);
                            double sum=0;unsigned count=0;
                            for(int dy=-6;dy<6;++dy)for(int dx=-6;dx<6;++dx){
                                const int sx=int(px)+dx,sy=int(py)+dy;
                                if(sx>=0&&sx<int(measurement.width)&&sy>=0&&sy<int(measurement.height)){
                                    sum+=(*support)[std::size_t(sy)*measurement.width+sx];++count;
                                }
                            }
                            measurement.reviewSupport.push_back(float(sum/std::max(1u,count)));
                        }
                    }
                }
                if(result.analysis){measurement.analysisIdentity=result.analysis->identity;measurement.stageSeconds=result.analysis->stageSeconds;measurement.diagnostics=result.analysis->diagnostics;}
                batch.measurements.push_back(std::move(measurement));
                if(canceled()||result.status==Raw::Bracketing::BracketingResult::Status::Canceled){batch.canceled=true;break;}
                if(options.reviewOnly&&result.status==Raw::Bracketing::BracketingResult::Status::Completed){++batch.completedSets;continue;}
                if(result.status!=Raw::Bracketing::BracketingResult::Status::Completed||!result.raw)throw std::runtime_error(result.message);
                auto destination=set.parentDirectory;
                FolderLease lease;
                if (!resources.outputFolder.empty()) {
                    destination = resources.outputFolder;
                } else if(options.location==OutputLocation::NewFolder){
                    lease.parent=destination;
                    destination=folders->Acquire(lease.parent);
                    lease.owner=folders;
                }
                const auto outputStart=std::chrono::steady_clock::now();
                publish(.85,"Saving merged master and capture evidence");
                const auto project=CreateLookProject(destination,set,request,result);
                batch.lookProjects.push_back(project.manifest);
                if(reportProgress)reportProgress({index+1,plan.bursts.size(),batch.outputs.size(),
                    (index+.85)/plan.bursts.size(),"Merged project saved",{},project.manifest});
                exportResult(project,result,destination,budget.budgetBytes,false);
                batch.measurements.back().outputSeconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-outputStart).count();
                ++batch.completedSets;
                publish(1,"Set finished");
            }catch(const std::exception& error){
                if(canceled()){batch.canceled=true;break;}
                batch.failures.push_back(Failure(set.name,error,attemptedBudget));
            }
        }
    }catch(const std::exception& error){batch.failures.push_back(Failure("Batch",error,resources.memoryBudgetBytes));}
    return batch;
}
}
