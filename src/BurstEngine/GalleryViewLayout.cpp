#include "GalleryViewState.h"
#include "Library/LibraryControls.h"
#include "ThumbnailCache.h"
#include "FolderGalleryCatalog.h"
#include "Raw/GalleryDateLabels.h"
#include "Raw/RawGallerySimilarity.h"
#include "Editor/Internal/RawLab/RawLabGalleryGridSubmission.h"
#include "Editor/Internal/RawLab/RawLabUiSupport.h"
#include "Utils/RawGallerySelectionVisuals.h"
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
using namespace Editor::RawLabInternal;

ImRect FitPhoto(ImRect area, int width, int height) {
    if (width <= 0 || height <= 0) return area;
    const float scale = std::min(area.GetWidth() / width, area.GetHeight() / height);
    const ImVec2 center = area.GetCenter();
    const ImVec2 half(width * scale * .5f, height * scale * .5f);
    return {{center.x - half.x, center.y - half.y}, {center.x + half.x, center.y + half.y}};
}

void DrawPhoto(ImRect image, ImTextureID texture) {
    // The DX11 backend uses top-left texture coordinates.
    ImGui::GetWindowDrawList()->AddImage(texture, image.Min, image.Max);
}

void Caption(const ImRect& box, const char* label, ImGuiCol color) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(color));
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), box.Min, box.Max, box.Max.x, label, nullptr, nullptr);
    ImGui::PopStyleColor();
}

float EnsureVisible(float scroll, float itemStart, float extent, float view) {
    if (itemStart < scroll) return itemStart;
    if (itemStart + extent > scroll + view) return itemStart + extent - view;
    return scroll;
}
} // namespace

