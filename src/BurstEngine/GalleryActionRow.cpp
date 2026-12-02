#include "GalleryActionRow.h"
#include "GalleryView.h"
#include <algorithm>

namespace Stack::BurstEngine {
namespace {
struct Target {
    GalleryAction action;
    const char* label;
};
constexpr Target targets[] = {
    {GalleryAction::Group, "Group"}, {GalleryAction::Merge, "Merge"},
    {GalleryAction::Export, "Export"}, {GalleryAction::NewFolder, "New folder"},
    {GalleryAction::Trash, "Trash"}
};

void Glyph(ImDrawList& draw, GalleryAction action, ImVec2 center, float size, ImU32 color) {
    const auto point = [&](float x, float y) {
        return ImVec2(center.x + x * size, center.y + y * size);
    };
    const auto line = [&](float x, float y, float toX, float toY) {
        draw.AddLine(point(x,y), point(toX,toY), color, size * .085f);
    };
    switch (action) {
    case GalleryAction::Group:
        draw.AddRect(point(-.26f,-.22f), point(.47f,.43f), color, size*.09f, size*.08f);
        line(-.46f,.19f,-.46f,-.43f);
        line(-.46f,-.43f,.25f,-.43f);
        break;
    case GalleryAction::Merge:
        line(-.45f,-.4f,-.45f,-.15f); line(.45f,-.4f,.45f,-.15f);
        line(-.45f,-.15f,0,.12f); line(.45f,-.15f,0,.12f);
        line(0,.10f,0,.48f); line(-.19f,.29f,0,.48f); line(0,.48f,.19f,.29f);
        break;
    case GalleryAction::Export:
        line(-.43f,.04f,-.43f,.43f); line(-.43f,.43f,.43f,.43f); line(.43f,.43f,.43f,.04f);
        line(0,.20f,0,-.46f); line(-.24f,-.22f,0,-.46f); line(0,-.46f,.24f,-.22f);
        break;
    case GalleryAction::NewFolder:
        line(-.46f,.37f,-.46f,-.37f); line(-.46f,-.37f,-.14f,-.37f);
        line(-.14f,-.37f,-.02f,-.22f); line(-.02f,-.22f,.46f,-.22f);
        line(.46f,-.22f,.46f,.37f); line(.46f,.37f,-.46f,.37f);
        line(-.16f,.07f,.16f,.07f); line(0,-.09f,0,.23f);
        break;
    case GalleryAction::Trash:
        line(-.43f,-.27f,.43f,-.27f); line(-.16f,-.43f,.16f,-.43f);
        line(-.32f,-.17f,-.26f,.43f); line(-.26f,.43f,.26f,.43f);
        line(.26f,.43f,.32f,-.17f); line(-.09f,-.07f,-.07f,.26f); line(.09f,-.07f,.07f,.26f);
        break;
    default: break;
    }
}
}

void GalleryActionRow::Reset() {
    hovered_ = -1;
    animating_ = false;
    visibility_.Reset(0.f);
    for (auto& channel : emphasis_) channel.Reset(0.f);
}

GalleryAction GalleryActionRow::Draw(ImVec2 topLeft, float availableWidth, bool dragging,
                                     std::size_t photoCount, bool reducedMotion) {
    hovered_ = -1;
    auto delivered = GalleryAction::None;
    if (!dragging && !animating_ && visibility_.Value() == 0.f) return delivered;
    if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        Reset();
        return delivered;
    }
    const auto& io = ImGui::GetIO();
    const auto motion = Animation::MotionSpec::Tween(.16f, Animation::Easing::EaseOut);
    const bool starting = visibility_.Retarget(dragging ? 1.f : 0.f, motion);
    visibility_.Advance(starting ? 0. : io.DeltaTime, reducedMotion);
    animating_ = visibility_.IsActive();
    const float visible = visibility_.Value();
    const float unit = ImGui::GetFontSize() / 16.f;
    const float cell = std::min(84.f * unit, std::max(1.f, availableWidth) / 5.f);
    const float left = topLeft.x + (availableWidth - 5.f * cell) * .5f;
    const float height = 64.f * unit;
    const auto text = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const bool lightInk = text.x * .213f + text.y * .715f + text.z * .072f > .5f;
    const float edge = lightInk ? 0.f : 1.f;
    auto* draw = ImGui::GetForegroundDrawList();
    for (int i = 0; i < 5; ++i) {
        const float x = left + i * cell;
        const bool enabled = photoCount>=2 || (targets[i].action!=GalleryAction::Group &&
            targets[i].action!=GalleryAction::Merge);
        // Hit areas stay put while the ink moves. Keep the rest of the canvas available for grouping.
        const bool over = dragging && ImGui::IsMouseHoveringRect({x,topLeft.y}, {x+cell,topLeft.y+height}, false);
        auto& emphasis = emphasis_[i];
        const bool changed = emphasis.Retarget(over && enabled ? 1.f : 0.f, motion);
        emphasis.Advance(changed ? 0. : io.DeltaTime, reducedMotion);
        animating_ |= emphasis.IsActive();
        const float hot = emphasis.Value();
        const ImVec2 center(x+cell*.5f, topLeft.y + (23.f + 7.f*(1.f-visible) - 4.f*hot)*unit);
        if (over) {
            hovered_ = i;
            targetCenter_ = center;
            if (enabled && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) delivered = targets[i].action;
        }
        if (visible == 0.f) continue;
        ImVec4 ink = text;
        ink.w *= visible * (enabled ? .82f + .18f*hot : .43f);
        const auto color = ImGui::GetColorU32(ink);
        const auto shadow = ImGui::GetColorU32(ImVec4(edge,edge,edge,visible*.88f));
        const float size = (23.f + 3.f*hot)*unit;
        Glyph(*draw, targets[i].action, {center.x+unit,center.y+unit}, size, shadow);
        Glyph(*draw, targets[i].action, center, size, color);
        const auto* label = targets[i].label;
        const ImVec2 labelPos(center.x-ImGui::CalcTextSize(label).x*.5f, center.y+17.f*unit);
        draw->AddText({labelPos.x+unit,labelPos.y+unit}, shadow, label);
        draw->AddText(labelPos, color, label);
    }
    return delivered;
}
}
