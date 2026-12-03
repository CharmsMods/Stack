#include "GalleryBrowseWarp.h"
#include <imgui_internal.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace Stack::Editor::RawLabInternal {
namespace {

float Smooth(float x) {
    x = std::clamp(x, 0.f, 1.f);
    return x * x * (3.f - 2.f * x);
}

// Measure each slice along the actual path between Browse and the panel.
// The near end moves ahead of the far end continuously, including when the
// anchor is inside the expanded window or the host changes aspect ratio.
struct Funnel {
    static constexpr int bands = 48;
    struct Slice {
        float distance, width, shellAlpha, contentAlpha;
    };
    std::array<Slice, bands + 1> slices;
    ImVec2 anchor, direction;
    float low, step;
    bool shell = false;

    Funnel(ImRect bounds, ImVec2 target, float amount) : anchor(target) {
        const auto center = bounds.GetCenter();
        const ImVec2 delta{center.x - anchor.x, center.y - anchor.y};
        const float length = std::hypot(delta.x, delta.y);
        direction = length > .001f ? ImVec2(delta.x / length, delta.y / length) : ImVec2(1.f, 0.f);
        const float extent = .5f * (std::abs(direction.x) * bounds.GetWidth() +
                                   std::abs(direction.y) * bounds.GetHeight());
        low = ImDot(center, direction) - extent;
        step = std::max(1.f, extent * 2.f) / bands;
        // Carry every slice toward Browse along its own displacement. Keep
        // slices behind the anchor together so the neck cannot fold over.
        const float spread = .72f * amount * (1.f - amount);
        const float reach = std::max(1.f, length + extent);
        for (int i = 0; i <= bands; ++i) {
            const float u = float(i) / bands;
            const float offset = length - extent + u * step * bands;
            const float travel = amount + spread * (2.f * Smooth(offset / reach) - 1.f);
            const float distance = offset * travel;
            const float width = travel * (.68f + .32f * travel);
            const float reveal = ImLerp(amount, width, .40f);
            // Dissolve detail before it can collapse to bright subpixel flecks.
            // The shell then mixes directly into the live icon and its actual
            // themed background through alpha, including the hover state.
            slices[i] = {distance, width, Smooth((reveal - .035f) / .65f),
                         Smooth((reveal - .38f) / .59f)};
        }
    }

    float Alpha(int i) const {
        return shell ? slices[i].shellAlpha : slices[i].contentAlpha;
    }

    void Write(ImDrawList& list, const ImDrawVert& v) const {
        const float band = std::clamp((ImDot(v.pos, direction) - low) / step, 0.f, float(bands));
        const int i = std::min(int(band), bands - 1);
        const float t = band - i;
        const float along = ImLerp(slices[i].distance, slices[i + 1].distance, t);
        const float across = ((v.pos.y - anchor.y) * direction.x - (v.pos.x - anchor.x) * direction.y) *
            ImLerp(slices[i].width, slices[i + 1].width, t);
        const ImVec2 p{anchor.x + direction.x * along - direction.y * across,
                       anchor.y + direction.y * along + direction.x * across};
        const ImU32 alpha = ImU32((v.col >> IM_COL32_A_SHIFT) * ImLerp(Alpha(i), Alpha(i + 1), t) + .5f);
        list.PrimWriteVtx(p, v.uv, (v.col & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT));
    }
};

ImDrawVert Intersect(const ImDrawVert& a, const ImDrawVert& b, float t) {
    ImDrawVert result{ImLerp(a.pos, b.pos, t), ImLerp(a.uv, b.uv, t), a.col};
    if (a.col != b.col) {
        result.col = 0;
        for (int shift = 0; shift < 32; shift += 8) {
            const float from = float((a.col >> shift) & 255);
            const float to = float((b.col >> shift) & 255);
            result.col |= ImU32(ImLerp(from, to, t) + .5f) << shift;
        }
    }
    return result;
}

// A triangle cut by a rectangle and two slice planes has at most nine vertices.
// Clip in source space because rectangular GPU scissors cannot follow a curve.
struct Polygon {
    ImDrawVert points[9];
    int count = 0;

    void Cut(ImVec2 normal, float edge, bool keepAbove, Polygon& out) const {
        out.count = 0;
        if (!count) return;
        auto previous = points[count - 1];
        float a = ImDot(previous.pos, normal) - edge;
        for (int i = 0; i < count; ++i) {
            const auto& next = points[i];
            const float b = ImDot(next.pos, normal) - edge;
            if ((a < 0 && b > 0) || (a > 0 && b < 0))
                out.points[out.count++] = Intersect(previous, next, a / (a - b));
            if (keepAbove ? b >= 0 : b <= 0) out.points[out.count++] = next;
            previous = next;
            a = b;
        }
    }

