#pragma once

#include "GalleryNavigatorPanel.h"
#include "RawLabGalleryFolderTree.h"
#include "GalleryFilesystemBrowser.h"
#include "GalleryFileTypeFilter.h"
#include "Library/LibraryControls.h"
#include "Raw/RawWorkspace.h"
#include <functional>
#include <optional>
#include <vector>

namespace Stack::Editor::RawLabInternal {

struct GalleryNavigatorAction {
    std::optional<RawWorkspace::GalleryContentMode> category;
    bool folderChanged = false, openFolder = false;
    std::optional<std::string> folder;
    std::optional<std::filesystem::path> openPath;
    std::optional<std::filesystem::path> openImage;
    std::vector<BrowserFiles::Change> fileChanges;
    std::optional<std::uint64_t> fileTypes;
    ImVec2 browseMinimum{},browseMaximum{};
};

// Presentation only: prepared counts/paths in, navigation intent out. The
// editor owns folder/category changes; the shell owns panel width and saving.
class GalleryNavigator : public GalleryNavigatorPanel {
public:
    GalleryNavigatorAction Render(GalleryFolderTree& tree,
        RawWorkspace::GalleryContentMode category, const std::optional<std::string>& folder,
        ImVec4 surface, const std::function<void()>& footer,
        std::uint64_t fileTypes = AllGalleryFileTypes);
    void SetFileErrorReporter(GalleryFilesystemBrowser::ErrorReporter reporter) {
        m_Filesystem.SetErrorReporter(std::move(reporter));
    }
    void SetFileProtectionProvider(GalleryFilesystemBrowser::ProtectionProvider provider) {
        m_Filesystem.SetProtectionProvider(std::move(provider));
    }
    std::vector<std::filesystem::path> SnapshotProtectedPaths() const { return m_Filesystem.SnapshotProtectedPaths(); }
    bool RequestNewFolder(const std::vector<std::filesystem::path>& sources) {return m_Filesystem.RequestNewFolder(sources);}
    bool FileOperationBusy() const { return m_Filesystem.FileOperationBusy(); }
    GalleryNavigatorFooterAction RenderFooter(bool grid,bool properties,bool canSort,const char* label);
private:
    GalleryFilesystemBrowser m_Filesystem;
};
} // namespace Stack::Editor::RawLabInternal
