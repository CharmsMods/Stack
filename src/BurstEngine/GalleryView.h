#pragma once

#include <cstdint>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Stack::BurstEngine {

class ThumbnailCache;
struct FolderGalleryResult;
enum class GalleryMode { Grid, Filmstrip };

struct GalleryItem {
    std::filesystem::path path;
    std::string label;
    bool finished = false;
    std::string sourceFolder;
};

// Own one view per open project. Supply a snapshot when its files change.
class GalleryView {
public:
    GalleryView();
    ~GalleryView();
    GalleryView(GalleryView&&) noexcept;
    GalleryView& operator=(GalleryView&&) noexcept;

    void SetItems(std::vector<GalleryItem> items, std::uint64_t revision);
    // Folder catalog snapshots are immutable. Sorting and scope projection run
    // off-thread; a wake requests a UI frame when the latest result is ready.
    void SetWake(std::function<void()> wake);
    void SetFolderItems(std::shared_ptr<const FolderGalleryResult> catalog,
                        std::filesystem::path relativeScope = {});
    void SetFolderScope(std::filesystem::path relativeScope);
    void UpdateFolder();
    bool FolderBusy() const;
    bool IncludeSubfolders() const;
    bool FocusSource(const std::filesystem::path& path);
    std::size_t VisibleCount() const;
    std::vector<std::filesystem::path> VisiblePaths() const;
    void SetMode(GalleryMode mode);
    GalleryMode Mode() const;
    bool Animating() const;
    std::size_t SelectedCount() const;
    std::vector<std::filesystem::path> SelectedPaths(bool sourcesOnly=false) const;

    // Fills the current region. An activated finished file is returned for
    // the window to reveal. Source activation opens the fitted preview here.
    std::optional<std::filesystem::path> Draw(ThumbnailCache& thumbnails);

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace Stack::BurstEngine
