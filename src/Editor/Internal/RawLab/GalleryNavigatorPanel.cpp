#include "GalleryNavigatorPanel.h"
#include "GalleryFileTypeFilter.h"
#include "App/AppHeaderStyle.h"

#include <imgui_internal.h>
#include <algorithm>
#include <cstring>

namespace Stack::Editor::RawLabInternal {
namespace {
namespace Ui = Stack::LibraryUi;
constexpr const char* CategoryLabels[]{"Original images", "Saved projects", "Brackets"};
constexpr Ui::Icon CategoryIcons[]{Ui::Icon::Gallery, Ui::Icon::SavedEdits, Ui::Icon::Bracket};
void Space(float height) { if (height > 0) ImGui::Dummy(ImVec2(0, height)); }
bool Equal(ImVec4 a, ImVec4 b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; }
}

void GalleryNavigatorPanel::PreparePalette(ImVec4 surface) {
    surface.w = 1.f;
    const std::array inputs{surface, ImGui::GetStyleColorVec4(ImGuiCol_Text),
        ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled)};
    if (m_PaletteReady && Equal(inputs[0], m_PaletteInputs[0]) &&
        Equal(inputs[1], m_PaletteInputs[1]) && Equal(inputs[2], m_PaletteInputs[2])) return;
    m_PaletteReady = true;
    m_PaletteInputs = inputs;
    m_Surface = surface;
    m_Buttons=Ui::GalleryColors(surface,inputs[1]);
    m_Secondary=Header::Blend(surface,m_Buttons.text,.72f);
}

void GalleryNavigatorPanel::Text(const char* text, ImVec2 minimum, ImVec2 maximum, bool secondary) {
    ImGui::PushStyleColor(ImGuiCol_Text, secondary ? m_Secondary : m_Buttons.text);
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), minimum, maximum,
        maximum.x, text, text + std::strlen(text), nullptr);
    ImGui::PopStyleColor();
}

bool GalleryNavigatorPanel::Button(const char* id, const char* label, Ui::Icon icon,
    ImVec2 size, bool selected, const char* count, ButtonLayout layout) {
    if (layout==ButtonLayout::Centered)
        return Ui::GalleryCenteredButton(id,label,icon,size,selected,m_Unit,m_Buttons);
    const float leading = layout == ButtonLayout::Folder ? 14.f : 0.f;
    ImGui::PushStyleColor(ImGuiCol_Button, selected ? m_Buttons.selected : ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, selected ? m_Buttons.selected : m_Buttons.hover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, m_Buttons.selected);
    const bool clicked = ImGui::Button(id, size);
    ImGui::PopStyleColor(3);
    if (!ImGui::IsItemVisible()) return clicked;
    const auto minimum = ImGui::GetItemRectMin(), maximum = ImGui::GetItemRectMax();
    auto* draw = ImGui::GetWindowDrawList();
    const float alpha = ImGui::GetStyle().Alpha;
    const auto ink = [&](ImVec4 color) { color.w *= alpha; return ImGui::ColorConvertFloat4ToU32(color); };
    if (selected) draw->AddRectFilled(ImVec2(minimum.x, minimum.y + 9 * m_Unit),
        ImVec2(minimum.x + 2 * m_Unit, maximum.y - 9 * m_Unit), ink(m_Buttons.text), m_Unit);
    const bool hasLabel = label[0] != '\0';
    const float iconLeft = (10 + leading) * m_Unit;
    Ui::DrawIcon(icon, ImVec2(minimum.x + iconLeft, (minimum.y + maximum.y - 17 * m_Unit) * .5f),
        17 * m_Unit, ink(m_Buttons.text));
    float textRight = maximum.x - 10 * m_Unit;
    if (layout == ButtonLayout::Sort) {
        textRight -= 16 * m_Unit;
        Ui::DrawIcon(Ui::Icon::ChevronDown, ImVec2(maximum.x - 20 * m_Unit,
            (minimum.y + maximum.y - 12 * m_Unit) * .5f), 12 * m_Unit, ink(m_Secondary));
    }
    if (count) {
        ImGui::PushFont(nullptr, 12 * m_Unit);
        const auto measured = ImGui::CalcTextSize(count);
        draw->AddText(ImVec2(textRight - measured.x, (minimum.y + maximum.y - measured.y) * .5f),
            ink(selected ? m_Buttons.text : m_Secondary), count);
        textRight -= measured.x + 12 * m_Unit;
        ImGui::PopFont();
    }
    const ImVec2 textMin(minimum.x + iconLeft + 26 * m_Unit,
        (minimum.y + maximum.y - ImGui::GetFontSize()) * .5f);
    if (hasLabel) Text(label, textMin, ImVec2(std::max(textMin.x, textRight), maximum.y));
    return clicked;
}

