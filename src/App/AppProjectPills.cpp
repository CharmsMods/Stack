#include "AppShell.h"
#include "ProjectSidebarEntry.h"
#include "ProjectSidebarMenu.h"
#include "AppHeaderStyle.h"
#include "GlassNavigationFeedback.h"
#include "imgui_internal.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <string>

void AppShell::RenderProjectPills(const ImVec2& position, const ImVec2& size) {
    auto& rail = m_NavigationRail;
    rail.projectMenuOpen = false;
    ImGui::SetCursorScreenPos(position);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 3.f * rail.scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 3.f * rail.scale);
    const bool visible = ImGui::BeginChild("OpenProjectPills", size, ImGuiChildFlags_None,
        ImGuiWindowFlags_NoBackground);
    if (!visible) {
        ImGui::EndChild();
        ImGui::PopStyleVar(3);
        return;
    }
    const bool enabled = CanSwitchProjectWorkspace();
    ImGui::BeginDisabled(!enabled);
    for (const auto& workspace : m_ProjectWorkspaces) {
        if (workspace->id == m_GalleryWorkspaceId ||
            (workspace->galleryOpening && workspace->galleryOrigin.Valid() && workspace->galleryOpenIntent &&
             workspace->galleryOpenIntent==m_GalleryNavigationMotion->Intent())) continue;
        const auto id = workspace->id;
        if ((m_WorkspaceTabAction==WorkspaceTabAction::Close && m_WorkspaceTabActionId==id) ||
            m_PendingWorkspaceRetirement==id ||
            (m_PendingFileAction==PendingFileAction::CloseWorkspace && m_ActiveProjectWorkspace==id)) continue;
        ImGui::PushID(static_cast<int>(id));
        const bool requested = workspace->pendingSidebarSelection &&
            workspace->pendingSidebarSelection == m_GalleryNavigationMotion->Intent();
        const bool selected = id == m_ActiveProjectWorkspace || requested;
        const bool loading = workspace->galleryOpening || workspace->galleryWaitingForAdmission || workspace->galleryWork || requested;
        const bool dirty = workspace->editor->NeedsWorkspaceSaveBeforeTransition();
        unsigned texture=0; int width=0,height=0;
        auto& editor=*workspace->editor;
        const bool automatic=editor.IsAutoBracketWorkspace();
        const char* name=automatic ? "Auto bracket" : editor.GetCurrentProjectName().empty()
            ? "Untitled project" : editor.GetCurrentProjectName().c_str();
        // The captured cover already owns a small texture. While work is queued
        // or running, avoid polling render geometry or requesting another decode.
        if (!loading && !automatic && !editor.TryGetViewportPreviewOverview(texture,width,height)) {
            Stack::Renderer::ViewportPreviewGeometry geometry;
            const bool partial=editor.TryGetViewportPreviewGeometry(geometry) && geometry.resident.Partial();
            if (!partial && !editor.TryGetActiveRawWorkspacePresentationTexture(texture,width,height) &&
                editor.GetViewportOutputRenderGeneration() &&
                (!editor.IsBracketingToolActive() || editor.HasCurrentRawWorkspacePresentation())) {
                auto& pipeline=editor.GetPipeline(); texture=pipeline.GetOutputTexture();
                width=pipeline.GetCanvasWidth();height=pipeline.GetCanvasHeight();
            }
        }
        if (!texture || width <= 0 || height <= 0) {
            const auto& cover = workspace->galleryOrigin.thumbnail;
            if (cover) {
                texture = cover->texture;
                width = cover->width;
                height = cover->height;
            } else if (!loading && ImGui::IsRectVisible(ImVec2(size.x, size.x * 2.f))) {
                editor.TryGetBracketSidebarTexture(texture, width, height);
            }
        }
        const float rowHeight=Stack::Navigation::ProjectEntryHeight(size.x,rail.scale,
            texture ? width : 0, texture ? height : 0);
        // The workspace scope supplies identity; renaming must not replace the
        // active/navigation item during a press or save completion.
        const bool clicked = ImGui::InvisibleButton("##ProjectPill",
            ImVec2(size.x - 4.f * rail.scale, rowHeight), ImGuiButtonFlags_EnableNav);
        const bool over = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
        if (clicked) {
            QueueWorkspaceTabAction(WorkspaceTabAction::Select, id);
        }
        const bool middleClose = enabled && ImGui::IsMouseClicked(ImGuiMouseButton_Middle) &&
            ImGui::GetTopMostPopupModal() == nullptr &&
            ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup | ImGuiHoveredFlags_NoNavOverride);
        if (middleClose) {
            ImGui::ClosePopupsOverWindow(ImGui::GetCurrentWindow(), false);
            QueueWorkspaceTabAction(WorkspaceTabAction::Close, id);
        }
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        auto* draw = ImGui::GetWindowDrawList();
        if (workspace->galleryArrivalPending && ImGui::IsItemVisible()) {
            if (workspace->galleryArrivalStarted < 0) {
                workspace->galleryArrivalStarted=ImGui::GetTime();
                m_GalleryNavigationMotion->FinishWaiting(workspace->galleryTileLoaderIntent);
            }
            const float elapsed=float((ImGui::GetTime()-workspace->galleryArrivalStarted)/.32);
            const bool reduced = Stack::Notifications::SystemReducedMotion();
            const float t=reduced?1.f:std::clamp(elapsed,0.f,1.f);
            const float ease=t*t*(3.f-2.f*t);
            const auto& origin=workspace->galleryOrigin;
            if (origin.Valid() && t<1.f) {
                const auto mix=[&](ImVec2 a,ImVec2 b) {return ImVec2(a.x+(b.x-a.x)*ease,a.y+(b.y-a.y)*ease);};
                const float sourceWidth = origin.thumbnail ? float(origin.thumbnail->width) : origin.maximum.x - origin.minimum.x;
                const float sourceHeight = origin.thumbnail ? float(origin.thumbnail->height) : origin.maximum.y - origin.minimum.y;
                const float fit=std::max(0.f,std::min((max.x-min.x-4.f*rail.scale)/sourceWidth,
                    (max.y-min.y-4.f*rail.scale)/sourceHeight));
                const ImVec2 extent(sourceWidth*fit,sourceHeight*fit);
                const ImVec2 destination((min.x+max.x-extent.x)*.5f,(min.y+max.y-extent.y)*.5f);
                const ImRect flying(mix(origin.minimum,destination),mix(origin.maximum,{destination.x+extent.x,destination.y+extent.y}));
                for(int i=int(origin.trailing.size());i-->0;) {
                    if(const auto& layer=origin.trailing[i]) {
                        const float offset=(i+1)*4.f*rail.scale*(1.f-ease);
                        auto* foreground=ImGui::GetForegroundDrawList();
                        foreground->AddImageRounded((ImTextureID)(intptr_t)layer->texture,
                            {flying.Min.x+offset,flying.Min.y-offset},{flying.Max.x+offset,flying.Max.y-offset},
                            origin.uvMinimum,origin.uvMaximum,ImGui::GetColorU32(ImVec4(1,1,1,1.f-ease)),3.f*rail.scale);
                    }
                }
                if (origin.thumbnail)
                    ImGui::GetForegroundDrawList()->AddImageRounded((ImTextureID)(intptr_t)origin.thumbnail->texture,
                        flying.Min,flying.Max,origin.uvMinimum,origin.uvMaximum,IM_COL32_WHITE,3.f*rail.scale);
                if(loading)
                    Stack::Navigation::GalleryNavigationTransition::DrawLoader(*ImGui::GetForegroundDrawList(),flying,1.f,reduced);
            }
            if (t >= 1.f) {
                workspace->galleryArrivalPending = false;
                workspace->galleryOrigin.trailing = {};
            }
        }
        if (ImGui::IsItemVisible() && !workspace->galleryArrivalPending && !ImGui::IsItemClicked(ImGuiMouseButton_Middle))
            Stack::Navigation::DrawProjectEntry(draw,min,max,rail.scale,texture,width,height,
                loading && !texture ? "" : automatic ? "Auto" : name,selected,dirty);
        if (ImGui::IsItemVisible() && !workspace->galleryArrivalPending && loading) {
            Stack::Navigation::GalleryNavigationTransition::DrawLoader(*draw,{min,max},1.f,Stack::Notifications::SystemReducedMotion());
        }
        // Resolve command status only while this particular menu is open.
        const bool menuOpen=ImGui::IsPopupOpen("ProjectActions");
        const auto fileContext=menuOpen?editor.GetProjectFileCommandContext():EditorModule::ProjectFileCommandContext{};
        switch(Stack::Navigation::DrawProjectMenu(name,dirty,automatic,
            fileContext.busy?fileContext.busyReason.c_str():"",rail.scale)) {
        case Stack::Navigation::ProjectMenuAction::Open: QueueWorkspaceTabAction(WorkspaceTabAction::Select,id);break;
        case Stack::Navigation::ProjectMenuAction::Close: QueueWorkspaceTabAction(WorkspaceTabAction::Close,id);break;
        case Stack::Navigation::ProjectMenuAction::ForceClose: QueueWorkspaceTabAction(WorkspaceTabAction::ForceClose,id);break;
        default:break;
        }
        // Include the opening frame, and release the hold after selection,
        // Escape or an outside click. The reveal update consumes this next frame.
        rail.projectMenuOpen |= ImGui::IsPopupOpen("ProjectActions");
        if ((selected || workspace->galleryArrivalPending || workspace->galleryWaitingForAdmission) &&
            m_ScrollActiveProjectTabIntoView) ImGui::SetScrollHereY(.5f);
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    m_ScrollActiveProjectTabIntoView = false;
    m_WorkspaceCompositor.KeepChrome(ImGui::GetWindowDrawList());
    ImGui::EndChild();
    ImGui::PopStyleVar(3);
}
