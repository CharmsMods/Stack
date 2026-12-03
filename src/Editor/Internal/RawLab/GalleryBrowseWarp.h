#pragma once

#include <imgui.h>
#include <vector>

struct ImGuiWindow;

namespace Stack::Editor::RawLabInternal {

// Reuse scratch capacity across children and animation frames. All geometry is
// rebuilt from the current popup so late thumbnails and window resizes stay live.
struct GalleryBrowseWarp {
    void Draw(ImGuiWindow& popup, ImVec2 anchor, float amount, unsigned shellIndices);

private:
    std::vector<ImDrawVert> vertices;
    std::vector<ImDrawIdx> indices;
    std::vector<unsigned> mapped;
    std::vector<ImDrawCmd> commands;
};

}
