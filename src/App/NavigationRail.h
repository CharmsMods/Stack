#pragma once

#include "imgui.h"
#include "Animation/ControlMotion.h"
#include "Animation/FrameTween.h"
#include "Library/LibraryControls.h"
#include <cstdint>

namespace Stack::Navigation {
inline constexpr float BarExtent = 52.f;
inline constexpr float ButtonExtent = 38.f;
inline constexpr float BarPadding = 7.f;

// Shell presentation only. Project documents and jobs keep their existing owners.
struct RailState {
    Stack::Animation::ControlMotion stackMenuMotion, libraryMotion, queueMotion;
    Stack::Animation::ControlMotion panelToggleMotion, activityMotion;
    bool panelOpen = true;
    bool pinnedOpen = true;
    bool openGalleryInSidebar = false;
    bool galleryView = true;
    LibraryUi::ViewSwitchMotion libraryViewMotion;
    float panelAmount = 1.0f;
    float revealAmount = 0.0f;
    Animation::FrameTween panelMotion, revealMotion;
    double visibleUntil = 0.0;
    bool suppressEdgeRevealUntilLeave = false;
    float scale = 1.0f;
    ImVec2 position{};
    float visibleWidth = 0.0f;
    ImVec2 panelPosition{}, panelSize{}, bodyPosition{}, bodySize{};
    float visiblePanelWidth = 0.0f;
    float galleryPanelWidth = 288.f;
    float queuePanelWidth = 288.f;
    float editorPanelWidth = 360.f;
    bool editorResize = false;
    float resizeAmount = 1.f;
    float galleryResizeStartWidth = 288.f, galleryResizeStartX = 0.f;
    float galleryResizeOriginalWidth = 288.f;
    bool galleryResizeActive = false;
    bool galleryResizeForQueue = false;
    int requestedDestination = -1;
    std::uint64_t requestedWorkspace = 0;
    std::uint64_t requestedLoadGeneration = 0;
    std::uint64_t lastEditingWorkspace = 0;
    std::uint64_t hoveredProject = 0;
    std::uint64_t previewProject = 0;
    std::uint64_t suppressedPreview = 0;
    int previewRootView = -1;
    double hoverStarted = 0.0;
    float previewAmount = 0.0f;
    bool menuOpen = false;
    bool projectMenuOpen = false;
};

enum class Glyph { Panel, Stack, Raw, Graph, Library, Queue, Mask, Capture };
void DrawGlyph(ImDrawList* draw, Glyph glyph, ImVec2 minimum, float size, ImU32 color);
void RegisterGalleryNavigatorSettings(RailState& state);
void RenderGalleryNavigatorResize(RailState& state, void (*onItem)() = nullptr);
void RenderQueueNavigatorResize(RailState& state, void (*onItem)() = nullptr);
void RenderEditorNavigatorResize(RailState& state, void (*onItem)() = nullptr);
void FinishGalleryNavigatorResize(RailState& state);

} // namespace Stack::Navigation
