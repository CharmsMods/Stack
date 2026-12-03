#include "App/UiPerformanceProbe.h"
#include "RawLabGalleryNavigator.h"
#include <algorithm>
namespace Stack::Editor::RawLabInternal {
namespace {
void Observe(GalleryPanelControl control) {
    using namespace Stack::UiPerformance;
    switch (control) {
    case GalleryPanelControl::Browse: Probe::Item(Probe::Visual::BrowseButton); break;
    case GalleryPanelControl::Grid: Probe::Item(Probe::Visual::GridButton); break;
    case GalleryPanelControl::Filmstrip: Probe::Item(Probe::Visual::FilmstripButton); break;
    case GalleryPanelControl::Properties: Probe::Item(Probe::Visual::PropertiesButton); break;
    }
}
}
GalleryNavigatorAction GalleryNavigator::Render(GalleryFolderTree& tree, RawWorkspace::GalleryContentMode category,
    const std::optional<std::string>& filter, ImVec4 surface, const std::function<void()>& footer,
    std::uint64_t fileTypes) {
    const auto* folder = filter ? tree.Find(*filter) : &tree.root;
    using Mode = RawWorkspace::GalleryContentMode;
    constexpr std::array modes{Mode::Gallery, Mode::Bracket, Mode::Denoise, Mode::BracketsAndDenoise, Mode::Projects};
    constexpr std::array<unsigned,3> counters{0,2,3};
    std::array<const char*,3> counts{};
    if (!tree.workspaceRoot.empty())
        for (unsigned i=0;i<counts.size();++i) counts[i]=folder ? folder->countLabels[counters[i]].c_str() : "0";
    const auto current = std::find(modes.begin(), modes.end(), category);
    const auto panel=RenderPanel(current==modes.end() ? -1 : static_cast<int>(current-modes.begin()),
        7,counts,surface,fileTypes,footer,Observe,true,
        tree.workspaceRoot.empty() ? "" : folder ? folder->countLabels[1].c_str() : "0");
    GalleryNavigatorAction result;
    if (panel.category>=0) result.category=modes[panel.category];
    result.fileTypes=panel.fileTypes;
    result.browseMinimum=panel.browseMinimum;
    result.browseMaximum=panel.browseMaximum;
    if(panel.browse) m_Filesystem.Open(filter && !tree.allSourceFolders ?
        tree.workspaceRoot/std::filesystem::u8path(*filter) : tree.workspaceRoot);
    const ImVec2 anchor{(panel.browseMinimum.x+panel.browseMaximum.x)*.5f,
        (panel.browseMinimum.y+panel.browseMaximum.y)*.5f};
    auto browser=m_Filesystem.RenderPopup({},anchor);
    result.fileChanges=std::move(browser.changes);
    result.openPath=browser.folder;result.openImage=browser.image;
    return result;
}

GalleryNavigatorFooterAction GalleryNavigator::RenderFooter(bool grid,bool properties,bool canSort,const char* label) {
    return GalleryNavigatorPanel::RenderFooter(grid,properties,canSort,label,[](bool grid) { Observe(grid ? GalleryPanelControl::Grid : GalleryPanelControl::Filmstrip); },Observe);
}
} // namespace Stack::Editor::RawLabInternal
