#pragma once

#include "GalleryView.h"
#include <unordered_map>
#include <unordered_set>

namespace Stack::RawWorkspace { enum class RawGalleryFilmstripSortMode; }

namespace Stack::BurstEngine {

using GalleryOrder = RawWorkspace::RawGalleryFilmstripSortMode;
using GalleryKeys = std::vector<std::string>;

struct GalleryPresentation {
    std::vector<GalleryItem> items;
    std::vector<unsigned> itemIds;
    std::unordered_map<std::filesystem::path, int> positions;
    GalleryKeys sourceKeys;
    std::vector<int> railStarts,railSlotForItem;
    std::size_t maxExpandedSize=1;
    bool hasGroups=false;
    std::size_t photoCount = 0;
    std::shared_ptr<const FolderGalleryResult> catalog;
    std::unordered_map<std::filesystem::path,std::size_t> catalogPositions;
    std::string originalCount;
    int lastOutput = -1;
    int outputCount = 0;
    void Prepare();
};

// The immutable view records the exact order on screen when an edit was made.
// A newer catalog can arrive while the edit is running.
struct GalleryOrderEdit {
    std::shared_ptr<const GalleryPresentation> visible;
    GalleryKeys moving;
    std::size_t insertion = 0;
    enum class Kind { Order, Group, Detach } kind = Kind::Order;
    GalleryKeys target;
};

struct GallerySortRequest {
    std::shared_ptr<const FolderGalleryResult> catalog;
    std::filesystem::path scope;
    GalleryOrder order;
    bool includeSubfolders = false;
    std::shared_ptr<const GalleryKeys> custom;
    std::shared_ptr<const GalleryOrderEdit> edit;
    bool usePreferences=false, commitPreferences=false;
    std::shared_ptr<const std::unordered_set<std::string>> expanded;
    std::shared_ptr<const std::vector<GalleryKeys>> groups;
    std::uint64_t fileTypes=~std::uint64_t{};
    std::shared_ptr<const std::unordered_set<std::string>> detached;
};

struct GallerySortResult {
    std::shared_ptr<const GalleryPresentation> display;
    std::shared_ptr<const GalleryKeys> custom;
    std::string error;
    std::optional<GalleryOrder> appliedOrder;
};

// At most one running operation and one replaceable request. The worker never
// touches the ImGui view or selection.
class GallerySort {
public:
    GallerySort();
    ~GallerySort();
    void SetWake(std::function<void()> wake);
    void Request(GallerySortRequest request);
    void Retire(std::shared_ptr<const GalleryPresentation> old);
    std::optional<GallerySortResult> Take();
private:
    struct Worker;
    std::unique_ptr<Worker> worker_;
};

} // namespace Stack::BurstEngine
