#pragma once

#include "GalleryView.h"
#include "GallerySort.h"
#include "Editor/Internal/RawLab/RawLabGalleryScroll.h"
#include <imgui.h>
#include <set>

namespace Stack::BurstEngine {

struct GalleryView::State {
    std::shared_ptr<const GalleryPresentation> display = std::make_shared<GalleryPresentation>();
    std::unique_ptr<GallerySort> sorter;
    std::function<void()> wake;
    std::shared_ptr<const FolderGalleryResult> catalog;
    std::filesystem::path scope;
    GalleryOrder order;
    std::shared_ptr<const GalleryKeys> custom;
    std::shared_ptr<const GalleryOrderEdit> edit;
    std::string sortError, preferenceWarning;
    bool includeSubfolders = true;
    float thumbnailScale = 1.f;
    bool folderBusy = false;
    bool hideWhileSorting = false;
    int collapseOnRelease = -1;
    std::optional<std::uint64_t> revision;
    std::set<int> selected;
    int focus = -1;
    int anchor = -1;
    GalleryMode mode = GalleryMode::Grid;
    bool reveal = false;
    bool focusNext = false;
    bool gridSeen = false;
    bool gridChanged = true;
    bool stripSeen = false;
    bool redrawOnce = false;
    bool reducedMotion = false;
    bool interacted = false;
    bool hadOutput = false;
    int gridFrame = -2;
    int modeButtonFrame = -1;
    float gridScroll = 0;
    float stripScroll = 0;
    Editor::RawLabInternal::GalleryScrollMotion strip;
    std::optional<std::filesystem::path> activated;

    State();
    void Adopt(std::shared_ptr<const GalleryPresentation> next);
    void Order(GalleryOrder target);
    void RequestSort(bool commit=false);
    void MoveSelection(std::size_t insertion);
    void ViewOptions(float unit);
    bool CustomOrder() const;
    void DragCard(int index, ImVec2 minimum, ImVec2 maximum);
    float DragScroll(float pointer, float minimum, float maximum, float unit);
    void Select(int index, bool extend, bool toggle);
    void Activate(int index);
    void SetMode(GalleryMode target);
    void Keys(int columns, int page);
    void DrawGrid(ThumbnailCache&);
    void DrawFilmstrip(ThumbnailCache&);
    void DrawCard(ThumbnailCache&, int index, ImVec2 tile, float imageHeight, bool labels);
};

} // namespace Stack::BurstEngine