void GalleryView::State::DrawCard(ThumbnailCache& cache, int index, ImVec2 tile, float imageHeight, bool labels) {
    const auto& item = display->items[index];
    ImGui::PushID(int(display->itemIds[index]));
    ImGui::InvisibleButton("##photo", tile);
    const ImRect bounds(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    const bool hovered = ImGui::IsItemHovered();
    const float unit = ImGui::GetFontSize() / 16.f;
    ImRect area(bounds.Min, {bounds.Max.x, bounds.Min.y + imageHeight});
    if (labels) area.Expand(-4.f * unit);
    const auto thumb = cache.Request(item.path, ThumbnailTier::Tile);
    const ImRect image = FitPhoto(area, thumb.width, thumb.height);
    if (hovered && !PointerBusy() && !drag.settling && hoveredCard!=index) {
        hoveredCard=index;
        if (!labels) redrawOnce=true; // The large preview is submitted before the filmstrip.
    }
    HandlePhotoInput(index, hovered, image.Min, image.Max, thumb);
    if (catalog && !folderBusy) CardMenu(index);
    if (thumb.texture) {
        DrawPhoto(image, thumb.texture);
    } else {
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(area.Min, area.Max, IM_COL32(128, 128, 128, 26), 4.f * unit);
        const char* role = item.finished ? "Output" : "RAW";
        const ImVec2 size = ImGui::CalcTextSize(role), center = area.GetCenter();
        draw->AddText({center.x - size.x * .5f, center.y - size.y * .5f},
            ImGui::GetColorU32(ImGuiCol_TextDisabled), role);
    }
    if (drag.active) ObserveDragTarget(index, bounds.Min, bounds.Max, image.Min, image.Max, thumb);
    if (drag.active && selected.count(index))
        ImGui::GetWindowDrawList()->AddRectFilled(image.Min, image.Max, IM_COL32(0,0,0,85));
    RawGallerySelectionVisuals::DrawTileSelection(ImGui::GetWindowDrawList(), bounds.Min, bounds.Max,
        selected.count(index) != 0, focus == index, hovered, 0, !labels, false, 0.f, &image.Min, &image.Max);
    if (item.group) {
        char caption[64];
        const auto partial = partialCounts.find(index);
        if (partial != partialCounts.end())
            std::snprintf(caption, sizeof(caption), "%zu of %zu selected", partial->second, item.group->members.size());
        else std::snprintf(caption, sizeof(caption), item.expandedMember ? "In group of %zu" : "Group of %zu",
            item.group->members.size());
        if (!labels && partial==partialCounts.end())
            std::snprintf(caption,sizeof(caption),"%zu",item.group->members.size());
        const auto size = ImGui::CalcTextSize(caption);
        const ImVec2 pos(labels ? bounds.Min.x+4.f*unit : bounds.Max.x-size.x-12.f*unit,bounds.Min.y+4.f*unit);
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(pos, {pos.x + size.x + 8.f*unit, pos.y + size.y + 4.f*unit},
            IM_COL32(15,16,20,220), 3.f*unit);
        draw->AddText({pos.x + 4.f*unit, pos.y + 2.f*unit}, IM_COL32_WHITE, caption);
    }
    if (labels) {
        const float y = bounds.Min.y + imageHeight + 2.f * unit;
        const float line = ImGui::GetTextLineHeight();
        Caption({{bounds.Min.x + 2.f * unit, y}, {bounds.Max.x, y + line}}, item.label.c_str(), ImGuiCol_Text);
        const auto* detail=item.sourceFolder.empty() ? (item.finished ? "Output" : "Source") : item.sourceFolder.c_str();
        Caption({{bounds.Min.x + 2.f * unit, y + line}, bounds.Max}, detail, ImGuiCol_TextDisabled);
    }
    ImGui::PopID();
}

void GalleryView::State::DrawGrid(ThumbnailCache& cache) {
    const auto& items = display->items;
    const int frame = ImGui::GetFrameCount();
    if (gridSeen && frame != gridFrame + 1) ImGui::SetNextWindowScroll({-1, gridScroll});
    if (focusNext) { ImGui::SetNextWindowFocus(); focusNext = false; }
    if (ImGui::BeginChild("Grid", {0, 0}, ImGuiChildFlags_None, ImGuiWindowFlags_NoNavInputs)) {
        gridFrame = frame;
        gridSeen = true;
        const float unit = ImGui::GetFontSize() / 16.f;
        const float available = std::max(1.f, ImGui::GetContentRegionAvail().x);
        const float gap = 16.f * unit;
        const float thumbnailUnit = unit * thumbnailScale;
        const float imageHeight = 108.f * thumbnailUnit;
        const float captionHeight = 2.f * ImGui::GetTextLineHeight() + 2.f * unit;
        const ImVec2 tile(std::min(available, 158.f * thumbnailUnit),
            std::max(148.f * thumbnailUnit, imageHeight + captionHeight));
        const int columns = std::max(1, int((available + gap) / (tile.x + gap)));
        const auto origin = ImGui::GetCursorScreenPos();
        const auto clip = ImGui::GetCurrentWindow()->ClipRect;
        const float rowGap = ImGui::GetStyle().ItemSpacing.y, stride = tile.y + rowGap;
        const int rows = (int(items.size()) + columns - 1) / columns;
        Keys(columns, columns * std::max(1, int(clip.GetHeight() / stride)));
        if (ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel != 0) interacted = true;
        gridScroll = ImGui::GetScrollY();
        const float dragScroll = DragScroll(ImGui::GetIO().MousePos.y, clip.Min.y, clip.Max.y, unit);
        if (dragScroll != 0.f) ImGui::SetScrollY(gridScroll + dragScroll);
        // The native scroll range still describes the previous submitted
        // content on the first frame after a collection shrinks.
        if (gridChanged) {
            gridChanged = false;
            const float gridEnd = origin.y - clip.Min.y + gridScroll + rows * stride - rowGap;
            const float maximum = std::max(0.f, gridEnd - clip.GetHeight());
            if (gridScroll > maximum + 1.f) {
                ImGui::SetScrollY(maximum);
                redrawOnce = true;
            }
        }
        if (mode == GalleryMode::Grid && reveal && focus >= 0) {
            const float top = origin.y - clip.Min.y + gridScroll + (focus / columns) * stride;
            ImGui::SetScrollY(std::max(0.f, EnsureVisible(gridScroll, top, tile.y, clip.GetHeight())));
            reveal = false;
            redrawOnce = true;
        }
        if (catalog) GridMarquee(origin, tile, {tile.x + gap, stride}, columns, int(items.size()));
        const auto visible = ComputeGalleryVisibleRange(rows, tile.y, rowGap, origin.y, clip.Min.y, clip.Max.y, 0);
        SubmitGalleryGrid(int(items.size()), columns, tile, gap, visible,
            [&](int index) { DrawCard(cache, index, tile, imageHeight, true); });
        if (!ImGui::IsWindowHovered()) hoveredCard=-1;
        if (marquee.active) DrawMarquee(origin);
        if (drag.active) ProbeInsertionGap(origin, tile, {tile.x + gap, stride}, columns, int(items.size()));
    } else {
        reveal = false;
    }
    ImGui::EndChild();
}

void GalleryView::State::DrawFilmstrip(ThumbnailCache& cache,const InspectorLane* lane) {
    const auto& items = display->items;
    const float unit = ImGui::GetFontSize() / 16.f;
    const float available = std::max(1.f, ImGui::GetContentRegionAvail().y);
    const float desiredTileHeight = 132.f * unit * thumbnailScale;
    const float baseHeight=std::min(available*.5f,desiredTileHeight+38.f*unit);
    const float maxRise=std::max(0.f,available*.66f-baseHeight);
    const float targetRise=display->maxExpandedSize>1
        ? std::min(maxRise, float(display->maxExpandedSize-1)*(desiredTileHeight+8.f*unit))
        : display->hasGroups ? std::min(maxRise,10.f*unit) : 0.f;
    if(stackRise!=targetRise || stackMotion.Active())
        stackMotion.Update(stackRise,targetRise,.19f,ImGui::GetTime(),ImGui::GetFrameCount(),LibraryUi::ReducedMotion());
    const float rise=std::min(maxRise,stackRise);
    const float railHeight=baseHeight+rise;
    const float previewHeight = std::max(1.f, available - railHeight - ImGui::GetStyle().ItemSpacing.y);
    bool overPreview=false;
    const float width=ImGui::GetContentRegionAvail().x;
    const float imageWidth=std::max(1.f,width-(lane ? lane->width+lane->gutter : 0.f));
    if (ImGui::BeginChild("Photo preview", {imageWidth, previewHeight}, ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNavInputs)) {
        const ImVec2 size = ImGui::GetContentRegionAvail();
        // Keep the preceding preview while a rail press can still become a drag.
        overPreview=ImGui::IsWindowHovered();
        const int hero = drag.pressed >= 0 ? drag.previousFocus : hoveredCard>=0 ? hoveredCard : focus;
        if (hero >= 0 && size.x > 0 && size.y > 0) {
            const auto& item = items[hero];
            ImGui::InvisibleButton("##preview",size);
            const ImRect area(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
            auto texture = cache.Request(item.path, ThumbnailTier::Preview);
            if (!texture.texture) texture = cache.Request(item.path, ThumbnailTier::Tile);
            const ImRect image = FitPhoto(area, texture.width, texture.height);
            if (texture.texture) DrawPhoto(image, texture.texture);
            if (catalog) {
                const bool hovered = ImGui::IsItemHovered() && image.Contains(ImGui::GetIO().MousePos);
                HandlePhotoInput(hero, hovered, image.Min, image.Max, texture);
                if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && drag.pressed==hero)
                    drag.previousFocus=hero;
            } else if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                Activate(hero);
            }
            Keys(1, std::max(1, int(size.x / ((124.f * thumbnailScale + 10.f) * unit))));
        }
    }
    ImGui::EndChild();
    if (lane && lane->width>.5f) {
        ImGui::SameLine(0,lane->gutter);
        lane->draw(previewHeight);
    }
    if (mode != GalleryMode::Filmstrip) return;
    if (focusNext) { ImGui::SetNextWindowFocus(); focusNext = false; }
    if (ImGui::BeginChild("Filmstrip", {0, 0}, ImGuiChildFlags_None,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNavInputs)) {
        stripSeen = true;
        const auto start = ImGui::GetCursorScreenPos();
        const auto size = ImGui::GetContentRegionAvail();
        const float barHeight = std::min(12.f * unit, std::max(1.f, size.y * .15f));
        const float baseY=start.y+rise;
        const float h = std::max(1.f, std::min(desiredTileHeight, size.y-rise-barHeight-21.f*unit));
        const ImVec2 tile(h*1.5f,h);
        const float gap = 10.f * unit, stride = tile.x + gap;
        const auto& slots=display->railStarts;
        const auto layout = ComputeFilmstripHorizontalLayout(slots.size(), tile.x, gap, size.x);
        const float maximum = std::max(0.f, layout.contentWidth - size.x);
        strip.PrepareUniform(maximum, stride);
        const auto last = strip.uniformStops.size() - 1;
        Keys(1, std::max(1, int(size.x / stride)));
        const bool revealMember=reveal && focus>=0;
        if (mode == GalleryMode::Filmstrip && revealMember) {
            stripScroll = std::clamp(EnsureVisible(stripScroll, display->railSlotForItem[focus]*stride, tile.x, size.x), 0.f, maximum);
            strip.glide.Reset(stripScroll);
            reveal = false;
        }
        stripScroll = std::clamp(stripScroll, 0.f, maximum);
        const auto& io = ImGui::GetIO();
        const float dragScroll = DragScroll(io.MousePos.x, start.x, start.x + size.x, unit);
        if (dragScroll != 0.f) {
            stripScroll = std::clamp(stripScroll + dragScroll, 0.f, maximum);
            strip.glide.Reset(stripScroll);
        }
        const float wheel = io.MouseWheelH != 0 ? -io.MouseWheelH : io.MouseWheel;
        const float pointerSlot=(io.MousePos.x-start.x-layout.leadingOffset+stripScroll)/stride;
        const int at=pointerSlot>=0 && pointerSlot<slots.size() ? int(pointerSlot) : -1;
        const int capacity=std::clamp(1+int(targetRise/std::max(30.f*unit,1.f)),2,12);
        const bool stackWheel=io.MouseWheelH==0 && io.MouseWheel!=0 && at>=0 && at<int(slots.size()) &&
            (pointerSlot-at)*stride<tile.x && io.MousePos.y>=start.y && io.MousePos.y<baseY+h &&
            items[slots[at]].expandedMember && int(items[slots[at]].group->members.size())>capacity && ImGui::IsWindowHovered();
        if(stackWheel) {
            int& depth=stackFirstDepth[slots[at]];
            depth=std::clamp(depth+(wheel>0 ? 1 : -1),0,int(items[slots[at]].group->members.size())-capacity);
        } else if (maximum > 0 && wheel != 0 && ImGui::IsWindowHovered()) {
            interacted = true;
            reducedMotion=LibraryUi::ReducedMotion();
            strip.glide.Wheel(wheel, strip.uniformStops, last, ImGui::GetTime(), reducedMotion);
            stripScroll = strip.glide.Position();
        }
        strip.glide.Step(stripScroll, strip.uniformStops, last, ImGui::GetTime(), reducedMotion);
        if (maximum > 0 && size.x > 0) {
            const float top = baseY + h + 21.f * unit;
            const ImRect rail({start.x, top}, {start.x + size.x, top + barHeight});
            ImS64 offset = ImS64(std::round(stripScroll));
            const auto old = offset;
            ImGui::ScrollbarEx(rail, ImGui::GetID("##strip-scroll"), ImGuiAxis_X, &offset,
                ImS64(size.x), ImS64(layout.contentWidth), ImDrawFlags_RoundCornersAll);
            if (offset != old) {
                interacted = true;
                stripScroll = std::clamp(float(offset), 0.f, maximum);
                strip.glide.Drag(stripScroll, maximum, ImGui::GetTime());
            }
        }
        const float origin = start.x + layout.leadingOffset - stripScroll;
        const auto visible = ComputeGalleryVisibleRange(int(slots.size()), tile.x, gap, origin, start.x, start.x + size.x, 0);
        const bool dateLabels=display->catalog &&
            (order==GalleryOrder::TimelineAll || order==GalleryOrder::TimelineOldestFirst);
        if(dateLabels) RawWorkspace::GalleryCalendarRevision();
        const auto timestamp=[&](int index) {
            const auto it=display->catalogPositions.find(items[index].path);
            if(it==display->catalogPositions.end()) return std::int64_t{0};
            const auto& f=display->catalog->entries[it->second];
            return f.captured ? f.captured : f.modified;
        };
        std::string previousDate;
        if(dateLabels && visible.first>0) previousDate=RawWorkspace::FriendlyGalleryDate(timestamp(slots[visible.first-1])).key;
        for (int i = visible.first; i < visible.lastExclusive; ++i) {
            const float left=origin+i*stride;
            if(dateLabels) {
                const auto& date=RawWorkspace::FriendlyGalleryDate(timestamp(slots[i]));
                if(date.key!=previousDate) {
                    previousDate=date.key;
                    Caption({{left,baseY+h+unit},{left+tile.x,baseY+h+20.f*unit}},date.label.c_str(),ImGuiCol_TextDisabled);
                }
            }
            const int first=slots[i];
            const auto& card=items[first];
            if(card.expandedMember) {
                const int total=int(card.group->members.size());
                const int shown=std::min(total,capacity);
                auto offset=stackFirstDepth.find(first);
                int depth=offset==stackFirstDepth.end() ? 0 : offset->second;
                if(revealMember && display->railSlotForItem[focus]==i) {
                    depth=std::clamp(depth,focus-first-shown+1,focus-first);
                    depth=std::clamp(depth,0,total-shown);
                    if(depth || offset!=stackFirstDepth.end()) stackFirstDepth[first]=depth;
                }
                const auto layout=RawWorkspace::ComputeRawGalleryFilmstripStackLayout(shown,h,gap,baseY,start.y);
                for(int row=shown-1;row>=0;--row) {
                    const float top=baseY-layout.cardStep*row;
                    const float exposed=row==0 ? h : std::min(h,layout.cardStep);
                    if(exposed<1.f) continue;
                    ImGui::PushClipRect({left,top},{left+tile.x,top+exposed},true);
                    ImGui::SetCursorScreenPos({left,top});
                    DrawCard(cache,first+depth+row,tile,h,false);
                    ImGui::PopClipRect();
                }
            } else {
                if(card.group && rise>0.f) {
                    const int layers=std::min(2,int(card.group->members.size())-1);
                    auto* draw=ImGui::GetWindowDrawList();
                    for(int z=layers;z>=1;--z) {
                        const auto& member=card.group->members[z-1]==card.path ? card.group->members.back() : card.group->members[z-1];
                        const auto back=cache.Request(member,ThumbnailTier::Tile);
                        const float inset=3.f*z*unit, offset=std::min(5.f*unit,rise/layers);
                        const ImVec2 lo{left+inset,baseY-offset*z},hi{left+tile.x-inset,baseY-offset*(z-1)};
                        draw->AddRectFilled(lo,hi,IM_COL32(76,78,80,255),unit);
                        if(back.texture) draw->AddImage(back.texture,lo,hi,{0,.2f},{1,.2f+offset/h});
                        draw->AddLine(lo,{hi.x,lo.y},IM_COL32(185,185,185,145),unit);
                    }
                }
                ImGui::SetCursorScreenPos({left,baseY});
                DrawCard(cache,first,tile,h,false);
            }
        }
        if (!overPreview && !ImGui::IsWindowHovered() && hoveredCard>=0) {
            hoveredCard=-1;
            redrawOnce=true;
        }
        if (drag.active && drag.insertion<0) {
            ProbeInsertionGap({origin,baseY},tile,{stride,tile.y},int(slots.size()),int(slots.size()));
            if(drag.insertion>=0) drag.insertion=drag.insertion<int(slots.size()) ? slots[drag.insertion] : int(items.size());
        }
        ImGui::SetCursorScreenPos(start);
        ImGui::Dummy({std::max(1.f, size.x), std::max(1.f, size.y)});
    } else {
        reveal = false;
        strip.glide.Reset(stripScroll);
    }
    ImGui::EndChild();
}

} // namespace Stack::BurstEngine
