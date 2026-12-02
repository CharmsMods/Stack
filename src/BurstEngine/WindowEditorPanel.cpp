#include "WindowView.h"
#include "WindowSession.h"
#include "WindowOptions.h"
#include "App/AppHeaderStyle.h"
#include "App/WorkspacePanelTab.h"
#include "Editor/NodeEditors/NodeEditorPanelPresentation.h"
#include "Editor/UI/WindowDrawOpacity.h"
#include "Notifications/NotificationPresenter.h"
#include <imgui_internal.h>
#include <algorithm>

namespace Stack::BurstEngine {
void WindowView::LayoutPanel(WindowSession& session,const ImGuiViewport* viewport,float scale) {
    auto& panel=panel_;
    panel.scale=scale;
    panel.visibleWidth=Navigation::BarExtent*scale;
    const bool gallery=page_==BurstPage::Folder;
    const auto& project=session.State();
    const bool available=gallery || (page_==BurstPage::Project && project.id && project.denoiseModelSha256.empty());
    const bool look=page_==BurstPage::Project && !project.lookManifest.empty() && !session.ProjectWorking(project.id);
    const auto owner=page_==BurstPage::Project ? project.id : 0;
    bool& open=gallery ? galleryPanelOpen_ : projectPanelOpen_;
    if (!panelInitialized_ || panelPage_!=page_ || panelProject_!=owner) {
        panelInitialized_=true;
        Navigation::FinishGalleryNavigatorResize(panel);
        if(panelProject_) projectPanels_[panelProject_]={editorTab_,projectPanelOpen_};
        if(owner) {
            const auto it=projectPanels_.find(owner);
            editorTab_=it==projectPanels_.end() ? (look ? EditorTab::Adjustments : EditorTab::Merge) : it->second.tab;
            projectPanelOpen_=it==projectPanels_.end() || it->second.open;
        }
        panelPage_=page_;panelProject_=owner;
        panel.panelAmount=available && open ? 1.f : 0.f;
        panel.panelMotion.Reset(panel.panelAmount);
    } else if (look && !hadLook_) editorTab_=EditorTab::Adjustments;
    hadLook_=look;
    panel.panelOpen=available && open;
    const bool resizeAllowed=gallery ? galleryControls_ && !session.Busy() : look && editorTab_==EditorTab::Adjustments;
    if (panel.galleryResizeActive && (!resizeAllowed || !panel.panelOpen || !ImGui::IsMouseDown(0))) {
        Navigation::FinishGalleryNavigatorResize(panel);
        open=panel.panelOpen;
    }
    const float availableWidth=std::max(0.f,viewport->WorkSize.x-panel.visibleWidth);
    const float rightEdge=resizeAllowed ? panel.editorPanelWidth : 360.f;
    const float preferredRight=std::min(rightEdge*scale,viewport->WorkSize.x*.6f);
    const float width=std::min(std::max(240.f*scale,preferredRight-panel.visibleWidth),availableWidth*.6f);
    const float target=panel.panelOpen ? 1.f : 0.f;
    if (panel.galleryResizeActive) panel.panelMotion.Reset(panel.panelAmount);
    else if (panel.panelAmount!=target || panel.panelMotion.Active())
        panel.panelMotion.Update(panel.panelAmount,target,.28f,Animation::FrameTween::ClockSeconds(),
            ImGui::GetFrameCount(),Notifications::SystemReducedMotion());
    panel.visiblePanelWidth=panel.panelAmount*width;
    panel.panelPosition={viewport->WorkPos.x+panel.visibleWidth,viewport->WorkPos.y};
    panel.panelSize={width,viewport->WorkSize.y};
    animating_|=panel.panelMotion.Active();
}

void WindowView::DrawSettings(WindowSession& session,ID3D11Device* device) {
    const bool gallery=page_==BurstPage::Folder;
    const auto& state=session.State();
    if (gallery) ImGui::TextDisabled("For the next Gallery merges");
    const bool busy=!gallery && session.ProjectWorking(state.id);
    ImGui::BeginDisabled(busy);
    if (auto options=DrawMergeOptions(gallery ? folder_.MergeOptions() : state.options)) {
        if (gallery) folder_.SetMergeOptions(std::move(*options));
        else session.SetOptions(std::move(*options));
    }
    ImGui::EndDisabled();
    models_.DrawAlignment();
    if (gallery) return;
    const auto owner=state.id;
    if (session.CanStart()) DrawReview(session,device);
    if (owner!=session.SelectedId()) return;
    if (!busy && !state.lookManifest.empty() && state.sources.size()>=2) {
        ImGui::BeginDisabled(state.options.formats.empty());
        const bool merge=ImGui::Button("Merge again");
        ImGui::EndDisabled();
        if (merge) {
            if (session.CanStart()) session.Start(state.options);
            else session.MergeSelection(state.sources,state.options);
        }
    }
}

void WindowView::DrawPanel(WindowSession& session,ID3D11Device* device) {
    auto& panel=panel_;
    if (panel.visiblePanelWidth<=.5f) return;
    const bool gallery=page_==BurstPage::Folder;
    if (!gallery && (!panelProject_ || page_!=BurstPage::Project || !session.State().denoiseModelSha256.empty())) return;
    const float unit=ImGui::GetFontSize()/13.f;
    const float fraction=panel.panelAmount;
    const auto tint=Header::ResolvePanelColor(ImGui::GetStyleColorVec4(ImGuiCol_WindowBg),Header::ResolveSectionTintOpacity(fraction));
    ImGui::SetNextWindowPos(panel.panelPosition);
    ImGui::SetNextWindowSize({panel.visiblePanelWidth,panel.panelSize.y});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize,{1,1});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,0.f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg,tint);
    const auto flags=ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoDocking|
        ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoFocusOnAppearing|ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##BurstSectionPanel",nullptr,flags)) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{14.f*unit,16.f*unit});
        const bool visible=ImGui::BeginChild("SectionContents",panel.panelSize,ImGuiChildFlags_AlwaysUseWindowPadding,
            ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar();
        if (visible) {
            const bool transition=panel.visiblePanelWidth<panel.panelSize.x-.5f;
            ImGui::BeginDisabled(transition);
            const auto tab=[&](const char* label,EditorTab id,bool active) {
                if (Navigation::PanelTab(label,active,panel.panelSize.x)) editorTab_=id;
            };
            if (gallery && !galleryControls_) {
                if(Navigation::PanelTab("Gallery",galleryControls_,panel.panelSize.x)) galleryControls_=true;
                ImGui::SameLine(0,8.f*unit);
            }
            if (hadLook_) {
                tab("Edit",EditorTab::Adjustments,editorTab_==EditorTab::Adjustments);
                ImGui::SameLine(0,8.f*unit);
            }
            const bool merge=gallery || !hadLook_ || editorTab_==EditorTab::Merge;
            if (gallery) {
                if(!galleryControls_ && Navigation::PanelTab("Merge settings",!galleryControls_,panel.panelSize.x)) galleryControls_=false;
            } else tab("Merge settings",EditorTab::Merge,merge);
            if (hadLook_) {
                ImGui::SameLine(0,8.f*unit);
                tab("Look tools",EditorTab::LookTools,editorTab_==EditorTab::LookTools);
            }
            ImGui::Spacing();
            if (gallery && galleryControls_) {
                if(folder_.DrawSidebar(tint)) { galleryControls_=false; animating_=true; }
                animating_|=folder_.Animating();
            } else {
                const auto active=gallery || !hadLook_ ? EditorTab::Merge : editorTab_;
                ImGui::PushID(static_cast<int>(panelProject_));
                ImGui::PushID(static_cast<int>(active));
                const bool bodyVisible=Editor::BeginControlsPanelBody(transition,&animating_);
                if (bodyVisible) {
                    if (active==EditorTab::Merge) DrawSettings(session,device);
                    else if (editor_.BoundTo(panelProject_)) {
                        if (active==EditorTab::Adjustments) editor_.DrawAdjustments();
                        else editor_.DrawLookTools();
                    }
                }
                auto* body=ImGui::GetCurrentWindow();
                ImGui::EndChild();
                if (bodyVisible) Editor::DrawControlsPanelScrollbar(body,panel.panelPosition.x+panel.panelSize.x,&animating_);
                ImGui::PopID();ImGui::PopID();
            }
            ImGui::EndDisabled();
            Editor::ApplyWindowDrawOpacity(ImGui::GetCurrentWindow(),fraction*fraction*(3.f-2.f*fraction));
        }
        ImGui::EndChild();
        if(ImGui::GetCurrentContext()->OpenPopupStack.empty()) ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(4);
    const bool resizeAllowed=gallery ? galleryControls_ && !session.Busy() : hadLook_ && editorTab_==EditorTab::Adjustments;
    if (resizeAllowed && (panel.panelAmount==1.f || panel.galleryResizeActive)) {
        Navigation::RenderEditorNavigatorResize(panel);
        (gallery ? galleryPanelOpen_ : projectPanelOpen_)=panel.panelOpen;
        animating_|=panel.galleryResizeActive || (!panel.panelOpen && panel.panelAmount>0.f);
    }
}

