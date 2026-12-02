#include "LookProjectSession.h"
#include "LookProjectInternal.h"
#include "WindowSession.h"
#include "App/AppPaths.h"
#include <fstream>
#include <set>

namespace Stack::BurstEngine {
namespace fs=std::filesystem;
namespace {
Json ReadIndex(const fs::path& file) {
    if(!fs::exists(file))return Json{{"version",1},{"projects",Json::object()}};
    if(fs::file_size(file)>64ull*1024*1024)throw std::runtime_error("The saved project list is too large.");
    std::ifstream stream(file,std::ios::binary);auto j=Json::parse(stream);
    if(j.value("version",0)!=1 || !j.at("projects").is_object())throw std::runtime_error("Cannot read the saved project list.");
    return j;
}
std::vector<fs::path> Paths(const Json& array) {
    std::vector<fs::path> paths;for(const auto& item:array)paths.push_back(TextPath(item.get<std::string>()));return paths;
}
Json Paths(const std::vector<fs::path>& paths) {
    auto array=Json::array();for(const auto& path:paths)array.push_back(PathText(path));return array;
}
LookProjectSummary Snapshot(const std::string& manifest,const Json& row) {
    LookProjectSummary p;p.manifest=TextPath(manifest);p.name=row.at("name");p.width=row.at("width");p.height=row.at("height");
    p.sources=Paths(row.at("sources"));p.outputs=Paths(row.at("outputs"));return p;
}

fs::path HistoryPath() {
    return AppPaths::GetRuntimeLayout().localDataDirectory/L"Burst"/L"look-projects.json";
}
}
SavedLookReferences ReadSavedLookReferences() {
    SavedLookReferences refs;
    const auto index=ReadIndex(HistoryPath());
    for(const auto& row:index.at("projects").items()) {
        const auto project=Snapshot(row.key(),row.value());
        refs.manifests.push_back(project.manifest);
        refs.paths.insert(refs.paths.end(),project.sources.begin(),project.sources.end());
        refs.paths.insert(refs.paths.end(),project.outputs.begin(),project.outputs.end());
    }
    return refs;
}
LookProjectHistory::LookProjectHistory(HANDLE event):event_(event),worker_([this]{Run();}) {}
LookProjectHistory::~LookProjectHistory(){
    {std::lock_guard guard(mutex_);stopping_=true;opens_.clear();}
    wake_.notify_one();if(worker_.joinable())worker_.join();
}
void LookProjectHistory::Remember(const WindowState& project) {
    if(project.lookManifest.empty())return;
    auto row=Json{{"name",project.name},{"width",project.coverWidth},{"height",project.coverHeight},
        {"sources",Paths(project.sources)},{"outputs",Paths(project.outputs)}};
    {std::lock_guard guard(mutex_);entries_[project.lookManifest]=std::move(row);}
    wake_.notify_one();
}
void LookProjectHistory::Open(const fs::path& path,std::uint64_t selection) {
    {std::lock_guard guard(mutex_);opens_.emplace_back(path,selection);}wake_.notify_one();
}
void LookProjectHistory::Post(LookHistoryUpdate update) {
    {std::lock_guard guard(mutex_);updates_.push_back(std::move(update));}SetEvent(event_);
}
std::vector<LookHistoryUpdate> LookProjectHistory::Drain() {
    std::lock_guard guard(mutex_);std::vector<LookHistoryUpdate> out;out.swap(updates_);return out;
}
void LookProjectHistory::Run() {
    fs::path file;
    try{
        file=HistoryPath();
        auto j=ReadIndex(file);LookHistoryUpdate restored;restored.startup=true;
        for(const auto& entry:j.at("projects").items())restored.projects.push_back(Snapshot(entry.key(),entry.value()));
        if(!restored.projects.empty())Post(std::move(restored));
    }catch(const std::exception& e){LookHistoryUpdate error;error.startup=true;error.error=e.what();Post(std::move(error));}
    for(;;){
        std::map<fs::path,Json> entries;
        std::vector<std::pair<fs::path,std::uint64_t>> opens;
        {
            std::unique_lock guard(mutex_);
            wake_.wait(guard,[&]{return stopping_||!entries_.empty()||!opens_.empty();});
            if(stopping_ && entries_.empty())return;
            entries.swap(entries_);opens.swap(opens_);
        }
        if(!entries.empty()){
            try{
                fs::create_directories(file.parent_path());
                LookProjectInternal::ProjectLock lock(file);
                auto j=ReadIndex(file);
                for(auto& [path,value]:entries)j["projects"][PathText(path)]=std::move(value);
                LookProjectInternal::WriteAtomic(file,j);
            }catch(const std::exception& e){LookHistoryUpdate error;error.error=e.what();Post(std::move(error));}
        }
        for(const auto& [path,selection]:opens){
            LookHistoryUpdate update;update.selection=selection;update.opened=path;
            try{update.projects.push_back(OpenLookProject(path));}
            catch(const std::exception& e){update.error=e.what();}
            Post(std::move(update));
        }
    }
}
std::uint64_t WindowSession::AdoptLookDocument(const LookProjectSummary& p) {
    const auto found=std::find_if(projects_.begin(),projects_.end(),[&](const auto& entry){
        return !entry.lookManifest.empty() && CompareStringOrdinal(entry.lookManifest.c_str(),-1,p.manifest.c_str(),-1,TRUE)==CSTR_EQUAL;
    });
    const bool fresh=found==projects_.end();
    if(!fresh && found->closing) {
        historyError_="This project is still closing. Open it again after the job finishes canceling.";
        return 0;
    }
    auto& project=fresh?AddProject():*found;
    project.lookManifest=p.manifest;project.name=p.name;project.sources=p.sources;
    project.coverWidth=p.width;project.coverHeight=p.height;
    if(fresh){
        project.phase=WindowPhase::Finished;project.fraction=1;project.status="Saved merge ready";
        project.outputFolder=p.manifest.parent_path().parent_path();
    }
    RecordOutputs(project,p.outputs);
    project.summary=std::to_string(project.sources.size())+" captures / "+std::to_string(project.outputs.size())+" saved";
    ++project.assetsRevision;++assetsRevision_;
    closedLooks_.erase(project.lookManifest);
    return project.id;
}
bool WindowSession::OpenLookProject(const LookProject& p) {
    const auto id=AdoptLookDocument(p);
    if(!id)return false;
    selected_=id;
    history_->Remember(State());RefreshWorkPhase();
    return true;
}
std::uint64_t WindowSession::ProjectForExport(const fs::path& manifest) {
    for(const auto& project:projects_) {
        if(!project.lookManifest.empty() &&
           CompareStringOrdinal(project.lookManifest.c_str(),-1,manifest.c_str(),-1,TRUE)==CSTR_EQUAL)
            return project.closing || ProjectWorking(project.id) ? 0 : project.id;
    }
    const auto found=closedLooks_.find(manifest);
    return found==closedLooks_.end() ? 0 : AdoptLookDocument(found->second);
}
void WindowSession::OpenLookProject(const fs::path& path) {
    if(path.empty())return;
    history_->Open(path,selected_);
    ++pendingLookOpens_;
}
void WindowSession::ReceiveLookHistory() {
    auto updates=history_->Drain();
    for(auto& update:updates){
        if(!update.opened.empty() && pendingLookOpens_)--pendingLookOpens_;
        if(!update.error.empty()){
            historyError_=(update.opened.empty()?"Saved project history: ":"Could not open "+PathText(update.opened)+": ")+update.error;
            continue;
        }
        if(update.startup) {
            // The catalogue describes saved merges, independently of this window's open tabs.
            std::set<fs::path,ManifestLess> open;
            for(const auto& project:projects_) if(!project.lookManifest.empty())open.insert(project.lookManifest);
            std::set<fs::path,ManifestLess> outputs(outputs_.begin(),outputs_.end());
            for(auto& saved:update.projects) {
                for(const auto& path:saved.outputs)if(outputs.insert(path).second)outputs_.push_back(path);
                if(!open.count(saved.manifest))closedLooks_.try_emplace(saved.manifest,std::move(saved));
            }
            ++assetsRevision_;
            continue;
        }
        const bool activate=selected_==update.selection;
        for(const auto& document:update.projects){
            const auto id=AdoptLookDocument(document);
            if(!id)continue;
            if(activate)SelectProject(id);
            history_->Remember(projects_[records_.at(id).index]);
        }
    }
    if(!updates.empty())RefreshWorkPhase();
}
void WindowSession::RecordLookOutputs(std::uint64_t id,const std::vector<fs::path>& paths) {
    const auto it=records_.find(id);if(it==records_.end())return;
    auto& project=projects_[it->second.index];
    const auto previous=project.outputs.size();
    RecordOutputs(project,paths);
    if(project.outputs.size()==previous)return;
    for(std::size_t i=previous;i<project.outputs.size();++i)project.rows.push_back({PathText(project.outputs[i])});
    project.summary=std::to_string(project.sources.size())+" captures / "+std::to_string(project.outputs.size())+" saved";
    history_->Remember(project);
}
void WindowSession::RefreshLookSources(std::uint64_t id,const std::vector<fs::path>& paths) {
    const auto it=records_.find(id);if(it==records_.end())return;
    auto& project=projects_[it->second.index];
    if(project.sources!=paths){
        project.sources=paths;++project.assetsRevision;++assetsRevision_;history_->Remember(project);
    }
}
}
