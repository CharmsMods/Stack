#include "NodeEditorPanelPresentation.h"
#include "Notifications/NotificationPresenter.h"
#include "App/AppHeaderStyle.h"
#include <imgui_internal.h>
#include <algorithm>
#include <cmath>

namespace Stack::Editor {
bool BeginControlsPanelBody(bool transitioning, bool* animating) {
    auto* host=ImGui::GetCurrentWindow();
    const auto windowId=host->GetID("ControlsScrollWindow");
    auto* body=ImGui::FindWindowByID(static_cast<ImGuiID>(host->StateStorage.GetInt(windowId)));
    const auto targetId=ImHashStr("ControlsScrollTarget");
    const auto currentId=ImHashStr("ControlsScrollCurrent");
    const auto appliedId=ImHashStr("ControlsScrollApplied");
    const auto frameId=ImHashStr("ControlsScrollFrame");
    const auto transitionId=ImHashStr("ControlsScrollTransition");
    const auto retainedScrollId=ImHashStr("ControlsRetainedScroll");
    const auto retainedHeightId=ImHashStr("ControlsRetainedHeight");
    auto& gui=*ImGui::GetCurrentContext();
    bool direct=true;
    if(body) {
        auto& state=body->StateStorage;
        const bool wasTransitioning=state.GetBool(transitionId);
        if (transitioning && !wasTransitioning) {
            state.SetFloat(retainedScrollId,body->Scroll.y);
            state.SetFloat(retainedHeightId,body->ContentSize.y);
        }
        if (transitioning || wasTransitioning) {
            // Clipped children may submit no controls. Keep their scroll range
            // through closing/reopening and the first fully visible frame.
            ImGui::SetNextWindowContentSize(ImVec2(0,state.GetFloat(retainedHeightId)));
            ImGui::SetNextWindowScroll(ImVec2(0,state.GetFloat(retainedScrollId)));
        }
        if (transitioning != wasTransitioning) state.SetBool(transitionId,transitioning);
        // NewFrame routes wheel input through native item/window ownership.
        // Filter only that accepted request, before BeginChild lays out controls.
        const bool wheel=gui.WheelingWindow==body && gui.WheelingWindowScrolledFrame==gui.FrameCount &&
            body->ScrollTarget.y<FLT_MAX && body->ScrollTargetCenterRatio.y==0.f;
        direct=transitioning || wasTransitioning || Stack::Notifications::SystemReducedMotion() || state.GetInt(frameId,-2)!=gui.FrameCount-1 ||
            body->Scroll.y!=state.GetFloat(appliedId,body->Scroll.y) ||
            (body->ScrollTarget.y<FLT_MAX && !wheel) ||
            gui.ActiveId==host->GetID("ControlsOverlayScroll");
        if(!direct) {
            float target=state.GetFloat(targetId,body->Scroll.y);
            float current=state.GetFloat(currentId,body->Scroll.y);
            if(wheel) {
                const float delta=body->ScrollTarget.y-body->Scroll.y;
                if(delta*(target-current)<0.f)target=current;
                target+=delta;
            }
            target=std::clamp(target,0.f,body->ScrollMax.y);
            current=std::clamp(current,0.f,body->ScrollMax.y);
            if(current!=target) {
                const float distanceToEdge = target < current ? current : body->ScrollMax.y-current;
                const float edgeBlend = std::clamp(distanceToEdge/100.f,0.f,1.f);
                Stack::Header::Approach(current,target,18.f+4.f*edgeBlend,.05f);
                ImGui::SetScrollY(body,current);
                if (animating) *animating = true;
            }
            state.SetFloat(targetId,target);state.SetFloat(currentId,current);
        }
    }
    const bool visible=ImGui::BeginChild("PanelBody",ImVec2(0,0),ImGuiChildFlags_None,
        ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollbar);
    body=ImGui::GetCurrentWindow();
    host->StateStorage.SetInt(windowId,static_cast<int>(body->ID));
    auto& state=body->StateStorage;
    // Scrollbar/key navigation and reopening take effect immediately, ending
    // any old wheel tail. Fractional wheel motion stays separate from ImGui's
    // pixel-rounded scroll so a small remaining distance cannot stall.
    if(direct || !visible) {state.SetFloat(targetId,body->Scroll.y);state.SetFloat(currentId,body->Scroll.y);}
    state.SetFloat(appliedId,body->Scroll.y);state.SetInt(frameId,gui.FrameCount);
    return visible;
}

void DrawControlsPanelScrollbar(ImGuiWindow* body,float seamX,bool* animating) {
    auto* host=ImGui::GetCurrentWindow();
    const auto id=host->GetID("ControlsOverlayScroll");
    auto& storage=body->StateStorage;
    const auto positionId=ImHashStr("ControlsScrollPosition");
    const auto timeId=ImHashStr("ControlsScrollTime");
    const float now=static_cast<float>(ImGui::GetTime());
    const bool moved=storage.GetFloat(positionId,body->Scroll.y)!=body->Scroll.y;
    if (moved || ImGui::GetActiveID()==id) storage.SetFloat(timeId,now);
    storage.SetFloat(positionId,body->Scroll.y);
    if (body->ScrollMax.y<=0) return;
    const float age=now-storage.GetFloat(timeId,-100.f);
    if (age>=.43f && ImGui::GetActiveID()!=id) return;
    if (animating) *animating = true;
    const bool reduced=Stack::Notifications::SystemReducedMotion();
    const float opacity=reduced ? (age<.35f ? 1.f : 0.f) :
        std::clamp(1.f-(age-.25f)/.18f,0.f,1.f);
    if (opacity<=0 && ImGui::GetActiveID()!=id) return;
    const float scale=ImGui::GetFontSize()/13.f;
    const ImRect rail({seamX-2.f*scale,body->InnerRect.Min.y},
        {seamX+1.f*scale,body->InnerRect.Max.y});
    const auto oldClip=host->ClipRect;
    host->ClipRect.Max.x=std::max(host->ClipRect.Max.x,rail.Max.x);
    host->DrawList->PushClipRect({rail.Min.x-5.f*scale,rail.Min.y},{rail.Max.x+5.f*scale,rail.Max.y},false);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarPadding,0.f);
    const auto touchPadding=ImGui::GetStyle().TouchExtraPadding;
    ImGui::GetStyle().TouchExtraPadding=ImVec2(4.f*scale,0);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding,3.f*scale);
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg,ImVec4(0,0,0,0));
    const auto ink=ImGui::GetStyleColorVec4(ImGuiCol_Text);
    for (const auto color:{ImGuiCol_ScrollbarGrab,ImGuiCol_ScrollbarGrabHovered,ImGuiCol_ScrollbarGrabActive})
        ImGui::PushStyleColor(color,ImVec4(ink.x,ink.y,ink.z,ink.w*opacity*.42f));
    const auto visible=static_cast<ImS64>(std::ceil(body->InnerRect.GetHeight()));
    ImS64 scroll=static_cast<ImS64>(body->Scroll.y);
    ImGui::ScrollbarEx(rail,id,ImGuiAxis_Y,&scroll,visible,
        visible+static_cast<ImS64>(std::ceil(body->ScrollMax.y)),ImDrawFlags_RoundCornersAll);
    if (static_cast<ImS64>(body->Scroll.y)!=scroll) {
        ImGui::SetScrollY(body,static_cast<float>(scroll));
        storage.SetFloat(timeId,now);
    }
    ImGui::PopStyleColor(4);ImGui::PopStyleVar(2);
    ImGui::GetStyle().TouchExtraPadding=touchPadding;
    host->DrawList->PopClipRect();host->ClipRect=oldClip;
}
}