void WindowView::HandleProjectClose(WindowSession& session) {
    if (!closeTarget_) return;
    const auto* project=session.FindProject(closeTarget_);
    if (!project) {closeTarget_=0;return;}
    const bool working=session.ProjectWorking(closeTarget_);
    const bool editorActive=editor_.PendingFor(project->lookManifest);
    const bool failed=editor_.SaveFailedFor(project->lookManifest);
    constexpr auto title="Close project?";
    bool close=!editorActive && !working && !failed && !forceClose_;
    if (!close || ImGui::IsPopupOpen(title)) {
        if (!ImGui::IsPopupOpen(title)) {
            if(ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel)) return;
            ImGui::OpenPopup(title);
        }
        ImGui::SetNextWindowSizeConstraints({240,0},{ImGui::GetMainViewport()->WorkSize.x*.9f,FLT_MAX});
        if (!ImGui::BeginPopupModal(title,nullptr,ImGuiWindowFlags_AlwaysAutoResize)) return;
        ImGui::TextWrapped("%s",project->name.c_str());
        if (editorActive) ImGui::TextWrapped("Finishing this project's edits or file operation before closing.");
        if (working) ImGui::TextWrapped("Closing this project cancels its queued or running job.");
        if (failed) ImGui::TextWrapped("An edit or preset could not be saved. Closing discards the unsaved changes.");
        if (!close) {
            ImGui::BeginDisabled(editorActive);
            close=ImGui::Button(working ? "Cancel job and close" : failed ? "Discard changes and close" : "Close project");
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Keep open") || ImGui::IsKeyPressed(ImGuiKey_Escape,false)) closeTarget_=0;
        }
        if (close || !closeTarget_) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (!close || !closeTarget_) return;
    const bool viewing=page_==BurstPage::Project && session.SelectedId()==closeTarget_;
    const auto manifest=project->lookManifest;
    if (session.CloseProject(closeTarget_,working)) {
        editor_.Release(manifest);
        projectPanels_.erase(closeTarget_);
        if (viewing) {page_=BurstPage::Folder;panelProject_=0;}
    }
    closeTarget_=0;
}
}
