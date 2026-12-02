#include "App/UiPerformanceProbe.h"
#include "RawLabGalleryNavigator.h"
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
    std::array<const char*,3> counts{};
    if (!tree.workspaceRoot.empty())
        for (unsigned i=0;i<counts.size();++i) counts[i]=folder ? folder->countLabels[i].c_str() : "0";
    const auto panel=RenderPanel(static_cast<int>(category),7,counts,surface,fileTypes,footer,Observe);
    GalleryNavigatorAction result;
    if (panel.category>=0) result.category=static_cast<RawWorkspace::GalleryContentMode>(panel.category);
    result.fileTypes=panel.fileTypes;
    result.browseMinimum=panel.browseMinimum;
    result.browseMaximum=panel.browseMaximum;
    if(panel.browse) m_Filesystem.Open(filter && !tree.allSourceFolders ?
        tree.workspaceRoot/std::filesystem::u8path(*filter) : tree.workspaceRoot);
    auto browser=m_Filesystem.RenderPopup();
    result.fileChanges=std::move(browser.changes);
    result.openPath=browser.folder;result.openImage=browser.image;
    return result;
}

GalleryNavigatorFooterAction GalleryNavigator::RenderFooter(bool grid,bool properties,bool canSort,const char* label) {
    return GalleryNavigatorPanel::RenderFooter(grid,properties,canSort,label,[](bool grid) { Observe(grid ? GalleryPanelControl::Grid : GalleryPanelControl::Filmstrip); },Observe);
}
} // namespace Stack::Editor::RawLabInternal
