#pragma once
#include <imgui_internal.h>
#include <algorithm>

namespace Stack::Editor::RawLabInternal {
// Smooth programmatic reveals and wheel steps on the same timeline. A new
// wheel event extends the destination from the last outstanding request.
template<class Motion>
inline void PrepareBrowserScroll(Motion& motion,bool reduced) {
    if(!motion.active)return;
    motion.tween.Update(motion.value,motion.target,.18f,ImGui::GetTime(),ImGui::GetFrameCount(),reduced);
    ImGui::SetNextWindowScroll({-1,motion.value});
    motion.active=motion.tween.Active();
}
template<class Motion>
inline void BrowserWheel(Motion& motion,float rowHeight,bool reduced) {
    auto* window=ImGui::GetCurrentWindow();
    if(!ImGui::IsWindowHovered() || ImGui::GetIO().KeyCtrl)return;
    ImGui::SetKeyOwner(ImGuiKey_MouseWheelY,window->ID);
    const float wheel=ImGui::GetIO().MouseWheel;
    if(!wheel || window->ScrollMax.y<=0)return;
    if(!motion.active)motion.value=motion.target=window->Scroll.y;
    motion.target=std::clamp(motion.target-wheel*std::min(rowHeight*3.f,window->InnerRect.GetHeight()*.67f),
        0.f,window->ScrollMax.y);
    motion.active=true;
    if(reduced){ImGui::SetScrollY(motion.target);motion.active=false;}
}
// Draw after content. The overlay thumb does not participate in layout.
inline void RenderGalleryBrowserScroll(float unit) {
    auto* window=ImGui::GetCurrentWindow();
    if(window->SkipItems || window->ScrollMax.y<=0)return;
    const auto bounds=window->InnerRect;
    auto* storage=ImGui::GetStateStorage();
    const auto scrollKey=window->GetID("BrowserLastScroll"),timeKey=window->GetID("BrowserScrollTime");
    const float now=static_cast<float>(ImGui::GetTime());
    if(storage->GetFloat(scrollKey,-1)!=window->Scroll.y) {
        storage->SetFloat(scrollKey,window->Scroll.y);storage->SetFloat(timeKey,now);
    }
    const ImGuiID id=window->GetID("BrowserOverlayScrollbar");
    const ImRect rail({bounds.Max.x-10*unit,bounds.Min.y+6*unit},{bounds.Max.x-2*unit,bounds.Max.y-6*unit});
    const bool hover=ImGui::IsWindowHovered() && rail.Contains(ImGui::GetIO().MousePos);
    const bool dragging=GImGui->ActiveId==id;
    const float alpha=hover || dragging?1.f:std::clamp((storage->GetFloat(timeKey)+.85f-now)/.25f,0.f,1.f);
    if(alpha<=0)return;
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg,{0,0,0,0});
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha,ImGui::GetStyle().Alpha*alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding,5*unit);
    ImS64 scroll=static_cast<ImS64>(window->Scroll.y);
    const ImS64 visible=static_cast<ImS64>(bounds.GetHeight());
    ImGui::ScrollbarEx(rail,id,ImGuiAxis_Y,&scroll,visible,visible+static_cast<ImS64>(window->ScrollMax.y),ImDrawFlags_RoundCornersAll);
    if(scroll!=static_cast<ImS64>(window->Scroll.y))ImGui::SetScrollY(static_cast<float>(scroll));
    ImGui::PopStyleVar(2);ImGui::PopStyleColor();
}
}
