#pragma once
#include <imgui.h>

namespace Stack::Ui {
// Application-owned context flag shared with the pinned ImGui adapter.
constexpr ImGuiConfigFlags NoHoverHints = 1 << 24;
inline bool HoverHintsEnabled() {
    return (ImGui::GetIO().ConfigFlags & NoHoverHints) == 0;
}

// The Explorer drag uses its own pointer capture, outside ImGui's payload API.
inline bool BeginPointerDragLabel() {
    auto& flags = ImGui::GetIO().ConfigFlags;
    const auto saved = flags;
    flags &= ~NoHoverHints;
    const bool visible = ImGui::BeginTooltip();
    flags = saved;
    return visible;
}
}
