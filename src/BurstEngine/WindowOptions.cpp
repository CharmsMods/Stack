#include "WindowOptions.h"
#include "WindowStyle.h"
#include <algorithm>
#include <array>

namespace Stack::BurstEngine {
namespace {
constexpr std::array<const char*, 4> FormatLabels{"DNG", "TIFF 16-bit", "JPEG", "PNG 16-bit"};
constexpr std::array<Output::Format, 4> Formats{
    Output::Format::Dng, Output::Format::Tiff16, Output::Format::Jpeg, Output::Format::Png
};

// Keep the full setting row keyboard accessible, including its switch.
void DrawSwitch(const char* label, bool& enabled)
{
    const float height = ImGui::GetFrameHeight();
    const float width = ImGui::GetContentRegionAvail().x;
    if (ImGui::InvisibleButton(label, {width, height}, ImGuiButtonFlags_EnableNav))
        enabled = !enabled;
    if (!ImGui::IsItemVisible())
        return;

    auto* draw = ImGui::GetWindowDrawList();
    const auto start = ImGui::GetItemRectMin();
    const auto end = ImGui::GetItemRectMax();
    const float middle = (start.y + end.y) * 0.5f;
    const float radius = height * 0.31f;
    const float right = end.x - radius * 0.4f;
    const float left = right - radius * 3.6f;
    const float thumb = enabled ? right - radius : left + radius;
    const auto track = enabled ? ImGuiCol_CheckMark
        : ImGui::IsItemHovered() ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg;
    draw->AddText({start.x, middle - ImGui::GetTextLineHeight() * 0.5f},
        ImGui::GetColorU32(ImGuiCol_Text), label);
    draw->AddRectFilled({left, middle - radius}, {right, middle + radius},
        ImGui::GetColorU32(track), radius);
    draw->AddRect({left, middle - radius}, {right, middle + radius},
        ImGui::GetColorU32(ImGuiCol_Border), radius);
    draw->AddCircleFilled({thumb, middle}, radius * 0.65f,
        ImGui::GetColorU32(enabled ? ImGuiCol_PlotLines : ImGuiCol_Text));
}

bool Choice(const char* label, bool selected, float width)
{
    if (selected)
        WindowStyle::PushPrimaryButton();
    const bool clicked = ImGui::Button(label, {width, 0});
    if (selected)
        ImGui::PopStyleColor(4);
    return clicked;
}

} // namespace

std::optional<BatchOptions> DrawMergeOptions(const BatchOptions& options)
{
    std::array<bool,4> formats{};
    for (std::size_t i=0; i<formats.size(); ++i)
        formats[i]=std::find(options.formats.begin(),options.formats.end(),Formats[i])!=options.formats.end();
    bool besideOriginals = options.location == OutputLocation::BesideOriginals;
    int smoothing = static_cast<int>(options.smoothing);
    bool estimateColor = options.clippedHighlights == Raw::Bracketing::ClippedHighlightMode::EstimateColor;
    const auto previousFormats=formats;
    const auto previousLocation=besideOriginals;
    const auto previousSmoothing=smoothing;
    const auto previousEstimate=estimateColor;
    bool autoResolution=options.autoResolution;
    bool aiAlignment=options.aiAlignment;
    ImGui::TextDisabled("Output formats");
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float half = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
    for (std::size_t i = 0; i < FormatLabels.size(); ++i) {
        if (i % 2)
            ImGui::SameLine();
        if (Choice(FormatLabels[i], formats[i], half))
            formats[i] = !formats[i];
    }

    ImGui::Spacing();
    ImGui::TextDisabled("Save to");
    if (Choice("New subfolder", !besideOriginals, half))
        besideOriginals = false;
    ImGui::SameLine();
    if (Choice("Beside originals", besideOriginals, half))
        besideOriginals = true;

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextDisabled("Reconstruction");
    DrawSwitch("Search for extra detail", autoResolution);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Look for repeatable detail and choose a supported output resolution. Off merges at native Bayer resolution.");
    static constexpr const char* smoothingLabels[]{"Off","Super-resolution only","All bracket results","Adapt to measured noise"};
    ImGui::Combo("Burst smoothing",&smoothing,smoothingLabels,4);
    DrawSwitch("Estimate clipped highlight color", estimateColor);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Use nearby color for highlights clipped in every exposure. Off fades them toward white.");
    DrawSwitch("AI-assisted alignment", aiAlignment);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Experimental. Requires the optional alignment model.");
    if (previousFormats==formats && previousLocation==besideOriginals && previousSmoothing==smoothing &&
        previousEstimate==estimateColor && options.autoResolution==autoResolution && options.aiAlignment==aiAlignment)
        return {};
    auto changed=options;
    changed.autoResolution=autoResolution;
    changed.aiAlignment=aiAlignment;
    if (previousFormats != formats) {
        changed.formats.clear();
        for (std::size_t i=0; i<formats.size(); ++i)
            if (formats[i]) changed.formats.push_back(Formats[i]);
    }
    changed.location=besideOriginals ? OutputLocation::BesideOriginals : OutputLocation::NewFolder;
    changed.smoothing=static_cast<Raw::Bracketing::BurstSmoothing>(smoothing);
    changed.clippedHighlights=estimateColor ? Raw::Bracketing::ClippedHighlightMode::EstimateColor
                                            : Raw::Bracketing::ClippedHighlightMode::SmoothWhite;
    return changed;
}
} // namespace Stack::BurstEngine
