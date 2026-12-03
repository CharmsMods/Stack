#pragma once
#include "Library/LibraryControls.h"
#include <array>
#include <cstdint>
#include <functional>
#include <optional>

namespace Stack::Editor::RawLabInternal {
enum class GalleryNavigatorFooterAction { None, Grid, Filmstrip, Sort, Properties, More };

// Shared Gallery navigator surface. Each product supplies its categories and folder action.
struct GalleryPanelResult {
    int category = -1;
    bool browse = false;
    ImVec2 browseMinimum{}, browseMaximum{};
    std::optional<std::uint64_t> fileTypes;
};
enum class GalleryPanelControl { Browse, Grid, Filmstrip, Properties };
class GalleryNavigatorPanel {
public:
    using Observer = void (*)(GalleryPanelControl);
    GalleryPanelResult RenderPanel(int category, unsigned visibleCategories,
        const std::array<const char*,3>& counts, ImVec4 surface, std::uint64_t fileTypes,
        const std::function<void()>& footer, Observer observer = nullptr, bool burstProjects = false,
        const char* savedProjectsCount = nullptr);
    GalleryNavigatorFooterAction RenderFooter(bool grid, bool properties,
        bool canSort, const char* sortLabel, void (*layoutProbe)(bool) = nullptr, Observer observer = nullptr);

private:
    enum class ButtonLayout { Navigation, Folder, Centered, Sort };
    void PreparePalette(ImVec4 surface);
    bool Button(const char* id, const char* label, LibraryUi::Icon icon,
        ImVec2 size, bool selected = false, const char* count = nullptr,
        ButtonLayout layout = ButtonLayout::Navigation);
    void Text(const char* text, ImVec2 minimum, ImVec2 maximum, bool secondary = false);
    float m_Unit = 1.f;
    bool m_PaletteReady = false;
    std::array<ImVec4, 3> m_PaletteInputs{};
    ImVec4 m_Surface{}, m_Secondary{};
    LibraryUi::GalleryButtonColors m_Buttons;
};
} // namespace Stack::Editor::RawLabInternal
