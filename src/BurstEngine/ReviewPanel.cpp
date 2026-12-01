#include "ReviewPanel.h"
#include <cmath>

namespace Stack::BurstEngine {
using namespace Raw::Bracketing;
namespace {
// Convert a point in the upright preview to its reference sensor location.
std::array<unsigned, 2> Sensor(unsigned x, unsigned y, unsigned w, unsigned h, unsigned orientation) {
    switch (orientation) {
    case 2:
        return {w - 1 - x, y};
    case 3:
        return {w - 1 - x, h - 1 - y};
    case 4:
        return {x, h - 1 - y};
    case 5:
        return {y, x};
    case 6:
        return {y, h - 1 - x};
    case 7:
        return {w - 1 - y, h - 1 - x};
    case 8:
        return {w - 1 - y, x};
    default:
        return {x, y};
    }
}
} // namespace
bool ReviewPanel::Draw(const std::shared_ptr<const BurstReview>& report, std::vector<ReviewMark>& marks,
                       const Upload& upload) {
    if (!report || report->frames.empty() || report->cells.empty())
        return false;
    if (ImGui::Button("Review uncertain areas"))
        ImGui::OpenPopup("Review uncertain areas");
    if (!ImGui::BeginPopup("Review uncertain areas"))
        return false;
    const auto& r = *report;
    constexpr unsigned s = BurstReview::samples;
    if (source.lock() != report) {
        source = report;
        cell = r.candidate;
        frame = 0;
        action = std::max(0, r.cells[cell].suggested);
        dirty = true;
        similar = false;
    }
    const unsigned sw = r.width * r.overviewScale, sh = r.height * r.overviewScale;
    const unsigned iw = r.orientation >= 5 ? sh : sw, ih = r.orientation >= 5 ? sw : sh;
    bool changed = false;
    if (dirty) {
        atlasWidth = std::max(iw, 2 * s);
        atlasHeight = ih + s;
        std::vector<unsigned char> rgba(atlasWidth * atlasHeight * 4, 255);
        const ReviewMark pending{(cell % r.width + .5f) / r.width,
                                 (cell / r.width + .5f) / r.height,
                                 static_cast<ReviewAction>(action),
                                 r.frames[frame].id,
                                 similar,
                                 remember,
                                 r.cells[cell].signature};
        for (unsigned y = 0; y < ih; ++y)
            for (unsigned x = 0; x < iw; ++x) {
                const auto uv = Sensor(x, y, sw, sh, r.orientation);
                const unsigned k = uv[1] / r.overviewScale * r.width + uv[0] / r.overviewScale;
                float cover =
                    ReviewInfluence(pending, (uv[0] + .5f) / sw, (uv[1] + .5f) / sh, r.cells[k], r.width, r.height);
                if (pending.action == ReviewAction::IgnoreFrame) {
                    const float dx = (pending.x - (uv[0] + .5f) / sw) * r.width,
                                dy = (pending.y - (uv[1] + .5f) / sh) * r.height;
                    cover = dx * dx + dy * dy <= 1 ? 1.f : 0.f;
                }
                const auto dest = (y * atlasWidth + x) * 4, p = 3 * (uv[1] * sw + uv[0]);
                for (unsigned c = 0; c < 3; ++c)
                    rgba[dest + c] = static_cast<unsigned char>(r.overview[p + c] * (1 - .45f * cover) +
                                                                (c == 1 ? 210 : 60) * .45f * cover);
            }
        for (unsigned j = 0; j < s; ++j)
            for (unsigned i = 0; i < s; ++i)
                for (unsigned c = 0; c < 3; ++c) {
                    const auto uv = Sensor(i, j, s, s, r.orientation);
                    const auto p = ((cell * s + uv[1]) * s + uv[0]) * 3 + c, q = ((ih + j) * atlasWidth + i) * 4 + c;
                    rgba[q] = r.frames[frame].rgb[p];
                    rgba[q + s * 4] = action == int(ReviewAction::RenderBlack)
                                          ? static_cast<unsigned char>(
                                                std::lround(r.merged[p] * std::exp2(ReviewBlackExposure * .5f)))
                                          : r.merged[p];
                }
        texture = upload(atlasWidth, atlasHeight, rgba);
        dirty = false;
    }
    if (!texture) {
        ImGui::TextDisabled("The review preview could not be displayed.");
        if (ImGui::SmallButton("Retry preview"))
            dirty = true;
    }
    ImGui::TextUnformatted("Choose an area. Green shows where the selected rule would apply.");
    if (texture) {
        const auto pos = ImGui::GetCursorScreenPos();
        const float w = std::min(
                        {320.f, ImGui::GetIO().DisplaySize.x * .72f, ImGui::GetIO().DisplaySize.y * .35f * iw / ih}),
                    h = w * ih / iw;
        ImGui::Image(texture, {w, h}, {0, 0}, {float(iw) / atlasWidth, float(ih) / atlasHeight});
        if (ImGui::IsItemClicked()) {
            const auto p = ImGui::GetMousePos();
            const auto uv = Sensor(std::min(iw - 1, unsigned((p.x - pos.x) / w * iw)),
                                   std::min(ih - 1, unsigned((p.y - pos.y) / h * ih)), sw, sh, r.orientation);
            cell = uv[1] / r.overviewScale * r.width + uv[0] / r.overviewScale;
            dirty = true;
            if (r.cells[cell].suggested >= 0)
                action = r.cells[cell].suggested;
        }
        ImGui::TextUnformatted(action == int(ReviewAction::RenderBlack)
                                   ? "Aligned input                 Shadow preview"
                                   : "Aligned input                 Merge preview");
        ImGui::Image(texture, {94, 94}, {0, float(ih) / atlasHeight}, {float(s) / atlasWidth, 1});
        ImGui::SameLine();
        ImGui::Image(texture, {94, 94}, {float(s) / atlasWidth, float(ih) / atlasHeight},
                     {float(2 * s) / atlasWidth, 1});
    }
    if (ImGui::BeginCombo("Input", r.frames[frame].name.c_str())) {
        for (unsigned i = 0; i < r.frames.size(); ++i) {
            ImGui::PushID(int(i));
            if (ImGui::Selectable(r.frames[i].name.c_str(), i == frame)) {
                frame = i;
                dirty = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    const auto& evidence = r.cells[cell];
    if (evidence.confidence < .5f)
        ImGui::TextDisabled("Too little aligned evidence to classify this area.");
    else if (evidence.signature[1] > evidence.signature[2])
        ImGui::TextDisabled("Local detail repeats across the aligned captures.");
    else
        ImGui::TextDisabled("Variation between captures exceeds repeatable detail.");
    if (!r.frames[frame].valid[cell])
        ImGui::TextDisabled("This capture has uncertain correspondence here.");
    static const char* actions[] = {"Reduce color speckles", "Preserve this detail", "Ignore this frame here",
                                    "Render this area black"};
    if (r.cells[cell].suggested >= 0 && r.cells[cell].suggested < 4)
        ImGui::Text("Past example suggests %s", actions[r.cells[cell].suggested]);
    if (ImGui::Combo("Treatment", &action, actions, 4))
        dirty = true;
    if (action == int(ReviewAction::RenderBlack))
        ImGui::TextDisabled("Applies an editable -8 EV shadow mask.");
    if (action != int(ReviewAction::IgnoreFrame)) {
        if (ImGui::Checkbox("Include similar areas in this burst", &similar))
            dirty = true;
        ImGui::Checkbox("Suggest on future sets", &remember);
    }
    ImGui::BeginDisabled(marks.size() >= 64);
    if (ImGui::Button("Apply to burst")) {
        ReviewMark mark{(cell % r.width + .5f) / r.width,
                        (cell / r.width + .5f) / r.height,
                        static_cast<ReviewAction>(action),
                        action == 2 ? r.frames[frame].id : "",
                        action != 2 && similar,
                        action != 2 && remember,
                        r.cells[cell].signature};
        marks.push_back(std::move(mark));
        changed = true;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Close"))
        ImGui::CloseCurrentPopup();
    if (!marks.empty() && ImGui::Button("Remove last instruction")) {
        marks.pop_back();
        changed = true;
    }
    ImGui::EndPopup();
    return changed;
}
} // namespace Stack::BurstEngine
