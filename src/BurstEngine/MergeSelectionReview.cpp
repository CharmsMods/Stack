#include "MergeSelectionReview.h"
#include "ThumbnailCache.h"
#include "WindowSession.h"
#include <algorithm>
#include <map>

namespace Stack::BurstEngine {
void MergeSelectionReview::Open(const WindowState& project, const SelectionResult& selection) {
    rows_.clear();
    otherIssues_.clear();
    owner_ = project.id;
    inspect_ = 0;
    preview_ = false;
    kept_ = project.sources.size();
    exclude_.assign(kept_, false);
    std::map<std::filesystem::path, std::size_t> indices;
    for (const auto& path : project.sources) {
        // A duplicate occurrence may itself be the issue; point to its last row.
        indices[path.lexically_normal()] = rows_.size();
        rows_.push_back({PathText(path.filename()), PathText(path), {}});
    }
    bool foundFirst = false;
    const auto addIssue = [&](const SelectionDiagnostic& issue) {
        const auto it = indices.find(issue.path.lexically_normal());
        std::string message = issue.message;
        if (!issue.relatedPath.empty()) message += "\nCompared with " + PathText(issue.relatedPath);
        if (it == indices.end()) {
            otherIssues_ += PathText(issue.path) + "\n" + message + "\n";
            return;
        }
        auto& text = rows_[it->second].issue;
        if (!text.empty()) text += "\n";
        text += message;
        if (!foundFirst) { inspect_ = it->second; foundFirst = true; }
    };
    for (const auto& issue : selection.skipped) addIssue(issue);
    for (const auto& issue : selection.warnings) addIssue(issue);
}

void MergeSelectionReview::Draw(WindowSession& session, ThumbnailCache& thumbnails) {
    const auto pending = session.PendingMergeReview();
    if (!pending) return;
    constexpr auto title = "Review selected burst";
    if (!ImGui::IsPopupOpen(title)) {
        if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return;
        ImGui::OpenPopup(title);
    }
    if (owner_ != pending->project.id) Open(pending->project, pending->selection);
    const auto* viewport = ImGui::GetMainViewport();
    const float scale = ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, {.5f,.5f});
    ImGui::SetNextWindowSize({std::min(540.f*scale, viewport->WorkSize.x*.94f),
                              std::min(530.f*scale, viewport->WorkSize.y*.9f)}, ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
    const auto& selection = pending->selection;
    ImGui::TextWrapped("%s", selection.error.empty()
        ? "Some capture metadata suggests a different burst. You can keep every frame."
        : selection.error.c_str());
    ImGui::TextDisabled("%zu of %zu captures included", kept_, rows_.size());
    ImGui::TextWrapped("Select a name to inspect it. Uncheck a capture to leave it out of this merge.");
    if (ImGui::BeginChild("##captures", {0, ImGui::GetFrameHeightWithSpacing()*5})) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows_.size()), ImGui::GetFrameHeightWithSpacing());
        while (clipper.Step()) for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            ImGui::PushID(i);
            bool keep = !exclude_[i];
            if (ImGui::Checkbox("##keep", &keep)) {
                exclude_[i] = !keep;
                if (keep) ++kept_; else --kept_;
            }
            ImGui::SameLine();
            if (!rows_[i].issue.empty()) { ImGui::TextUnformatted("!"); ImGui::SameLine(); }
            if (ImGui::Selectable(rows_[i].name.c_str(), inspect_ == i, ImGuiSelectableFlags_NoAutoClosePopups,
                                  {0,ImGui::GetFrameHeight()}))
                inspect_ = i;
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    if (!rows_.empty()) {
        const auto& row = rows_[inspect_];
        ImGui::TextWrapped("%s", row.path.c_str());
        if (!row.issue.empty()) ImGui::TextWrapped("%s", row.issue.c_str());
        ImGui::Checkbox("Preview frame", &preview_);
        if (preview_) {
            const auto image = thumbnails.Request(pending->project.sources[inspect_]);
            if (image.texture && image.width > 0 && image.height > 0) {
                const float fit = std::min(ImGui::GetContentRegionAvail().x / image.width, 100.f*scale / image.height);
                ImGui::Image(image.texture, {image.width*fit, image.height*fit});
            } else ImGui::TextDisabled("Preview unavailable or loading");
        }
    }
    if (!otherIssues_.empty()) ImGui::TextWrapped("%s", otherIssues_.c_str());
    ImGui::Separator();
    const bool revised = kept_ != rows_.size();
    ImGui::BeginDisabled(kept_ < 2 || (!revised && !selection.error.empty()));
    const bool merge = ImGui::Button(revised ? "Check and merge remaining" : "Merge all selected");
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool cancel = ImGui::Button("Cancel merge") || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (merge || cancel) {
        if (cancel) session.CancelMergeReview(owner_);
        else if (revised) session.RetryMergeReview(owner_, exclude_);
        else session.AcceptMergeReview(owner_);
        owner_ = 0;
        rows_.clear(); exclude_.clear(); otherIssues_.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
}