GalleryPanelResult GalleryNavigatorPanel::RenderPanel(int category, unsigned visibleCategories,
    const std::array<const char*,3>& counts, ImVec4 surface, std::uint64_t fileTypes,
    const std::function<void()>& footer, Observer observer, bool burstProjects, const char* savedProjectsCount) {
    GalleryPanelResult result;
    m_Unit = ImGui::GetFontSize() / 16.f;
    PreparePalette(surface);

    const bool compact = ImGui::GetWindowHeight() < 560 * m_Unit;
    const float rowHeight = (compact ? 30.f : 32.f) * m_Unit;
    ImGui::PushFont(nullptr, 14 * m_Unit);
    ImGui::PushStyleColor(ImGuiCol_Text, m_Buttons.text);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, m_Secondary);
    ImGui::PushStyleColor(ImGuiCol_Separator, Header::Blend(m_Surface, m_Buttons.text, .14f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5 * m_Unit);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 10 * m_Unit);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 5 * m_Unit);
    const float footerHeight = 90 * m_Unit;
    const float contentHeight = std::max(1.f, ImGui::GetContentRegionAvail().y-footerHeight-12*m_Unit);
    // On short windows only the content scrolls; view controls stay reachable.
    if (ImGui::BeginChild("NavigatorContent", {0, contentHeight}, ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground)) {
        const float contentWidth=ImGui::GetContentRegionAvail().x;
        const float linkWidth=26*m_Unit;
        ImVec2 linkAt{};
        for (int index = 0; index < 3; ++index) {
            if (!(visibleCategories & (1u << index))) continue;
            // Keep the three shared category IDs and their linked selection (3).
            if (index == 1 && savedProjectsCount) {
                if (Button("##SavedProjects", "Projects", Ui::Icon::SavedEdits,
                        ImVec2(-1, rowHeight), category == 4, savedProjectsCount))
                    result.category = 4;
                Space(2 * m_Unit);
            }
            ImGui::PushID(index);
            const bool projectRow=burstProjects && index>0;
            const char* label=projectRow ? (index==1 ? "Brackets" : "Denoise") : CategoryLabels[index];
            const auto icon=projectRow ? (index==1 ? Ui::Icon::Bracket : Ui::Icon::Denoise) : CategoryIcons[index];
            if (Button("##Category", label, icon,
                    ImVec2(projectRow ? std::max(1.f,contentWidth-linkWidth) : -1.f, rowHeight),
                    category==index || (projectRow && category==3),
                    counts[index]))
                result.category = index;
            if (projectRow && index==1) {
                const auto end=ImGui::GetItemRectMax();
                linkAt={end.x,end.y+m_Unit-linkWidth*.5f};
            }
            ImGui::PopID();
            if (index != 2) Space(2 * m_Unit);
        }
        if (burstProjects) {
            const auto below=ImGui::GetCursorScreenPos();
            ImGui::SetCursorScreenPos(linkAt);
            if (ImGui::InvisibleButton("Link Brackets and Denoise", {linkWidth,linkWidth},
                                       ImGuiButtonFlags_EnableNav)) result.category=3;
            const auto color=category==3 || ImGui::IsItemHovered() ? m_Buttons.text : m_Secondary;
            Ui::DrawIcon(Ui::Icon::Chain,{linkAt.x+5*m_Unit,linkAt.y+5*m_Unit},16*m_Unit,ImGui::GetColorU32(color));
            ImGui::SetCursorScreenPos(below);
        }
        Space((compact ? 10 : 20) * m_Unit);
        if (Button("##ImageTypes", fileTypes == AllGalleryFileTypes ? "Images" : "Images (filtered)",
                Ui::Icon::Gallery, ImVec2(-1, rowHeight), false, nullptr, ButtonLayout::Sort))
            ImGui::OpenPopup("ImageTypes");
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * m_Unit, 12 * m_Unit));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(12 * m_Unit, 7 * m_Unit));
        if (ImGui::BeginPopup("ImageTypes")) {
            auto next = fileTypes;
            if (ImGui::SmallButton("All")) next = AllGalleryFileTypes;
            ImGui::SameLine();
            if (ImGui::SmallButton("None")) next = 0;
            ImGui::Separator();
            if (ImGui::BeginTable("Formats", 2)) {
                for (unsigned i = 0; i < GalleryFileTypeCount; ++i) {
                    ImGui::TableNextColumn();
                    const auto bit = std::uint64_t{1} << i;
                    bool checked = (next & bit) != 0;
                    if (ImGui::Checkbox(GalleryFileTypes[i].label, &checked))
                        next = checked ? next | bit : next & ~bit;
                }
                ImGui::EndTable();
            }
            if (next != fileTypes) result.fileTypes = next;
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar(2);
        Space(6 * m_Unit);
        const auto heading = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        ImGui::PushFont(nullptr, 12 * m_Unit);
        ImGui::SetCursorScreenPos(ImVec2(heading.x + 4 * m_Unit, heading.y + 6 * m_Unit));
        ImGui::TextColored(m_Secondary, "Folders");
        ImGui::SetCursorScreenPos(ImVec2(heading.x + std::max(0.f, width - 88 * m_Unit), heading.y));
        if (Button("##OpenSource", "Browse", Ui::Icon::AllFolders, ImVec2(88 * m_Unit, 28 * m_Unit)))
            result.browse = true;
        if (observer) observer(GalleryPanelControl::Browse);
        const auto browse=ImGui::GetItemRectMin(),browseMax=ImGui::GetItemRectMax();
        result.browseMinimum={browse.x+10*m_Unit,(browse.y+browseMax.y-17*m_Unit)*.5f};
        result.browseMaximum={result.browseMinimum.x+17*m_Unit,result.browseMinimum.y+17*m_Unit};
        ImGui::PopFont();
    }
    ImGui::EndChild();
    Space(12 * m_Unit);
    if (ImGui::BeginChild("NavigatorFooter", ImVec2(0, footerHeight), ImGuiChildFlags_None,
            ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImGui::Separator();
        Space(10 * m_Unit);
        if (footer) footer();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(5);
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(3);
    ImGui::PopFont();
    return result;
}

GalleryNavigatorFooterAction GalleryNavigatorPanel::RenderFooter(bool grid, bool properties,
    bool canSort, const char* sortLabel, void (*layoutProbe)(bool), Observer observer) {
    using Action = GalleryNavigatorFooterAction;
    Action result = Action::None;
    const float width = ImGui::GetContentRegionAvail().x;
    const auto origin = ImGui::GetCursorScreenPos();
    const auto layout=Ui::GalleryLayoutSwitch(grid,width,m_Unit,m_Buttons,layoutProbe);
    if(layout==Ui::GalleryLayoutAction::Grid) result=Action::Grid;
    if(layout==Ui::GalleryLayoutAction::Filmstrip) result=Action::Filmstrip;
    ImGui::PushFont(nullptr, 12 * m_Unit);
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + 44 * m_Unit));
    const float sortWidth = std::max(32 * m_Unit, width - 72 * m_Unit);
    ImGui::BeginDisabled(!canSort);
    if (Button("##Sort", "View options", Ui::Icon::Sort, ImVec2(sortWidth, 32 * m_Unit), false, nullptr, ButtonLayout::Sort)) result = Action::Sort;
    ImGui::EndDisabled();
    ImGui::SameLine(0, 4 * m_Unit);
    if (Button("##Properties", "", Ui::Icon::Details, ImVec2(32 * m_Unit, 32 * m_Unit), properties, nullptr, ButtonLayout::Centered)) result = Action::Properties;
    if (observer) observer(GalleryPanelControl::Properties);
    ImGui::SameLine(0, 4 * m_Unit);
    if (Button("##More", "", Ui::Icon::MoreHorizontal, ImVec2(32 * m_Unit, 32 * m_Unit), false, nullptr, ButtonLayout::Centered)) result = Action::More;
    ImGui::PopFont();
    return result;
}
} // namespace Stack::Editor::RawLabInternal
