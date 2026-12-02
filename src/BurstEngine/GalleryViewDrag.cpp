#include "GalleryViewState.h"
#include <imgui_internal.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace Stack::BurstEngine {
namespace {
constexpr double GatherTime = .18;
constexpr double SettleTime = .14;
float Progress(double start, double duration) {
    const float t = std::clamp(float((ImGui::GetTime() - start) / duration), 0.f, 1.f);
    return 1.f - (1.f-t)*(1.f-t)*(1.f-t);
}
ImVec2 Blend(ImVec2 from, ImVec2 to, float t) {
    return {from.x+(to.x-from.x)*t, from.y+(to.y-from.y)*t};
}
}

void GalleryView::State::ResetInput() {
    hoveredCard=-1;
    drag = {};
    marquee = {};
    collapseOnRelease = -1;
    menuIndex = -1;
    row.Reset();
}

void GalleryView::State::BeginInput() {
    auto& io = ImGui::GetIO();
    if (PointerBusy() && (io.AppFocusLost ||
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))) {
        ResetInput();
        return;
    }
    if (PointerBusy() && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        // Consume Escape for this pointer gesture, including when reduced motion snaps it closed.
        keysHandledFrame = ImGui::GetFrameCount();
        if (drag.active && !reducedMotion) {
            drag.active = false;
            drag.settling = true;
            drag.started = ImGui::GetTime();
            drag.destination = drag.photos[0].origin;
            drag.pressed = -1;
            collapseOnRelease = -1;
        } else ResetInput();
        return;
    }
    drag.target = drag.insertion = -1;
    if (drag.pressed < 0 || drag.active) return;
    if (ImGui::IsMouseDragging(ImGuiMouseButton_Left) ||
        (ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
         io.MouseDragMaxDistanceSqr[0] >= io.MouseDragThreshold * io.MouseDragThreshold)) {
        drag.paths = Paths();
        if (drag.paths.empty()) { ResetInput(); return; }
        drag.active = true;
        drag.total = drag.paths.size();
        drag.started = ImGui::GetTime();
        drag.gatherFrame = ImGui::GetFrameCount();
        collapseOnRelease = -1;
        BOOL animate = TRUE;
        if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0)) reducedMotion = !animate;
    } else if (!io.MouseDown[0] && !ImGui::IsMouseReleased(ImGuiMouseButton_Left)) ResetInput();
}

void GalleryView::State::HandlePhotoInput(int index, bool hovered, ImVec2 photoMin, ImVec2 photoMax,
                                          const ThumbnailView& thumb) {
    if (!hovered || folderBusy || drag.active) return;
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (collapseOnRelease == index && !marquee.pressed && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
            Select(index, false, false);
        return;
    }
    const int previousFocus = focus;
    ImGui::SetWindowFocus();
    const auto& io = ImGui::GetIO();
    if (selectedSources.size() > 1 && selected.count(index) && !io.KeyShift && !io.KeyCtrl) {
        focus = index;
        collapseOnRelease = index;
    } else Select(index, io.KeyShift, io.KeyCtrl);
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) Activate(index);
    if (!catalog || !selected.count(index)) return;

    drag = {};
    drag.pressed = index;
    drag.previousFocus = previousFocus;
    const ImRect photo(photoMin, photoMax);
    ImVec2 size = photo.GetSize(), origin = photo.GetCenter();
    drag.grabFraction = {std::clamp((io.MousePos.x-photoMin.x)/std::max(1.f,size.x),0.f,1.f),
                         std::clamp((io.MousePos.y-photoMin.y)/std::max(1.f,size.y),0.f,1.f)};
    // The large Filmstrip preview lifts a thumbnail from the point grabbed.
    const float tileExtent = 158.f * ImGui::GetFontSize()/16.f * thumbnailScale;
    const float extent = std::max(size.x, size.y);
    if (extent > tileExtent) {
        size.x *= tileExtent / extent;
        size.y *= tileExtent / extent;
        origin = {io.MousePos.x + (.5f-drag.grabFraction.x)*size.x,
                  io.MousePos.y + (.5f-drag.grabFraction.y)*size.y};
    }
    drag.photos[0] = {thumb, origin, size};
    drag.photoCount = 1;
}

