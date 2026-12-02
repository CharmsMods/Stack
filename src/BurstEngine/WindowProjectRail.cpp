#include "WindowProjectRail.h"
#include "ThumbnailCache.h"
#include "WindowSession.h"
#include "App/AppHeaderStyle.h"
#include "App/NavigationRail.h"
#include "App/ProjectSidebarEntry.h"
#include "App/ProjectSidebarMenu.h"
#include <imgui_internal.h>

namespace Stack::BurstEngine {
namespace {
bool RailButton(const char* label, Navigation::Glyph glyph, bool selected, float scale,
    const Header::Palette& palette, bool& animating)
{
    const float extent = Navigation::ButtonExtent * scale;
    const bool click = ImGui::InvisibleButton(label, {extent, extent}, ImGuiButtonFlags_EnableNav);
    const ImRect box(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    const bool hover = ImGui::IsItemHovered();
    auto* draw = ImGui::GetWindowDrawList();
    const auto key=ImGui::GetItemID();
    auto* storage=ImGui::GetStateStorage();
    float amount=storage->GetFloat(key);
    const float target=selected ? 1.f : hover ? .6f : 0.f;
    Header::Approach(amount,target,24.f);
    storage->SetFloat(key,amount);
    animating |= amount!=target;
    if (amount>.001f) {
        auto fill=ImGui::IsItemActive()?palette.pressed:palette.selected;
        fill.w*=amount;
        draw->AddRectFilled(box.Min,box.Max,ImGui::GetColorU32(fill),9.f*scale);
    }
    if (ImGui::IsItemFocused()) draw->AddRect(box.Min,box.Max,ImGui::GetColorU32(palette.focus),9.f*scale,0,1.25f*scale);
    const float icon = 21.f * scale;
    const auto center = box.GetCenter();
    Navigation::DrawGlyph(draw, glyph, {center.x - icon * .5f, center.y - icon * .5f},
        icon, ImGui::GetColorU32(palette.text));
    if (hover) ImGui::SetTooltip("%s", label);
    return click;
}
}

RailAction ProjectRail::Draw(WindowSession& session, ThumbnailCache& thumbnails, BurstPage page,bool panelOpen)
{
    animating_=false;
    closeTarget_=0;
    const float scale = ImGui::GetStyle().FontScaleDpi;
    const float size = Navigation::ButtonExtent * scale;
    auto action = RailAction::None;
    const auto workspace = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    const auto palette = Header::ResolvePalette(workspace);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Header::ResolvePanelColor(workspace, Header::SectionTintOpacity));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {Navigation::BarPadding * scale, Navigation::BarPadding * scale});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 6.f * scale});
    if (ImGui::BeginChild("BurstNavigationRail", {Navigation::BarExtent * scale, 0},
            ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        const bool panelAvailable=page==BurstPage::Folder || (page==BurstPage::Project &&
            session.SelectedId() && session.State().denoiseModelSha256.empty());
        ImGui::BeginDisabled(!panelAvailable);
        if(RailButton("Side panel",Navigation::Glyph::Panel,panelOpen && panelAvailable,scale,palette,animating_))
            action=RailAction::TogglePanel;
        ImGui::EndDisabled();
        if(RailButton("Stack menu",Navigation::Glyph::Stack,ImGui::IsPopupOpen("Stack menu"),scale,palette,animating_))
            ImGui::OpenPopup("Stack menu");
        if(ImGui::IsPopupOpen("Stack menu"))
            ImGui::SetNextWindowPos({ImGui::GetWindowPos().x+ImGui::GetWindowWidth()+6.f*scale,ImGui::GetItemRectMin().y},ImGuiCond_Appearing);
        if(ImGui::BeginPopup("Stack menu")) {
            if(ImGui::MenuItem("Open saved Burst project…"))action=RailAction::OpenSavedSet;
            if(page==BurstPage::Project && session.SelectedId() && ImGui::MenuItem("Close project")) {
                closeTarget_=session.SelectedId();
                action=RailAction::CloseProject;
            }
            ImGui::EndPopup();
        }
        if (RailButton("Gallery", Navigation::Glyph::Library, page==BurstPage::Folder, scale, palette, animating_))
            action = RailAction::ShowFolder;
        if (RailButton("All exports", Navigation::Glyph::Queue, page==BurstPage::Exports, scale, palette, animating_))
            action = RailAction::ShowExports;
        ImGui::Separator();
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 3.f * scale);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 3.f * scale});
        if (ImGui::BeginChild("OpenProjectPills", {0,0}, ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground)) {
            const auto& projects = session.Projects();
            if (revision_!=session.AssetsRevision() || scale_!=scale) {
                rowOffsets_.assign(1,0.f);
                for (const auto& item:projects)
                    rowOffsets_.push_back(rowOffsets_.back()+Navigation::ProjectEntryHeight(size,scale,
                        item.coverWidth,item.coverHeight)+3.f*scale);
                scale_=scale;
                revision_=session.AssetsRevision();
            }
            const float start=ImGui::GetCursorPosY(), scroll=ImGui::GetScrollY();
            const auto first=std::upper_bound(rowOffsets_.begin(),rowOffsets_.end(),scroll);
            const auto count=static_cast<int>(projects.size());
            const int begin=std::max(0,static_cast<int>(first-rowOffsets_.begin())-1);
            for (int i=begin; i<count && rowOffsets_[i]<scroll+ImGui::GetWindowHeight(); ++i) {
                const auto& project = projects[i];
                ImGui::SetCursorPosY(start+rowOffsets_[i]);
                ImGui::PushID(static_cast<int>(project.id));
                ImGui::BeginDisabled(project.closing);
                if (ImGui::InvisibleButton("##ProjectPill", {size-4.f*scale,rowOffsets_[i+1]-rowOffsets_[i]-3.f*scale}, ImGuiButtonFlags_EnableNav)) {
                    session.SelectProject(project.id);
                    action = RailAction::ShowProject;
                }
                const auto lo=ImGui::GetItemRectMin(), hi=ImGui::GetItemRectMax();
                const bool middleClose=ImGui::IsMouseClicked(ImGuiMouseButton_Middle) &&
                    !ImGui::GetTopMostPopupModal() &&
                    ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup | ImGuiHoveredFlags_NoNavOverride);
                if(middleClose) {
                    ImGui::ClosePopupsOverWindow(ImGui::GetCurrentWindow(),false);
                    closeTarget_=project.id;
                    action=RailAction::CloseProject;
                }
                const auto& covers = project.outputs.empty() ? project.sources : project.outputs;
                const auto photo = !project.lookManifest.empty() ? thumbnails.Request(project.lookManifest)
                    : covers.empty() ? ThumbnailView{} : thumbnails.Request(covers.front());
                auto* draw=ImGui::GetWindowDrawList();
                Navigation::DrawProjectEntry(draw,lo,hi,scale,photo.texture,photo.width,photo.height,
                    project.name.c_str(),page==BurstPage::Project && project.id==session.SelectedId(),false,{0,0},{1,1});
                if (project.phase==WindowPhase::Processing) {
                    const float right=lo.x+(hi.x-lo.x)*static_cast<float>(project.fraction);
                    draw->AddLine({lo.x,hi.y-scale},{hi.x,hi.y-scale},ImGui::GetColorU32(ImGuiCol_Border),2*scale);
                    draw->AddLine({lo.x,hi.y-scale},{right,hi.y-scale},ImGui::GetColorU32(ImGuiCol_CheckMark),2*scale);
                } else if (project.phase==WindowPhase::WaitingForMemory || project.phase==WindowPhase::Failed ||
                           project.phase==WindowPhase::Queued || project.phase==WindowPhase::Analyzing) {
                    const auto ink=ImGui::GetColorU32(project.phase==WindowPhase::Failed
                        ? ImGuiCol_PlotLinesHovered : ImGuiCol_TextDisabled);
                    draw->AddCircleFilled({hi.x-3*scale,lo.y+3*scale},2.f*scale,ink);
                }
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s\n%s",project.name.c_str(),project.closing?"Closing project…":project.status.c_str());
                if(!project.closing) {
                    const bool busy=ImGui::IsPopupOpen("ProjectActions") && session.ProjectWorking(project.id);
                    const auto command=Navigation::DrawProjectMenu(project.name.c_str(),false,false,
                        busy?project.status.c_str():nullptr,scale,&animating_);
                    if(command==Navigation::ProjectMenuAction::Open) {
                        session.SelectProject(project.id);
                        action=RailAction::ShowProject;
                    } else if(command==Navigation::ProjectMenuAction::Close || command==Navigation::ProjectMenuAction::ForceClose) {
                        closeTarget_=project.id;
                        action=command==Navigation::ProjectMenuAction::Close ? RailAction::CloseProject : RailAction::ForceCloseProject;
                    }
                }
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            if (count) {
                ImGui::SetCursorPosY(start+rowOffsets_.back()-3.f*scale);
                ImGui::Dummy({1,0});
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();
    return action;
}
}
