#include "App/UiPerformanceProbe.h"
#include "Editor/EditorModule.h"
#include "RawLabGalleryDetails.h"
#include "RawLabFilmstripPayload.h"
#include "RawLabUiSupport.h"
#include "App/AppHeaderStyle.h"
#include "App/WorkspaceInputScope.h"
#include "Library/LibraryControls.h"
#include "Editor/UI/WindowDrawOpacity.h"
#include "Utils/HoverTextScope.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

#include <imgui.h>
#include <imgui_internal.h>

namespace {
// Only the first reveal needs a mesh. Interpolated vertex alpha keeps the
// existing image texture and UVs, including when the detailed preview arrives.
void DrawRevealingPreview(ImDrawList& draw, ImTextureID texture, ImVec2 low, ImVec2 high,
                          float alpha, float progress) {
    constexpr int cells = 24;
    constexpr int stride = cells + 1;
    const float width = high.x - low.x, height = high.y - low.y;
    const float radius = std::max(1.f, .5f * std::hypot(width, height));
    const float feather = .62f;
    const float front = progress * (1.f + feather);
    draw.PushTextureID(texture);
    draw.PrimReserve(cells * cells * 6, stride * stride);
    const unsigned first = draw._VtxCurrentIdx;
    for (int y = 0; y <= cells; ++y) {
        const float v = float(y) / cells;
        const float dy = (v - .5f) * height;
        for (int x = 0; x <= cells; ++x) {
            const float u = float(x) / cells;
            const float dx = (u - .5f) * width;
            const float distance = std::sqrt(dx * dx + dy * dy) / radius;
            const float t = std::clamp((front - distance) / feather, 0.f, 1.f);
            const float opacity = alpha * t * t * (3.f - 2.f * t);
            draw.PrimWriteVtx({low.x + width * u, low.y + height * v}, {u, 1.f - v},
                              ImGui::GetColorU32(ImVec4(1, 1, 1, opacity)));
            if (x == cells || y == cells) continue;
            const unsigned i = first + y * stride + x;
            draw.PrimWriteIdx(ImDrawIdx(i));
            draw.PrimWriteIdx(ImDrawIdx(i + 1));
            draw.PrimWriteIdx(ImDrawIdx(i + stride + 1));
            draw.PrimWriteIdx(ImDrawIdx(i));
            draw.PrimWriteIdx(ImDrawIdx(i + stride + 1));
            draw.PrimWriteIdx(ImDrawIdx(i + stride));
        }
    }
    draw.PopTextureID();
}
}

void EditorModule::RenderRawWorkspaceLabGalleryWorkspace(const ImVec2& size) {
    ImGuiExtras::HoverTextScope noHoverText;
    if (!m_GalleryDenoiseAwaitingModel.empty()) RenderPendingGalleryDenoise();
    const bool transitioning=m_PermanentGalleryWorkspace && m_GalleryNavigationMotion &&
        m_GalleryNavigationMotion->FoldersMoving();
    const bool folders=m_PermanentGalleryWorkspace && IsRawWorkspaceFolderBrowserOpen();
    const ImVec2 origin=ImGui::GetCursorScreenPos();
    if(!folders || transitioning) {
        Stack::Workspace::InputScope suppress(transitioning,false);
        ImGui::BeginChild("GalleryNavigationContent",size,ImGuiChildFlags_None,
            ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
        RenderRawWorkspaceGalleryContentSurface(size);
        if(transitioning)Stack::Editor::ApplyWindowDrawOpacity(ImGui::GetCurrentWindow(),
            1.f-m_GalleryNavigationMotion->FolderAmount());
        ImGui::EndChild();
    }
    if(folders || transitioning) {
        ImGui::SetNextWindowPos(origin);ImGui::SetNextWindowSize(size);
        ImGui::SetNextWindowViewport(ImGui::GetWindowViewport()->ID);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0.f);
        ImGui::Begin("GallerySourceFolderSurface",nullptr,ImGuiWindowFlags_NoDecoration|
            ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBackground|
            ImGuiWindowFlags_NoFocusOnAppearing|(transitioning?ImGuiWindowFlags_NoInputs:0));
        Stack::Workspace::InputScope suppress(transitioning,false);
        if(m_GalleryNavigationMotion)ImGui::PushStyleVar(ImGuiStyleVar_Alpha,
            ImGui::GetStyle().Alpha*m_GalleryNavigationMotion->FolderAmount());
        RenderRawGallerySourceFolders(size);
        if(m_GalleryNavigationMotion)ImGui::PopStyleVar();
        ImGui::End();ImGui::PopStyleVar(2);
    }
    if (Stack::UiPerformance::Probe::Active()) {
        namespace P=Stack::UiPerformance::Probe;
        P::Drawn(P::Visual::GalleryMode,P::Key(m_RawWorkspaceGalleryLayoutAnimation.ShowingGrid()?1.f:2.f,
            m_GalleryNavigationMotion ? m_GalleryNavigationMotion->FolderAmount() : (folders?1.f:0.f)));
        P::Motion(P::Visual::GalleryMode,transitioning || m_RawWorkspaceGalleryLayoutAnimation.Animating());
    }
}

