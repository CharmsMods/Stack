#pragma once

#include <imgui_internal.h>
#include <cstdint>
#include <string>
#include <vector>

namespace Stack::Editor::RawLabInternal {

// While the pointer is captured only visible cards need preview styling. The
// committed set is resolved once, from the displayed sections on release.
class GalleryGridMarquee {
public:
    void Start(std::uint64_t navigation, float scroll, const std::vector<std::string>& selection);
    void Update(std::uint64_t navigation, float scroll);
    void Cancel();
    void Draw() const;
    bool Pressed() const { return id_ != 0; }
    bool Active() const { return active_; }
    bool Released() const { return release_; }
    bool VisualSelection(const ImRect& tile, bool selected) const;
    float EdgeScroll(float rowHeight) const;
    bool Commit(std::vector<std::string>& selection);
    std::vector<std::string> hits;

    // Inclusive tile range for the part of this section exposed by its header.
    // Empty ranges have last < first. Gaps are excluded by these bounds.
    struct Cells { int left=0,right=-1,first=0,last=-1; };
    Cells Intersections(ImVec2 start, ImVec2 tile, ImVec2 stride,
        int columns, int rows, float sectionHeight) const;

private:
    ImGuiID id_=0;
    int frame_=-1;
    std::uint64_t navigation_=0;
    bool active_=false, release_=false, toggle_=false, additive_=false;
    std::vector<std::string> baseline_;
    ImVec2 anchor_{};
    ImRect rectangle_{};
};
}