void GalleryView::State::ObserveDragTarget(int index, ImVec2 lo, ImVec2 hi, ImVec2 photoMin,
                                           ImVec2 photoMax, const ThumbnailView& thumb) {
    const ImRect photo(photoMin, photoMax);
    const auto& io = ImGui::GetIO();
    if (drag.gatherFrame == ImGui::GetFrameCount() && index != drag.pressed &&
        selected.count(index) && drag.photoCount < drag.photos.size()) {
        drag.photos[drag.photoCount++] = {thumb, photo.GetCenter(), photo.GetSize()};
    }
    if (!ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) ||
        !ImGui::IsMouseHoveringRect(lo, hi)) return;
    drag.clipMin = ImGui::GetCurrentWindow()->InnerClipRect.Min;
    drag.clipMax = ImGui::GetCurrentWindow()->InnerClipRect.Max;
    const float edge = std::min((hi.x-lo.x)*.18f, 15.f*ImGui::GetFontSize()/16.f);
    if (CustomOrder() && (io.MousePos.x < lo.x+edge || io.MousePos.x > hi.x-edge)) {
        const bool after = io.MousePos.x > hi.x-edge;
        drag.insertion = index + int(after);
        const float x = after ? hi.x : lo.x;
        drag.targetMin = {x,lo.y}; drag.targetMax = {x,hi.y};
    } else if (!selected.count(index)) {
        const auto& group = display->items[index].group;
        if (drag.previousTarget != index) {
            drag.previousTarget = index;
            drag.unionCount = drag.total;
            if (group) {
                for (const auto& member : group->members)
                    if (!selectedSources.count(member)) ++drag.unionCount;
            } else ++drag.unionCount;
        }
        if (drag.unionCount > drag.total) {
            drag.target = index;
            drag.targetMin = lo; drag.targetMax = hi;
        }
    }
}

