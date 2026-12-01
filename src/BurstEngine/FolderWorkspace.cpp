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
    catalog_.SetWake(std::move(wake));
}

void FolderWorkspace::Open(std::filesystem::path path)
{
    focusPath_.clear();
    focusMessage_.clear();
    pendingPath_=std::move(path);
    generation_=catalog_.Open(pendingPath_);
}

const std::filesystem::path& FolderWorkspace::Root() const
{
    return snapshot_ ? snapshot_->root : pendingPath_;
}

std::optional<std::filesystem::path> FolderWorkspace::Update()
{
    auto result=catalog_.Take();
    if (!result || result->generation!=generation_) return {};
    pendingPath_.clear();
    if (result->regularFile) {
        if (!RawWorkspace::IsGalleryRawPath(result->root)) return std::move(result->root);
        Open(result->root.parent_path());
        focusPath_=std::move(result->root);
        return {};
    }
    snapshot_=std::make_shared<FolderGalleryResult>(std::move(*result));
    scope_.SetCatalog(*snapshot_);
    if (!focusPath_.empty()) scope_.SelectRoot();
    gallery_.SetFolderItems(snapshot_,scope_.RelativeFolder());
    return {};
}

std::filesystem::path FolderWorkspace::SearchRoot() const {
    if(!snapshot_)return {};
    return scope_.RelativeFolder().empty() ? snapshot_->root : snapshot_->root/scope_.RelativeFolder();
}

FolderAction FolderWorkspace::Draw(WindowSession& session, ThumbnailCache& thumbnails, ModelPicker& models,
                                   const std::string& notice)
{
    FolderAction action=FolderAction::None;
    if (ImGui::Button("Open folder…")) action=FolderAction::Browse;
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
        if (scope_.Draw(gallery_.IncludeSubfolders())) gallery_.SetFolderScope(scope_.RelativeFolder());
    }
    const bool refreshing=snapshot_ && pendingPath_==snapshot_->root;
    if (!pendingPath_.empty() && !refreshing) {
        ImGui::TextDisabled("Reading folder…");
    } else if (!snapshot_) {
        ImGui::TextDisabled("Open a folder or drop RAW captures here.");
        if (ImGui::Button("Denoise photos…")) models.OpenDenoise({});
        ImGui::SameLine();
        models.DrawAlignment();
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
        const bool wrapActions=ImGui::GetContentRegionAvail().x < ImGui::GetFontSize()*29.f;
        const float footer=(wrapActions?2.f:1.f)*ImGui::GetFrameHeightWithSpacing()+ImGui::GetTextLineHeightWithSpacing()+
            2.f*ImGui::GetStyle().ItemSpacing.y+1.f;
        if (ImGui::BeginChild("##source-gallery",{0,-footer},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar))
            gallery_.Draw(thumbnails);
        ImGui::EndChild();
        ImGui::Separator();
        if (!snapshot_->error.empty()) ImGui::TextWrapped("%s",snapshot_->error.c_str());
        else if (!focusMessage_.empty()) ImGui::TextWrapped("%s",focusMessage_.c_str());
        else if (refreshing) ImGui::TextDisabled("Refreshing folder…");
        else if (gallery_.FolderBusy()) ImGui::TextDisabled("Updating gallery…");
        else if (!snapshot_->complete) ImGui::TextDisabled("%zu captures  ·  Reading camera metadata…",gallery_.VisibleCount());
        else ImGui::TextDisabled("%zu captures",gallery_.VisibleCount());
        const auto selected=gallery_.SelectedCount();
        const auto count=selected ? selected : gallery_.VisibleCount();
        ImGui::BeginDisabled(count<2 || refreshing || gallery_.FolderBusy());
        WindowStyle::PushPrimaryButton();
        if (ImGui::Button(selected ? "Find bursts in selection" : "Find bursts in folder")) {
            session.Select(selected ? gallery_.SelectedPaths() : gallery_.VisiblePaths());
            action=FolderAction::ShowProject;
        }
        ImGui::PopStyleColor(4);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Review compatible groups of two or more captures before merging.");
        ImGui::SameLine();
        if (ImGui::Button("Denoise photos…"))
            models.OpenDenoise(refreshing ? std::vector<std::filesystem::path>{} : gallery_.SelectedPaths(true));
        if (!wrapActions) ImGui::SameLine();
        models.DrawAlignment();
    }
    if (models.DrawDenoise(session)) action=FolderAction::ShowProject;
    if (!notice.empty()) ImGui::TextWrapped("%s",notice.c_str());
    return action;
}
}
