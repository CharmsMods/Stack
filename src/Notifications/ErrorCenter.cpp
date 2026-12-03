#include "ErrorCenter.h"
#include "NotificationPresenter.h"
#include <algorithm>
#include <cmath>
#include <ctime>
#include <imgui_internal.h>

namespace Stack::Notifications {
ImVec4 ErrorCenter::LogoInk(ImVec4 normal) {
    const auto sequence = history.Sequence();
    if (sequence == seen_)
        return normal;
    const auto now = ImGui::GetTime();
    if (pulseSequence_ != sequence) {
        if (!pulseSequence_ || now - pulseStart_ > 1.6)
            pulseStart_ = now;
        pulseSequence_ = sequence;
    }
    const float t = static_cast<float>((now - pulseStart_) / 1.6);
    const float pulse = t < 1.f && !SystemReducedMotion() ? .14f * (1.f - std::cos(t * 12.56637f)) * .5f : 0.f;
    return ImLerp(normal, ImVec4(1.f, .23f, .22f, normal.w), .73f + pulse);
}

bool ErrorCenter::Draw(const PresentationContext &context) {
    if (!open_ && !requested_)
        return false;
    constexpr auto title = "Errors###StackErrorHistory";
    if (requested_) {
        ImGui::OpenPopup(title);
        requested_ = false;
        open_ = true;
    }
    auto *vp = ImGui::GetMainViewport();
    const float unit = ImGui::GetFontSize() / 16.f;
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::SetNextWindowSize(
        {std::min(780.f * unit, vp->WorkSize.x * .88f), std::min(560.f * unit, vp->WorkSize.y * .78f)});
    ImGui::SetNextWindowPos(vp->GetWorkCenter(), ImGuiCond_Always, {.5f, .5f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16.f * unit, 16.f * unit});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 16.f * unit);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
    if (ImGui::BeginPopupModal(title, nullptr,
                               ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings)) {
        auto next = history.Snapshot();
        if (next != snapshot_) {
            auto index = 0;
            if (snapshot_ && selected_ < static_cast<int>(snapshot_->entries.size())) {
                const auto &old = snapshot_->entries[selected_];
                const auto found =
                    std::find_if(next->entries.begin(), next->entries.end(), [&](const auto &entry) {
                        return old.owner == entry.owner && old.title == entry.title &&
                               old.message == entry.message && old.details == entry.details &&
                               old.severity == entry.severity;
                    });
                if (found != next->entries.end())
                    index = static_cast<int>(found - next->entries.begin());
            }
            selected_ = index;
            snapshot_ = std::move(next);
            detailsHeader_.clear();
            labels_.clear();
            labels_.reserve(snapshot_->entries.size());
            for (const auto& entry : snapshot_->entries) {
                const auto& label = entry.title.empty() ? entry.message : entry.title;
                labels_.push_back({std::min(label.size(), label.find_first_of("\r\n")),
                    entry.count > 1 ? std::to_string(entry.count) + " occurrences" : std::string{}});
            }
        }
        seen_ = snapshot_->sequence;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Errors");
        ImGui::SameLine();
        const float closeWidth = ImGui::CalcTextSize("Close").x + ImGui::GetStyle().FramePadding.x * 2;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                             std::max(0.f, ImGui::GetContentRegionAvail().x - closeWidth));
        if (ImGui::Button("Close") || (ImGui::IsKeyPressed(ImGuiKey_Escape, false) &&
                                       ImGui::GetCurrentContext()->OpenPopupStack.Size ==
                                           ImGui::GetCurrentContext()->BeginPopupStack.Size)) {
            ImGui::CloseCurrentPopup();
            open_ = false;
        }
        if (!snapshot_->storageIssue.empty())
            ImGui::TextWrapped("%s", snapshot_->storageIssue.c_str());
        ImGui::Separator();
        const auto &entries = snapshot_->entries;
        if (entries.empty())
            ImGui::TextDisabled("No errors recorded.");
        else {
            const float height = std::max(30.f, ImGui::GetContentRegionAvail().y * .54f);
            if (ImGui::BeginChild("Error list", {0, height})) {
                ImGuiListClipper clip;
                clip.Begin(static_cast<int>(entries.size()));
                while (clip.Step())
                    for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                        const auto &e = entries[i];
                        const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
                        ImGui::PushID(i);
                        if (ImGui::Selectable("##error", i == selected_, 0, {0, rowHeight}) && selected_ != i) {
                            selected_ = i;
                            detailsHeader_.clear();
                        }
                        const auto lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
                        const auto& count = labels_[i].occurrences;
                        const float width = count.empty() ? 0.f : ImGui::CalcTextSize(count.c_str()).x;
                        const auto &label = e.title.empty() ? e.message : e.title;
                        const char* last = label.c_str() + labels_[i].end;
                        const float right = std::max(lo.x + 1.f, hi.x - width - 14.f * unit);
                        auto *draw = ImGui::GetWindowDrawList();
                        ImGui::RenderTextEllipsis(draw, {lo.x + 4.f * unit, lo.y}, {right, hi.y}, right,
                                                  label.c_str(), last, nullptr);
                        if (width > 0)
                            draw->AddText({hi.x - width - 3.f * unit, lo.y},
                                          ImGui::GetColorU32(ImGuiCol_TextDisabled), count.c_str());
                        ImGui::PopID();
                    }
                if (context.keepFixed)
                    context.keepFixed(ImGui::GetWindowDrawList());
            }
            ImGui::EndChild();
            ImGui::Separator();
            if (ImGui::BeginChild("Error details")) {
                const auto &e = entries[selected_];
                if (detailsHeader_.empty()) {
                    const std::time_t time = static_cast<std::time_t>(e.lastSeen / 1000);
                    std::tm local{};
                    char date[48]{};
                    if (!localtime_s(&local, &time))
                        std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M:%S", &local);
                    detailsHeader_ = e.severity + "  ·  " + e.owner + "  ·  " + date;
                }
                ImGui::TextDisabled("%s", detailsHeader_.c_str());
                if (!e.title.empty())
                    ImGui::TextWrapped("%s", e.title.c_str());
                if (!e.message.empty())
                    ImGui::TextWrapped("%s", e.message.c_str());
                if (!e.details.empty())
                    ImGui::TextWrapped("%s", e.details.c_str());
                if (context.keepFixed)
                    context.keepFixed(ImGui::GetWindowDrawList());
            }
            ImGui::EndChild();
        }
        if (context.keepFixed)
            context.keepFixed(ImGui::GetWindowDrawList());
        ImGui::EndPopup();
    } else
        open_ = ImGui::IsPopupOpen(title);
    ImGui::PopStyleVar(3);
    return open_;
}
}
