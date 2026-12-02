#pragma once
#include <imgui.h>

namespace Stack::Navigation {
inline bool BarePanelButton(const char* label, bool active, float horizontalPadding = 7.f) {
    const ImVec4 transparent(0.0f, 0.0f, 0.0f, 0.0f);
    const ImVec4 textColor = active
        ? ImGui::GetStyleColorVec4(ImGuiCol_SliderGrabActive)
        : ImGui::GetStyleColorVec4(ImGuiCol_Text);
    ImGui::PushStyleColor(ImGuiCol_Button, transparent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, transparent);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, transparent);
    ImGui::PushStyleColor(ImGuiCol_Text, textColor);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleVar(
        ImGuiStyleVar_FramePadding,
        ImVec2(horizontalPadding, 5.0f));
    const bool pressed = ImGui::Button(label);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
    return pressed;
}

inline bool PanelTab(const char* label,bool active,float width,float reserved=0.f) {
    const float unit=ImGui::GetFontSize()/13.f;
    if (ImGui::GetCursorPosX()>14.f*unit &&
        ImGui::GetCursorPosX()+ImGui::CalcTextSize(label).x+16.f*unit>width-14.f*unit-reserved)
        ImGui::NewLine();
    const bool clicked=BarePanelButton(label,active);
    if (active) {
        const auto lo=ImGui::GetItemRectMin(),hi=ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddLine({lo.x+6.f*unit,hi.y-unit},{hi.x-6.f*unit,hi.y-unit},
            ImGui::GetColorU32(ImGuiCol_Text,.75f),1.5f*unit);
    }
    return clicked;
}
}
