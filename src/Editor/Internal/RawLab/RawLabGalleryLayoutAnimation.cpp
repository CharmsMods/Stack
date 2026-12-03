#include "RawLabGalleryLayoutAnimation.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

namespace Stack::Editor::RawLabInternal {

void GalleryLayoutAnimation::Reset() {
    m_RemovalPending = m_Removing = false;
    m_Leaving = m_ChangingMode = false;
    m_PreviewOpacity = m_NumberOpacity = m_CaptionOpacity = 1.f;
    m_Workspace.clear();
    m_Layout.clear();
    m_From.clear();
    m_Presented.clear();
    m_Frame = -1;
    m_Progress = 1.0f;
    m_Active = false;
    m_AnchorKey.clear();
    m_AnchorPending = false;
    m_Viewport = {};
}

void GalleryLayoutAnimation::BeginGalleryFrame(const std::string& workspace, bool requestedGrid,
    int frame, double time, std::uint64_t orderRevision, std::uint64_t gridRevision, bool reducedMotion) {
    // Keep the outgoing layout live until its last caption disappears. The
    // preference already reflects the requested mode, even during a reversal.
    constexpr float captionEnd = .065f;
    constexpr float numberEnd = captionEnd + .070f;
    constexpr float previewEnd = numberEnd + .095f;
    constexpr float gridEnd = .095f;
    const bool continuous = !reducedMotion && m_Frame >= 0 && m_Frame == frame - 1 && workspace == m_Workspace;
    const float step = std::clamp(static_cast<float>(time - m_LastModeFrame), 0.f, .04f);
    m_LastModeFrame = time;
    bool grid = requestedGrid;
    if (continuous && requestedGrid != m_Grid) {
        m_ChangingMode = true;
        m_DecorationTime = std::max(0.f, m_DecorationTime - (m_Leaving ? step : 0.f));
        if (m_DecorationTime > 0.f) grid = m_Grid;
    } else if (m_Leaving) {
        // Reversing before the photos moved cancels the destination anchor.
        AnchorApplied();
    }
    BeginFrame(workspace, grid, frame, time, orderRevision ^ (grid ? gridRevision : 0), reducedMotion);
    m_Leaving = requestedGrid != grid;
    const float duration = grid ? gridEnd : previewEnd;
    if (!continuous || !m_ChangingMode) {
        m_DecorationTime = duration;
        m_ChangingMode = false;
        m_PreviewOpacity = m_NumberOpacity = m_CaptionOpacity = 1.f;
        return;
    }
    if (!m_Leaving && !m_Active) {
        m_DecorationTime = std::min(duration, m_DecorationTime + step);
        m_ChangingMode = m_DecorationTime < duration;
    }
    // The same clock runs backwards on departure. Geometry owns the interval
    // at zero, so destination decorations cannot appear over moving photos.
    const auto fade = [&](float start, float end) {
        const float t = std::clamp((m_DecorationTime - start) / (end - start), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    };
    m_CaptionOpacity = fade(0.f, grid ? gridEnd : captionEnd);
    m_NumberOpacity = grid ? m_CaptionOpacity : fade(captionEnd, numberEnd);
    m_PreviewOpacity = grid ? 1.f : fade(numberEnd, previewEnd);
}

void GalleryLayoutAnimation::BeginFrame(
    const std::string& workspace, bool grid, int frame, double time,
    std::uint64_t orderRevision, bool reducedMotion) {
    if (workspace != m_Workspace || m_Frame != frame - 1) {
        Reset();
        m_Workspace = workspace;
        m_Grid = grid;
        m_OrderRevision = orderRevision;
    }
    if (reducedMotion) {
        m_RemovalPending = m_Removing = false;
        m_Active = false;
        m_Progress = 1.0f;
        m_From.clear();
        m_Presented.clear();
    } else if (grid != m_Grid || orderRevision != m_OrderRevision) {
        // A reversal starts from the geometry currently on screen.
        m_From = m_Active ? Sample() : m_Layout;
        m_Removing = m_RemovalPending;
        m_RemovalPending = false;
        m_StartedAt = time;
        m_Duration = grid != m_Grid ? 0.26 : 0.22;
        m_Progress = 0.0f;
        m_Active = std::any_of(m_From.begin(), m_From.end(), [](const auto& entry) {
            return entry.second.rendered && entry.second.image.Overlaps(entry.second.clip) &&
                entry.second.clip.GetWidth() > 0 && entry.second.clip.GetHeight() > 0;
        });
        m_Layout.clear();
        if (!m_Active) m_From.clear();
    } else if (m_Active) {
        const float elapsed = std::clamp(static_cast<float>((time - m_StartedAt) / m_Duration), 0.0f, 1.0f);
        const float remaining = 1.0f - elapsed;
        m_Progress = 1.0f - remaining * remaining * remaining;
        if (elapsed >= 1.0f) {
            m_Active = false;
            m_From.clear();
            m_Presented.clear();
        }
    }
    m_Grid = grid;
    m_OrderRevision = orderRevision;
    m_Frame = frame;
    m_NextOrder = 0;
}

void GalleryLayoutAnimation::EndFrame() {
    for (auto entry = m_Layout.begin(); entry != m_Layout.end();) {
        if (entry->second.frame != m_Frame) entry = m_Layout.erase(entry);
        else ++entry;
    }
}

bool GalleryLayoutAnimation::Observe(
    const std::string& key, const ImRect& image, const ImRect& clip, float opacity) {
    ImRect exposed = clip;
    const auto slot = m_Layout.find(key);
    if (slot != m_Layout.end() && slot->second.frame == m_Frame) exposed.ClipWith(slot->second.clip);
    m_Layout.insert_or_assign(key, Pose{image, exposed, opacity, true, ++m_NextOrder, m_Frame});
    // A destination-only thumbnail joins the flight once. Ordinary discovery
    // and reordering still show new arrivals directly in their real slots.
    if (m_Active && m_ChangingMode && !m_Leaving && image.Overlaps(exposed) &&
        m_From.find(key) == m_From.end()) {
        m_From.emplace(key, OffscreenEndpoint(m_Layout.at(key), m_Grid));
    }
    return m_Active && m_From.find(key) != m_From.end();
}

void GalleryLayoutAnimation::ObserveSlot(
    const std::string& key, const ImRect& image, const ImRect& clip) {
    m_Layout.insert_or_assign(key, Pose{image, clip, 1.0f, false, ++m_NextOrder, m_Frame});
}

void GalleryLayoutAnimation::PrepareSwitch(const std::string& preferredKey) {
    const Layout displayed = m_Active ? Sample() : Layout{};
    const auto& layout = m_Active ? displayed : m_Layout;
    const Pose* anchor = nullptr;
    float nearest = std::numeric_limits<float>::max();
    for (const auto& [key, pose] : layout) {
        if (!pose.image.Overlaps(pose.clip) ||
            pose.clip.GetWidth() <= 0 || pose.clip.GetHeight() <= 0) continue;
        const ImVec2 center = pose.image.GetCenter();
        const ImVec2 viewportCenter = m_Viewport.GetCenter();
        const float distance = (center.x - viewportCenter.x) * (center.x - viewportCenter.x) +
            (center.y - viewportCenter.y) * (center.y - viewportCenter.y);
        if (key == preferredKey || distance < nearest) {
            anchor = &pose;
            m_AnchorKey = key;
            nearest = distance;
            if (key == preferredKey) break;
        }
    }
    m_AnchorPending = anchor != nullptr;
    if (anchor) {
        const ImVec2 center = anchor->image.GetCenter();
        m_AnchorFraction = ImVec2(
            std::clamp((center.x - m_Viewport.Min.x) / std::max(1.0f, m_Viewport.GetWidth()), .1f, .9f),
            std::clamp((center.y - m_Viewport.Min.y) / std::max(1.0f, m_Viewport.GetHeight()), .1f, .9f));
    }
}

GalleryLayoutAnimation::Pose GalleryLayoutAnimation::Interpolate(
    const Pose& from, const Pose& to, float amount) {
    return {ImRect(ImLerp(from.image.Min, to.image.Min, amount),
                   ImLerp(from.image.Max, to.image.Max, amount)),
            ImRect(ImLerp(from.clip.Min, to.clip.Min, amount),
                   ImLerp(from.clip.Max, to.clip.Max, amount)),
            ImLerp(from.opacity, to.opacity, amount), from.rendered || to.rendered, to.order, to.frame};
}

GalleryLayoutAnimation::Pose GalleryLayoutAnimation::OffscreenEndpoint(const Pose& pose, bool grid) const {
    Pose endpoint = pose;
    if (m_Removing) {
        const auto center=pose.image.GetCenter();
        const ImVec2 half(pose.image.GetWidth()*.43f,pose.image.GetHeight()*.43f);
        endpoint.image=ImRect(ImVec2(center.x-half.x,center.y-half.y+8.f),ImVec2(center.x+half.x,center.y+half.y+8.f));
        endpoint.opacity=0.f;
        return endpoint;
    }
    const ImVec2 shift = grid
        ? ImVec2(0.0f, pose.clip.Max.y - pose.image.Min.y + pose.image.GetHeight())
        : ImVec2(pose.clip.Max.x - pose.image.Min.x + pose.image.GetWidth(), 0.0f);
    endpoint.image.Translate(shift);
    endpoint.opacity = 0.0f;
    return endpoint;
}

GalleryLayoutAnimation::Pose GalleryLayoutAnimation::SamplePose(
    const std::string& key, const Pose& destination) const {
    const auto from = m_From.find(key);
    if (from == m_From.end()) return destination;
    Pose pose = Interpolate(from->second, destination, m_Progress);
    // The viewport clips motion, not the destination stack's exposed strip.
    // Interpolating those strips cuts a moving photo into a stationary slot.
    pose.clip = from->second.clip;
    pose.clip.Add(destination.clip);
    if (m_Viewport.GetWidth() > 0 && m_Viewport.GetHeight() > 0) pose.clip.Add(m_Viewport);
    if (destination.clip.GetWidth() <= 0 || destination.clip.GetHeight() <= 0) {
        // Let the complete photo arrive behind its cover before retiring it.
        pose.opacity *= std::clamp((1.0f - m_Progress) / .15f, 0.0f, 1.0f);
    }
    return pose;
}

GalleryLayoutAnimation::Layout GalleryLayoutAnimation::Sample() const {
    Layout result;
    result.reserve(m_From.size() + m_Layout.size());
    for (const auto& [key, destination] : m_Layout) {
        result.emplace(key, SamplePose(key, destination));
    }
    for (const auto& [key, origin] : m_From) {
        if (m_Layout.find(key) == m_Layout.end())
            result.emplace(key, Interpolate(origin, OffscreenEndpoint(origin, m_Grid), m_Progress));
    }
    return result;
}

void GalleryLayoutAnimation::Draw(ImDrawList* draw, const ImRect& bounds,
    const std::function<Texture(const std::string&)>& texture) {
    if (!m_Active) return;
    // Keep owned key storage while the same photos animate. Clearing first
    // destroys every long path string and reallocates it on the next frame.
    std::size_t presentedCount = 0;
    const auto present = [&](const std::string& key, Pose pose) {
        if (presentedCount == m_Presented.size()) m_Presented.emplace_back(key, pose);
        else {
            auto& entry = m_Presented[presentedCount];
            entry.first = key;
            entry.second = pose;
        }
        ++presentedCount;
    };
    for (const auto& [key, destination] : m_Layout) {
        // New images are drawn by their normal tile; the overlay owns only
        // identities that existed before this layout change.
        if (m_From.find(key) != m_From.end() && Participates(key))
            present(key, SamplePose(key, destination));
    }
    for (const auto& [key, origin] : m_From) {
        if (m_Layout.find(key) == m_Layout.end() && Participates(key))
            present(key, Interpolate(origin, OffscreenEndpoint(origin, m_Grid), m_Progress));
    }
    m_Presented.resize(presentedCount);
    std::sort(m_Presented.begin(), m_Presented.end(), [](const auto& a, const auto& b) {
        return a.second.order < b.second.order;
    });
    for (auto& [key, pose] : m_Presented) {
        pose.rendered = false;
        if (pose.opacity <= .001f) continue;
        ImRect clip = pose.clip;
        clip.ClipWith(bounds);
        if (clip.GetWidth() <= 0 || clip.GetHeight() <= 0 || !pose.image.Overlaps(clip)) continue;
        const Texture image = texture(key);
        if (!image.handle || image.width <= 0 || image.height <= 0) {
            pose.rendered = false;
            continue;
        }
        pose.clip = clip;
        pose.rendered = true;
        const float scale = std::min(pose.image.GetWidth() / image.width, pose.image.GetHeight() / image.height);
        const ImVec2 center = pose.image.GetCenter();
        const ImVec2 half(image.width * scale * .5f, image.height * scale * .5f);
        draw->PushClipRect(clip.Min, clip.Max, true);
        draw->AddImage(static_cast<ImTextureID>(static_cast<intptr_t>(image.handle)),
            ImVec2(center.x - half.x, center.y - half.y), ImVec2(center.x + half.x, center.y + half.y),
            ImVec2(0, 1), ImVec2(1, 0),
            ImGui::GetColorU32(ImVec4(1, 1, 1, pose.opacity)));
        draw->PopClipRect();
    }
}

bool GalleryLayoutAnimation::DisplayRect(
    const std::string& key, const ImRect& target, ImRect& displayed) const {
    if (!m_Active || m_From.find(key) == m_From.end()) return false;
    const auto destination = m_Layout.find(key);
    if (destination == m_Layout.end()) return false;
    const auto& image = destination->second.image;
    if (image.GetWidth() <= 0 || image.GetHeight() <= 0) return false;
    const auto pose = SamplePose(key, destination->second);
    const ImVec2 scale(pose.image.GetWidth() / image.GetWidth(), pose.image.GetHeight() / image.GetHeight());
    const auto map = [&](const ImVec2& point) {
        return ImVec2(pose.image.Min.x + (point.x - image.Min.x) * scale.x,
            pose.image.Min.y + (point.y - image.Min.y) * scale.y);
    };
    displayed = ImRect(map(target.Min), map(target.Max));
    return true;
}

std::string GalleryLayoutAnimation::ImageAt(const ImVec2& point) const {
    if (!m_Active) return {};
    for (auto presented = m_Presented.rbegin(); presented != m_Presented.rend(); ++presented) {
        if (!presented->second.rendered) continue;
        const auto destination = m_Layout.find(presented->first);
        const auto origin = m_From.find(presented->first);
        if (origin == m_From.end()) continue;
        // Texture readiness and draw order come from the last presentation,
        // but picking must use the same current pose as the tile's hit rectangle.
        // Otherwise a fast move can disable the tile under the pointer for a frame.
        const auto pose = destination != m_Layout.end()
            ? SamplePose(presented->first, destination->second)
            : Interpolate(origin->second, OffscreenEndpoint(origin->second, m_Grid), m_Progress);
        if (pose.opacity > .01f && pose.clip.Contains(point) && pose.image.Contains(point) &&
            (m_Viewport.GetWidth() <= 0 || m_Viewport.GetHeight() <= 0 || m_Viewport.Contains(point)))
            return presented->first;
    }
    return {};
}

bool GalleryLayoutAnimation::Protects(const std::string& key) const {
    return m_Active && Participates(key);
}

bool GalleryLayoutAnimation::Participates(const std::string& key) const {
    const auto visible = [](const Layout& layout, const std::string& candidate) {
        const auto pose = layout.find(candidate);
        return pose != layout.end() && pose->second.clip.GetWidth() > 0 &&
            pose->second.clip.GetHeight() > 0 && pose->second.image.Overlaps(pose->second.clip);
    };
    return visible(m_From, key) || visible(m_Layout, key);
}

}

namespace Stack::Editor::RawLabInternal {
bool GalleryLayoutAnimation::PresentedBounds(const std::string& key,ImRect& bounds) const {
    const auto found=m_Layout.find(key);
    if(found==m_Layout.end() || !found->second.rendered)return false;
    const auto pose=m_Active ? SamplePose(key,found->second) : found->second;
    if(!pose.image.Overlaps(pose.clip))return false;
    bounds=pose.image;return true;
}
}
