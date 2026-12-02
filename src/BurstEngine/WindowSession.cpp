#include "WindowSession.h"
#include "ProjectQueue.h"
#include "LookProjectSession.h"
#include "SingleImageBatch.h"
#include "OnlineDenoise/OnlineDenoiseModels.h"

#include <algorithm>
#include <set>
#include <utility>

namespace Stack::BurstEngine {
namespace {
bool Working(WindowPhase phase) {
    return phase==WindowPhase::Queued || phase==WindowPhase::WaitingForMemory ||
        phase==WindowPhase::Analyzing || phase==WindowPhase::Processing;
}
BatchOptions PersistentOptions(BatchOptions options) {
    options.reviewOnly=false;
    options.reviews.clear();
    return options;
}
}

WindowSession::WindowSession() : updateEvent_(CreateEventW(nullptr,FALSE,FALSE,nullptr)) {
    if(!updateEvent_)throw std::runtime_error(WindowsError("Create Burst update event"));
    queue_=std::make_unique<ProjectQueue>(updateEvent_.Get());
    history_=std::make_unique<LookProjectHistory>(updateEvent_.Get());
}
WindowSession::~WindowSession() { CancelAll(); queue_.reset(); }

WindowState& WindowSession::AddProject() {
    const auto id=nextId_++;
    records_[id].index=projects_.size();
    auto& project=projects_.emplace_back();
    project.id=id;
    return project;
}
const WindowState& WindowSession::State() const {
    static const WindowState empty;
    const auto* project=FindProject(selected_);
    return project ? *project : empty;
}
const WindowState* WindowSession::FindProject(std::uint64_t id) const {
    const auto it=records_.find(id);
    return it==records_.end() ? nullptr : &projects_[it->second.index];
}
bool WindowSession::ProjectWorking(std::uint64_t id) const {
    const auto it=records_.find(id);
    return it!=records_.end() && bool(it->second.cancel);
}
void WindowSession::SelectProject(std::uint64_t id) {
    if(const auto* project=FindProject(id); project && !project->closing){
        selected_=id;
        if(!Busy())workPhase_=State().phase;
    }
}
bool WindowSession::CloseProject(std::uint64_t id,bool cancelRunning) {
    const auto it=records_.find(id);
    if(it==records_.end())return false;
    auto& project=projects_[it->second.index];
    if(it->second.cancel && !cancelRunning)return false;
    if(id==selected_)selected_=0;
    if(it->second.cancel) {
        project.closing=true;
        it->second.cancel->store(true,std::memory_order_relaxed);
        queue_->Wake();
    } else RetireProject(id);
    RefreshWorkPhase();
    return true;
}
void WindowSession::RetireProject(std::uint64_t id) {
    const auto record=records_.find(id);
    const auto index=record->second.index;
    auto& project=projects_[index];
    // Keep only the saved merge's lookup metadata. Reviews, job plans and editor
    // instance identity retire with this tab. Its files stay available to reopen.
    if(!project.lookManifest.empty()) {
        auto& summary=closedLooks_[project.lookManifest];
        summary.manifest=std::move(project.lookManifest);
        summary.name=std::move(project.name);
        summary.sources=std::move(project.sources);
        summary.outputs=std::move(project.outputs);
        summary.width=project.coverWidth;
        summary.height=project.coverHeight;
    }
    pendingMergeReviews_.erase(std::remove(pendingMergeReviews_.begin(),pendingMergeReviews_.end(),id),
                              pendingMergeReviews_.end());
    projects_.erase(projects_.begin()+index);
    records_.erase(record);
    for(std::size_t i=index;i<projects_.size();++i)records_.at(projects_[i].id).index=i;
    ++assetsRevision_;
}
void WindowSession::SetOptions(BatchOptions options) {
    if(selected_&&!Working(State().phase))projects_[records_.at(selected_).index].options=PersistentOptions(std::move(options));
}
bool WindowSession::Busy() const {return Working(workPhase_);}
bool WindowSession::CanStart() const {
    return selected_ && records_.at(selected_).plan && !Working(State().phase);
}
bool WindowSession::Canceling() const {
    const auto it=records_.find(selected_);
    return it!=records_.end() && it->second.cancel && it->second.cancel->load(std::memory_order_relaxed);
}
std::vector<Raw::Bracketing::ReviewMark>& WindowSession::ReviewMarks(unsigned index) {
    return projects_.at(records_.at(selected_).index).reviews.at(index).recipe.reviewMarks;
}
void WindowSession::Select(std::vector<std::filesystem::path> paths) {
    AddSelection(std::move(paths),{},false,SelectionIntent::DiscoverBursts);
}
void WindowSession::QueueSelection(std::vector<std::filesystem::path> paths,BatchOptions options) {
    AddSelection(std::move(paths),std::move(options),true,SelectionIntent::DiscoverBursts);
}
void WindowSession::MergeSelection(std::vector<std::filesystem::path> paths,BatchOptions options) {
    AddSelection(std::move(paths),std::move(options),true,SelectionIntent::MergeAsOne);
}
void WindowSession::QueueSingleImageDenoise(std::vector<std::filesystem::path> paths,std::string modelSha256,BatchOptions options) {
    if(paths.empty())return;
    const auto* model=OnlineDenoise::FindOnlineModel(modelSha256);
    const auto recipe=model ? std::make_shared<const RawRecipe::RawRgbDenoiseRecipe>(SingleImageModelRecipe(modelSha256)) : nullptr;
    const auto folders=std::make_shared<BatchOutputFolders>();
    const auto less=[](const std::filesystem::path& a,const std::filesystem::path& b){
        return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_LESS_THAN;
    };
    std::set<std::filesystem::path,decltype(less)> seen(less);
    const auto pinned=PersistentOptions(std::move(options));
    bool first=true;
    for(auto& path:paths){
        path=path.lexically_normal();
        if(path.empty()||!seen.insert(path).second)continue;
        auto& project=AddProject();
        if(first){selected_=project.id;first=false;}
        project.name=PathText(path.filename());
        project.summary=model ? model->name : "Single-image denoise";
        project.options=pinned;
        project.options.formats={Output::Format::Dng};
        project.sources.push_back(std::move(path));
        project.denoiseModelSha256=modelSha256;
        auto& record=records_.at(project.id);
        record.folders=folders;
        record.denoiseRecipe=recipe;
        if(recipe)SubmitSingleImage(project.id);
        else {
            project.phase=WindowPhase::Failed;
            project.status="Unknown single-image denoising model.";
        }
    }
    if(!first){++assetsRevision_;RefreshWorkPhase();}
}
void WindowSession::SubmitSingleImage(std::uint64_t id) {
    auto& record=records_.at(id);
    auto& project=projects_[record.index];
    project.phase=WindowPhase::Queued;project.fraction=0;project.status="Denoise queued";
    project.retryDetail.clear();project.rows.clear();
    record.cancel=std::make_shared<std::atomic_bool>(false);
    ProjectTask task;task.id=id;task.paths=project.sources;task.options=project.options;
    task.denoiseRecipe=record.denoiseRecipe;task.folders=record.folders;task.cancel=record.cancel;
    queue_->Submit(std::move(task));
}
void WindowSession::RetrySingleImageDenoise() {
    if(!selected_||Working(State().phase)||!records_.at(selected_).denoiseRecipe)return;
    SubmitSingleImage(selected_);RefreshWorkPhase();
}
void WindowSession::AddSelection(std::vector<std::filesystem::path> paths,BatchOptions options,bool autoStart,SelectionIntent intent) {
    if(intent==SelectionIntent::DiscoverBursts)paths.erase(std::remove_if(paths.begin(),paths.end(),[&](const auto& path){
        if(CompareStringOrdinal(path.extension().c_str(),-1,L".burstproject",-1,TRUE)!=CSTR_EQUAL)return false;
        OpenLookProject(path);
        return true;
    }),paths.end());
    if(paths.empty())return;
    auto& project=AddProject();selected_=project.id;
    project.sources=std::move(paths);project.options=PersistentOptions(std::move(options));
    auto& record=records_.at(project.id);record.autoStart=autoStart;
    record.folders=std::make_shared<BatchOutputFolders>();
    record.intent=intent;
    SubmitSelection(project,record);
}
void WindowSession::SubmitSelection(WindowState& project,Record& record) {
    project.name=PathText(project.sources.front().filename());
    project.summary=std::to_string(project.sources.size())+" files selected";
    project.status=record.intent==SelectionIntent::MergeAsOne?"Waiting to check selected captures":"Waiting to identify capture sets";
    project.phase=WindowPhase::Queued;project.fraction=0;project.rows.clear();
    record.cancel=std::make_shared<std::atomic_bool>(false);
    ProjectTask task;task.id=project.id;task.paths=project.sources;task.cancel=record.cancel;task.intent=record.intent;
    queue_->Submit(std::move(task));++assetsRevision_;RefreshWorkPhase();
}
void WindowSession::StartProject(std::uint64_t id,BatchOptions options) {
    auto& record=records_.at(id);
    auto& project=projects_[record.index];
    if(!record.plan||Working(project.phase)||options.formats.empty())return;
    project.options=PersistentOptions(options);
    project.retryDetail.clear();
    for(const auto& m:project.reviews)options.reviews[m.setIdentity]=m.recipe.reviewMarks;
    project.phase=WindowPhase::Queued;project.status=options.reviewOnly?"Review queued":"Merge queued";project.fraction=0;
    record.cancel=std::make_shared<std::atomic_bool>(false);
    ProjectTask task;task.id=id;task.plan=record.plan;task.cancel=record.cancel;
    task.folders=record.folders;task.options=std::move(options);
    queue_->Submit(std::move(task));
}
void WindowSession::Start(BatchOptions options) {
    if(!CanStart())return;
    if(!State().lookManifest.empty()){
        // A requested new merge is a new project. Keep its predecessor's
        // exported files, selected look and history attached to its own row.
        const auto& old=State();
        WindowState next;
        next.name=old.name;next.sources=old.sources;next.coverWidth=old.coverWidth;next.coverHeight=old.coverHeight;
        next.hasReview=old.hasReview;next.reviews=old.reviews;
        next.phase=WindowPhase::Ready;next.summary=std::to_string(next.sources.size())+" captures";
        const auto& prior=records_.at(selected_);
        auto& project=AddProject();next.id=project.id;project=std::move(next);
        auto& record=records_.at(project.id);
        record.plan=prior.plan;record.folders=prior.folders;
        selected_=project.id;++assetsRevision_;
    }
    StartProject(selected_,std::move(options));RefreshWorkPhase();
}
void WindowSession::QueueAllReady(BatchOptions options) {
    options=PersistentOptions(std::move(options));
    for(const auto& project:projects_)if(project.phase==WindowPhase::Ready)StartProject(project.id,options);
    RefreshWorkPhase();
}
void WindowSession::Cancel() {
    if(!selected_)return;
    auto& record=records_.at(selected_);
    if(record.cancel)record.cancel->store(true,std::memory_order_relaxed);
    queue_->Wake();
}
void WindowSession::CancelAll() {
    for(auto& [id,record]:records_)if(record.cancel)record.cancel->store(true,std::memory_order_relaxed);
    if(queue_)queue_->Wake();
}
void WindowSession::AdoptSelection(std::uint64_t id,SelectionResult plan) {
    auto& record=records_.at(id);
    auto& original=projects_[record.index];
    // A cancel arriving after analysis finishes still prevents queued merges.
    const bool canceled=plan.canceled||(record.cancel && record.cancel->load(std::memory_order_relaxed));
    record.cancel.reset();
    if(!canceled && record.intent==SelectionIntent::MergeAsOne){
        const bool complete=plan.skipped.empty() && plan.bursts.size()==1 &&
            plan.bursts.front().sources.size()==original.sources.size();
        if(!complete && plan.error.empty())
            plan.error="The prepared set does not contain every selected capture.";
        if(!plan.error.empty() || !plan.warnings.empty()){
            original.phase=WindowPhase::NeedsInput;
            original.status=plan.error.empty()?"Review possible capture mismatch":plan.error;
            record.review=std::make_unique<SelectionResult>(std::move(plan));
            pendingMergeReviews_.push_back(id);
            return;
        }
    }
    if(canceled||!plan.error.empty()||plan.bursts.empty()){
        original.phase=canceled?WindowPhase::Canceled:WindowPhase::Failed;
        original.status=canceled?"Selection canceled":!plan.error.empty()?std::move(plan.error):"No compatible capture sets";
        for(const auto& skipped:plan.skipped)original.rows.push_back({PathText(skipped.path.filename())+" / "+skipped.message,true});
        return;
    }
    const BatchOptions options=original.options;
    const bool autoStart=record.autoStart;
    const auto folders=record.folders;
    bool first=true;
    for(auto& set:plan.bursts){
        // Keep the original analysis row and ID for the first real project.
        auto& project=first?projects_[record.index]:AddProject();
        project.coverWidth=set.transposeForDisplay?set.height:set.width;
        project.coverHeight=set.transposeForDisplay?set.width:set.height;
        project.name=set.name;project.phase=WindowPhase::Ready;project.status="Ready to merge";project.fraction=0;
        project.options=options;std::vector<std::filesystem::path> sources;project.rows.clear();
        project.summary=std::to_string(set.sources.size())+" captures";
        for(const auto& source:set.sources){
            sources.push_back(source.path);project.rows.push_back({source.displayName});
        }
        if(project.sources!=sources){project.sources=std::move(sources);++project.assetsRevision;}
        if(first)for(const auto& skipped:plan.skipped)project.rows.push_back({PathText(skipped.path.filename())+" / "+skipped.message,true});
        auto single=std::make_shared<SelectionResult>();single->bursts.push_back(std::move(set));
        auto& item=records_.at(project.id);item.plan=std::move(single);item.folders=folders;
        if(autoStart)StartProject(project.id,options);
        first=false;
    }
    ++assetsRevision_;
}

std::optional<WindowSession::MergeReview> WindowSession::PendingMergeReview() const {
    if(pendingMergeReviews_.empty())return {};
    const auto& record=records_.at(pendingMergeReviews_.front());
    return MergeReview{projects_[record.index],*record.review};
}
void WindowSession::CancelMergeReview(std::uint64_t id) {
    if(pendingMergeReviews_.empty() || pendingMergeReviews_.front()!=id)return;
    pendingMergeReviews_.pop_front();
    auto& record=records_.at(id);
    record.review.reset();
    auto& project=projects_[record.index];
    project.phase=WindowPhase::Canceled;project.status="Merge canceled";
    RefreshWorkPhase();
}
void WindowSession::AcceptMergeReview(std::uint64_t id) {
    const auto review=PendingMergeReview();
    if(!review || review->project.id!=id || !review->selection.error.empty())return;
    pendingMergeReviews_.pop_front();
    auto plan=std::move(records_.at(id).review);
    plan->warnings.clear();
    AdoptSelection(id,std::move(*plan));
    RefreshWorkPhase();
}
void WindowSession::RetryMergeReview(std::uint64_t id,const std::vector<bool>& exclude) {
    auto review=PendingMergeReview();
    if(!review || review->project.id!=id || review->project.sources.size()!=exclude.size())return;
    auto& record=records_.at(id);
    auto& project=projects_[record.index];
    std::vector<std::filesystem::path> kept;
    for(std::size_t i=0;i<exclude.size();++i)if(!exclude[i])kept.push_back(project.sources[i]);
    if(kept.size()<2 || kept.size()==project.sources.size())return;
    pendingMergeReviews_.pop_front();
    record.review.reset();project.sources=std::move(kept);++project.assetsRevision;
    SubmitSelection(project,record);
}
void WindowSession::RecordOutputs(WindowState& project,const std::vector<std::filesystem::path>& paths) {
    for(const auto& path:paths){
        project.outputFolder=path.parent_path();
        if(std::find(project.outputs.begin(),project.outputs.end(),path)==project.outputs.end()){
            project.outputs.push_back(path);
            if (!project.denoiseModelSha256.empty() && project.sources.size()==1)
                denoiseSources_.emplace(path,project.sources.front());
            if(std::find(outputs_.begin(),outputs_.end(),path)==outputs_.end())outputs_.push_back(path);
            ++project.assetsRevision;++assetsRevision_;
        }
    }
}
void WindowSession::AdoptBatch(std::uint64_t id,BatchResult batch,bool reviewOnly) {
    auto& record=records_.at(id);
    record.cancel.reset();
    auto& project=projects_[record.index];
    if(!batch.lookProjects.empty())project.lookManifest=batch.lookProjects.front();
    // A new run may have no review payload. Keep earlier editable marks.
    for(auto& m:batch.measurements){
        if(m.review||project.reviews.empty()){project.reviews.clear();project.reviews.push_back(std::move(m));}
    }
    project.hasReview=!project.reviews.empty()&&bool(project.reviews.front().review);
    project.rows.clear();
    RecordOutputs(project,batch.outputs);
    for(auto& path:batch.outputs)project.rows.push_back({PathText(path)});
    for(const auto& failure:batch.failures)project.rows.push_back({failure.message,true});
    if(batch.canceled){project.phase=WindowPhase::Canceled;project.status="Canceled";}
    else if(!batch.failures.empty()){project.phase=WindowPhase::Failed;project.status=batch.failures.front().message;}
    else if(reviewOnly){project.phase=WindowPhase::Ready;project.status="Review ready";project.fraction=1;}
    else {project.phase=WindowPhase::Finished;project.status=record.denoiseRecipe?"Denoise complete":"Merge complete";project.fraction=1;}
    if(!record.denoiseRecipe)
        project.summary=std::to_string(project.sources.size())+" captures / "+std::to_string(project.outputs.size())+" saved";
    if(!project.lookManifest.empty())history_->Remember(project);
}
void WindowSession::RefreshWorkPhase() {
    readyCount_=activeCount_=queuedCount_=0;
    workPhase_=WindowPhase::Empty;
    for(const auto& project:projects_){
        if(project.phase==WindowPhase::Ready)++readyCount_;
        else if(project.phase==WindowPhase::Processing||project.phase==WindowPhase::Analyzing)++activeCount_;
        else if(project.phase==WindowPhase::WaitingForMemory||project.phase==WindowPhase::Queued)++queuedCount_;
        if(project.phase==WindowPhase::Processing)workPhase_=project.phase;
        else if(project.phase==WindowPhase::Analyzing&&workPhase_!=WindowPhase::Processing)workPhase_=project.phase;
        else if(project.phase==WindowPhase::WaitingForMemory&&workPhase_!=WindowPhase::Analyzing&&workPhase_!=WindowPhase::Processing)workPhase_=project.phase;
        else if(project.phase==WindowPhase::Queued&&!Working(workPhase_))workPhase_=project.phase;
    }
    if(workPhase_==WindowPhase::Empty)workPhase_=State().phase;
}
void WindowSession::ReceiveUpdates() {
    ReceiveLookHistory();
    auto changes=queue_->Drain();
    bool phasesChanged=false;
    for(auto& change:changes){
        if(!FindProject(change.id))continue;
        if(change.coverWidth&&change.coverHeight){
            auto& project=projects_[records_.at(change.id).index];
            if(project.coverWidth!=change.coverWidth||project.coverHeight!=change.coverHeight){
                project.coverWidth=change.coverWidth;project.coverHeight=change.coverHeight;
                ++project.assetsRevision;++assetsRevision_;
            }
        }
        if(change.selection){AdoptSelection(change.id,std::move(*change.selection));phasesChanged=true;}
        else if(change.batch){AdoptBatch(change.id,std::move(*change.batch),change.reviewOnly);phasesChanged=true;}
        else {
            auto& project=projects_[records_.at(change.id).index];
            RecordOutputs(project,change.partialOutputs);
            if(!change.lookManifest.empty()){
                project.lookManifest=std::move(change.lookManifest);
                history_->Remember(project);
            }
            phasesChanged|=project.phase!=change.phase;
            project.phase=change.phase;project.fraction=std::clamp(change.fraction,0.,1.);
            project.status=std::move(change.detail);
            if(!change.retryDetail.empty())project.retryDetail=std::move(change.retryDetail);
        }
        // Selection and batch completions have relinquished this target's job.
        // Adopt any committed outputs before releasing ownership.
        if((change.selection || change.batch) && FindProject(change.id)->closing && !ProjectWorking(change.id))
            RetireProject(change.id);
    }
    if(phasesChanged)RefreshWorkPhase();
}
} // namespace Stack::BurstEngine
