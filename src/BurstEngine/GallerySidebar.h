#pragma once
#include "Editor/Internal/RawLab/GalleryNavigatorPanel.h"
namespace Stack::BurstEngine {
class GalleryView;
enum class ProjectFilter { Originals, Brackets, Denoise, Both };
enum class GalleryCommand { None, Layout, Settings, Browse, Refresh, Denoise, FindBursts };
class GallerySidebar {
public:
    GalleryCommand Draw(GalleryView&, GalleryView& savedView,ProjectFilter& filter,const std::array<const char*,2>& projectCounts,ImVec4 surface);
    ImVec2 BrowseAnchor() const { return browseAnchor_; }
private:
    ImVec2 browseAnchor_{};
    Editor::RawLabInternal::GalleryNavigatorPanel panel_;
};
}
