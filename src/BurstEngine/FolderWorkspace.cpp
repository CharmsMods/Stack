#include "FolderWorkspace.h"
#include "ModelPicker.h"
#include "Raw/RawGalleryInputPolicy.h"
#include "WindowSession.h"
#include "WindowStyle.h"
#include <imgui.h>
#include <algorithm>

namespace Stack::BurstEngine {
void FolderWorkspace::SetWake(std::function<void()> wake)
{
    gallery_.SetWake(wake);
    files_.SetWake(wake);
    catalog_.SetWake(std::move(wake));
}

void FolderWorkspace::Open(std::filesystem::path path)
{
    gallery_.CancelInteraction();
    restoring_=false;
    focusPath_.clear();
    pickedPaths_.clear();
    chooseExternalAction_=false;
    focusMessage_.clear();
    recentMerge_=0;
    pendingPath_=std::move(path);
    generation_=catalog_.Open(pendingPath_);
}

void FolderWorkspace::OpenCaptures(std::vector<std::filesystem::path> paths) {
    // Same-folder picks share the regular Gallery. A search spanning unrelated
    // folders should neither recursively scan a common drive nor discover sets on open.
    if (paths.empty()) return;
    gallery_.CancelInteraction();
    focusPath_.clear();
    pickedPaths_.clear();
    chooseExternalAction_=false;
    focusMessage_.clear();
    if (pendingPath_.empty() && gallery_.SelectSources(paths)) return;
    const auto parent=paths.front().parent_path();
    const bool oneFolder=std::all_of(paths.begin(),paths.end(),[&](const auto& path) {
        return CompareStringOrdinal(parent.c_str(),-1,path.parent_path().c_str(),-1,TRUE)==CSTR_EQUAL;
    });
    if (oneFolder) {
        Open(parent);
    } else {
        if (!pendingPath_.empty() || restoring_) {
            catalog_.Cancel();
            pendingPath_.clear();
            restoring_=false;
        }
        chooseExternalAction_=true;
    }
    pickedPaths_=std::move(paths);
}

FolderAction FolderWorkspace::DrawExternalSelection(WindowSession& session) {
    if (!chooseExternalAction_ || pickedPaths_.empty()) return FolderAction::None;
    constexpr auto title="Open selected captures";
    if (!ImGui::IsPopupOpen(title)) {
        if (ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel))
            return FolderAction::None;
        ImGui::OpenPopup(title);
    }
    const auto width=std::min(430.f*ImGui::GetStyle().FontScaleDpi,ImGui::GetMainViewport()->WorkSize.x*.94f);
    ImGui::SetNextWindowSize({width,0},ImGuiCond_Appearing);
    FolderAction result=FolderAction::None;
    if (ImGui::BeginPopupModal(title,nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("The current gallery cannot show all %zu picked captures together.",pickedPaths_.size());
        if (ImGui::Button("Merge as one burst")) {
            Merge(session,std::move(pickedPaths_));
            chooseExternalAction_=false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Detect bursts")) {
            session.Select(std::move(pickedPaths_));
            result=FolderAction::ShowProject;
            chooseExternalAction_=false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape,false)) chooseExternalAction_=false;
        if (!chooseExternalAction_) { pickedPaths_.clear(); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
    return result;
}

void FolderWorkspace::Restore() {
    restoring_=true;
    pickedModeDuringRestore_=false;
    generation_=catalog_.RestoreLastLocation();
}

void FolderWorkspace::RememberLocation() {
    if (snapshot_ && snapshot_->error.empty())
        catalog_.RememberLocation(snapshot_->root,scope_.RelativeFolder(),gallery_.Mode()==GalleryMode::Filmstrip);
}

void FolderWorkspace::Merge(WindowSession& session, std::vector<std::filesystem::path> paths) {
    if (paths.size()<2) {
        focusMessage_="Select at least two captures to merge.";
        recentMerge_=0;
        return;
    }
    session.MergeSelection(std::move(paths));
    recentMerge_=session.SelectedId();
    focusMessage_.clear();
}

std::optional<std::filesystem::path> FolderWorkspace::Update()
{
    const auto refresh=files_.TakeRefreshRoot();
    if (!refresh.empty() && snapshot_ && refresh==snapshot_->root && pendingPath_.empty()) Open(refresh);
    auto result=catalog_.Take();
    if (!result || result->generation!=generation_) return {};
    const bool restore=restoring_;
    restoring_=false;
    pendingPath_.clear();
    if (restore && !pickedModeDuringRestore_ && result->restoredFilmstrip)
        gallery_.SetMode(*result->restoredFilmstrip ? GalleryMode::Filmstrip : GalleryMode::Grid);
    if (result->root.empty()) return {};
    if (result->regularFile) {
        if (!RawWorkspace::IsGalleryRawPath(result->root)) return std::move(result->root);
        Open(result->root.parent_path());
        focusPath_=std::move(result->root);
        return {};
    }
    const bool newLocation=!snapshot_ || snapshot_->root!=result->root || !snapshot_->error.empty();
    snapshot_=std::make_shared<FolderGalleryResult>(std::move(*result));
    scope_.SetCatalog(*snapshot_);
    if (restore) scope_.RestoreScope(snapshot_->restoredScope);
    if (!focusPath_.empty() || (!pickedPaths_.empty() && !chooseExternalAction_)) scope_.SelectRoot();
    gallery_.SetFolderItems(snapshot_,scope_.RelativeFolder());
    if ((newLocation && !restore) || (restore && pickedModeDuringRestore_)) RememberLocation();
    return {};
}

std::filesystem::path FolderWorkspace::SearchRoot() const {
    if(!snapshot_)return {};
    return scope_.RelativeFolder().empty() ? snapshot_->root : snapshot_->root/scope_.RelativeFolder();
}

FolderAction FolderWorkspace::Draw(WindowSession& session, ThumbnailCache& thumbnails, ModelPicker& models,
                                   const std::string& notice, bool editorBusy)
{
    FolderAction action=FolderAction::None;
    const auto initialMode=gallery_.Mode();
    if (ImGui::Button("Explorer…")) action=FolderAction::Browse;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Browse folders and captures");
    ImGui::SameLine();
    const bool searchShortcut=!ImGui::GetIO().WantTextInput &&
        !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel) &&
        ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_F);
    if (ImGui::Button("Search…") || searchShortcut) action=FolderAction::Search;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Search filenames and folders in Explorer (Ctrl+F)");
    if (snapshot_) {
        ImGui::SameLine();
        if (ImGui::Button("Refresh")) Open(snapshot_->root);
        ImGui::SameLine();
        if (scope_.Draw(gallery_.IncludeSubfolders())) {
            gallery_.SetFolderScope(scope_.RelativeFolder());
            RememberLocation();
        }
    }
    const bool refreshing=snapshot_ && pendingPath_==snapshot_->root;
    if (!pendingPath_.empty() && !refreshing) {
        ImGui::TextDisabled("Reading folder…");
    } else if (!snapshot_) {
        gallery_.Draw(thumbnails,restoring_ ? "Opening Gallery…" : "Open Explorer or drop a folder to browse your captures.");
        if (recentMerge_ && session.SelectedId()==recentMerge_) ImGui::TextDisabled("%s",session.State().status.c_str());
    } else {
        if (pendingPath_.empty() && !pickedPaths_.empty() && !chooseExternalAction_) {
            gallery_.UpdateFolder();
            if (!gallery_.FolderBusy()) {
                if (gallery_.SelectSources(pickedPaths_)) pickedPaths_.clear();
                // The first published listing already contains every path. Later snapshots enrich metadata.
                else chooseExternalAction_=true;
            }
        }
        if (pendingPath_.empty() && !focusPath_.empty()) {
            gallery_.UpdateFolder();
            if (!gallery_.FolderBusy()) {
                if (gallery_.FocusSource(focusPath_)) focusPath_.clear();
                else if (snapshot_->complete) {
                    focusMessage_=focusPath_.filename().u8string()+" is outside the original-capture gallery.";
                    focusPath_.clear();
                }
            }
        }
        const bool wrapActions=ImGui::GetContentRegionAvail().x < ImGui::GetFontSize()*36.f;
        const float footer=(wrapActions?2.f:1.f)*ImGui::GetFrameHeightWithSpacing()+ImGui::GetTextLineHeightWithSpacing()+
            2.f*ImGui::GetStyle().ItemSpacing.y+1.f;
        if (ImGui::BeginChild("##source-gallery",{0,-footer},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar))
            gallery_.Draw(thumbnails);
        ImGui::EndChild();
        if (auto event=gallery_.TakeAction()) {
            switch(event->action) {
            case GalleryAction::Merge: Merge(session,std::move(event->paths)); break;
            case GalleryAction::NewFolder:
            case GalleryAction::Trash:
            case GalleryAction::Export: {
                const auto intent=event->action==GalleryAction::NewFolder ? FolderFileIntent::NewFolder :
                    event->action==GalleryAction::Trash ? FolderFileIntent::Trash : FolderFileIntent::Export;
                files_.Begin(intent,std::move(event->paths),snapshot_,SearchRoot(),session);
                break;
            }
            default: break; // Group is handled within Gallery.
            }
        }
        ImGui::Separator();
        if (!snapshot_->error.empty()) ImGui::TextWrapped("%s",snapshot_->error.c_str());
        else if (!focusMessage_.empty()) ImGui::TextWrapped("%s",focusMessage_.c_str());
        else if (recentMerge_ && session.SelectedId()==recentMerge_)
            ImGui::TextDisabled("%zu captures  ·  %s",session.State().sources.size(),session.State().status.c_str());
        else if (refreshing) ImGui::TextDisabled("Refreshing folder…");
        else if (gallery_.FolderBusy()) ImGui::TextDisabled("Updating gallery…");
        else if (!snapshot_->complete) ImGui::TextDisabled("%zu captures  ·  Reading camera metadata…",gallery_.VisibleCount());
        else ImGui::TextDisabled("%zu captures",gallery_.VisibleCount());
        const auto selected=gallery_.SelectedCount();
        const auto count=selected ? selected : gallery_.VisibleCount();
        ImGui::BeginDisabled(selected<2 || refreshing || gallery_.FolderBusy());
        WindowStyle::PushPrimaryButton();
        if (ImGui::Button("Merge selection")) Merge(session,gallery_.SelectedPaths());
        ImGui::PopStyleColor(4);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Queue the selected captures as one burst. You can also drag them onto Merge.");
        ImGui::SameLine();
        ImGui::BeginDisabled(count<2 || refreshing || gallery_.FolderBusy());
        if (ImGui::Button("Detect bursts")) {
            session.Select(selected ? gallery_.SelectedPaths() : gallery_.VisiblePaths());
            action=FolderAction::ShowProject;
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Find compatible sets automatically in %zu %s captures.",count,selected?"selected":"visible");
        if (!wrapActions) ImGui::SameLine();
        if (ImGui::Button("Denoise photos…"))
            models.OpenDenoise(refreshing ? std::vector<std::filesystem::path>{} : gallery_.SelectedPaths(true));
        ImGui::SameLine();
        models.DrawAlignment();
    }
    if (gallery_.Mode()!=initialMode) {
        if (restoring_) pickedModeDuringRestore_=true;
        else RememberLocation();
    }
    if (!gallery_.SettlingDrop()) {
        if (const auto id=files_.Draw(session,editorBusy)) {
            session.SelectProject(id);
            action=FolderAction::ExportProject;
        }
    }
    if (const auto picked=DrawExternalSelection(session); picked!=FolderAction::None) action=picked;
    if (models.DrawDenoise(session)) action=FolderAction::ShowProject;
    if (!notice.empty()) ImGui::TextWrapped("%s",notice.c_str());
    return action;
}
}
