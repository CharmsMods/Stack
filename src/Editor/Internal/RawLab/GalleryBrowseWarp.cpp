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

// Bend the edge facing Browse into the button, then pull the opposite edge
// through the same narrowing curve. Opening traverses these poses backwards.
struct Funnel {
    static constexpr int bands = 48;
    std::array<float, bands + 1> scales;
    int axis;
    float low, step, start, stride, crossTarget, opacity;

    Funnel(ImRect bounds, ImVec2 anchor, float amount, float unit) {
        const auto center = bounds.GetCenter();
        const auto size = bounds.GetSize();
        axis = std::abs(anchor.x - center.x) * size.y >= std::abs(anchor.y - center.y) * size.x ? 0 : 1;
        const int cross = 1 - axis;
        low = bounds.Min[axis];
        step = std::max(1.f, size[axis]) / bands;
        crossTarget = anchor[cross];
        opacity = Smooth(amount / .14f);
        const float closed = 1.f - amount;
        const float bend = Smooth(closed / .52f);
        const float pull = Smooth((closed - .19f) / .81f);
        const bool towardLow = anchor[axis] < center[axis];
        const float radius = 7.f * unit;
        const float endScale = std::min(1.f, radius * 2.f / std::max(1.f, size[cross]));
        // Ordered endpoints avoid folds when the anchor lies inside the panel.
        start = ImLerp(low, anchor[axis] - radius, towardLow ? bend : pull);
        const float end = ImLerp(bounds.Max[axis], anchor[axis] + radius, towardLow ? pull : bend);
        stride = (end - start) / bands;
        for (int i = 0; i <= bands; ++i) {
            const float u = float(i) / bands;
            const float along = ImLerp(pull, 1.f, towardLow ? 1.f - u : u);
            const float pinch = bend * (.5f - .5f * std::cos(IM_PI * along));
            scales[i] = ImLerp(1.f, endScale, pinch);
        }
    }

    ImVec2 Map(ImVec2 p) const {
        const float band = std::clamp((p[axis] - low) / step, 0.f, float(bands));
        const int i = std::min(int(band), bands - 1);
        const float t = band - i;
        p[axis] = start + stride * band;
        p[1 - axis] = ImLerp(crossTarget, p[1 - axis], ImLerp(scales[i], scales[i + 1], t));
        return p;
    }

    void Write(ImDrawList& list, const ImDrawVert& v) const {
        const ImU32 alpha = ImU32((v.col >> IM_COL32_A_SHIFT) * opacity);
        list.PrimWriteVtx(Map(v.pos), v.uv, (v.col & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT));
    }
};

ImDrawVert Intersect(const ImDrawVert& a, const ImDrawVert& b, int axis, float edge) {
    const float t = (edge - a.pos[axis]) / (b.pos[axis] - a.pos[axis]);
    ImDrawVert result{ImLerp(a.pos, b.pos, t), ImLerp(a.uv, b.uv, t), a.col};
    result.pos[axis] = edge;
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

    void Cut(int axis, float edge, bool keepAbove, Polygon& out) const {
        out.count = 0;
        if (!count) return;
        auto previous = points[count - 1];
        for (int i = 0; i < count; ++i) {
            const auto& next = points[i];
            const float a = previous.pos[axis] - edge, b = next.pos[axis] - edge;
            if ((a < 0 && b > 0) || (a > 0 && b < 0))
                out.points[out.count++] = Intersect(previous, next, axis, edge);
            if (keepAbove ? b >= 0 : b <= 0) out.points[out.count++] = next;
            previous = next;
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
    // Most glyphs and icons fit one short span. Share their mapped vertices
    // within the current index range, even across adjacent texture commands.
    if (lo.x >= clip.x && lo.y >= clip.y && hi.x <= clip.z && hi.y <= clip.w &&
        hi[warp.axis] - lo[warp.axis] <= warp.step && list._VtxCurrentIdx < 65532) {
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
    triangle.Cut(0, clip.x, true, scratch);
    scratch.Cut(0, clip.z, false, triangle);
    triangle.Cut(1, clip.y, true, scratch);
    scratch.Cut(1, clip.w, false, triangle);
    if (triangle.count < 3) return;
    const int first = std::max(0, int(std::floor((lo[warp.axis] - warp.low) / warp.step)));
    for (int i = first; i < Funnel::bands; ++i) {
        const float edge = warp.low + i * warp.step;
        if (edge >= hi[warp.axis]) break;
        Polygon strip;
        triangle.Cut(warp.axis, edge, true, scratch);
        scratch.Cut(warp.axis, edge + warp.step, false, strip);
        strip.Emit(list, warp);
    }
}
}

void GalleryBrowseWarp::Draw(ImGuiWindow& popup, ImVec2 anchor, float amount, float unit) {
    const Funnel warp(popup.Rect(), anchor, amount, unit);
    const auto* viewport = ImGui::GetMainViewport();
    const auto bend = [&](auto&& self, ImGuiWindow& window) -> void {
        auto& list = *window.DrawList;
        if (list.IdxBuffer.Size) {
            if (warp.opacity > 0.f) {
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
                list.PushTexture(cmd.TexRef);
                const auto* source = vertices.data() + cmd.VtxOffset;
                for (unsigned i = 0; i < cmd.ElemCount; i += 3) {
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
