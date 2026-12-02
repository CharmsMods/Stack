#pragma once

#include "GalleryView.h"
#include "Animation/FrameTween.h"
#include "Editor/Internal/RawLab/GalleryFileTypeFilter.h"
#include "GallerySort.h"
#include "GalleryActionRow.h"
#include "ThumbnailCache.h"
#include <array>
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
    struct DateJump { std::string label, detail; int index; };
    std::vector<DateJump> dateJumps;
    bool dateJumpsReady=false;
    std::uint64_t calendarRevision=0;
    std::shared_ptr<const GalleryKeys> custom;
    std::shared_ptr<const GalleryOrderEdit> edit;
    std::string sortError, preferenceWarning;
    std::uint64_t fileTypes = Editor::RawLabInternal::AllGalleryFileTypes;
    bool propertiesOpen = true;
    std::size_t selectedDngOutputs=0;
    int hoveredCard = -1;
    bool includeSubfolders = false;
    float thumbnailScale = 1.f;
    bool folderBusy = false;
    bool hideWhileSorting = false;
    int collapseOnRelease = -1;
    std::optional<std::uint64_t> revision;
    std::set<int> selected; // Cards with at least one selected source.
    std::unordered_set<std::filesystem::path> selectedSources;
    std::unordered_map<int, std::size_t> partialCounts; // Collapsed cards with an exact subset.
    std::shared_ptr<const std::unordered_set<std::string>> expanded;
    std::optional<GalleryActionEvent> action;
    GalleryActionRow row;
    struct DragPhoto {
        ThumbnailView thumb;
        ImVec2 origin, size;
    };
    struct Drag {
        int pressed = -1, target = -1, insertion = -1, previousFocus = -1;
        bool active = false, settling = false, accepted = false;
        int gatherFrame = -1, previousTarget = -1;
        std::size_t unionCount = 0;
        double started = 0;
        ImVec2 grabFraction, center, destination, targetMin, targetMax, clipMin, clipMax;
        std::array<DragPhoto, 4> photos;
        std::size_t photoCount = 0, total = 0;
        std::vector<std::filesystem::path> paths;
    } drag;
    struct Marquee {
        bool pressed = false, active = false, additive = false, toggle = false;
        ImVec2 start;
        // Only the changed rows/columns need updating as the rectangle moves.
        int firstRow=0,lastRow=-1,firstCol=0,lastCol=-1;
        std::set<int> baseline;
        std::unordered_set<std::filesystem::path> baselineSources;
    } marquee;
    std::uint64_t presentationRevision=0;
    int lastFrame = -1, menuIndex = -1;
    std::filesystem::path pendingSourceFocus;
    bool PointerBusy() const {return drag.pressed >= 0 || drag.active || marquee.pressed;}
    void ResetInput();
    void BeginInput();
    void FinishDrag(ImVec2 start, float width);
    void HandlePhotoInput(int index, bool hovered, ImVec2 photoMin, ImVec2 photoMax, const ThumbnailView&);
    void ObserveDragTarget(int index, ImVec2 minimum, ImVec2 maximum, ImVec2 photoMin,
                           ImVec2 photoMax, const ThumbnailView&);
    void ProbeInsertionGap(ImVec2 origin, ImVec2 tile, ImVec2 stride, int columns, int count);
    void DrawMarquee(ImVec2 origin) const;
    void GridMarquee(ImVec2 origin, ImVec2 tile, ImVec2 stride, int columns, int count);
    void SelectCard(int index, bool on);
    void ClearSelection();
    void IndexSelection(const GalleryPresentation& view);
    std::vector<std::filesystem::path> Paths(bool sourcesOnly=false) const;
    GalleryKeys RelativeKeys(const std::vector<std::filesystem::path>& paths) const;
    void Dispatch(GalleryAction, std::vector<std::filesystem::path> paths, int target=-1);
    void ToggleGroup(int index);
    void Detach(std::vector<std::filesystem::path> paths);
    void SelectionMenu(int index);
    void CardMenu(int index);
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
    int keysHandledFrame = -1;
    float gridScroll = 0;
    float stripScroll = 0;
    float stackRise=0;
    Animation::FrameTween stackMotion;
    std::unordered_map<int,int> stackFirstDepth; // Only groups scrolled by the user.

    Editor::RawLabInternal::GalleryScrollMotion strip;
    std::optional<std::filesystem::path> activated;

    State();
    void Adopt(std::shared_ptr<const GalleryPresentation> next);
    void Order(GalleryOrder target);
    void RequestSort(bool commit=false);
    void MoveSelection(std::size_t insertion, const std::vector<std::filesystem::path>& paths);
    void ViewOptions(float unit,State* savedView);
    bool CustomOrder() const;
    float DragScroll(float pointer, float minimum, float maximum, float unit);
    void Select(int index, bool extend, bool toggle);
    void Activate(int index);
    void SetMode(GalleryMode target);
    void Keys(int columns, int page);
    void DrawGrid(ThumbnailCache&);
    void DrawFilmstrip(ThumbnailCache&, const InspectorLane*);
    void DrawCard(ThumbnailCache&, int index, ImVec2 tile, float imageHeight, bool labels);
};

} // namespace Stack::BurstEngine
