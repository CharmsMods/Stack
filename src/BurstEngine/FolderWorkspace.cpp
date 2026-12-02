#include "FolderWorkspace.h"
#include "ModelPicker.h"
#include "LookEditor.h"
#include "Raw/RawGalleryInputPolicy.h"
#include "WindowSession.h"
#include <imgui.h>
#include <algorithm>

namespace Stack::BurstEngine {
void FolderWorkspace::SetWake(std::function<void()> wake) {
    explorer_.SetWake(wake);
    gallery_.SetWake(wake);
    files_.SetWake(wake);
    catalog_.SetWake(std::move(wake));
}

void FolderWorkspace::Reload(const std::filesystem::path& path) {
    pendingPath_=path;
    generation_=catalog_.Open(pendingPath_,gallery_.IncludeSubfolders());
}

void FolderWorkspace::Open(std::filesystem::path path, bool fromExplorer) {
    if (path.empty()) return;
    gallery_.CancelInteraction();
    restoring_=false;
    rememberFolder_=true;
    fromExplorer_=fromExplorer;
    syncExplorer_=!fromExplorer;
    recentMerge_=0;
    message_.clear();
    if (snapshot_ && snapshot_->root!=path) {
        gallery_.SetFolderItems(nullptr);
        snapshot_.reset();
    }
    folderLabel_=path.u8string();
    Reload(path);
}

void FolderWorkspace::OpenContainingFolder(const std::vector<std::filesystem::path>& paths) {
    if (paths.empty()) return;
    const auto folder=paths.front().parent_path();
    Open(folder);
    if (std::any_of(paths.begin()+1,paths.end(),[&](const auto& path) {
        return CompareStringOrdinal(folder.c_str(),-1,path.parent_path().c_str(),-1,TRUE)!=CSTR_EQUAL;
    })) message_="Opened the first photo’s folder. Other folders are available in Explorer.";
}

void FolderWorkspace::ShowExplorer() { openExplorer_=true; }
void FolderWorkspace::Hide() {
    gallery_.CancelInteraction();
    savedGallery_.CancelInteraction();
    openExplorer_=false;
    sidebarCommand_=GalleryCommand::None;
    commandSources_.clear();
    explorer_.Close();
}
bool FolderWorkspace::Animating() const {
    return openExplorer_ || sidebarCommand_!=GalleryCommand::None || propertiesMotion_.Active() || propertiesAmount_!=(gallery_.PropertiesOpen() ? 1.f : 0.f) || (explorer_.IsOpen() && explorer_.NeedsFrame()) || (ShowingProjects() ? savedGallery_ : gallery_).Animating();
}
void FolderWorkspace::Restore() {
    restoring_=true;
    rememberFolder_=false;
    generation_=catalog_.RestoreLastLocation();
}

void FolderWorkspace::Merge(WindowSession& session, std::vector<std::filesystem::path> paths) {
    if (paths.size()<2) {
        message_="Select at least two captures to merge.";
        recentMerge_=0;
        return;
    }
    if (mergeOptions_.formats.empty()) {
        message_="Choose an output format in Merge settings, then drop the photos on Merge.";
        recentMerge_=0;
        return;
    }
    session.MergeSelection(std::move(paths),mergeOptions_);
    recentMerge_=session.SelectedId();
    message_.clear();
}

std::optional<std::filesystem::path> FolderWorkspace::Update() {
    const auto refreshed=files_.TakeRefreshRoot();
    if (!refreshed.empty() && snapshot_ && refreshed==snapshot_->root && pendingPath_.empty()) {
        explorer_.Refresh();
        Reload(refreshed);
    }
    auto result=catalog_.Take();
    if (!result || result->generation!=generation_) return {};
    if (!propertiesChosen_ && result->restoredProperties.has_value()) {
        propertiesChosen_=true;
        gallery_.SetPropertiesOpen(*result->restoredProperties);
        propertiesAmount_=gallery_.PropertiesOpen() ? 1.f : 0.f;
        propertiesMotion_.Reset(propertiesAmount_);
    }
    if (!modeChosen_ && result->restoredFilmstrip.has_value()) {
        gallery_.SetMode(*result->restoredFilmstrip ? GalleryMode::Filmstrip : GalleryMode::Grid);
        modeChosen_=true;
    }
    if (result->locationOnly) {
        pendingPath_=result->root;
        folderLabel_=pendingPath_.u8string();
        if (syncExplorer_) explorer_.SyncLocation(pendingPath_);
        return {};
    }
    const bool wasRestoring=restoring_;
    restoring_=false;
    pendingPath_.clear();
    if (result->root.empty()) {
        if (wasRestoring) {
            folderLabel_.clear();
            if (syncExplorer_) explorer_.SyncLocation({});
        }
        return {};
    }
    if (result->regularFile) {
        if (!fromExplorer_ && !RawWorkspace::IsGalleryRawPath(result->root)) return std::move(result->root);
        Open(result->root.parent_path());
        return {};
    }
    const bool firstListing=!snapshot_ || snapshot_->root!=result->root || !snapshot_->error.empty();
    snapshot_=std::make_shared<FolderGalleryResult>(std::move(*result));
    gallery_.SetFolderItems(snapshot_);
    if (firstListing && snapshot_->error.empty()) {
        folderLabel_=snapshot_->root.u8string();
        if (syncExplorer_) explorer_.SyncLocation(snapshot_->root);
    }
    if (rememberFolder_ && snapshot_->error.empty()) {
        catalog_.RememberFolder(snapshot_->root);
        rememberFolder_=false;
    }
    return {};
}

FolderAction FolderWorkspace::DrawGallery(WindowSession& session, ThumbnailCache& thumbnails, ModelPicker& models,
                                          const std::string& notice,LookEditor& editor) {
    gallery_.UpdateFolder();
    RefreshSavedGallery(session);
    auto& visible=ShowingProjects() ? savedGallery_ : gallery_;
    if(ShowingProjects() && visible.Mode()!=gallery_.Mode()) visible.SetMode(gallery_.Mode());
    const auto initialMode=visible.Mode();

    const float footer=ImGui::GetTextLineHeightWithSpacing();
    const auto space=ImGui::GetContentRegionAvail();
    const float unit=ImGui::GetFontSize()/16.f;
    const float target=gallery_.PropertiesOpen() ? 1.f : 0.f;
    if(propertiesAmount_!=target || propertiesMotion_.Active())
        propertiesMotion_.Update(propertiesAmount_,target,.24f,ImGui::GetTime(),ImGui::GetFrameCount(),LibraryUi::ReducedMotion());
    const float fullWidth=std::min(320.f*unit,space.x*.34f);
    const float detailsWidth=fullWidth*propertiesAmount_;
    const float gutter=gallery_.Mode()==GalleryMode::Grid ? std::clamp(space.x*.025f,12.f*unit,36.f*unit)*propertiesAmount_ : 0.f;
    const float height=std::max(1.f,space.y-footer);
    const auto drawInspector=[&](float laneHeight) {
        if(ImGui::BeginChild("PropertiesClip",{detailsWidth,laneHeight},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar)) {
            if(ImGui::BeginChild("Properties",{fullWidth,laneHeight},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar)) {
                ImGui::BeginDisabled(target==0.f);
                DrawProperties(thumbnails,editor);
                ImGui::EndDisabled();
            }
            ImGui::EndChild();
        }
        ImGui::EndChild();
    };
    const bool filmstrip=visible.Mode()==GalleryMode::Filmstrip && visible.VisibleCount()>0;
    const float bodyWidth=filmstrip ? space.x : std::max(1.f,space.x-detailsWidth-gutter);
    std::optional<std::filesystem::path> opened;
    if (ImGui::BeginChild("##source-gallery",{bodyWidth,height},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar)) {
        const char* emptyMessage=ShowingProjects() ? "No saved Burst projects for this folder." :
            snapshot_ ? "No original RAW captures in this folder." : restoring_ || !pendingPath_.empty() ?
            "Opening folder…" : "Choose a folder in Browse to see its captures.";
        const GalleryView::InspectorLane lane{detailsWidth,gutter,drawInspector};
        opened=visible.Draw(thumbnails,emptyMessage,filmstrip ? &lane : nullptr);
    }
    ImGui::EndChild();
    if(!filmstrip && detailsWidth>.5f) {
        ImGui::SameLine(0,gutter);
        drawInspector(height);
    }
    if (opened && ShowingProjects()) {
        const auto id=session.ProjectForExport(*opened);
        if(id) { session.SelectProject(id); return FolderAction::ShowProject; }
        if (_wcsicmp(opened->extension().c_str(),L".burstproject")==0) editor.Open(*opened);
        else {
            for(const auto& project:session.Projects()) {
                if(!project.closing && std::find(project.outputs.begin(),project.outputs.end(),*opened)!=project.outputs.end()) {
                    session.SelectProject(project.id);
                    return FolderAction::ShowProject;
                }
            }
            visible.SetMode(GalleryMode::Filmstrip);
        }
    }
    if (initialMode!=visible.Mode()) {
        if(ShowingProjects()) gallery_.SetMode(visible.Mode());
        modeChosen_=true;
        catalog_.RememberMode(gallery_.Mode()==GalleryMode::Filmstrip);
    }

    if (auto event=gallery_.TakeAction(); event && snapshot_) {
        switch(event->action) {
        case GalleryAction::Merge: Merge(session,std::move(event->paths)); break;
        case GalleryAction::FindBursts:
            session.Select(std::move(event->paths));
            return FolderAction::ShowProject;
        case GalleryAction::NewFolder:
        case GalleryAction::Trash:
        case GalleryAction::Export: {
            const auto intent=event->action==GalleryAction::NewFolder ? FolderFileIntent::NewFolder :
                event->action==GalleryAction::Trash ? FolderFileIntent::Trash : FolderFileIntent::Export;
            files_.Begin(intent,std::move(event->paths),snapshot_,snapshot_->root,session);
            break;
        }
        default: break; // Group is handled within Gallery.
        }
    }
    ImGui::TextDisabled("%zu selected",visible.SelectedCount());
    ImGui::SameLine();
    if (!notice.empty()) ImGui::TextUnformatted(notice.c_str());
    else if (snapshot_ && !snapshot_->error.empty()) ImGui::TextUnformatted(snapshot_->error.c_str());
    else if (!message_.empty()) ImGui::TextUnformatted(message_.c_str());
    else if (recentMerge_ && session.SelectedId()==recentMerge_)
        ImGui::TextDisabled("%zu captures  ·  %s",session.State().sources.size(),session.State().status.c_str());
    else if(ShowingProjects() && !editor.GalleryEditStatus().empty()) ImGui::TextUnformatted(editor.GalleryEditStatus().c_str());
    else if(ShowingProjects()) ImGui::TextDisabled("%s",savedCount_.c_str());
    else if (snapshot_ && !snapshot_->complete)
        ImGui::TextDisabled("%zu captures  ·  Reading folder…",gallery_.VisibleCount());
    else if (snapshot_) ImGui::TextDisabled("%zu captures   ·   %s",
        gallery_.VisibleCount(),folderLabel_.c_str());
    else ImGui::Dummy({0,ImGui::GetTextLineHeight()});
    if(sidebarCommand_==GalleryCommand::Denoise) models.OpenDenoise(std::move(commandSources_));
    if(sidebarCommand_==GalleryCommand::FindBursts) {
        sidebarCommand_=GalleryCommand::None;
        session.Select(std::move(commandSources_));
        return FolderAction::ShowProject;
    }
    sidebarCommand_=GalleryCommand::None;
    return models.DrawDenoise(session) ? FolderAction::ShowProject : FolderAction::None;
}

bool FolderWorkspace::DrawSidebar(ImVec4 surface) {
    const bool subfolders=gallery_.IncludeSubfolders();
    const bool properties=gallery_.PropertiesOpen();
    const auto command=sidebar_.Draw(gallery_,savedGallery_,projectFilter_,{projectCounts_[0].c_str(),projectCounts_[1].c_str()},surface);
    if(command==GalleryCommand::Browse) ShowExplorer();
    else if(command==GalleryCommand::Refresh && snapshot_) {
        explorer_.Refresh();
        Reload(snapshot_->root);
    } else if(command==GalleryCommand::Denoise || command==GalleryCommand::FindBursts) {
        commandSources_=gallery_.SelectedPaths(true);
        sidebarCommand_=command;
    }
    if(properties!=gallery_.PropertiesOpen()) {
        propertiesChosen_=true;
        catalog_.RememberProperties(gallery_.PropertiesOpen());
    }
    if (command==GalleryCommand::Layout) {
        modeChosen_=true;
        catalog_.RememberMode(gallery_.Mode()==GalleryMode::Filmstrip);
    }
    if(snapshot_ && subfolders!=gallery_.IncludeSubfolders()) Reload(snapshot_->root);
    return command==GalleryCommand::Settings;
}

FolderAction FolderWorkspace::Draw(WindowSession& session, ThumbnailCache& thumbnails, ModelPicker& models,
                                   const std::string& notice, LookEditor& editor, SIZE monitorWorkSize) {
    const bool focusSearch=!ImGui::GetIO().WantTextInput &&
        !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel) &&
        ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_F,ImGuiInputFlags_RouteGlobal);
    if (openExplorer_ || focusSearch) {
        openExplorer_=false;
        explorer_.Open(snapshot_ ? snapshot_->root : pendingPath_,focusSearch);
    }
    if (explorer_.IsOpen()) {
        if (auto folder=explorer_.Draw({float(monitorWorkSize.cx),float(monitorWorkSize.cy)},sidebar_.BrowseAnchor())) {
            if (folder->empty()) syncExplorer_=false;
            else Open(std::move(*folder),true);
        }
    }
    FolderAction action=FolderAction::None;
    if (ImGui::BeginChild("##folder-contents",{0,0},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar)) {
        action=DrawGallery(session,thumbnails,models,notice,editor);
        if (!gallery_.SettlingDrop()) {
            if (const auto id=files_.Draw(session,editor.Busy() || editor.Saving() || editor.HasPendingOpen())) {
                session.SelectProject(id);
                action=FolderAction::ExportProject;
            }
        }
    }
    ImGui::EndChild();
    return action;
}
}
