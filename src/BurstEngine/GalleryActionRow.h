#pragma once

#include "Animation/ScalarChannel.h"
#include <array>
#include <cstddef>
#include <imgui.h>

namespace Stack::BurstEngine {
enum class GalleryAction;

class GalleryActionRow {
public:
    GalleryAction Draw(ImVec2 topLeft, float availableWidth, bool dragging, std::size_t photoCount, bool reducedMotion);
    bool Hovered() const { return hovered_ >= 0; }
    ImVec2 TargetCenter() const { return targetCenter_; }
    bool Animating() const { return animating_; }
    void Reset();
private:
    Animation::ScalarChannel visibility_;
    std::array<Animation::ScalarChannel, 5> emphasis_;
    ImVec2 targetCenter_{};
    int hovered_ = -1;
    bool animating_ = false;
};
}
