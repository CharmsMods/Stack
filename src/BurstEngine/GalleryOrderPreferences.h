#pragma once
#include "GallerySort.h"
#include "Raw/RawGallerySimilarity.h"

namespace Stack::BurstEngine {
struct SavedGalleryOrder {
    GalleryOrder mode=GalleryOrder::TimelineAll;
    std::shared_ptr<const GalleryKeys> custom;
    std::string warning;
    std::shared_ptr<const std::vector<GalleryKeys>> groups;
    std::shared_ptr<const std::unordered_set<std::string>> detached;
};
using GalleryOrderChange=std::function<std::shared_ptr<const GalleryKeys>(std::shared_ptr<const GalleryKeys>)>;

// Worker-only. A missing preference has the same default as Stack's Gallery.
SavedGalleryOrder ReadGalleryOrder(const std::filesystem::path& root);
SavedGalleryOrder WriteGalleryOrder(const std::filesystem::path& root,GalleryOrder mode,
    const GalleryOrderChange& change, const GalleryOrderEdit* groupingEdit = nullptr);
void ApplyGalleryGroupEdit(SavedGalleryOrder&, const GalleryOrderEdit&);
}
