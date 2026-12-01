#include "WindowStyle.h"

#include "App/settings/AppearanceTheme.h"

namespace Stack::BurstEngine::WindowStyle {
namespace {

ImVec4 SystemColor(int index)
{
    const COLORREF color = GetSysColor(index);
    return {GetRValue(color) / 255.0f, GetGValue(color) / 255.0f, GetBValue(color) / 255.0f, 1.0f};
}

} // namespace

bool HighContrast()
{
    HIGHCONTRASTW settings{sizeof(settings)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(settings), &settings, 0)
        && (settings.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

StackAppearance::AppearanceManager& Appearance()
{
    static StackAppearance::AppearanceManager manager;
    return manager;
}

void ConfigureFont()
{
    Appearance().Load(false);
    Appearance().SetupFonts(ImGui::GetIO());
}

void Apply(float dpiScale, bool highContrast)
{
    auto& style = ImGui::GetStyle();
    style = ImGuiStyle{};
    Appearance().ApplyCurrentTheme(ImGui::GetIO(), style);
    style.Colors[ImGuiCol_WindowBg] = Appearance().GetEffectiveWindowBackgroundColor();
    style.ScaleAllSizes(dpiScale);
    style.FontSizeBase = 16.0f;
    style.FontScaleDpi = dpiScale;
    if (highContrast) {
        const auto surface = SystemColor(COLOR_WINDOW);
        const auto text = SystemColor(COLOR_WINDOWTEXT);
        const auto active = SystemColor(COLOR_HIGHLIGHT);
        for (auto role : {ImGuiCol_WindowBg, ImGuiCol_ChildBg, ImGuiCol_PopupBg, ImGuiCol_FrameBg,
                          ImGuiCol_Button, ImGuiCol_FrameBgActive, ImGuiCol_FrameBgHovered})
            style.Colors[role] = surface;
        for (auto role : {ImGuiCol_Text, ImGuiCol_TextDisabled, ImGuiCol_Border, ImGuiCol_Separator})
            style.Colors[role] = text;
        for (auto role : {ImGuiCol_NavCursor, ImGuiCol_CheckMark, ImGuiCol_HeaderActive,
                          ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive})
            style.Colors[role] = active;
    }
}
ImVec4 WarningColor()
{
    return ImGui::GetStyleColorVec4(ImGuiCol_PlotLinesHovered);
}

void PushPrimaryButton()
{
    const auto* colors = ImGui::GetStyle().Colors;
    const auto accent=colors[ImGuiCol_NavCursor];
    const float luminance=accent.x*.2126f+accent.y*.7152f+accent.z*.0722f;
    ImGui::PushStyleColor(ImGuiCol_Text, luminance>.5f ? ImVec4(0,0,0,1) : ImVec4(1,1,1,1));
    ImGui::PushStyleColor(ImGuiCol_Button, colors[ImGuiCol_NavCursor]);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, colors[ImGuiCol_SliderGrab]);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, colors[ImGuiCol_SliderGrabActive]);
}

} // namespace Stack::BurstEngine::WindowStyle
