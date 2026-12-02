#include "LookProjectSession.h"
#include "LookProjectInternal.h"
#include "WindowSession.h"
#include "App/AppPaths.h"
#include <fstream>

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
LookProject Snapshot(const std::string& manifest,const Json& row) {
    LookProject p;p.manifest=TextPath(manifest);p.name=row.at("name");p.width=row.at("width");p.height=row.at("height");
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
void LookProjectHistory::Remember(const WindowState& project,bool selected) {
    if(project.lookManifest.empty())return;
    auto row=Json{{"name",project.name},{"width",project.coverWidth},{"height",project.coverHeight},
        {"sources",Paths(project.sources)},{"outputs",Paths(project.outputs)}};
    {std::lock_guard guard(mutex_);entries_[project.lookManifest]=std::move(row);if(selected)selected_=project.lookManifest;}
    wake_.notify_one();
}
void LookProjectHistory::Select(const fs::path& path) {
    if(path.empty())return;
    {std::lock_guard guard(mutex_);selected_=path;}wake_.notify_one();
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
        restored.selected=TextPath(j.value("selected",std::string{}));
        for(const auto& entry:j.at("projects").items())restored.projects.push_back(Snapshot(entry.key(),entry.value()));
        if(!restored.projects.empty())Post(std::move(restored));
    }catch(const std::exception& e){LookHistoryUpdate error;error.startup=true;error.error=e.what();Post(std::move(error));}
    for(;;){
        std::map<fs::path,Json> entries;fs::path selected;
        std::vector<std::pair<fs::path,std::uint64_t>> opens;
        {
            std::unique_lock guard(mutex_);
            wake_.wait(guard,[&]{return stopping_||!entries_.empty()||!selected_.empty()||!opens_.empty();});
            if(stopping_ && entries_.empty() && selected_.empty())return;
            entries.swap(entries_);selected.swap(selected_);opens.swap(opens_);
        }
        if(!entries.empty()||!selected.empty()){
            try{
                fs::create_directories(file.parent_path());
                LookProjectInternal::ProjectLock lock(file);
                auto j=ReadIndex(file);
                for(auto& [path,value]:entries)j["projects"][PathText(path)]=std::move(value);
                if(!selected.empty())j["selected"]=PathText(selected);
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
std::uint64_t WindowSession::AdoptLookDocument(const LookProject& p) {
    const auto found=std::find_if(projects_.begin(),projects_.end(),[&](const auto& entry){
        return !entry.lookManifest.empty() && CompareStringOrdinal(entry.lookManifest.c_str(),-1,p.manifest.c_str(),-1,TRUE)==CSTR_EQUAL;
    });
    const bool fresh=found==projects_.end();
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
    return project.id;
}
void WindowSession::OpenLookProject(const LookProject& p) {
    const auto id=AdoptLookDocument(p);selected_=id;
    history_->Remember(State(),true);RefreshWorkPhase();
}
void WindowSession::OpenLookProject(const fs::path& path) {
    if(path.empty())return;
    history_->Open(path,selected_);
    ++pendingLookOpens_;
}
void WindowSession::ReceiveLookHistory() {
    const auto updates=history_->Drain();
    for(const auto& update:updates){
        if(!update.opened.empty() && pendingLookOpens_)--pendingLookOpens_;
        if(!update.error.empty()){
            auto& row=AddProject();row.name=update.opened.empty()?"Saved projects":PathText(update.opened.filename());
            row.phase=WindowPhase::Failed;row.status=update.error;row.rows.push_back({update.error,true});++assetsRevision_;
            if(!selected_ || (!update.opened.empty()&&selected_==update.selection))selected_=row.id;
            continue;
        }
        const auto previous=selected_;std::uint64_t restored=0;
        for(const auto& document:update.projects){
            const auto id=AdoptLookDocument(document);
            if(!restored||document.manifest==update.selected)restored=id;
            if(!update.startup){
                const bool activate=previous==update.selection;
                history_->Remember(projects_[records_.at(id).index],activate);if(activate)selected_=id;
            }
        }
        if(update.startup && !previous)selected_=restored;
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
    history_->Remember(project,false);
}
void WindowSession::RefreshLookSources(std::uint64_t id,const std::vector<fs::path>& paths) {
    const auto it=records_.find(id);if(it==records_.end())return;
    auto& project=projects_[it->second.index];
    if(project.sources!=paths){
        project.sources=paths;++project.assetsRevision;++assetsRevision_;history_->Remember(project,false);
    }
}
}