void EditorModule::RenderRawWorkspaceGalleryContentSurface(const ImVec2& size) {
    m_RawGalleryPresentationFrame=ImGui::GetFrameCount();
    const bool grid = m_RawWorkspaceGalleryLayoutAnimation.ShowingGrid();
    auto& wheelMember = m_RawWorkspaceGalleryPreview.wheelMember;
    if (wheelMember) {
        const bool stillSelected = m_RawWorkspaceLabFilmstripHoverProjectPath.empty()
            ? m_RawWorkspace.selectedSourceKeys.size() == 1 &&
              m_RawWorkspace.selectedSourceKeys.front() == m_RawWorkspaceLabFilmstripHoverSourceKey
            : m_RawWorkspaceLabSelectedProjectPaths.size() == 1 &&
              m_RawWorkspaceLabSelectedProjectPaths.front() == m_RawWorkspaceLabFilmstripHoverProjectPath;
        if (grid || !stillSelected) wheelMember = 0;
    }
    const bool previewHoverArmed = m_RawWorkspaceGalleryPreviewHovered;
    m_RawWorkspaceGalleryPreviewHovered = false;
    const float unit = ImGui::GetFontSize() / 13.0f;
    const bool showProperties = m_RawWorkspaceLabUi.galleryPropertiesOpen;
    const float target = showProperties ? 1.f : 0.f;
    if (m_RawGalleryPropertiesAmount < 0.f)
        m_RawGalleryPropertiesAmount = target;
    m_RawGalleryPropertiesMotion.Update(m_RawGalleryPropertiesAmount,target,.24f,
        ImGui::GetTime(),ImGui::GetFrameCount(),Stack::LibraryUi::ReducedMotion());
    const float propertiesAmount = m_RawGalleryPropertiesAmount;
    const float fullDetailsWidth = std::min(320.0f * ImGui::GetFontSize() / 16.f,
        std::max(1.0f, size.x * 0.34f));
    const float detailsWidth = fullDetailsWidth * propertiesAmount;
    if(Stack::UiPerformance::Probe::Active()) {
        namespace P=Stack::UiPerformance::Probe;
        P::Drawn(P::Visual::Controls,P::Key(detailsWidth));
        P::Motion(P::Visual::Controls,propertiesAmount!=target);
    }
    // Return the inspector lane and its gutter to the grid as the panel closes.
    const float gridGutter = grid ? std::clamp(size.x * .025f, 12.f * unit, 36.f * unit) : 0.f;
    const float imageWidth = std::max(1.0f, size.x - (detailsWidth + gridGutter * propertiesAmount));

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    // This is one docked workspace surface. Inner layout children must not
    // inherit rounded, separately shaded window chrome from the app theme.
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, GetWorkspaceBaseColor());
    ImGui::BeginChild("RawGalleryWorkspace", size, false,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    if (grid) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * unit, 12.0f * unit));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(16.0f, 16.0f));
        auto* host = ImGui::GetCurrentWindow();
        auto& scrollState = host->StateStorage;
        const auto timeKey = ImGui::GetID("GridScrollTime");
        const float now = static_cast<float>(ImGui::GetTime());
        const float age = now-scrollState.GetFloat(timeKey,-100.f);
        const float opacity = std::clamp((2.f-age)/.18f,0.f,1.f) * m_RawWorkspaceGalleryLayoutAnimation.CaptionOpacity();
        ImGui::PushStyleColor(ImGuiCol_ScrollbarBg,{0,0,0,0});
        for (auto color : {ImGuiCol_ScrollbarGrab,ImGuiCol_ScrollbarGrabHovered,ImGuiCol_ScrollbarGrabActive}) {
            auto ink = ImGui::GetStyleColorVec4(color); ink.w*=opacity; ImGui::PushStyleColor(color,ink);
        }
        auto& position = m_RawWorkspaceGalleryGridStacks.gridPosition;
        const bool restoreScroll = m_PermanentGalleryWorkspace &&
            position.NeedsRestore(m_RawGalleryPresentationFrame);
        if (restoreScroll) ImGui::SetNextWindowScroll({-1.f, position.offset});
        const bool gridVisible = ImGui::BeginChild("Grid", ImVec2(imageWidth, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding,
            ImGuiWindowFlags_NoScrollWithMouse);
        if (restoreScroll) {
            m_RawWorkspaceLabGalleryScrollTargetY = m_RawWorkspaceLabGalleryScrollCurrentY = ImGui::GetScrollY();
        }
        RenderRawWorkspaceLabGalleryContent(false);
        // Gaps retain the last hover; leaving the grid restores selection.
        if (!m_RawWorkspaceGalleryLayoutAnimation.LeavingLayout() && !ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) {
            m_RawWorkspaceLabFilmstripHoverSourceKey.clear();
            m_RawWorkspaceLabFilmstripHoverProjectPath.clear();
            m_RawWorkspaceLabFilmstripHoverSuppressed = false;
        } else m_RawWorkspaceLabFilmstripHoverFrame = ImGui::GetFrameCount();
        const auto* body = ImGui::GetCurrentWindow();
        if (gridVisible) {
            if ((position.HasPosition() && position.offset != body->Scroll.y) ||
                (ImGui::GetIO().MouseWheel != 0.f && ImGui::IsWindowHovered())) {
                scrollState.SetFloat(timeKey, now);
            }
            position.Remember(m_RawGalleryPresentationFrame, body->Scroll.y);
        }
        ImGui::EndChild();
        ImGui::PopStyleColor(4);
        ImGui::PopStyleVar(2);
    }

    // Grid thumbnails already own their cache requests. With properties fully
    // closed there is no preview consumer to resolve, upload or format for.
    if (grid && propertiesAmount == 0.f) {
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
        return;
    }

    // Resolve after the grid handles input, since its actions may change selection.
    auto& preview = m_RawWorkspaceGalleryPreview;
    const std::string workspaceKey = m_RawWorkspace.workspaceRoot.lexically_normal().generic_string();
    if (preview.workspaceKey != workspaceKey) {
        preview = {};
        preview.workspaceKey = workspaceKey;
    }
    // Hover drives browsing even while another image is selected. Edit actions
    // capture their selection separately and never use this preview identity.
    const auto* requestedSource = m_RawWorkspaceLabFilmstripHoverSourceKey.empty() ? nullptr :
        FindRawWorkspaceSourceByKey(m_RawWorkspaceLabFilmstripHoverSourceKey);
    std::filesystem::path requestedProject = m_RawWorkspaceLabFilmstripHoverProjectPath;
    if (!requestedSource && requestedProject.empty()) {
        requestedProject = m_RawWorkspaceLabFocusedProjectPath;
        // A mixed selection may retain an unrelated original. Resolve a
        // focused project's own reference below instead of borrowing that image.
        requestedSource = !requestedProject.empty() || m_RawWorkspace.selectedSourceKey.empty() ? nullptr :
            FindRawWorkspaceSourceByKey(m_RawWorkspace.selectedSourceKey);
    }
    if (!requestedSource && !requestedProject.empty()) {
        const auto& projects = GetRawWorkspaceGalleryPresentation().projects;
        const auto project = std::find_if(projects.begin(), projects.end(), [&](const auto& item) {
            return item.projectPath == requestedProject;
        });
        if (project != projects.end()) {
            requestedSource = FindRawWorkspaceSourceByKey(project->referenceSourceKey);
            if (!requestedSource && project->projectIndex < m_RawWorkspace.sourceSetProjects.size()) {
                const auto& card = m_RawWorkspace.sourceSetProjects[project->projectIndex];
                requestedSource = card.thumbnailOriginal ? card.thumbnailOriginal.get() :
                    card.linkedOriginal ? card.linkedOriginal.get() : card.masterSource.get();
            }
        }
    }
    if (!requestedSource && requestedProject.empty() && !m_Project->rawSourceKey.empty())
        requestedSource = FindRawWorkspaceSourceByKey(m_Project->rawSourceKey);

    struct Thumbnail {
        unsigned int texture = 0;
        std::shared_ptr<const Raw::RawMetadata> metadata;
        int width = 0;
        int height = 0;
        bool available = false;
        bool edited = false;
        bool ready() const { return texture != 0 && width > 0 && height > 0; }
    };
    const auto resolve = [&](const Stack::RawWorkspace::SourceRecord* source,
                             const std::filesystem::path& projectPath) {
        Thumbnail result;
        if (projectPath.empty()) {
            if (!source) return result;
            result.available = true;
            result.texture = GetRawWorkspaceThumbnailTexture(*source, &result.width, &result.height, true);
            result.metadata = GetRawWorkspaceThumbnailMetadata(source->relativePathKey);
            return result;
        }
        Stack::RawWorkspace::SourceRecord thumbnailSource;
        result.available = source != nullptr;
        bool projectFound = false;
        if (!projectPath.empty()) {
            const auto& gallery = GetRawWorkspaceGalleryPresentation();
            const auto normalizedProjectPath = projectPath.lexically_normal();
            const auto project = std::find_if(gallery.projects.begin(), gallery.projects.end(),
                [&](const auto& candidate) {
                    return !candidate.projectPath.empty() &&
                        candidate.projectPath.lexically_normal() == normalizedProjectPath;
                });
            if (project != gallery.projects.end()) {
                projectFound = true;
                if (!source && project->projectIndex < m_RawWorkspace.sourceSetProjects.size()) {
                    const auto& card = m_RawWorkspace.sourceSetProjects[project->projectIndex];
                    source = card.thumbnailOriginal ? card.thumbnailOriginal.get() :
                        card.linkedOriginal ? card.linkedOriginal.get() : card.masterSource.get();
                }
                result.available = source || !project->coverThumbnailCachePath.empty() ||
                    (m_GalleryComparisonEnabled && UsesGalleryPresetPreviews());
                result.edited = !project->coverThumbnailCachePath.empty() ||
                    (m_GalleryComparisonEnabled && UsesGalleryPresetPreviews());
                thumbnailSource.relativePathKey = project->projectCoverKey;
                thumbnailSource.thumbnail.absolutePath = project->coverThumbnailCachePath;
                thumbnailSource.thumbnail.status = Stack::RawWorkspace::ThumbnailStatus::Ready;
            }
        }
        if (!result.available) return result;
        result.texture = GetRawWorkspaceThumbnailTexture(result.edited ? thumbnailSource : *source, &result.width, &result.height, true);
        if (source) {
            const auto original = GetRawWorkspaceThumbnailTexture(*source,nullptr,nullptr,true);
            if (original && original == result.texture) result.edited = false;
            result.metadata = GetRawWorkspaceThumbnailMetadata(source->relativePathKey);
        } else if (projectFound) {
            const auto cover = m_RawWorkspaceThumbnailTextures.find(thumbnailSource.relativePathKey);
            if (cover != m_RawWorkspaceThumbnailTextures.end() && cover->second.transparentCover &&
                !(m_GalleryComparisonEnabled && UsesGalleryPresetPreviews())) result.available = false;
        }
        return result;
    };
    const Thumbnail requested = resolve(requestedSource, requestedProject);
    const std::string requestedSourceKey = requestedSource ? requestedSource->relativePathKey : std::string{};
    // Retain the old image only while a resolvable thumbnail loads. A missing
    // original with no saved cover is not a pending image from the old project.
    if (!requested.available && (!preview.sourceKey.empty() || !preview.projectPath.empty())) {
        preview = {};
        preview.workspaceKey = workspaceKey;
    }
    const auto* displayedSource = preview.sourceKey.empty() ? nullptr : FindRawWorkspaceSourceByKey(preview.sourceKey);
    if (!displayedSource && preview.projectPath == requestedProject) displayedSource = requestedSource;
    if (!displayedSource && preview.projectPath.empty()) {
        preview.sourceKey.clear();
        preview.previousSourceKey.clear();
        preview.blend = 1.0f;
    }
    const Thumbnail displayed = displayedSource == requestedSource && preview.projectPath == requestedProject
        ? requested : resolve(displayedSource, preview.projectPath);
    // Keep the previous image and its properties while an uncached thumbnail loads.
    if (requested.ready() && (preview.sourceKey != requestedSourceKey ||
            preview.projectPath != requestedProject)) {
        const double now = ImGui::GetTime();
        const bool rapidSwitch = preview.blend < 1.0f ||
            (preview.lastChangedAt >= 0.0 && now - preview.lastChangedAt < .16);
        const bool sameAspect = displayed.ready() && std::abs(
            static_cast<float>(requested.width) / requested.height -
            static_cast<float>(displayed.width) / displayed.height) < .001f;
        // Rapid sweeps switch at full opacity. Restarting an unfinished fade
        // from an older image makes the preview jump backwards and pulse.
        // Different aspect ratios also switch directly, keeping letterbox
        // changes out of the dissolve.
        if (!rapidSwitch && sameAspect) {
            preview.previousSourceKey = preview.sourceKey;
            preview.previousProjectPath = preview.projectPath;
            preview.blend = 0.0f;
        } else {
            preview.previousSourceKey.clear();
            preview.previousProjectPath.clear();
            preview.blend = 1.0f;
        }
        preview.sourceKey = requestedSourceKey;
        preview.projectPath = requestedProject;
        preview.lastChangedAt = now;
        displayedSource = requestedSource;
    }
    if (preview.blend < 1.0f) {
        preview.blend = std::min(1.0f, preview.blend +
            std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.05f) / 0.12f);
        if (preview.blend >= 1.0f) {
            preview.previousSourceKey.clear();
            preview.previousProjectPath.clear();
        }
    }
    const Thumbnail current = displayedSource == requestedSource && preview.projectPath == requestedProject
        ? requested : displayed;
    const Thumbnail previous = preview.previousSourceKey.empty() && preview.previousProjectPath.empty() ? Thumbnail{} :
        resolve(FindRawWorkspaceSourceByKey(preview.previousSourceKey), preview.previousProjectPath);
    if (!grid && m_RawWorkspaceGalleryLayoutAnimation.PreviewOpacity() > 0.f && current.ready() && preview.reveal < 1.f) {
        preview.revealFrame = ImGui::GetFrameCount();
        preview.reveal = Stack::LibraryUi::ReducedMotion() ? 1.f :
            std::min(1.f, preview.reveal + std::clamp(ImGui::GetIO().DeltaTime, 0.f, .025f) / .34f);
    }
    const auto drawPreview = [&](const ImVec2& available) {
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 extent(origin.x + available.x, origin.y + available.y);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec4 background = GetWorkspaceBaseColor();
        draw->AddRectFilled(origin, extent, ImGui::GetColorU32(background));
        const auto imageBounds = [&](const Thumbnail& thumbnail) {
            const ImVec2 imageSize = Stack::Editor::RawLabInternal::FitLabImage(
                static_cast<float>(thumbnail.width), static_cast<float>(thumbnail.height),
                ImVec2(std::max(1.0f, available.x - 32.0f * unit),
                       std::max(1.0f, available.y - 24.0f * unit)));
            const ImVec2 minimum(origin.x + (available.x - imageSize.x) * 0.5f,
                origin.y + (available.y - imageSize.y) * 0.5f);
            return std::make_pair(minimum, ImVec2(minimum.x + imageSize.x, minimum.y + imageSize.y));
        };
        const auto drawImage = [&](const Thumbnail& thumbnail, float alpha) {
            if (!thumbnail.ready() || alpha <= 0.0f) return;
            const auto [minimum, maximum] = imageBounds(thumbnail);
            const auto texture = static_cast<ImTextureID>(static_cast<intptr_t>(thumbnail.texture));
            if (!grid && preview.reveal < 1.f)
                DrawRevealingPreview(*draw, texture, minimum, maximum, alpha, preview.reveal);
            else
                draw->AddImage(texture, minimum, maximum, {0, 1}, {1, 0},
                    ImGui::GetColorU32(ImVec4(1, 1, 1, alpha)));
            if (!grid && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(minimum, maximum)) {
                m_RawWorkspaceGalleryPreviewHovered = previewHoverArmed || ImGui::GetIO().MouseDelta.y < -0.5f;
            }
        };
        // Dissolve the new image over an opaque old image to avoid a dark dip.
        drawImage(previous, 1.0f);
        Thumbnail full = current;
        if (full.ready() && requestedSource && displayedSource == requestedSource &&
            requestedProject.empty() && preview.projectPath.empty()) {
            const ImVec2 area(std::max(1.f, available.x - 32.f * unit), std::max(1.f, available.y - 24.f * unit));
            if (auto detail = GetGalleryOriginalDetail(*requestedSource, area, full.width, full.height))
                full.texture = detail;
        }
        drawImage(full, previous.ready() ? preview.blend : 1.0f);
        if(full.ready() && ImGui::IsWindowHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            const auto bounds=imageBounds(full);
            if(ImGui::IsMouseHoveringRect(bounds.first,bounds.second)) {
                // Open the displayed identity, even while another hover target loads.
                if(!preview.projectPath.empty())RequestOpenRawWorkspaceProjectFromGallery(preview.projectPath);
                else if(!preview.sourceKey.empty())SelectRawWorkspaceSourceForGallery(preview.sourceKey,false,false,true);
                return;
            }
        }
        if (grid) {
            ImGui::Dummy(available);
            return;
        }
        ImGui::InvisibleButton("PreviewBrowse", available);
        const bool hovered = ImGui::IsItemHovered();
        if (m_PermanentGalleryWorkspace) {
            auto& drag = m_RawWorkspaceLabFilmstripDragState;
            auto& transfer = m_RawWorkspaceGalleryGridStacks.transfer;
            if (ImGui::IsItemClicked()) {
                drag = {};
                if (full.ready() && preview.projectPath.empty() && !preview.sourceKey.empty()) {
                    const auto [minimum, maximum] = imageBounds(full);
                    const ImRect photo(minimum, maximum);
                    if (photo.Contains(ImGui::GetIO().MousePos)) {
                        // A waiting thumbnail can finish between mouse-down and the drag threshold.
                        drag.sourceKey = preview.sourceKey;
                        drag.originMinimum = minimum;
                        drag.tileSize = photo.GetSize();
                    }
                }
            }
            if (!drag.sourceKey.empty() && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                if (!transfer.active) {
                    const ImRect photo(drag.originMinimum, {drag.originMinimum.x + drag.tileSize.x, drag.originMinimum.y + drag.tileSize.y});
                    BeginGalleryThrow(drag.sourceKey, nullptr, false, photo);
                    if (transfer.active) {
                        drag.sourceStackMembers = transfer.keys;
                        drag.collapsedStackSource = transfer.keys.size() > 1;
                        drag.phase = RawGalleryFilmstripDragPhase::Dragging;
                        drag.phaseStartedAt = ImGui::GetTime();
                        const float width = 90.f * unit;
                        drag.imageHeight = width * photo.GetHeight() / std::max(1.f, photo.GetWidth());
                        drag.tileSize = {width, drag.imageHeight};
                        drag.originMinimum = {photo.GetCenter().x - width * .5f, photo.GetCenter().y - drag.imageHeight * .5f};
                    }
                }
                if (transfer.active) {
                    drag.proxyMinimum = ImGui::GetIO().MousePos;
                    ImGui::SetDragDropPayload(Stack::Editor::RawLabInternal::kRawLabFilmstripSourcePayload,
                        drag.sourceKey.c_str(), drag.sourceKey.size() + 1, ImGuiCond_Once);
                }
                ImGui::EndDragDropSource();
            }
        }
        auto* storage = ImGui::GetStateStorage();
        const ImGuiID wheelKey = ImGui::GetID("PreviewBrowseWheel");
        // Keep the index while the pointer travels to Grid so it fades with
        // the corner numbers. Direct thumbnail browsing takes ownership again.
        if (!hovered) storage->SetFloat(wheelKey, 0.f);
        if (hovered && ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY) &&
            !ImGui::IsAnyItemActive() && ImGui::GetIO().MouseWheel != 0.f) {
            const float accumulated = storage->GetFloat(wheelKey) + ImGui::GetIO().MouseWheel;
            const int steps = static_cast<int>(std::clamp(accumulated, -100.f, 100.f));
            storage->SetFloat(wheelKey, accumulated - steps);
            if (steps == 0) return;
            if (m_PermanentGalleryWorkspace && m_GalleryNavigationMotion)
                m_GalleryNavigationMotion->BrowseDuringOpen();
            // Resolve browsing order only on wheel input, using the same cached
            // filtered stacks as the filmstrip, including their member images.
            const bool projectsOnly = m_RawWorkspaceLabUi.galleryNavigationMode ==
                RawGalleryNavigationMode::ProjectRoot && m_RawWorkspaceGalleryContentMode !=
                Stack::RawWorkspace::GalleryContentMode::Gallery;
            const auto& sourceKey = requestedSource ? requestedSource->relativePathKey : preview.sourceKey;
            struct Target { std::string source; std::filesystem::path project; } chosen;
            std::size_t slot = 0, member = 0;
            // Walk the cached order directly. Copy only the chosen identity, since
            // selection below can invalidate the presentation and its references.
            const auto advance = [&](const auto& stacks, auto members, auto matches) {
                if (stacks.empty()) return false;
                for (; slot < stacks.size(); ++slot) {
                    const auto& keys = members(stacks[slot]);
                    const auto it = std::find_if(keys.begin(), keys.end(), matches);
                    if (it != keys.end()) {
                        member = static_cast<std::size_t>(it - keys.begin());
                        break;
                    }
                }
                const bool found = slot < stacks.size();
                if (!found) slot = 0;
                const auto oldSlot = slot, oldMember = member;
                for (int i = 0; i < std::abs(steps); ++i) {
                    if (steps < 0) {
                        if (member + 1 < members(stacks[slot]).size()) ++member;
                        else if (slot + 1 < stacks.size()) { ++slot; member = 0; }
                        else break;
                    } else {
                        if (member > 0) --member;
                        else if (slot > 0) { --slot; member = members(stacks[slot]).size() - 1; }
                        else break;
                    }
                }
                const bool changed = !preview.wheelMember || !found || slot != oldSlot || member != oldMember;
                preview.wheelMember = member + 1;
                return changed;
            };
            if (projectsOnly) {
                const auto& presentation = GetRawWorkspacePanelGalleryPresentation();
                const auto& stacks = ResolveRawWorkspaceGalleryProjectStacks();
                if (!advance(stacks, [](const auto& stack) -> const auto& { return stack.projectIndices; },
                    [&](auto i) { return presentation.projects[i].projectPath == requestedProject; })) return;
                const auto& project = presentation.projects[stacks[slot].projectIndices[member]];
                chosen = {project.referenceSourceKey, project.projectPath};
            } else {
                const auto& stacks = ResolveRawWorkspaceVisibleGalleryStacks();
                if (!advance(stacks, [](const auto& stack) -> const auto& { return stack.sourceKeys; },
                    [&](const auto& key) { return key == sourceKey; })) return;
                chosen.source = stacks[slot].sourceKeys[member];
            }
            if (chosen.project.empty()) {
                m_RawWorkspaceLabSelectedProjectPaths.clear();
                m_RawWorkspaceLabFocusedProjectPath.clear();
                m_RawWorkspaceLabFocusedProjectName.clear();
                SelectRawWorkspaceSourceForGallery(chosen.source, false, false, false);
            } else {
                m_RawWorkspaceLabSelectedProjectPaths.assign(1, chosen.project);
                m_RawWorkspaceLabFocusedProjectPath = chosen.project;
                m_RawWorkspaceLabProjectSelectionAnchor = chosen.project;
                const auto& presentation = GetRawWorkspacePanelGalleryPresentation();
                for (const auto& family : ResolveRawWorkspaceGalleryProjectStacks()) {
                    for (const auto member : family.projectIndices) {
                        const auto& project = presentation.projects[member];
                        if (project.projectPath != chosen.project) continue;
                        m_RawWorkspaceLabFocusedProjectName = project.projectName;
                        for (const auto sibling : family.projectIndices)
                            m_RawWorkspaceGalleryProjectCoverIds[presentation.projects[sibling].projectCoverKey] = project.projectCoverKey;
                    }
                }
                m_RawWorkspace.selectedSourceKeys.clear();
                m_RawWorkspace.selectedSourceKey.clear();
                InvalidateRawWorkspaceGalleryPresentation(false);
            }
            auto& slots = m_RawWorkspaceGalleryGridStacks.filmstripSlots;
            if (slots.enabled && slot < slots.count) {
                // Both ends of the visible span advance monotonically, so find
                // the closest centered stop without scanning the whole folder.
                const float center = slots.Position(slot) + (slots.ItemWidth(slot) + slots.gap) * .5f;
                const auto middle = [&](std::size_t i) { return slots.Position(i) + slots.spans[i] * .5f; };
                std::size_t low = 0, high = slots.lastStop;
                while (low < high) {
                    const auto mid = low + (high - low) / 2;
                    if (middle(mid) < center) low = mid + 1;
                    else high = mid;
                }
                if (low && center - middle(low - 1) <= middle(low) - center) --low;
                auto& glide = m_RawWorkspaceGalleryGridStacks.filmstripScroll.glide;
                glide.Follow(slots.Position(low), ImGui::GetTime(), Stack::LibraryUi::ReducedMotion());
                m_RawWorkspaceLabFilmstripScrollTargetX = glide.Position();
            }
            m_RawWorkspaceLabFilmstripHoverSourceKey = chosen.source;
            m_RawWorkspaceLabFilmstripHoverProjectPath = chosen.project;
            m_RawWorkspaceLabFilmstripHoverSuppressed = false;
            m_RawWorkspaceLabFilmstripHoverFrame = ImGui::GetFrameCount();
        }
    };
    const auto drawEmpty = [&] {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f * unit, 8.0f * unit));
        if (!requested.available && !requestedProject.empty()) {
            ImGui::TextDisabled("No saved cover or original image is available.");
        } else if (m_RawWorkspace.workspaceRoot.empty()) {
            ImGui::TextUnformatted("Browse RAW images");
            ImGui::TextWrapped("Open a folder to browse its images and camera properties.");
            if (ImGui::Button("Open RAW Folder", ImVec2(160.0f * unit, 32.0f * unit)))
                OpenRawWorkspaceFolderDialog();
        } else if (!requested.available && !IsRawWorkspaceScanBusy() && m_RawWorkspace.sources.empty()) {
            ImGui::TextWrapped("No RAW images in this folder.");
            if (ImGui::Button("Choose another folder")) OpenRawWorkspaceFolderDialog();
        }
        ImGui::PopStyleVar();
    };
    if (!grid) {
        ImGui::BeginChild("Image", ImVec2(imageWidth, 0.0f), false,
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        const float previewOpacity = m_RawWorkspaceGalleryLayoutAnimation.PreviewOpacity();
        if (previewOpacity > 0.f) {
            if (current.ready()) drawPreview(ImGui::GetContentRegionAvail());
            else {
                ImGui::SetCursorPos(ImVec2(20.0f * unit, 20.0f * unit));
                drawEmpty();
            }
            Stack::Editor::ApplyWindowDrawOpacity(ImGui::GetCurrentWindow(), previewOpacity);
        }
        ImGui::EndChild();
    }
    if (detailsWidth > .5f) {
        ImGui::SameLine(0.0f, gridGutter * propertiesAmount);
        ImGui::BeginChild("PropertiesClip", ImVec2(detailsWidth, 0), ImGuiChildFlags_None,
            ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        Stack::Workspace::InputScope propertiesInput(!showProperties, false);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::BeginChild("Properties", ImVec2(fullDetailsWidth, 0.0f), ImGuiChildFlags_None,
            ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        std::function<void(const ImVec2&)> comparison;
        if (!preview.projectPath.empty() && current.ready()) comparison = [&](const ImVec2& available) {
            const auto original = resolve(displayedSource,{});
            const auto origin = ImGui::GetCursorScreenPos();
            const float slot = std::max(1.f,(available.y-12.f)*.5f);
            const auto drawComparison = [&](const Thumbnail& photo, const char* label, const char* unavailable, float y) {
                auto* draw = ImGui::GetWindowDrawList();
                draw->AddText({origin.x+12.f, y},ImGui::GetColorU32(ImGuiCol_TextDisabled),label);
                const float labelHeight = ImGui::GetFontSize()+4.f;
                const float room = std::max(1.f,slot-labelHeight);
                if (photo.ready()) {
                    const float scale = std::min(std::max(1.f,available.x-24.f)/photo.width,room/photo.height);
                    const ImVec2 minimum(origin.x+(available.x-photo.width*scale)*.5f,y+labelHeight+(room-photo.height*scale)*.5f);
                    draw->AddImageRounded((ImTextureID)(intptr_t)photo.texture,minimum,
                        {minimum.x+photo.width*scale,minimum.y+photo.height*scale},{0,1},{1,0},IM_COL32_WHITE,4.f);
                } else draw->AddText({origin.x+12.f,y+labelHeight},ImGui::GetColorU32(ImGuiCol_TextDisabled),
                    unavailable);
            };
            drawComparison(current.edited ? current : Thumbnail{},"Edited","Edited preview unavailable",origin.y);
            drawComparison(original,"Original",displayedSource ? "Loading original..." : "Original unavailable",origin.y+slot+8.f);
            ImGui::Dummy(available);
        };
        if (current.ready())
            RenderRawGalleryProperties(displayedSource, current.metadata, preview.projectPath,
                [&](const ImVec2& available) { drawPreview(available); },comparison);
        else RenderRawGalleryProperties(displayedSource, current.metadata,
            current.ready() ? preview.projectPath : requestedProject, {});
        Stack::Editor::ApplyWindowDrawOpacity(ImGui::GetCurrentWindow(), propertiesAmount);
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::EndChild();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

bool EditorModule::HasUiPresentationMotion(int frame) const {
    return (m_RawWorkspaceGalleryPreview.revealFrame == frame && m_RawWorkspaceGalleryPreview.reveal < 1.f) ||
        (m_RawWorkspaceGalleryGridStacks.transfer.Animating() && m_RawWorkspaceGalleryGridStacks.transfer.lastFrame==frame) || m_RawGalleryFolderCards.Active(frame) || (m_RawGalleryPresentationFrame==frame &&
        (m_RawGalleryPropertiesMotion.Active() || m_RawWorkspaceGalleryLayoutAnimation.Animating() ||
         m_RawGallerySelectionMotion[0].Active() || m_RawGalleryGroupsMoving ||
         std::abs(m_RawWorkspaceLabGalleryScrollTargetY-m_RawWorkspaceLabGalleryScrollCurrentY)>.05f)) ||
        (m_RawWorkspaceGalleryGridStacks.filmstripScroll.frame==frame &&
         m_RawWorkspaceGalleryGridStacks.filmstripScroll.glide.Active());
}
