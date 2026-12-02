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
struct FolderGalleryEntry;
struct GalleryItem;
class GallerySidebar;

class ThumbnailCache;
struct FolderGalleryResult;
enum class GalleryMode { Grid, Filmstrip };

enum class GalleryAction { None, Group, Merge, Export, NewFolder, Trash, FindBursts };
struct GalleryActionEvent {
    GalleryAction action;
    std::vector<std::filesystem::path> paths;
};

struct GalleryManualStack {
    std::string key;
    std::vector<std::filesystem::path> members;
};

struct GalleryItem {
    std::filesystem::path path;
    std::string label;
    bool finished = false;
    std::string sourceFolder;
    std::shared_ptr<const GalleryManualStack> group;
    bool expandedMember = false;
    std::size_t PhotoCount() const { return group && !expandedMember ? group->members.size() : 1; }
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
    // An explicit picker selection applies atomically to a ready folder projection.
    bool SelectSources(const std::vector<std::filesystem::path>& paths);
    std::size_t VisibleCount() const;
    std::vector<std::filesystem::path> VisiblePaths() const;
    void SetMode(GalleryMode mode);
    GalleryMode Mode() const;
    bool Animating() const;
    bool SettlingDrop() const;
    std::size_t SelectedCount() const;
    std::vector<std::filesystem::path> SelectedPaths(bool sourcesOnly=false) const;

    std::optional<std::filesystem::path> DrawOutputs(ThumbnailCache&);
    std::optional<GalleryActionEvent> TakeAction();
    void CancelInteraction();

    struct InspectorLane {
        float width=0, gutter=0;
        std::function<void(float)> draw;
    };
    // Fills the current region. An activated finished file is returned for
    // the window to reveal. Source activation opens the fitted preview here.
    std::optional<std::filesystem::path> Draw(ThumbnailCache& thumbnails, const char* emptyMessage = nullptr,
                                              const InspectorLane* lane = nullptr);
    std::uint64_t PresentationRevision() const;
    const FolderGalleryEntry* SourceEntry(const std::filesystem::path&) const;
    const GalleryItem* InspectedItem() const;
    bool MatchesFileType(const std::filesystem::path&) const;
    int Position(const std::filesystem::path&) const;
    bool SelectionAcceptsLooks() const;
    bool PropertiesOpen() const;
    void SetPropertiesOpen(bool open);
    const FolderGalleryEntry* InspectorEntry() const;
    const std::filesystem::path* FocusedPath() const;
    friend class GallerySidebar;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace Stack::BurstEngine