void GalleryView::State::FinishDrag(ImVec2 start, float width) {
    const auto intent = row.Draw(start, width, drag.active, drag.total, reducedMotion);
    if (!drag.active && !drag.settling) {
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            collapseOnRelease = -1;
            drag = {};
        }
        return;
    }
    const float unit = ImGui::GetFontSize()/16.f;
    auto* draw = ImGui::GetForegroundDrawList();
    const bool overRow = drag.active && row.Hovered();
    const bool overCard = drag.active && !overRow && (drag.target >= 0 || drag.insertion >= 0);
    if (overCard) {
        draw->PushClipRect(drag.clipMin, drag.clipMax, true);
        const auto color = ImGui::GetColorU32(ImGuiCol_NavCursor);
        if (drag.insertion >= 0) draw->AddLine(drag.targetMin, drag.targetMax, color, 3.f*unit);
        else {
            draw->AddRect(drag.targetMin, drag.targetMax, color, 3.f*unit, 2.f*unit);
            char label[64];
            std::snprintf(label, sizeof(label), "Group %zu photos", drag.unionCount);
            const auto size = ImGui::CalcTextSize(label);
            ImVec2 pos(drag.targetMin.x + 4.f*unit, drag.targetMax.y - size.y - 6.f*unit);
            draw->AddRectFilled(pos, {pos.x + size.x + 8.f*unit, pos.y + size.y + 4.f*unit}, IM_COL32(16,16,20,235), 3.f*unit);
            draw->AddText({pos.x+4.f*unit,pos.y+2.f*unit}, IM_COL32_WHITE, label);
        }
        draw->PopClipRect();
    }
    const ImVec2 pointer = ImGui::GetIO().MousePos;
    if (drag.active) {
        drag.center = {pointer.x + (0.5f-drag.grabFraction.x)*78.f*unit,
                       pointer.y + (0.5f-drag.grabFraction.y)*58.f*unit};
        // Leave the icon and its label visible while aiming, including when grabbed near a tile edge.
        if (overRow) drag.center.y = std::max(drag.center.y, start.y+95.f*unit);
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            if (intent != GalleryAction::None) {
                Dispatch(intent, std::move(drag.paths));
                drag.destination = row.TargetCenter();
            } else if (overCard) {
                if (drag.target >= 0) Dispatch(GalleryAction::Group, std::move(drag.paths), drag.target);
                else MoveSelection(std::size_t(drag.insertion), drag.paths);
                drag.destination = Blend(drag.targetMin, drag.targetMax, .5f);
            }
            drag.accepted = intent != GalleryAction::None || overCard;
            drag.pressed = -1;
            drag.active = false;
            drag.settling = true;
            drag.started = ImGui::GetTime();
            drag.paths.clear();
        }
    }
    const float progress = reducedMotion ? 1.f : Progress(drag.started, drag.settling ? SettleTime : GatherTime);
    if (drag.settling && progress >= 1.f) { drag = {}; redrawOnce = true; return; }
    if (progress < 1.f || drag.settling) redrawOnce = true;
    const float overlap = (overRow || overCard ? 3.f : 8.f)*unit;
    ImVec2 front;
    for (std::size_t j=drag.photoCount; j>0; --j) {
        const auto i = j-1;
        const auto& photo = drag.photos[i];
        const float scale = std::min(80.f*unit/std::max(1.f,photo.size.x),60.f*unit/std::max(1.f,photo.size.y));
        ImVec2 size(photo.size.x*scale, photo.size.y*scale);
        ImVec2 center(drag.center.x+float(i)*overlap, drag.center.y-float(i)*overlap);
        if (drag.settling) {
            center = Blend(center, drag.accepted ? drag.destination : photo.origin, progress);
            size = Blend(size, drag.accepted ? ImVec2(4.f,4.f) : photo.size, progress);
        } else {
            center = Blend(photo.origin, center, progress);
            size = Blend(photo.size, size, progress);
        }
        const ImVec2 lo(center.x-size.x*.5f,center.y-size.y*.5f), hi(center.x+size.x*.5f,center.y+size.y*.5f);
        draw->AddRectFilled({lo.x-1,lo.y-1},{hi.x+1,hi.y+1},IM_COL32(35,35,38,235),2.f);
        if (photo.thumb.texture) draw->AddImage(photo.thumb.texture, lo, hi);
        else draw->AddRectFilled(lo, hi, IM_COL32(87,90,100,255), 2.f);
        if (i==0) front=hi;
    }
    if (drag.active) {
        char count[32];
        std::snprintf(count, sizeof(count), "%zu", drag.total);
        const auto text = ImGui::CalcTextSize(count);
        const ImVec2 pos(front.x-text.x*.5f,front.y-text.y*.6f);
        draw->AddRectFilled({pos.x-5.f*unit,pos.y-2.f*unit}, {pos.x+text.x+5.f*unit,pos.y+text.y+2.f*unit},
            IM_COL32(27,31,39,255), text.y*.5f);
        draw->AddText(pos, IM_COL32_WHITE, count);
    }
}

void GalleryView::State::ProbeInsertionGap(ImVec2 origin, ImVec2 tile, ImVec2 stride,
                                          int columns, int count) {
    if (!drag.active || !CustomOrder() || drag.target >= 0 || drag.insertion >= 0 ||
        !ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) return;
    const auto mouse = ImGui::GetIO().MousePos;
    const auto clip = ImGui::GetCurrentWindow()->InnerClipRect;
    if (!clip.Contains(mouse)) return;
    drag.clipMin = clip.Min;
    drag.clipMax = clip.Max;
    const int column = int(std::floor((mouse.x-origin.x)/stride.x));
    const int rowIndex = int(std::floor((mouse.y-origin.y)/stride.y));
    if (column < 0 || column >= columns || rowIndex < 0) return;
    const int i = rowIndex*columns + column;
    if (i >= count) return;
    const float x = origin.x + column*stride.x, y = origin.y + rowIndex*stride.y;
    if (mouse.y > y+tile.y) {
        if (mode == GalleryMode::Filmstrip) return;
        drag.insertion = std::min(count, (rowIndex+1)*columns);
        drag.targetMin = {origin.x, y+tile.y};
        drag.targetMax = {origin.x+columns*stride.x-(stride.x-tile.x), y+tile.y};
    } else if (mouse.x > x+tile.x) {
        drag.insertion = i+1;
        drag.targetMin = {x+tile.x, y};
        drag.targetMax = {x+tile.x, y+tile.y};
    }
}

