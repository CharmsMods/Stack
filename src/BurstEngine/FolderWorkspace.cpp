#include "FolderWorkspace.h"
#include "ModelPicker.h"
#include "Raw/RawGalleryInputPolicy.h"
#include "WindowSession.h"
#include "WindowStyle.h"
#include <imgui.h>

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
    focusMessage_.clear();
    pendingPath_=std::move(path);
    generation_=catalog_.Open(pendingPath_);
}

void FolderWorkspace::Restore() {
    restoring_=true;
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

const std::filesystem::path& FolderWorkspace::Root() const
{
    return snapshot_ ? snapshot_->root : pendingPath_;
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
    if (restore && result->restoredFilmstrip)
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
    if (!focusPath_.empty()) scope_.SelectRoot();
    gallery_.SetFolderItems(snapshot_,scope_.RelativeFolder());
    if (newLocation && !restore) RememberLocation();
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
    } else {
        if (!focusPath_.empty()) {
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
        if (auto event=gallery_.TakeAction(); event && !refreshing) {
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
    if (gallery_.Mode()!=initialMode) RememberLocation();
    if (const auto id=files_.Draw(session,editorBusy)) {
        session.SelectProject(id);
        action=FolderAction::ExportProject;
    }
    if (models.DrawDenoise(session)) action=FolderAction::ShowProject;
    if (!notice.empty()) ImGui::TextWrapped("%s",notice.c_str());
    return action;
}
}