    void Emit(ImDrawList& list, const Funnel& warp) const {
        if (count < 3) return;
        list.PrimReserve(3 * (count - 2), count);
        const unsigned start = list._VtxCurrentIdx;
        for (int i = 2; i < count; ++i) {
            list.PrimWriteIdx(ImDrawIdx(start));
            list.PrimWriteIdx(ImDrawIdx(start + i - 1));
            list.PrimWriteIdx(ImDrawIdx(start + i));
        }
        for (int i = 0; i < count; ++i) warp.Write(list, points[i]);
    }
};

void BendTriangle(ImDrawList& list, const Funnel& warp, ImVec4 clip, const ImDrawVert* source,
                  const ImDrawIdx* face, unsigned* mapped) {
    if (face[0] == face[1] || face[1] == face[2] || face[0] == face[2]) return;
    const auto& a = source[face[0]];
    const auto& b = source[face[1]];
    const auto& c = source[face[2]];
    const ImVec2 lo = ImMin(a.pos, ImMin(b.pos, c.pos));
    const ImVec2 hi = ImMax(a.pos, ImMax(b.pos, c.pos));
    if (hi.x <= clip.x || hi.y <= clip.y || lo.x >= clip.z || lo.y >= clip.w) return;
    const float pa = ImDot(a.pos, warp.direction);
    const float pb = ImDot(b.pos, warp.direction);
    const float pc = ImDot(c.pos, warp.direction);
    const float firstPosition = std::min({pa, pb, pc});
    const float lastPosition = std::max({pa, pb, pc});
    const int last = std::clamp(int(std::ceil((lastPosition - warp.low) / warp.step)), 0, Funnel::bands);
    if (warp.Alpha(last) == 0.f) return;
    // Most glyphs and icons fit one short span. Share their mapped vertices
    // within the current index range, even across adjacent texture commands.
    if (lo.x >= clip.x && lo.y >= clip.y && hi.x <= clip.z && hi.y <= clip.w &&
        lastPosition - firstPosition <= warp.step && list._VtxCurrentIdx < 65532) {
        const unsigned base = list._CmdHeader.VtxOffset;
        int fresh = 0;
        for (int i = 0; i < 3; ++i) fresh += mapped[face[i]] <= base;
        list.PrimReserve(3, fresh);
        for (int i = 0; i < 3; ++i) {
            auto& index = mapped[face[i]];
            if (index <= base) {
                index = base + list._VtxCurrentIdx + 1;
                warp.Write(list, source[face[i]]);
            }
            list.PrimWriteIdx(ImDrawIdx(index - 1 - base));
        }
        return;
    }
    Polygon triangle{{a,b,c},3};
    Polygon scratch;
    triangle.Cut({1,0}, clip.x, true, scratch);
    scratch.Cut({1,0}, clip.z, false, triangle);
    triangle.Cut({0,1}, clip.y, true, scratch);
    scratch.Cut({0,1}, clip.w, false, triangle);
    if (triangle.count < 3) return;
    const int first = std::max(0, int(std::floor((firstPosition - warp.low) / warp.step)));
    for (int i = first; i < last; ++i) {
        const float edge = warp.low + i * warp.step;
        if (warp.Alpha(i + 1) == 0.f) continue;
        Polygon strip;
        triangle.Cut(warp.direction, edge, true, scratch);
        scratch.Cut(warp.direction, warp.low + (i + 1) * warp.step, false, strip);
        strip.Emit(list, warp);
    }
}
}

void GalleryBrowseWarp::Draw(ImGuiWindow& popup, ImVec2 anchor, float amount, unsigned shellIndices) {
    Funnel warp(popup.Rect(), anchor, amount);
    const auto* viewport = ImGui::GetMainViewport();
    const auto bend = [&](auto&& self, ImGuiWindow& window) -> void {
        auto& list = *window.DrawList;
        if (list.IdxBuffer.Size) {
            if (warp.slices.back().contentAlpha > 0.f || (&window == &popup && warp.slices.back().shellAlpha > 0.f)) {
                vertices.assign(list.VtxBuffer.begin(), list.VtxBuffer.end());
                indices.assign(list.IdxBuffer.begin(), list.IdxBuffer.end());
                mapped.assign(vertices.size(), 0);
                commands.assign(list.CmdBuffer.begin(), list.CmdBuffer.end());
            } else {
                commands.clear();
            }
            list.VtxBuffer.resize(0);
            list.IdxBuffer.resize(0);
            list.CmdBuffer.resize(0);
            list._VtxCurrentIdx = list._CmdHeader.VtxOffset = 0;
            list._VtxWritePtr = list.VtxBuffer.Data;
            list._IdxWritePtr = list.IdxBuffer.Data;
            list.AddDrawCmd();
            list.PushClipRect(viewport->Pos, {viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y});
            for (const auto& cmd : commands) {
                if (cmd.UserCallback) {
                    list.AddCallback(cmd.UserCallback, cmd.UserCallbackData);
                    continue;
                }
                if (!cmd.ElemCount) continue;
                if (warp.slices.back().contentAlpha == 0.f && cmd.IdxOffset >= shellIndices) continue;
                list.PushTexture(cmd.TexRef);
                const auto* source = vertices.data() + cmd.VtxOffset;
                for (unsigned i = 0; i < cmd.ElemCount; i += 3) {
                    warp.shell = &window == &popup && cmd.IdxOffset + i < shellIndices;
                    if (!warp.shell && warp.slices.back().contentAlpha == 0.f) break;
                    const auto* face = indices.data() + cmd.IdxOffset + i;
                    BendTriangle(list, warp, cmd.ClipRect, source, face, mapped.data() + cmd.VtxOffset);
                }
                list.PopTexture();
            }
            list.PopClipRect();
        }
        for (auto* child : window.DC.ChildWindows)
            if (child->Active && !child->Hidden) self(self, *child);
    };
    bend(bend, popup);
}

}
