#include "GalleryGridMarquee.h"
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace Stack::Editor::RawLabInternal {
void GalleryGridMarquee::Start(std::uint64_t navigation, float scroll, const std::vector<std::string>& selection) {
    if (Pressed() || (GImGui->CurrentItemFlags & ImGuiItemFlags_Disabled) || !ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
        !ImGui::IsWindowHovered() || GImGui->HoveredId || ImGui::IsAnyItemActive() ||
        ImGui::GetDragDropPayload() || ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId)) return;
    auto* window=ImGui::GetCurrentWindow();
    const auto& io=ImGui::GetIO();
    if (!window->InnerClipRect.Contains(io.MousePos)) return;
    id_=window->GetID("##GalleryBackgroundMarquee");
    ImGui::SetActiveID(id_,window);
    ImGui::SetKeyOwner(ImGuiKey_MouseLeft,id_,ImGuiInputFlags_LockUntilRelease);
    anchor_={io.MousePos.x-window->Pos.x, io.MousePos.y-window->Pos.y+scroll};
    navigation_=navigation;
    frame_=ImGui::GetFrameCount();
    toggle_=io.KeyCtrl;
    additive_=io.KeyCtrl || io.KeyShift;
    if (additive_) baseline_=selection;
}
void GalleryGridMarquee::Update(std::uint64_t navigation, float scroll) {
    if (!Pressed()) return;
    const auto& io=ImGui::GetIO();
    const int frame=ImGui::GetFrameCount();
    auto* window=ImGui::GetCurrentWindow();
    if (frame>frame_+1 || navigation!=navigation_ || io.AppFocusLost || (GImGui->CurrentItemFlags & ImGuiItemFlags_Disabled) ||
        !ImGui::IsMousePosValid() || ImGui::IsKeyPressed(ImGuiKey_Escape,false) ||
        ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId) ||
        (GImGui->ActiveId && GImGui->ActiveId!=id_) || (!io.MouseDown[0] && !io.MouseReleased[0])) {
        Cancel();
        return;
    }
    frame_=frame;
    ImGui::KeepAliveID(id_);
    active_|=ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left);
    release_=io.MouseReleased[0];
    const ImVec2 a{window->Pos.x+anchor_.x,window->Pos.y+anchor_.y-scroll};
    const auto b=ImClamp(io.MousePos,window->InnerClipRect.Min,window->InnerClipRect.Max);
    rectangle_=ImRect(ImMin(a,b),ImMax(a,b));
}
void GalleryGridMarquee::Cancel() {
    if (id_ && GImGui->ActiveId==id_) ImGui::ClearActiveID();
    id_=0;active_=false;release_=false;hits.clear();baseline_.clear();
}
bool GalleryGridMarquee::VisualSelection(const ImRect& tile,bool selected) const {
    if (!active_) return selected;
    if (!rectangle_.Overlaps(tile)) return additive_ && selected;
    return !toggle_ || !selected;
}
float GalleryGridMarquee::EdgeScroll(float rowHeight) const {
    if (!active_ || release_) return 0.f;
    auto& io=ImGui::GetIO();
    const auto& clip=ImGui::GetCurrentWindow()->InnerClipRect;
    const float band=std::min(36.f*ImGui::GetFontSize()/14.f,clip.GetHeight()*.2f);
    if (band<=0.f) return 0.f;
    const float upper=std::clamp((clip.Min.y+band-io.MousePos.y)/band,0.f,1.f);
    const float lower=std::clamp((io.MousePos.y-(clip.Max.y-band))/band,0.f,1.f);
    return (lower*lower-upper*upper)*rowHeight*5.f*std::min(io.DeltaTime,.05f);
}
GalleryGridMarquee::Cells GalleryGridMarquee::Intersections(ImVec2 start,ImVec2 tile,ImVec2 stride,
        int columns,int rows,float sectionHeight) const {
    if (!active_ || !release_ || !rows || columns<=0 || tile.x<=0 || tile.y<=0) return {};
    auto region=rectangle_;
    const ImRect section(start,{start.x+(columns-1)*stride.x+tile.x,start.y+sectionHeight});
    if (!region.Overlaps(section)) return {};
    region.ClipWith(section);
    return {
        std::max(0,int(std::floor((region.Min.x-start.x-tile.x)/stride.x))+1),
        std::min(columns-1,int(std::ceil((region.Max.x-start.x)/stride.x))-1),
        std::max(0,int(std::floor((region.Min.y-start.y-tile.y)/stride.y))+1),
        std::min(rows-1,int(std::ceil((region.Max.y-start.y)/stride.y))-1)
    };
}
bool GalleryGridMarquee::Commit(std::vector<std::string>& selection) {
    if (!release_) return false;
    // A new published selection supersedes the gesture's captured baseline.
    if (additive_ && baseline_!=selection) { Cancel(); return false; }
    std::vector<std::string> next;
    std::unordered_set<std::string> existing;
    if (additive_) existing.insert(selection.begin(),selection.end());
    std::unordered_set<std::string> inside;
    inside.reserve(hits.size());
    for (const auto& key:hits) inside.insert(key);
    if (additive_)
        for (const auto& key:selection)
            if (!toggle_ || !inside.count(key)) next.push_back(key);
    for (auto& key:hits)
        if (!existing.count(key) && inside.erase(key)) next.push_back(std::move(key));
    Cancel();
    if (next==selection) return false;
    selection=std::move(next);
    return true;
}
void GalleryGridMarquee::Draw() const {
    if (!active_) return;
    auto* draw=ImGui::GetWindowDrawList();
    draw->AddRectFilled(rectangle_.Min,rectangle_.Max,ImGui::GetColorU32(ImGuiCol_Text,.10f));
    draw->AddRect(rectangle_.Min,rectangle_.Max,ImGui::GetColorU32(ImGuiCol_Text,.55f));
}
}
