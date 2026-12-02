#pragma once
#include "Editor/Internal/RawLab/GalleryNavigatorPanel.h"
namespace Stack::BurstEngine {
class GalleryView;
enum class GalleryCommand { None, Layout, Browse, Refresh, Denoise, FindBursts };
class GallerySidebar {
public:
    GalleryCommand Draw(GalleryView&, ImVec4 surface);
private:
    Editor::RawLabInternal::GalleryNavigatorPanel panel_;
};
}
