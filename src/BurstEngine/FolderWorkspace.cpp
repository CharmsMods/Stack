#include "FolderWorkspace.h"
#include "ModelPicker.h"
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

void FolderWorkspace::ShowExplorer() { explorerVisible_=true; }
void FolderWorkspace::Hide() {
    gallery_.CancelInteraction();
    explorer_.Close();
}
bool FolderWorkspace::Animating() const {
    return (explorer_.IsOpen() && explorer_.NeedsFrame()) || gallery_.Animating();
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
    session.MergeSelection(std::move(paths));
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

void FolderWorkspace::DrawExplorer() {
    if (!explorer_.IsOpen())
        explorer_.Open(snapshot_ ? snapshot_->root : pendingPath_);
    if (auto folder=explorer_.Draw()) {
        if (folder->empty()) syncExplorer_=false;
        else Open(std::move(*folder),true);
    }
}

FolderAction FolderWorkspace::DrawGallery(WindowSession& session, ThumbnailCache& thumbnails, ModelPicker& models,
                                          const std::string& notice) {
    const auto initialMode=gallery_.Mode();
    bool layoutPicked=false;
    const bool recursive=gallery_.IncludeSubfolders();
    const float footer=ImGui::GetFrameHeightWithSpacing()+ImGui::GetTextLineHeightWithSpacing()+
        ImGui::GetStyle().ItemSpacing.y*2.f+1.f;
    if (ImGui::BeginChild("##source-gallery",{0,-footer},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar)) {
        const char* emptyMessage=snapshot_ ? "No original RAW captures in this folder." : restoring_ || !pendingPath_.empty() ?
            "Opening folder…" : "Choose a folder in Explorer to see its captures.";
        gallery_.Draw(thumbnails,emptyMessage,&layoutPicked);
    }
    ImGui::EndChild();
    if (layoutPicked || initialMode!=gallery_.Mode()) {
        modeChosen_=true;
        catalog_.RememberMode(gallery_.Mode()==GalleryMode::Filmstrip);
    }
    if (snapshot_ && recursive!=gallery_.IncludeSubfolders()) Reload(snapshot_->root);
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
    ImGui::Separator();
    if (!notice.empty()) ImGui::TextUnformatted(notice.c_str());
    else if (snapshot_ && !snapshot_->error.empty()) ImGui::TextUnformatted(snapshot_->error.c_str());
    else if (!message_.empty()) ImGui::TextUnformatted(message_.c_str());
    else if (recentMerge_ && session.SelectedId()==recentMerge_)
        ImGui::TextDisabled("%zu captures  ·  %s",session.State().sources.size(),session.State().status.c_str());
    else if (snapshot_ && !snapshot_->complete)
        ImGui::TextDisabled("%zu captures  ·  Reading folder…",gallery_.VisibleCount());
    else if (snapshot_ && gallery_.VisibleCount())
        ImGui::TextDisabled("%zu captures  ·  Drag photos for actions",gallery_.VisibleCount());
    else ImGui::Dummy({0,ImGui::GetTextLineHeight()});
    if (ImGui::Button("Denoise photos…")) models.OpenDenoise(gallery_.SelectedPaths(true));
    ImGui::SameLine();
    models.DrawAlignment();
    return models.DrawDenoise(session) ? FolderAction::ShowProject : FolderAction::None;
}

FolderAction FolderWorkspace::Draw(WindowSession& session, ThumbnailCache& thumbnails, ModelPicker& models,
                                   const std::string& notice, bool editorBusy) {
    const bool focusSearch=!ImGui::GetIO().WantTextInput &&
        !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel) &&
        ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_F,ImGuiInputFlags_RouteGlobal);
    if (ImGui::Button(explorerVisible_ ? "Hide Explorer" : "Show Explorer")) {
        explorerVisible_=!explorerVisible_;
        if (!explorerVisible_) explorer_.Close();
    }
    if (focusSearch) {
        ShowExplorer();
        explorer_.Open(snapshot_ ? snapshot_->root : pendingPath_,true);
    }
    if (snapshot_) {
        ImGui::SameLine();
        if (ImGui::Button("Refresh")) {
            explorer_.Refresh();
            Reload(snapshot_->root);
        }
    }
    if (!folderLabel_.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s",folderLabel_.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",folderLabel_.c_str());
    }
    if (explorerVisible_) {
        const auto available=ImGui::GetContentRegionAvail();
        const auto unit=ImGui::GetFontSize()/16.f;
        const bool beside=available.x>=650.f*unit;
        const ImVec2 size=beside ? ImVec2(std::clamp(available.x*.30f,230.f*unit,300.f*unit),0) :
            ImVec2(0,std::max(1.f,std::min(200.f*unit,available.y*.34f)));
        if (ImGui::BeginChild("##folder-navigator",size,ImGuiChildFlags_Borders,ImGuiWindowFlags_NoScrollbar))
            DrawExplorer();
        ImGui::EndChild();
        if (beside) ImGui::SameLine();
    }
    FolderAction action=FolderAction::None;
    if (ImGui::BeginChild("##folder-contents",{0,0},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar)) {
        action=DrawGallery(session,thumbnails,models,notice);
        if (!gallery_.SettlingDrop()) {
            if (const auto id=files_.Draw(session,editorBusy)) {
                session.SelectProject(id);
                action=FolderAction::ExportProject;
            }
        }
    }
    ImGui::EndChild();
    return action;
}
}