void GalleryView::State::DrawMarquee(ImVec2 origin) const {
    if (!marquee.active) return;
    const auto mouse = ImGui::GetIO().MousePos;
    const ImVec2 from(origin.x+marquee.start.x, origin.y+marquee.start.y);
    const ImVec2 lo(std::min(from.x,mouse.x),std::min(from.y,mouse.y));
    const ImVec2 hi(std::max(from.x,mouse.x),std::max(from.y,mouse.y));
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(lo, hi, ImGui::GetColorU32(ImGuiCol_NavCursor,.18f));
    draw->AddRect(lo, hi, ImGui::GetColorU32(ImGuiCol_NavCursor));
}

void GalleryView::State::GridMarquee(ImVec2 origin, ImVec2 tile, ImVec2 stride, int cols, int count) {
    const auto& io = ImGui::GetIO();
    const auto clip = ImGui::GetCurrentWindow()->InnerClipRect;
    const ImVec2 point(io.MousePos.x-origin.x,io.MousePos.y-origin.y);
    if (!marquee.pressed && !drag.active && !folderBusy && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        ImGui::IsWindowHovered() && clip.Contains(io.MousePos)) {
        const int col=int(std::floor(point.x/stride.x)), rowIndex=int(std::floor(point.y/stride.y));
        const bool onCard = col>=0 && col<cols && rowIndex>=0 && rowIndex*cols+col<count &&
            point.x-col*stride.x < tile.x && point.y-rowIndex*stride.y < tile.y;
        if (!onCard) {
            ImGui::SetWindowFocus();
            marquee = {};
            marquee.pressed = true;
            marquee.start = point;
            marquee.toggle = io.KeyCtrl;
            marquee.additive = io.KeyCtrl || io.KeyShift;
            if (marquee.additive) {
                marquee.baseline = selected;
                marquee.baselineSources = selectedSources;
            } else ClearSelection();
        }
    }
    if (!marquee.pressed) return;
    if (ImGui::IsMouseDragging(ImGuiMouseButton_Left)) marquee.active = true;
    if (marquee.active) {
        ImVec2 lo(std::min(point.x,marquee.start.x),std::min(point.y,marquee.start.y));
        ImVec2 hi(std::max(point.x,marquee.start.x),std::max(point.y,marquee.start.y));
        const int r0=std::max(0,int(std::ceil((lo.y-tile.y)/stride.y)));
        const int r1=std::min((count-1)/cols,int(std::floor(hi.y/stride.y)));
        const int c0=std::max(0,int(std::ceil((lo.x-tile.x)/stride.x)));
        const int c1=std::min(cols-1,int(std::floor(hi.x/stride.x)));
        const auto update = [&](int a,int b,int c,int e,int skipA,int skipB,int skipC,int skipE,bool inside) {
            for (int r=a;r<=b;++r) {
                for (int col=c;col<=e;++col) {
                    if (r>=skipA && r<=skipB && col>=skipC && col<=skipE) { col=skipE; continue; }
                    const int i=r*cols+col;
                    if (i>=count) break;
                    const bool original=marquee.baseline.count(i)!=0;
                    SelectCard(i, inside ? !(marquee.toggle && original) : original);
                    // Collapsing a partially selected expanded group preserves its
                    // exact photo subset. Restore that subset when the rectangle leaves.
                    const auto& item=display->items[i];
                    if (!inside && original && item.group && !item.expandedMember) {
                        std::size_t retained = 0;
                        for (const auto& path : item.group->members) {
                            if (marquee.baselineSources.count(path)) ++retained;
                            else selectedSources.erase(path);
                        }
                        if (retained < item.PhotoCount()) partialCounts[i] = retained;
                    }
                }
            }
        };
        if (r0!=marquee.firstRow || r1!=marquee.lastRow || c0!=marquee.firstCol || c1!=marquee.lastCol) {
            update(marquee.firstRow,marquee.lastRow,marquee.firstCol,marquee.lastCol,r0,r1,c0,c1,false);
            update(r0,r1,c0,c1,marquee.firstRow,marquee.lastRow,marquee.firstCol,marquee.lastCol,true);
            marquee.firstRow=r0; marquee.lastRow=r1; marquee.firstCol=c0; marquee.lastCol=c1;
        }
    }
    if (!io.MouseDown[0]) marquee={};
}
} // namespace Stack::BurstEngine
