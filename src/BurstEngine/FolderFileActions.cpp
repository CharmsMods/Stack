#include "FolderFileActions.h"
#include "FolderFileOperations.h"
#include "WindowExports.h"
#include "WindowSession.h"

#include <imgui.h>
#include <algorithm>
#include <cstring>
#include <set>

namespace Stack::BurstEngine {
namespace fs=std::filesystem;
namespace {
struct PathLess {
    bool operator()(const fs::path& a,const fs::path& b) const {
        return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_LESS_THAN;
    }
};
bool Working(WindowPhase phase) {
    return phase==WindowPhase::Analyzing || phase==WindowPhase::Processing ||
           phase==WindowPhase::Queued || phase==WindowPhase::WaitingForMemory;
}
const char* Title(FolderFileIntent intent) {
    switch(intent) {
    case FolderFileIntent::Export:return "Export selected captures";
    case FolderFileIntent::NewFolder:return "Move captures to a new folder";
    case FolderFileIntent::Trash:return "Move captures to the Recycle Bin";
    }
    return "";
}
}

FolderFileActions::~FolderFileActions() {
    if(worker_.joinable())worker_.join();
}
void FolderFileActions::Clear() {
    catalog_.reset();
    matches_.clear();
    finishedFileCount_=0;
    paths_.clear();
    pathLabels_.clear();
    destinationLabel_.clear();
    destination_.clear();
    message_.clear();
    finished_=false;
}
void FolderFileActions::Begin(FolderFileIntent intent,std::vector<fs::path> paths,
        std::shared_ptr<const FolderGalleryResult> catalog,const fs::path& scope,const WindowSession& session) {
    Receive();
    if(worker_.joinable() || !catalog || paths.empty())return;
    Clear();
    catalog_=std::move(catalog);
    intent_=intent;
    destination_=scope.empty()?catalog_->root:scope;
    paths_=std::move(paths);
    strcpy_s(name_,"New folder");
    open_=true;
    if(intent_!=FolderFileIntent::Export) {
        pathLabels_.reserve(paths_.size());
        for(const auto& path:paths_)pathLabels_.push_back(PathText(path));
        destinationLabel_=PathText(destination_);
        return;
    }
    const std::set<fs::path,PathLess> selected(paths_.begin(),paths_.end());
    const std::set<fs::path,PathLess> finished(session.AllOutputs().begin(),session.AllOutputs().end());
    finishedFileCount_=std::count_if(selected.begin(),selected.end(),[&](const auto& path){return finished.count(path)>0;});
    const auto match=[&](const auto& project,const fs::path& manifest) {
        bool sameSources=false;
        if(project.sources.size()==selected.size()) {
            const std::set<fs::path,PathLess> sources(project.sources.begin(),project.sources.end());
            sameSources=std::includes(sources.begin(),sources.end(),selected.begin(),selected.end(),PathLess{});
        }
        // The folder can also contain exported DNGs. Resolve those by the
        // owning project's output list, never by file extension.
        bool sameOutputs=false;
        if(selected.size()<=project.outputs.size()) {
            const std::set<fs::path,PathLess> outputs(project.outputs.begin(),project.outputs.end());
            sameOutputs=std::all_of(selected.begin(),selected.end(),[&](const auto& path){return outputs.count(path)>0;});
        }
        if(sameSources || sameOutputs)
            matches_.emplace_back(manifest,project.name+"  ·  "+PathText(manifest.parent_path()));
    };
    for(const auto& project:session.Projects())
        if(!project.lookManifest.empty() && !project.closing && !Working(project.phase))
            match(project,project.lookManifest);
    for(const auto& [path,summary]:session.ClosedLooks())match(summary,path);
}

void FolderFileActions::Start(const WindowSession& session) {
    FolderMoveRequest request;
    request.catalog=catalog_;
    request.paths=paths_;
    request.parent=destination_;
    if(intent_==FolderFileIntent::NewFolder)request.newFolder=name_;
    for(const auto& project:session.Projects()) {
        request.protectedPaths.insert(request.protectedPaths.end(),project.sources.begin(),project.sources.end());
        request.protectedPaths.insert(request.protectedPaths.end(),project.outputs.begin(),project.outputs.end());
    }
    done_.store(false,std::memory_order_relaxed);
    try {
        worker_=std::thread([this,req=std::move(request),wake=wake_] {
            FolderFileResult result;
            try {result=OrganizeFolderCaptures(req);}
            catch(const std::exception& error) {result.message=error.what();}
            changed_=result.changed;
            message_=std::move(result.message);
            done_.store(true,std::memory_order_release);
            if(wake)wake();
        });
    } catch(const std::exception& error) {
        message_=error.what();
        finished_=true;
    }
}
void FolderFileActions::Receive() {
    if(!worker_.joinable() || !done_.load(std::memory_order_acquire))return;
    worker_.join();
    if(changed_)refreshRoot_=catalog_->root;
    changed_=false;
    finished_=true;
}
fs::path FolderFileActions::TakeRefreshRoot() {
    Receive();
    fs::path root;
    root.swap(refreshRoot_);
    return root;
}
std::uint64_t FolderFileActions::Draw(WindowSession& session,bool editorBusy) {
    Receive();
    if(!catalog_)return 0;
    if(open_ && matches_.size()==1) {
        open_=false;
        const auto id=session.ProjectForExport(matches_.front().first);
        Clear();
        return id;
    }
    const char* title=Title(intent_);
    if(open_) {
        ImGui::OpenPopup(title);
        open_=false;
    }
    const auto scale=ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowSize({std::min(450.f*scale,ImGui::GetMainViewport()->WorkSize.x-20.f*scale),0},ImGuiCond_Appearing);
    if(!ImGui::BeginPopupModal(title,nullptr,ImGuiWindowFlags_AlwaysAutoResize))return 0;
    bool close=false;
    std::uint64_t exportId=0;
    if(worker_.joinable()) {
        ImGui::TextDisabled("Checking references and organizing %zu %s…",paths_.size(),paths_.size()==1?"capture":"captures");
    } else if(finished_) {
        ImGui::TextWrapped("%s",message_.c_str());
        close=ImGui::Button("Done");
    } else if(intent_==FolderFileIntent::Export) {
        if(matches_.empty() && finishedFileCount_==paths_.size()) {
            if(paths_.size()==1)ImGui::TextUnformatted("This file is a finished export.");
            else ImGui::TextWrapped("These %zu files are finished exports.",paths_.size());
            if(ImGui::Button("Open with…"))
                message_=OpenExportsWith(static_cast<HWND>(ImGui::GetMainViewport()->PlatformHandleRaw),paths_);
            ImGui::SameLine();
            if(ImGui::Button(paths_.size()==1?"Show in Explorer":"Show first file in Explorer"))
                message_=RevealExport(paths_.front());
            if(!message_.empty())ImGui::TextWrapped("%s",message_.c_str());
        } else if(matches_.empty() && finishedFileCount_!=0) {
            ImGui::TextWrapped("The selection contains both original captures and finished files. Select a saved merge's captures to choose its export format, or select its finished files.");
        } else if(matches_.empty()) {
            ImGui::TextWrapped("This selection has no matching saved merge. To export an image from these original captures, drop the set on Merge. Finished files are available in All exports.");
        } else {
            ImGui::TextWrapped("Choose the saved merge to export.");
            for(std::size_t i=0;i<matches_.size();++i) {
                const auto& [manifest,label]=matches_[i];
                ImGui::PushID(static_cast<int>(i));
                if(ImGui::Selectable(label.c_str())) {exportId=session.ProjectForExport(manifest);close=true;}
                if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",label.c_str());
                ImGui::PopID();
            }
        }
        if(ImGui::Button("Close"))close=true;
    } else {
        ImGui::Text("%zu selected %s",paths_.size(),paths_.size()==1?"capture":"captures");
        if(ImGui::BeginChild("##captured-paths",{0,ImGui::GetTextLineHeightWithSpacing()*
               std::min<std::size_t>(paths_.size(),5)+ImGui::GetStyle().FramePadding.y*2},
               ImGuiChildFlags_Borders,ImGuiWindowFlags_HorizontalScrollbar)) {
            ImGuiListClipper clip;
            clip.Begin(static_cast<int>(paths_.size()));
            while(clip.Step())for(int i=clip.DisplayStart;i<clip.DisplayEnd;++i)
                ImGui::TextUnformatted(pathLabels_[i].c_str());
        }
        ImGui::EndChild();
        if(intent_==FolderFileIntent::NewFolder) {
            ImGui::TextWrapped("Create the folder in %s",destinationLabel_.c_str());
            ImGui::InputText("Folder name",name_,sizeof(name_));
        } else {
            ImGui::TextWrapped("You can restore these files to their original folders from the Windows Recycle Bin.");
        }
        const bool busy=session.Busy() || session.OpeningSavedProject() || editorBusy;
        if(busy)ImGui::TextWrapped("Wait for active jobs and project operations to finish before moving captures.");
        ImGui::BeginDisabled(busy || (intent_==FolderFileIntent::NewFolder && !name_[0]));
        if(ImGui::Button(intent_==FolderFileIntent::NewFolder?"Create folder and move":"Move to Recycle Bin"))
            Start(session);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if(ImGui::Button("Cancel"))close=true;
    }
    if(close) {
        ImGui::CloseCurrentPopup();
        Clear();
    }
    ImGui::EndPopup();
    return exportId;
}
}
