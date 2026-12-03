#include "Raw/GalleryBrowseMetadata.h"
#include "Raw/RawGalleryInputPolicy.h"
#include "App/WorkspacePresentation.h"
#include "Editor/EditorModule.h"

#include "App/AppPaths.h"
#include "App/settings/AppearanceTheme.h"
#include "Async/TaskSystem.h"
#include "Editor/Internal/EditorRenderWorkerScheduling.h"
#include "Library/LibraryManager.h"
#include "Raw/RawLoader.h"
#include "Raw/RawSourceFolders.h"
#include "Restormer/RestormerClient.h"
#include "Renderer/GLHelpers.h"
#include "Renderer/GLLoader.h"
#include "Utils/FileDialogs.h"
#include "Utils/ImGuiExtras.h"

#include <imgui_internal.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

constexpr double kRawWorkspacePersistDebounceSeconds = 0.35;
constexpr std::size_t kRawWorkspaceThumbnailApplyBatchSize = 8;
constexpr std::size_t kRawWorkspaceCatalogApplyBatchSize = 32;
constexpr auto kRawWorkspaceCatalogPublishInterval = std::chrono::milliseconds(50);
constexpr float kRawWorkspaceControlsDefaultWidth = 420.0f;
constexpr float kRawWorkspaceControlsMinWidth = 340.0f;
constexpr float kRawWorkspaceControlsMaxWidth = 1040.0f;

struct RawWorkspaceThumbnailUpdate {
    std::size_t sourceIndex = 0;
    std::string sourceKey;
    Stack::RawWorkspace::ThumbnailInfo thumbnail;
    bool transientPreview = false;
};

struct RawWorkspaceProgressivePreviewSession {
    std::mutex mutex;
    std::condition_variable completed;
    std::size_t activeBatches = 0;
};

struct RawWorkspaceCachedSourceIdentity {
    std::uintmax_t fileSizeBytes = 0;
    std::int64_t modifiedTimeTicks = 0;
    std::string fingerprint;
    int algorithmVersion = 0;
    std::int64_t captureTimestamp = 0;
    bool captureMetadataChecked = false;
    Stack::RawWorkspace::GalleryCaptureMetadata groupingMetadata;
};

void SetRawWorkspaceStatusNoThrow(
    std::string& target,
    const char* message) noexcept {
    try {
        target = message ? message : "";
    } catch (...) {
        target.clear();
    }
}

double RawWorkspaceClockSeconds() {
    return ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
}

bool RawWorkspaceDebounceElapsed(double dirtyTime) {
    if (!ImGui::GetCurrentContext() || dirtyTime < 0.0) {
        return true;
    }
    return (ImGui::GetTime() - dirtyTime) >= kRawWorkspacePersistDebounceSeconds;
}

float NormalizeRawWorkspaceControlsPanelWidth(float width) {
    if (!std::isfinite(width) || width <= 0.0f) {
        width = kRawWorkspaceControlsDefaultWidth;
    }
    return std::clamp(
        width,
        kRawWorkspaceControlsMinWidth,
        kRawWorkspaceControlsMaxWidth);
}

int FindDirectDownstreamRawDecode(
    const EditorNodeGraph::Graph& graph,
    int rawNodeId) {
    if (rawNodeId <= 0) {
        return -1;
    }

    for (const EditorNodeGraph::Link& link : graph.GetLinks()) {
        if (link.fromNodeId != rawNodeId ||
            link.fromSocketId != EditorNodeGraph::kRawOutputSocketId ||
            link.toSocketId != EditorNodeGraph::kRawInputSocketId) {
            continue;
        }

        const EditorNodeGraph::Node* downstream = graph.FindNode(link.toNodeId);
        if (downstream &&
            downstream->kind == EditorNodeGraph::NodeKind::RawDecode) {
            return downstream->id;
        }
    }

    return -1;
}

int FindUpstreamRawDecode(const EditorNodeGraph::Graph& graph, int nodeId) {
    std::unordered_set<int> visited;
    int currentNodeId = nodeId;

    for (int depth = 0; depth < 64 && currentNodeId > 0; ++depth) {
        if (!visited.insert(currentNodeId).second) {
            break;
        }

        const EditorNodeGraph::Node* node = graph.FindNode(currentNodeId);
        if (!node) {
            break;
        }

        if (node->kind == EditorNodeGraph::NodeKind::RawDecode) {
            return node->id;
        }

        if (node->kind == EditorNodeGraph::NodeKind::RawSource) {
            const int downstreamRawDecode =
                FindDirectDownstreamRawDecode(graph, node->id);
            return downstreamRawDecode > 0 ? downstreamRawDecode : -1;
        }

        const EditorNodeGraph::Link* input = graph.FindInputLink(
            node->id,
            node->kind == EditorNodeGraph::NodeKind::RawDevelop
                ? EditorNodeGraph::kRawInputSocketId
                : EditorNodeGraph::kImageInputSocketId);
        if (!input) {
            break;
        }
        currentNodeId = input->fromNodeId;
    }

    return -1;
}

int FindFirstNodeOfKind(
    const EditorNodeGraph::Graph& graph,
    EditorNodeGraph::NodeKind kind) {
    for (const EditorNodeGraph::Node& node : graph.GetNodes()) {
        if (node.kind == kind) {
            return node.id;
        }
    }
    return -1;
}

} // namespace

bool EditorModule::FocusRawWorkspace() {
    SwitchToSubWindow(EditorSubWindow::NodeGraph);

    const int selectedNodeId = m_Project->graph.GetSelectedNodeId();
    const int selectedRawDecodeId = FindUpstreamRawDecode(m_Project->graph, selectedNodeId);
    if (selectedRawDecodeId > 0) {
        SelectGraphNode(selectedRawDecodeId);
        return true;
    }

    const int firstRawDecodeId = FindFirstNodeOfKind(m_Project->graph, EditorNodeGraph::NodeKind::RawDecode);
    if (firstRawDecodeId > 0) {
        SelectGraphNode(firstRawDecodeId);
        return true;
    }

    const int firstRawSourceId = FindFirstNodeOfKind(m_Project->graph, EditorNodeGraph::NodeKind::RawSource);
    if (firstRawSourceId > 0) {
        SelectGraphNode(firstRawSourceId);
        return true;
    }

    return false;
}

std::filesystem::path EditorModule::GetRawWorkspaceAppStatePath() const {
    return AppPaths::GetSettingsDirectory() / "RawWorkspaceState.json";
}

Stack::RawWorkspace::AppState
EditorModule::BuildRawWorkspaceAppStateSnapshot() const {
    Stack::RawWorkspace::AppState appState;
    appState.lastWorkspaceRoot = m_PermanentGalleryWorkspace && m_RawGalleryFolderFilter
        ? m_RawWorkspace.workspaceRoot/std::filesystem::u8path(*m_RawGalleryFolderFilter) : m_RawWorkspace.workspaceRoot;
    appState.recentWorkspaceRoots = m_RawWorkspace.recentWorkspaceRoots;
    appState.registeredSourceFolders = m_RawWorkspace.registeredSourceFolders;
    appState.allSourceFolders = m_RawWorkspace.allSourceFolders;
    appState.controlsPanelWidth = NormalizeRawWorkspaceControlsPanelWidth(
        m_RawWorkspaceLayoutUi.controlsPanelWidth);
    appState.rawLabToolRailWidth = m_RawWorkspaceLabUi.toolRailWidth;
    appState.rawLabLowerShelfHeight = m_RawWorkspaceLabUi.lowerShelfHeight;
    appState.rawLabLowerShelfOpen = m_RawWorkspaceLabUi.lowerShelfOpen;
    appState.rawLabToolRailOnRight = m_RawWorkspaceLabUi.toolRailOnRight;
    appState.rawLabFilmstripHeight = m_RawWorkspaceLabUi.filmstripHeight;
    appState.galleryIncludeSubfolders=m_RawGalleryIncludeSubfolders;
    appState.galleryWorkspaceGrid=m_RawWorkspaceLabUi.galleryWorkspaceGrid;
    appState.rawLabGalleryThumbnailScale =
        m_RawWorkspaceLabUi.galleryThumbnailScale;
    appState.rawLabActiveTool =
        static_cast<int>(m_RawWorkspaceLabUi.activeTool == RawLabTool::GraphNode
            ? RawLabTool::Zones : m_RawWorkspaceLabUi.activeTool);
    appState.rawLabActivePointCurve =
        std::clamp(m_RawWorkspaceLabUi.activePointCurve, 0, 3);
    appState.viewSectionTab=m_ViewSectionTab;
    appState.viewSectionOpen=m_ViewSectionOpen;
    appState.rawLabColorWarpLiveCloud =
        m_RawWorkspaceLabUi.colorWarpLiveCloud;
    appState.rawLabLastGalleryHost =
        static_cast<int>(m_RawWorkspaceLabUi.lastGalleryHost);
    appState.rawLabGalleryDisplayMode =
        m_RawWorkspaceGalleryDisplayMode ==
                Stack::RawWorkspace::GalleryDisplayMode::List
            ? 1
            : 0;
    appState.rawLabGalleryContentMode = static_cast<int>(m_RawWorkspaceGalleryContentMode);
    return appState;
}

EditorModule::RawWorkspaceScanSnapshot EditorModule::GetRawWorkspaceScanSnapshot() const {
    std::lock_guard<std::mutex> lock(m_RawWorkspaceScanMutex);
    return m_RawWorkspaceScanSnapshot;
}

EditorModule::RawWorkspaceThumbnailSnapshot EditorModule::GetRawWorkspaceThumbnailSnapshot() const {
    std::lock_guard<std::mutex> lock(m_RawWorkspaceThumbnailMutex);
    return m_RawWorkspaceThumbnailSnapshot;
}

void EditorModule::EnsureRawWorkspaceLoaded() {
    if (!m_RawWorkspaceAppStateLoaded) {
        LoadRawWorkspaceAppState();
    }
}

void EditorModule::OpenRawWorkspaceFolderDialog() {
    EnsureRawWorkspaceLoaded();
    const std::string path = FileDialogs::OpenFolderDialog("Open RAW Folder");
    if (!path.empty()) {
        RequestOpenRawWorkspace(std::filesystem::u8path(path));
    }
}

void EditorModule::RescanRawWorkspace() {
    if(RequestAutoBracketForeground("rescan the folder",[this]{RescanRawWorkspace();}))return;
    EnsureRawWorkspaceLoaded();
    RequestRawWorkspaceScan();
}

void EditorModule::ClearRawWorkspaceForUser() {
    if(RequestAutoBracketForeground("clear the folder",[this]{ClearRawWorkspaceForUser();}))return;
    EnsureRawWorkspaceLoaded();
    const auto notifier = GetNotifier();
    const auto activity = notifier.BeginActivity("Clearing gallery");
    ClearRawWorkspace();
    notifier.CompleteActivity(activity, "Gallery cleared.");
}

void EditorModule::SelectRawWorkspaceSourceForPreview(const std::string& sourceKey) {
    EnsureRawWorkspaceLoaded();
    // This compatibility entry point comes from the graph's explicit
    // "Edit In RAW Tab" action. Browsing a Gallery source is selection-only;
    // entering its editing session must remain an explicit open.
    RequestOpenRawWorkspaceSourceForEditing(sourceKey);
}

void EditorModule::SelectRawWorkspaceSourceForGallery(
    const std::string& sourceKey,
    bool toggle,
    bool extendRange,
    bool openForEditing,
    const std::vector<std::string>* visibleSourceOrder,
    Stack::Renderer::GalleryTransitionOrigin origin) {
    if(!openForEditing && IsBracketingToolActive() && !m_RawWorkspaceLabUi.galleryWorkspaceOpen) {
        SelectBracketingSources({sourceKey},toggle,extendRange);
        return;
    }
    EnsureRawWorkspaceLoaded();
    const auto target = std::find_if(
        m_RawWorkspace.sources.begin(), m_RawWorkspace.sources.end(),
        [&](const Stack::RawWorkspace::SourceRecord& source) {
            return source.relativePathKey == sourceKey;
        });
    if (target == m_RawWorkspace.sources.end()) return;
    if (openForEditing && m_PermanentGalleryWorkspace) {
        QueueGalleryOriginalOpen(*target, std::move(origin));
        openForEditing = false;
    }

    bool selectedRange = false;
    if (extendRange && !m_RawWorkspace.selectedSourceKey.empty()) {
        std::vector<std::string> catalogOrder;
        if (!visibleSourceOrder) {
            catalogOrder.reserve(m_RawWorkspace.sources.size());
            for (const auto& source : m_RawWorkspace.sources) {
                catalogOrder.push_back(source.relativePathKey);
            }
            visibleSourceOrder = &catalogOrder;
        }
        const auto anchor = std::find(visibleSourceOrder->begin(),
            visibleSourceOrder->end(), m_RawWorkspace.selectedSourceKey);
        const auto clicked = std::find(visibleSourceOrder->begin(),
            visibleSourceOrder->end(), sourceKey);
        if (anchor != visibleSourceOrder->end() && clicked != visibleSourceOrder->end()) {
            if (!toggle) m_RawWorkspace.selectedSourceKeys.clear();
            std::unordered_set<std::string> selectedKeys(
                m_RawWorkspace.selectedSourceKeys.begin(),
                m_RawWorkspace.selectedSourceKeys.end());
            const auto last = std::max(anchor, clicked);
            for (auto current = std::min(anchor, clicked); current <= last; ++current) {
                if (selectedKeys.insert(*current).second) {
                    m_RawWorkspace.selectedSourceKeys.push_back(*current);
                }
            }
            selectedRange = true;
        }
    }
    if (!selectedRange && toggle) {
        const auto selected = std::find(
            m_RawWorkspace.selectedSourceKeys.begin(),
            m_RawWorkspace.selectedSourceKeys.end(),
            sourceKey);
        if (selected == m_RawWorkspace.selectedSourceKeys.end()) {
            m_RawWorkspace.selectedSourceKeys.push_back(sourceKey);
        } else {
            m_RawWorkspace.selectedSourceKeys.erase(selected);
        }
        m_RawWorkspace.selectedSourceKey = sourceKey;
    } else if (!selectedRange) {
        m_RawWorkspace.selectedSourceKeys.assign(1u, sourceKey);
        m_RawWorkspace.selectedSourceKey = sourceKey;
    }
    InvalidateRawWorkspaceGalleryPresentation(false);
    PersistRawWorkspaceCatalog();
    SaveRawWorkspaceAppState();
    if (openForEditing) {
        RequestOpenRawWorkspaceSourceForEditing(sourceKey);
    }
}

bool EditorModule::QueueGalleryOriginalOpen(const Stack::RawWorkspace::SourceRecord& source,
    Stack::Renderer::GalleryTransitionOrigin origin) {
    if (!m_RawGalleryOpenSelectionHandler) return false;
    if (origin.thumbnailKey.empty()) origin = CaptureGalleryTransitionOrigin(source.absolutePath, source.relativePathKey);
    RawGalleryOpenSelection selection;
    selection.items.push_back({source.absolutePath, false,
        Stack::RawWorkspace::ResolveSourceWorkspaceRoot(source, m_RawWorkspace.workspaceRoot), std::move(origin)});
    m_RawGalleryOpenSelectionHandler(std::move(selection), false);
    return true;
}

bool EditorModule::RequestOpenRawWorkspaceSourceForEditing(
    const std::string& sourceKey) {
    const Stack::RawWorkspace::SourceRecord* source =
        FindRawWorkspaceSourceByKey(sourceKey);
    if (!source) {
        return false;
    }
    if (m_PermanentGalleryWorkspace) return QueueGalleryOriginalOpen(*source);
    if(RequestAutoBracketForeground("open an image",[this,sourceKey]{RequestOpenRawWorkspaceSourceForEditing(sourceKey);}))return true;
    if (IsDeferredLoadedProjectApplyActive() ||
        IsRawWorkspaceProjectLoadBusy()) {
        PostNotification(
            UiNotificationSeverity::Warning,
            "Finish opening the current RAW selection before opening another image.",
            "raw-workspace-selection-load-busy");
        return false;
    }

    auto openAction = [this, sourceKey](std::string* error) {
        if (!FindRawWorkspaceSourceByKey(sourceKey)) {
            if (error) {
                *error = "The selected RAW image is no longer in the current Gallery folder.";
            }
            return false;
        }
        if (const auto* selected=FindRawWorkspaceSourceByKey(sourceKey);
            selected && Stack::RawWorkspace::IsGalleryRasterPath(selected->absolutePath)) {
            CloseRawWorkspaceGalleryWorkspace();
            RequestOpenEditorTab();
            RequestLoadSourceImage(selected->absolutePath.u8string(), true);
            return true;
        }
        m_RawWorkspaceExplicitReplacementSourceKey = sourceKey;
        CloseRawWorkspaceGalleryWorkspace();
        if (m_RawWorkspaceLabUi.activeTool == RawLabTool::MultiFrame)
            m_RawWorkspaceLabUi.activeTool = RawLabTool::Light;
        if (m_RawWorkspaceRootTabActive) {
            // An explicit open replaces the active editing session. It is not
            // ordinary one-click Gallery browsing, so an Editor-project lock
            // must not swallow the request.
            m_RawWorkspaceLockedByEditorProject = false;
            SelectRawWorkspaceSource(sourceKey);
        } else {
            m_PendingRawWorkspaceExplicitOpenSourceKey = sourceKey;
            RequestOpenRawWorkspaceTab();
        }
        return true;
    };

    const bool opensCurrentSingleRawProject =
        IsRawWorkspaceProjectActive() &&
        !m_Project->rawSourceKey.empty() &&
        sourceKey == m_Project->rawSourceKey;
    if ((NeedsWorkspaceSaveBeforeTransition() || IsProjectFileSaveBusy() || IsRawWorkspaceProjectSaveBusy()) &&
        !opensCurrentSingleRawProject) {
        QueueRawWorkspaceProjectReplacement(
            "open the selected RAW image",
            source->fileName.empty() ? sourceKey : source->fileName,
            std::move(openAction),
            sourceKey);
        RequestOpenRawWorkspaceTab();
        return true;
    }

    std::string error;
    return openAction(&error);
}

bool EditorModule::IsRawWorkspaceScanBusy() const {
    return Async::IsBusy(GetRawWorkspaceScanSnapshot().state);
}

bool EditorModule::IsRawWorkspaceScanBlockingGallery() const {
    const RawWorkspaceScanSnapshot snapshot = GetRawWorkspaceScanSnapshot();
    return Async::IsBusy(snapshot.state) && !snapshot.sourcesPublished;
}

bool EditorModule::IsRawWorkspaceThumbnailBusy() const {
    return Async::IsBusy(GetRawWorkspaceThumbnailSnapshot().state);
}

bool EditorModule::CanEditRawWorkspaceFilmstripOrganization() const {
    // Organization edits use published source identities, not the scanner's
    // private work. Each action revalidates its members before committing.
    // The main-thread catalog also remains usable after a failed refresh.
    return !m_RawWorkspace.sources.empty() &&
        (!m_RawWorkspace.workspaceRoot.empty() || m_RawWorkspace.allSourceFolders);
}

void EditorModule::InvalidateRawWorkspaceGalleryPresentation(bool navigatorContentsChanged) {
    ++m_RawWorkspaceGalleryRevision;
    if (navigatorContentsChanged) ++m_RawWorkspaceNavigatorRevision;
}

std::shared_ptr<Stack::RawWorkspace::GallerySourceClaim> EditorModule::HoldGallerySources(
    const std::vector<std::filesystem::path>& sources) {
    if (!m_GalleryProcessingSources)
        m_GalleryProcessingSources = std::make_shared<Stack::RawWorkspace::GalleryProcessingSources>();
    return std::make_shared<Stack::RawWorkspace::GallerySourceClaim>(m_GalleryProcessingSources, sources);
}

void EditorModule::RefreshGalleryProcessingVisibility() {
    if (!m_GalleryProcessingSources || m_GalleryProcessingSourceRevision == m_GalleryProcessingSources->revision) return;
    m_GalleryProcessingSourceRevision = m_GalleryProcessingSources->revision;
    InvalidateRawWorkspaceGalleryPresentation();
    RefreshGalleryHiddenSourceKeys();
}

void EditorModule::RefreshGalleryHiddenSourceKeys() {
    if (!m_GalleryProcessingSources || m_GalleryHiddenKeysNavigatorRevision == m_RawWorkspaceNavigatorRevision) return;
    m_GalleryHiddenKeysNavigatorRevision = m_RawWorkspaceNavigatorRevision;
    m_GalleryHiddenSourceKeys.clear();
    if (m_GalleryProcessingSources->counts.empty()) return;
    for (const auto& source : m_RawWorkspace.sources) {
        if (m_GalleryProcessingSources->Contains(source.absolutePath))
            m_GalleryHiddenSourceKeys.insert(source.relativePathKey);
    }
    const auto hidden = [&](const auto& key) { return m_GalleryHiddenSourceKeys.count(key) != 0; };
    auto& selected = m_RawWorkspace.selectedSourceKeys;
    selected.erase(std::remove_if(selected.begin(), selected.end(), hidden), selected.end());
    if (hidden(m_RawWorkspace.selectedSourceKey)) {
        m_RawWorkspace.selectedSourceKey = selected.empty() ? std::string{} : selected.front();
    }
}

bool EditorModule::ConsumeRawWorkspaceCatalogChanged() {
    const bool changed = m_RawWorkspaceCatalogChanged;
    m_RawWorkspaceCatalogChanged = false;
    return changed;
}

const Stack::RawWorkspace::GalleryPresentation& EditorModule::GetRawWorkspaceGalleryPresentation() {
    if (m_RawWorkspaceGalleryPresentationRevision != m_RawWorkspaceGalleryRevision) {
        RefreshGalleryHiddenSourceKeys();
        m_RawWorkspaceGalleryPresentationCache =
            Stack::RawWorkspace::BuildGalleryPresentation(m_RawWorkspace,
                m_GalleryHiddenSourceKeys.empty() ? nullptr : &m_GalleryHiddenSourceKeys);
        m_GalleryPresetProjects.clear();
        for (const auto& card : m_RawWorkspaceGalleryPresentationCache.projects)
            m_GalleryPresetProjects.emplace(card.projectCoverKey,card.projectIndex);
        m_RawWorkspaceGalleryPresentationRevision = m_RawWorkspaceGalleryRevision;
    }
    return m_RawWorkspaceGalleryPresentationCache;
}

std::string EditorModule::GetRawWorkspaceScanStatusText() const {
    return GetRawWorkspaceScanSnapshot().statusText;
}

std::string EditorModule::GetRawWorkspaceThumbnailStatusText() const {
    return GetRawWorkspaceThumbnailSnapshot().statusText;
}

std::string EditorModule::GetRawWorkspaceProgramBarStatus() const {
    if (m_RawWorkspace.workspaceRoot.empty()) {
        return "RAW Workspace";
    }

    const RawWorkspaceScanSnapshot scanSnapshot = GetRawWorkspaceScanSnapshot();
    const RawWorkspaceThumbnailSnapshot thumbnailSnapshot = GetRawWorkspaceThumbnailSnapshot();
    std::vector<std::string> parts;

    std::filesystem::path workspaceName = m_RawWorkspace.workspaceRoot.filename();
    if (workspaceName.empty()) {
        workspaceName = m_RawWorkspace.workspaceRoot;
    }
    parts.emplace_back("RAW: " + workspaceName.string());
    parts.emplace_back(std::to_string(m_RawWorkspace.sources.size()) + " files");

    const Stack::RawWorkspace::SourceRecord* selectedSource =
        FindRawWorkspaceSourceByKey(m_RawWorkspace.selectedSourceKey);
    if (selectedSource != nullptr) {
        parts.emplace_back(selectedSource->fileName);
        const char* projectLabel =
            Stack::RawWorkspace::ProjectStatusLabel(selectedSource->project.status);
        if (projectLabel != nullptr && projectLabel[0] != '\0') {
            parts.emplace_back(projectLabel);
        }
    }

    std::string busyText;
    if (Async::IsBusy(scanSnapshot.state)) {
        busyText = scanSnapshot.statusText.empty() ? "Scanning" : scanSnapshot.statusText;
    } else if (Async::IsBusy(thumbnailSnapshot.state)) {
        const Stack::RawWorkspace::ThumbnailProgress& progress = thumbnailSnapshot.progress;
        busyText = "Thumbnails " +
            std::to_string(std::clamp(progress.completed + progress.failed, 0, std::max(1, progress.total))) +
            "/" +
            std::to_string(std::max(1, progress.total));
    } else if (IsRawWorkspaceProjectLoadBusy()) {
        busyText = GetRawWorkspaceProjectLoadStatusText();
        if (busyText.empty()) {
            busyText = "Loading project";
        }
    } else if (IsRawWorkspaceProjectSaveBusy()) {
        busyText = GetRawWorkspaceProjectSaveStatusText();
        if (busyText.empty()) {
            busyText = "Saving project";
        }
    } else if (selectedSource != nullptr &&
        IsRawWorkspaceProjectActive() &&
        m_Project->rawSourceKey == selectedSource->relativePathKey &&
        (IsEditorRenderBusy() || m_RenderDirty || m_RawWorkspaceFullResolutionPreviewPending)) {
        busyText = Stack::Restormer::Client::Instance().IsInferenceActive()
            ? "AI denoise updating"
            : "Rendering";
    }
    if (!busyText.empty()) {
        parts.emplace_back(busyText);
    } else if (!m_RawWorkspaceStaleRenderStatusText.empty()) {
        parts.emplace_back("Preview stale");
    }

    std::ostringstream out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            out << " | ";
        }
        out << parts[i];
    }
    return out.str();
}

Stack::RawWorkspace::ScanProgress EditorModule::GetRawWorkspaceScanProgress() const {
    return GetRawWorkspaceScanSnapshot().progress;
}

Stack::RawWorkspace::ThumbnailProgress EditorModule::GetRawWorkspaceThumbnailProgress() const {
    return GetRawWorkspaceThumbnailSnapshot().progress;
}

void EditorModule::LoadRawWorkspaceAppState() {
    if (m_RawWorkspaceAppStateLoaded) {
        return;
    }
    m_RawWorkspaceAppStateLoaded = true;
    (void)GetRawViewportPreferences();

    Stack::RawWorkspace::AppState appState;
    std::string error;
    if (!Stack::RawWorkspace::LoadAppState(GetRawWorkspaceAppStatePath(), appState, &error)) {
        PostNotification(
            UiNotificationSeverity::Error,
            error.empty() ? "RAW Workspace state could not be loaded." : error,
            "raw-workspace-state-load");
    }

    m_RawWorkspace.recentWorkspaceRoots = appState.recentWorkspaceRoots;
    m_RawWorkspace.registeredSourceFolders = appState.registeredSourceFolders;
    ++m_RawGalleryFolderCardRevision;
    // Gallery selection is session-only. The RAW tab begins without an image
    // loaded or enlarged in the workspace.
    m_RawWorkspace.selectedSourceKey.clear();
    m_RawWorkspaceLayoutUi.controlsPanelWidth =
        NormalizeRawWorkspaceControlsPanelWidth(appState.controlsPanelWidth);
    m_RawWorkspaceLabUi.toolRailWidth = std::clamp(
        appState.rawLabToolRailWidth > 0.0f ? appState.rawLabToolRailWidth : 340.0f,
        240.0f,
        420.0f);
    m_RawWorkspaceLabUi.lowerShelfHeight = std::clamp(
        appState.rawLabLowerShelfHeight > 0.0f ? appState.rawLabLowerShelfHeight : 180.0f,
        80.0f,
        420.0f);
    m_RawWorkspaceLabUi.lowerShelfOpen = appState.rawLabLowerShelfOpen;
    m_RawWorkspaceLabUi.toolRailOnRight = false;
    m_RawWorkspaceLabUi.filmstripHeight = std::clamp(
        appState.rawLabFilmstripHeight > 0.0f ? appState.rawLabFilmstripHeight : 132.0f,
        96.0f,
        280.0f);
    m_RawGalleryIncludeSubfolders=appState.galleryIncludeSubfolders;
    if (m_PermanentGalleryWorkspace) m_RawWorkspaceLabUi.galleryWorkspaceGrid=appState.galleryWorkspaceGrid;
    m_RawWorkspaceLabUi.galleryThumbnailScale = std::clamp(
        appState.rawLabGalleryThumbnailScale > 0.0f
            ? appState.rawLabGalleryThumbnailScale
            : 1.0f,
        0.65f,
        1.75f);
    // Graph-node selection belongs to its project; it is not a global startup tool.
    m_RawWorkspaceLabUi.activeTool = appState.rawLabActiveTool == static_cast<int>(RawLabTool::GraphNode)
        ? RawLabTool::Zones : appState.rawLabActiveTool == static_cast<int>(RawLabTool::Exposure)
        ? RawLabTool::Exposure : appState.rawLabActiveTool == static_cast<int>(RawLabTool::Detail)
        ? RawLabTool::Detail : appState.rawLabActiveTool == static_cast<int>(RawLabTool::Calibration)
        ? RawLabTool::Calibration : appState.rawLabActiveTool ==
            static_cast<int>(RawLabTool::Color)
        ? RawLabTool::Color
        : static_cast<RawLabTool>(
              std::clamp(appState.rawLabActiveTool, 0, 7));
    m_RawWorkspaceLabUi.lastCurvesTool =
        Stack::EditorModuleTypes::RawLabDrawerTool(m_RawWorkspaceLabUi.activeTool) == RawLabTool::Zones
            ? m_RawWorkspaceLabUi.activeTool : RawLabTool::Zones;
    m_RawWorkspaceLabUi.lastColorTool =
        m_RawWorkspaceLabUi.activeTool == RawLabTool::Calibration
            ? RawLabTool::Calibration : RawLabTool::Color;
    m_RawWorkspaceLabUi.activePointCurve =
        std::clamp(appState.rawLabActivePointCurve, 0, 3);
    m_ViewSectionTab=appState.viewSectionTab;
    m_ViewSectionOpen=appState.viewSectionOpen;
    m_RawWorkspaceLabUi.settingsTabActive=m_ViewSectionTab==2;
    m_RawAssetCapture.assetsTab=m_ViewSectionTab==3;
    m_RawWorkspaceLabUi.colorWarpLiveCloud =
        appState.rawLabColorWarpLiveCloud;
    m_RawWorkspaceLabUi.lastGalleryHost =
        appState.rawLabLastGalleryHost == static_cast<int>(RawGalleryHost::NativeWindow)
            ? RawGalleryHost::NativeWindow
            : RawGalleryHost::Filmstrip;
    m_RawWorkspaceLabUi.galleryHost = m_RawWorkspaceLabUi.galleryWorkspaceOpen
        ? RawGalleryHost::Filmstrip : RawGalleryHost::Closed;
    m_RawWorkspaceGalleryDisplayMode =
        appState.rawLabGalleryDisplayMode == 1
            ? Stack::RawWorkspace::GalleryDisplayMode::List
            : Stack::RawWorkspace::GalleryDisplayMode::Grid;
    m_RawWorkspaceGalleryContentMode = static_cast<Stack::RawWorkspace::GalleryContentMode>(
        std::clamp(appState.rawLabGalleryContentMode,0,static_cast<int>(Stack::RawWorkspace::GalleryContentMode::BracketsAndDenoise)));

    if (appState.allSourceFolders && m_PermanentGalleryWorkspace &&
        !m_RawWorkspace.registeredSourceFolders.empty()) {
        m_RawWorkspace.workspaceRoot = appState.lastWorkspaceRoot.empty()
            ? m_RawWorkspace.registeredSourceFolders.front() : appState.lastWorkspaceRoot;
        m_RawWorkspace.allSourceFolders = true;
        RequestRawWorkspaceScan();
    } else if (!appState.lastWorkspaceRoot.empty()) {
        RequestOpenRawWorkspace(appState.lastWorkspaceRoot);
    }
    if (m_PermanentGalleryWorkspace) RequestRawWorkspaceFolderCardPreviews();
}

void EditorModule::SaveRawWorkspaceAppState() {
    if (Stack::Workspace::IsPreview()) return;
    // Project editors do not write the shared file, but foreground preference
    // edits still reach its Gallery owner through the shell's explicit route.
    if (m_RawWorkspacePresentationPreferencesChangedHandler)
        m_RawWorkspacePresentationPreferencesChangedHandler(GetRawWorkspacePresentationPreferences());
    QueueRawWorkspaceAppStateSave();
}

void EditorModule::QueueRawWorkspaceAppStateSave() {
    if (!m_WorkspaceAppStatePersistenceEnabled || Stack::Workspace::IsPreview()) return;
    m_RawWorkspaceAppStatePersistGeneration.fetch_add(1, std::memory_order_relaxed);
    m_RawWorkspaceAppStatePersistDirty = true;
    m_RawWorkspaceAppStatePersistDirtyTime = RawWorkspaceClockSeconds();
    StartRawWorkspaceAppStatePersistIfNeeded();
}

void EditorModule::SaveRawWorkspaceGalleryGroupingState() {
    ++m_RawWorkspaceFilmstripOrganizationRevision;
    if (Stack::Workspace::IsPreview() || m_RawWorkspace.allSourceFolders) return;
    const auto key = GetRawWorkspaceGalleryScopeKey();
    const auto grouping = m_RawWorkspaceManualGroupings.find(key);
    if (!key.empty() && grouping != m_RawWorkspaceManualGroupings.end()) {
        std::string error;
        if (!Stack::RawWorkspace::SaveGalleryState(
                Stack::RawWorkspace::BuildManagedLayout(m_RawWorkspace.workspaceRoot),
                grouping->second, &error)) {
            PostNotification(UiNotificationSeverity::Error, error, "gallery-state-save");
        }
    }
}

void EditorModule::StartRawWorkspaceAppStatePersistIfNeeded() {
    if (!m_WorkspaceAppStatePersistenceEnabled) return;
    if (!m_RawWorkspaceAppStatePersistDirty ||
        m_RawWorkspaceAppStatePersistInFlight) {
        return;
    }
    if (!RawWorkspaceDebounceElapsed(m_RawWorkspaceAppStatePersistDirtyTime)) {
        m_RawWorkspaceAppStatePersistTaskState = Async::TaskState::Queued;
        m_RawWorkspaceAppStatePersistStatusText = "Saving RAW Workspace state...";
        return;
    }

    Stack::RawWorkspace::AppState appState =
        BuildRawWorkspaceAppStateSnapshot();

    const std::filesystem::path appStatePath = GetRawWorkspaceAppStatePath();
    const std::uint64_t generation =
        m_RawWorkspaceAppStatePersistGeneration.load(std::memory_order_relaxed);
    m_RawWorkspaceAppStatePersistDirty = false;
    m_RawWorkspaceAppStatePersistDirtyTime = -1.0;
    m_RawWorkspaceAppStatePersistInFlight = true;
    m_RawWorkspaceAppStatePersistInFlightGeneration = generation;
    m_RawWorkspaceAppStatePersistTaskState = Async::TaskState::Queued;
    m_RawWorkspaceAppStatePersistStatusText = "Saving RAW Workspace state...";

    bool submitted = false;
    try {
        submitted = ProjectTasks().Submit("Saving workspace", [
            this,
            generation,
            appStatePath,
            appState = std::move(appState)
        ]() mutable {
            std::string error;
            bool success = false;
            try {
                success = Stack::RawWorkspace::SaveAppStateIfCurrent(
                    appStatePath,
                    appState,
                    [this, generation]() {
                        return generation ==
                            m_RawWorkspaceAppStatePersistGeneration.load(
                                std::memory_order_relaxed);
                    },
                    &error);
            } catch (...) {
                SetRawWorkspaceStatusNoThrow(
                    error,
                    "RAW Workspace state could not be saved.");
            }

            ProjectTasks().PostToMain([
                this,
                generation,
                success,
                error = std::move(error)
            ]() mutable {
                if (generation != m_RawWorkspaceAppStatePersistInFlightGeneration) {
                    return;
                }

                m_RawWorkspaceAppStatePersistInFlight = false;
                m_RawWorkspaceAppStatePersistInFlightGeneration = 0;
                if (generation != m_RawWorkspaceAppStatePersistGeneration.load(std::memory_order_relaxed)) {
                    m_RawWorkspaceAppStatePersistTaskState = m_RawWorkspaceAppStatePersistDirty
                        ? Async::TaskState::Queued
                        : Async::TaskState::Idle;
                    m_RawWorkspaceAppStatePersistStatusText = m_RawWorkspaceAppStatePersistDirty
                        ? "Saving RAW Workspace state..."
                        : std::string();
                    StartRawWorkspaceAppStatePersistIfNeeded();
                    return;
                }
                if (success) {
                    m_RawWorkspaceAppStatePersistTaskState = m_RawWorkspaceAppStatePersistDirty
                        ? Async::TaskState::Queued
                        : Async::TaskState::Idle;
                    m_RawWorkspaceAppStatePersistStatusText = m_RawWorkspaceAppStatePersistDirty
                        ? "Saving RAW Workspace state..."
                        : std::string();
                } else {
                    m_RawWorkspaceAppStatePersistTaskState = Async::TaskState::Failed;
                    m_RawWorkspaceAppStatePersistStatusText = error.empty()
                        ? "RAW Workspace state could not be saved."
                        : error;
                    PostNotification(
                        UiNotificationSeverity::Error,
                        m_RawWorkspaceAppStatePersistStatusText,
                        "raw-workspace-state-save");
                }
                StartRawWorkspaceAppStatePersistIfNeeded();
            });
        });
    } catch (...) {
        submitted = false;
    }
    if (!submitted &&
        generation == m_RawWorkspaceAppStatePersistInFlightGeneration) {
        m_RawWorkspaceAppStatePersistInFlight = false;
        m_RawWorkspaceAppStatePersistInFlightGeneration = 0;
        m_RawWorkspaceAppStatePersistDirty = true;
        m_RawWorkspaceAppStatePersistDirtyTime = RawWorkspaceClockSeconds();
        m_RawWorkspaceAppStatePersistTaskState = Async::TaskState::Failed;
        m_RawWorkspaceAppStatePersistStatusText =
            "RAW Workspace state save could not be queued; it will retry.";
    }
}

void EditorModule::ResetRawWorkspaceAppStatePersistState() {
    m_RawWorkspaceAppStatePersistGeneration.fetch_add(1, std::memory_order_relaxed);
    m_RawWorkspaceAppStatePersistTaskState = Async::TaskState::Idle;
    m_RawWorkspaceAppStatePersistDirty = false;
    m_RawWorkspaceAppStatePersistInFlight = false;
    m_RawWorkspaceAppStatePersistInFlightGeneration = 0;
    m_RawWorkspaceAppStatePersistDirtyTime = -1.0;
    m_RawWorkspaceAppStatePersistStatusText.clear();
}

void EditorModule::FlushRawWorkspacePersistenceForShutdown() {
    m_RawWorkspaceAppStatePersistGeneration.fetch_add(1, std::memory_order_relaxed);
    m_RawWorkspaceCatalogPersistGeneration.fetch_add(1, std::memory_order_relaxed);

    if (m_RawWorkspaceAppStateLoaded && m_WorkspaceAppStatePersistenceEnabled) {
        Stack::RawWorkspace::AppState appState =
            BuildRawWorkspaceAppStateSnapshot();

        std::string appStateError;
        const bool appStateSaved =
            Stack::RawWorkspace::SaveAppState(GetRawWorkspaceAppStatePath(), appState, &appStateError);
        m_RawWorkspaceAppStatePersistDirty = false;
        m_RawWorkspaceAppStatePersistInFlight = false;
        m_RawWorkspaceAppStatePersistInFlightGeneration = 0;
        m_RawWorkspaceAppStatePersistDirtyTime = -1.0;
        m_RawWorkspaceAppStatePersistTaskState = appStateSaved
            ? Async::TaskState::Idle
            : Async::TaskState::Failed;
        m_RawWorkspaceAppStatePersistStatusText = appStateSaved
            ? std::string()
            : (appStateError.empty() ? "RAW Workspace state could not be saved." : appStateError);
    }

    // A retired project tab has already handed catalog publication to Gallery
    // and disabled persistence. Never revisit its photo drive synchronously
    // while releasing the editor on the UI thread.
    if (m_WorkspaceAppStatePersistenceEnabled &&
        !m_RawWorkspace.workspaceRoot.empty() && !m_RawWorkspace.allSourceFolders &&
        GetRawWorkspaceScanSnapshot().completedSuccessfully) {
        const Stack::RawWorkspace::ManagedLayout layout =
            Stack::RawWorkspace::BuildGalleryLayout(m_RawWorkspace.workspaceRoot);
        std::string catalogError;
        const bool catalogSaved = Stack::RawWorkspace::WriteCatalogSkeleton(
            layout,
            m_RawWorkspace.sources,
            m_PinnedRawWorkspaceSource.has_value()
                ? m_RawWorkspaceSelectedSourceBeforePinnedProject
                : m_RawWorkspace.selectedSourceKey,
            &catalogError);
        m_RawWorkspaceCatalogPersistDirty = false;
        m_RawWorkspaceCatalogPersistInFlight = false;
        m_RawWorkspaceCatalogPersistInFlightGeneration = 0;
        m_RawWorkspaceCatalogPersistDirtyTime = -1.0;
        m_RawWorkspaceCatalogPersistTaskState = catalogSaved
            ? Async::TaskState::Idle
            : Async::TaskState::Failed;
        m_RawWorkspaceCatalogPersistStatusText = catalogSaved
            ? std::string()
            : (catalogError.empty() ? "RAW Workspace catalog could not be saved." : catalogError);
    } else {
        m_RawWorkspaceCatalogPersistDirty = false;
        m_RawWorkspaceCatalogPersistInFlight = false;
        m_RawWorkspaceCatalogPersistInFlightGeneration = 0;
        m_RawWorkspaceCatalogPersistDirtyTime = -1.0;
        m_RawWorkspaceCatalogPersistTaskState = Async::TaskState::Idle;
        m_RawWorkspaceCatalogPersistStatusText.clear();
    }
}

void EditorModule::RequestOpenRawWorkspace(const std::filesystem::path& selectedFolder) {
    if(selectedFolder.empty())return;
    if(RequestAutoBracketForeground("open another folder",[this,selectedFolder]{RequestOpenRawWorkspace(selectedFolder);}))return;
    m_GalleryDiscoveryGeneration = 0;
    const auto generation=++m_RawWorkspaceFolderOpenGeneration;
    auto prepare=[this,selectedFolder,generation,roots=m_RawWorkspace.registeredSourceFolders,
                        gallery=m_PermanentGalleryWorkspace]() mutable {
        std::filesystem::path root;
        Stack::RawWorkspace::RawGalleryManualGrouping grouping;
        std::string error;
        bool ready=true;
        try {
            root=Stack::RawWorkspace::OwningPhotoRoot(selectedFolder);
            if(!gallery && !Stack::RawWorkspace::EnsureManagedFolders(root,&error))ready=false;
            const auto layout=Stack::RawWorkspace::BuildManagedLayout(root);
            if(ready && Stack::RawWorkspace::IsMarkedCloset(layout.dataDirectory) &&
                !Stack::RawWorkspace::LoadGalleryState(layout,grouping,&error))ready=gallery;
            roots.push_back(root);roots=Stack::RawWorkspace::NormalizeSourceFolders(roots);
        }catch(const std::exception& e){error=e.what();ready=false;}
        auto apply=[this,generation,root,selectedFolder,gallery,grouping=std::move(grouping),roots=std::move(roots),error,ready]() mutable {
            if(generation!=m_RawWorkspaceFolderOpenGeneration)return;
            if(!error.empty())PostNotification(ready?UiNotificationSeverity::Warning:UiNotificationSeverity::Error,error,"gallery-state-load");
            if(ready) {
                ApplyRawWorkspaceFolder(root,std::move(grouping),std::move(roots));
                if(gallery) {
                    // Storage may belong to an ancestor. Browse the clicked
                    // directory without moving project/catalog ownership.
                    const auto relative=selectedFolder.lexically_normal().lexically_relative(root.lexically_normal());
                    m_RawGalleryFolderTree.workspaceKey=GetRawWorkspaceGalleryScopeKey();
                    m_RawGalleryFolderTree.revision=std::numeric_limits<std::uint64_t>::max();
                    if(!relative.empty() && relative!="." && !relative.is_absolute() && *relative.begin()!="..")
                        m_RawGalleryFolderFilter=relative.generic_u8string();
                }
            }
            else {
                std::lock_guard lock(m_RawWorkspaceScanMutex);
                m_RawWorkspaceScanSnapshot.state=Async::TaskState::Failed;
                m_RawWorkspaceScanSnapshot.statusText=error;
            }
        };
        if(gallery)ProjectTasks().PostToMain(std::move(apply));else apply();
    };
    if(!m_PermanentGalleryWorkspace){prepare();return;}
    {
        std::lock_guard lock(m_RawWorkspaceScanMutex);
        ++m_RawWorkspaceScanGeneration;
        m_RawWorkspaceScanSnapshot.state=Async::TaskState::Queued;
        m_RawWorkspaceScanSnapshot.sourcesPublished=!m_RawWorkspace.sources.empty();
        m_RawWorkspaceScanSnapshot.statusText="Opening source folder...";
    }
    if(!ProjectTasks().SubmitHighPriority("Opening source folder",std::move(prepare))) {
        std::lock_guard lock(m_RawWorkspaceScanMutex);
        m_RawWorkspaceScanSnapshot.state=Async::TaskState::Failed;
        m_RawWorkspaceScanSnapshot.statusText="The folder could not be scheduled for opening.";
        PostNotification(UiNotificationSeverity::Error,m_RawWorkspaceScanSnapshot.statusText,"gallery-folder-open");
    }
}

void EditorModule::ApplyRawWorkspaceFolder(const std::filesystem::path& workspaceRoot,
    Stack::RawWorkspace::RawGalleryManualGrouping grouping,std::vector<std::filesystem::path> roots) {
    PreserveActiveRawProjectSourceForLibraryNavigation();
    RememberRawWorkspaceFolderCards();
    m_RawGallerySourceFoldersOpen = false;
    m_RawWorkspace.allSourceFolders = false;
    m_RawWorkspace.nestedClosets.clear();

    m_RawWorkspace.workspaceRoot = workspaceRoot;
    m_RawWorkspace.registeredSourceFolders = std::move(roots);
    ++m_RawGalleryFolderCardRevision;
    m_RawWorkspaceManualGroupings[m_RawWorkspace.workspaceRoot.generic_string()] = std::move(grouping);
    // A newly opened folder contains RAW sources before it has any saved
    // projects. Do not carry the previous folder's Projects-only filter into
    // it, or the completed scan looks like an empty filmstrip.
    m_RawWorkspaceGalleryContentMode =
        Stack::RawWorkspace::GalleryContentMode::Gallery;
    if(m_PermanentGalleryWorkspace) {
        // Opening a source folder leaves any project/capture picker scope.
        // Reusing its project ID or subfolder filter can hide every new image.
        m_RawWorkspaceLabUi.galleryNavigationMode=RawGalleryNavigationMode::ProjectRoot;
        m_RawWorkspaceLabUi.galleryProjectId.clear();
        m_RawGalleryFolderWorkspaceRoot=m_RawWorkspace.workspaceRoot;
        m_RawGalleryFolderFilter.reset();
        m_RawWorkspaceLabCollapsedGalleryGroups.clear();
        m_RawWorkspaceLabGalleryScrollTargetY=m_RawWorkspaceLabGalleryScrollCurrentY=0.f;
        m_RawWorkspaceLabFilmstripScrollTargetX=0.f;
        m_RawWorkspaceLabFilmstripScrollLastAppliedX=-1.f;
        m_RawWorkspaceGalleryLayoutAnimation.Reset();
    }
    m_RawWorkspace.sources.clear();
    m_RawWorkspace.selectedSourceKey.clear();
    m_RawWorkspace.selectedSourceKeys.clear();
    m_RawWorkspace.sourceSetProjects.clear();
    m_RawWorkspaceLabSelectedProjectPaths.clear();
    m_RawWorkspaceLabFocusedProjectPath.clear();
    m_RawWorkspaceLabFocusedProjectName.clear();
    m_RawWorkspaceLabProjectSelectionAnchor.clear();
    InvalidateRawWorkspaceGalleryPresentation();
    m_RawWorkspacePreviewStageFailureSourceKey.clear();
    m_RawWorkspaceRecipePreviewCache.clear();
    m_RawWorkspacePreviewStageQueued = false;
    m_RawWorkspacePreviewStageSourceKey.clear();
    m_RawWorkspacePreviewStageQueuedFrame = -1;
    ClearRawWorkspaceThumbnailTextures();
    {
        std::lock_guard<std::mutex> lock(m_RawWorkspaceThumbnailMutex);
        ++m_RawWorkspaceThumbnailGeneration;
        m_RawWorkspaceThumbnailSnapshot = {};
        m_RawWorkspaceThumbnailScheduler.Clear();
        m_RawWorkspaceThumbnailWorkerActive = false;
        m_RawWorkspaceThumbnailDecodeRepairAttempts.clear();
    }
    ResetRawWorkspaceCatalogPersistState();
    Stack::RawWorkspace::AddRecentWorkspace(m_RawWorkspace, m_RawWorkspace.workspaceRoot);
    if (m_RawWorkspaceFolderChangedHandler) m_RawWorkspaceFolderChangedHandler(m_RawWorkspace.workspaceRoot);
    SaveRawWorkspaceAppState();
    RequestRawWorkspaceScan();
}

void EditorModule::RequestRawWorkspaceScan(bool allowCachedCatalog) {
    try {
        RequestRawWorkspaceScanImpl(allowCachedCatalog);
    } catch (...) {
        std::lock_guard<std::mutex> lock(m_RawWorkspaceScanMutex);
        const std::uint64_t generation = ++m_RawWorkspaceScanGeneration;
        m_RawWorkspaceScanSnapshot = {};
        m_RawWorkspaceScanSnapshot.generation = generation;
        m_RawWorkspaceScanSnapshot.state = Async::TaskState::Failed;
        SetRawWorkspaceStatusNoThrow(
            m_RawWorkspaceScanSnapshot.errorMessage,
            "Could not prepare the Workspace scan.");
        SetRawWorkspaceStatusNoThrow(
            m_RawWorkspaceScanSnapshot.statusText,
            "Could not prepare the Workspace scan.");
    }
}

void EditorModule::RequestRawWorkspaceScanImpl(bool allowCachedCatalog) {
    m_GalleryDiscoveryGeneration = 0;
    // An explicit reconnect/rescan retries failed tiles without discarding
    // successful resident images. No recurring drive polling is necessary.
    for(auto& item:m_RawWorkspaceThumbnailTextures)
        if(item.second.decodeState==Async::TaskState::Failed)item.second.decodeState=Async::TaskState::Idle;
    if (m_RawWorkspace.allSourceFolders) { RequestRawWorkspaceAggregateScan(); return; }
    if (m_RawWorkspace.workspaceRoot.empty()) {
        return;
    }

    ResetRawWorkspaceSimilarityStacks(true);

    const std::filesystem::path workspaceRoot = m_RawWorkspace.workspaceRoot;
    const bool allowCatalogWarmStart = allowCachedCatalog && m_RawWorkspace.sources.empty();
    std::unordered_map<std::string, RawWorkspaceCachedSourceIdentity>
        reusableIdentities;
    reusableIdentities.reserve(m_RawWorkspace.sources.size());
    for (const auto& source : m_RawWorkspace.sources) {
        reusableIdentities.emplace(
            source.relativePathKey,
            RawWorkspaceCachedSourceIdentity {
                source.fileSizeBytes,
                source.modifiedTimeTicks,
                source.fingerprint,
                source.sourceIdentityAlgorithmVersion,
                source.captureTimestamp,
                source.captureMetadataChecked, source.groupingMetadata });
    }

    std::uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(m_RawWorkspaceScanMutex);
        generation = ++m_RawWorkspaceScanGeneration;
        m_RawWorkspaceScanSnapshot = {};
        m_RawWorkspaceScanSnapshot.generation = generation;
        m_RawWorkspaceScanSnapshot.state = Async::TaskState::Queued;
        m_RawWorkspaceScanSnapshot.sourcesPublished =
            !m_RawWorkspace.sources.empty();
        m_RawWorkspaceScanSnapshot.statusText = "Scanning Workspace...";
    }

    if (m_PermanentGalleryWorkspace && m_RawWorkspace.sources.empty())
        m_GalleryDiscoveryGeneration = generation;

    bool submitted = false;
    try {
        submitted = ProjectTasks().Submit("Scanning folder", 
            [
                this,
                generation,
                workspaceRoot,
                allowCatalogWarmStart,
                galleryBrowse = m_PermanentGalleryWorkspace,
                reusableIdentities = std::move(reusableIdentities)
            ]() mutable {
                auto isScanCancelled = [this, generation]() {
                    std::lock_guard<std::mutex> lock(m_RawWorkspaceScanMutex);
                    return generation != m_RawWorkspaceScanGeneration;
                };
                auto markScanFailed = [this, generation](const char* message) noexcept {
                    try {
                        std::lock_guard<std::mutex> lock(m_RawWorkspaceScanMutex);
                        if (generation != m_RawWorkspaceScanGeneration) {
                            return;
                        }
                        m_RawWorkspaceScanSnapshot.state = Async::TaskState::Failed;
                        SetRawWorkspaceStatusNoThrow(
                            m_RawWorkspaceScanSnapshot.errorMessage,
                            message);
                        SetRawWorkspaceStatusNoThrow(
                            m_RawWorkspaceScanSnapshot.statusText,
                            message);
                    } catch (...) {
                    }
                };
                auto updateProgress =
                    [this, generation](
                        const Stack::RawWorkspace::ScanProgress& progress) {
                        std::lock_guard<std::mutex> lock(m_RawWorkspaceScanMutex);
                        if (generation != m_RawWorkspaceScanGeneration) {
                            return;
                        }
                        m_RawWorkspaceScanSnapshot.state =
                            Async::TaskState::Running;
                        m_RawWorkspaceScanSnapshot.progress = progress;
                        m_RawWorkspaceScanSnapshot.statusText =
                            progress.statusText.empty()
                            ? std::string("Scanning Workspace...")
                            : progress.statusText;
                    };
                auto isRawPath = [](const std::filesystem::path& path) {
                    return Raw::RawLoader::IsRawPath(path.string()) ||
                        Stack::RawWorkspace::DefaultRawPathPredicate(path);
                };

                try {
                    if (allowCatalogWarmStart) {
                        const Stack::RawWorkspace::ManagedLayout cachedLayout =
                            Stack::RawWorkspace::BuildGalleryLayout(workspaceRoot);
                        std::vector<Stack::RawWorkspace::SourceRecord> cachedSources;
                        std::vector<Stack::RawWorkspace::SourceSetProjectCatalogEntry>
                            cachedProjects;
                        if (Stack::RawWorkspace::LoadCatalogSnapshot(
                                cachedLayout,
                                cachedSources,
                                nullptr,
                                nullptr,
                                &cachedProjects) &&
                            !cachedSources.empty() &&
                            !isScanCancelled()) {
                            for (const auto& source : cachedSources) {
                                reusableIdentities[source.relativePathKey] =
                                    RawWorkspaceCachedSourceIdentity {
                                        source.fileSizeBytes,
                                        source.modifiedTimeTicks,
                                        source.fingerprint,
                                        source.sourceIdentityAlgorithmVersion,
                                        source.captureTimestamp,
                                        source.captureMetadataChecked, source.groupingMetadata };
                            }
                            ProjectTasks().PostToMain([
                                this,
                                generation,
                                workspaceRoot = cachedLayout.workspaceRoot,
                                cachedSources = std::move(cachedSources),
                                cachedProjects = std::move(cachedProjects)
                            ]() mutable {
                                {
                                    std::lock_guard<std::mutex> lock(
                                        m_RawWorkspaceScanMutex);
                                    if (generation != m_RawWorkspaceScanGeneration ||
                                        !m_RawWorkspace.sources.empty()) {
                                        return;
                                    }
                                    m_RawWorkspace.workspaceRoot =
                                        std::move(workspaceRoot);
                                    m_RawWorkspace.sources =
                                        std::move(cachedSources);
                                    m_RawWorkspace.sourceSetProjects =
                                        std::move(cachedProjects);
                                    m_RawWorkspaceScanSnapshot.sourcesPublished = true;
                                }
                                InvalidateRawWorkspaceGalleryPresentation();
                                RequestRawWorkspaceSimilarityRebuild();
                                });
                        }
                    }

                    auto previewSession = std::make_shared<
                        RawWorkspaceProgressivePreviewSession>();
                    std::vector<Stack::RawWorkspace::SourceRecord>
                        progressiveBatch;
                    progressiveBatch.reserve(kRawWorkspaceCatalogApplyBatchSize);
                    auto flushProgressiveBatch = [
                        this,
                        generation,
                        galleryBrowse,
                        &progressiveBatch,
                        previewSession
                    ](const Stack::RawWorkspace::ManagedLayout& layout) {
                        if (progressiveBatch.empty()) return true;
                        std::vector<Stack::RawWorkspace::SourceRecord> batch =
                            std::move(progressiveBatch);
                        progressiveBatch.clear();
                        progressiveBatch.reserve(kRawWorkspaceCatalogApplyBatchSize);
                        std::vector<Stack::RawWorkspace::SourceRecord>
                            quickSources;
                        quickSources.reserve(batch.size());
                        for (const auto& source : batch) {
                            if (!galleryBrowse && !source.browsePreview && !source.thumbnail.camera.bytes && source.thumbnail.status !=
                                Stack::RawWorkspace::ThumbnailStatus::Valid) {
                                quickSources.push_back(source);
                            }
                        }

                        if (!ProjectTasks().PostToMain([
                                this,
                                generation,
                                batch = std::move(batch)
                            ]() mutable {
                                {
                                    std::lock_guard<std::mutex> lock(
                                        m_RawWorkspaceScanMutex);
                                    if (generation !=
                                        m_RawWorkspaceScanGeneration) {
                                        return;
                                    }
                                    m_RawWorkspaceScanSnapshot.
                                        sourcesPublished = true;
                                }
                                // Index this main-thread snapshot once, rather
                                // than searching the entire catalog per source.
                                std::unordered_map<std::string, std::size_t> sourceIndices;
                                sourceIndices.reserve(m_RawWorkspace.sources.size() + batch.size());
                                for (std::size_t index = 0; index < m_RawWorkspace.sources.size(); ++index) {
                                    sourceIndices.emplace(m_RawWorkspace.sources[index].relativePathKey, index);
                                }
                                for (auto& source : batch) {
                                    const auto found = sourceIndices.find(source.relativePathKey);
                                    if (found == sourceIndices.end()) {
                                        sourceIndices.emplace(source.relativePathKey, m_RawWorkspace.sources.size());
                                        m_RawWorkspace.sources.push_back(
                                            std::move(source));
                                        continue;
                                    }
                                    auto* existing = &m_RawWorkspace.sources[found->second];
                                    if (existing->fingerprint == source.fingerprint || (existing->fingerprint.empty() && existing->browsePreview &&
                                        existing->absolutePath == source.absolutePath && existing->fileSizeBytes == source.fileSizeBytes &&
                                        existing->modifiedTimeTicks == source.modifiedTimeTicks)) {
                                        if(!source.thumbnail.camera.bytes) source.thumbnail.camera=existing->thumbnail.camera;
                                        source.project = std::move(existing->project);
                                        source.sourceSetProjectMemberships = std::move(existing->sourceSetProjectMemberships);
                                        if (!source.thumbnail.similarityDescriptor.IsValid())
                                            source.transientThumbnail.similarityDescriptor = existing->transientThumbnail.similarityDescriptor;
                                    }
                                    *existing = std::move(source);
                                }
                                // Normalize saved order once the authoritative scan includes every member.
                                InvalidateRawWorkspaceGalleryPresentation();
                                RequestRawWorkspaceSimilarityRebuild();
                            })) {
                            return false;
                        }

                        bool previewsSubmitted = true;
                        // Keep one job per uncached source so batching catalog
                        // publication does not serialize the quick RAW decodes.
                        for (auto& quickSource : quickSources) {
                            {
                                std::lock_guard<std::mutex> lock(previewSession->mutex);
                                ++previewSession->activeBatches;
                            }
                            const bool submittedPreview = ProjectTasks().Submit(
                                "Building previews",
                                [this, generation, layout, source = std::move(quickSource),
                                 previewSession]() mutable {
                                    try {
                                        const auto canceled = [this, generation]() {
                                            std::lock_guard<std::mutex> lock(m_RawWorkspaceScanMutex);
                                            return generation != m_RawWorkspaceScanGeneration;
                                        };
                                        if (!canceled()) {
                                            auto result = Stack::RawWorkspace::GenerateFastNeutralThumbnail(
                                                layout, source,
                                                Stack::RawWorkspace::kFastNeutralThumbnailMaxDimension,
                                                canceled);
                                            if (result.success) {
                                                ProjectTasks().PostToMain([
                                                    this, generation, sourceKey = source.relativePathKey,
                                                    thumbnail = std::move(result.thumbnail)
                                                ]() mutable {
                                                    {
                                                        std::lock_guard<std::mutex> lock(m_RawWorkspaceScanMutex);
                                                        if (generation != m_RawWorkspaceScanGeneration) return;
                                                    }
                                                    const auto found = std::find_if(
                                                        m_RawWorkspace.sources.begin(),
                                                        m_RawWorkspace.sources.end(),
                                                        [&](const auto& candidate) {
                                                            return candidate.relativePathKey == sourceKey;
                                                        });
                                                    if (found == m_RawWorkspace.sources.end()) return;
                                                    found->transientThumbnail = std::move(thumbnail);
                                                    InvalidateRawWorkspaceGalleryPresentation(false);
                                                    RequestRawWorkspaceSimilarityRebuild();
                                                });
                                            }
                                        }
                                    } catch (...) {
                                        // The durable pass retries after scan intake closes.
                                    }
                                    {
                                        std::lock_guard<std::mutex> lock(previewSession->mutex);
                                        --previewSession->activeBatches;
                                    }
                                    previewSession->completed.notify_all();
                                });
                            if (!submittedPreview) {
                                {
                                    std::lock_guard<std::mutex> lock(previewSession->mutex);
                                    --previewSession->activeBatches;
                                }
                                previewSession->completed.notify_all();
                            }
                            previewsSubmitted = submittedPreview && previewsSubmitted;
                        }
                        return previewsSubmitted;
                    };

                    bool firstSourcePublication = true;
                    auto lastSourcePublication = std::chrono::steady_clock::now();
                    auto sourceReady = [
                        galleryBrowse,
                        &updateProgress,
                        &progressiveBatch,
                        &flushProgressiveBatch,
                        &firstSourcePublication,
                        &lastSourcePublication,
                        &isScanCancelled
                    ](
                        const Stack::RawWorkspace::ManagedLayout& layout,
                        Stack::RawWorkspace::SourceRecord& source,
                        Stack::RawWorkspace::ScanProgress& progress) {
                        progress.stage = Stack::RawWorkspace::ScanProgress::
                            Stage::CheckingSavedPreviews;
                        if(galleryBrowse) Stack::RawWorkspace::RefreshGalleryBrowseMetadata(layout,source,isScanCancelled);
                        else Stack::RawWorkspace::ClassifyThumbnailMetadata(
                            layout,
                            source,
                            Stack::RawWorkspace::
                                kNeutralThumbnailMaxDimension);
                        source.browsePreview |= galleryBrowse && source.thumbnail.status != Stack::RawWorkspace::ThumbnailStatus::Valid;
                        ++progress.cachedPreviewsChecked;
                        updateProgress(progress);
                        progressiveBatch.push_back(source);
                        const auto now = std::chrono::steady_clock::now();
                        // Show the first source immediately. Later scanner
                        // yields combine ready records by count or elapsed time;
                        // scan completion flushes the final partial batch.
                        // Once all paths are visible, batch metadata changes to avoid
                        // rebuilding a large live grid for each verified original.
                        const int batchScale = galleryBrowse ? 4 : 1;
                        if (firstSourcePublication ||
                            progressiveBatch.size() >= kRawWorkspaceCatalogApplyBatchSize * batchScale ||
                            now - lastSourcePublication >= kRawWorkspaceCatalogPublishInterval * batchScale) {
                            if (!flushProgressiveBatch(layout)) {
                                throw std::runtime_error("Could not publish progressive RAW previews.");
                            }
                            firstSourcePublication = false;
                            lastSourcePublication = now;
                        }
                    };

                    auto reuseSourceIdentity = [
                        &reusableIdentities
                    ](Stack::RawWorkspace::SourceRecord& source) {
                        const auto cached = reusableIdentities.find(
                            source.relativePathKey);
                        if (cached == reusableIdentities.end() ||
                            cached->second.fileSizeBytes !=
                                source.fileSizeBytes ||
                            cached->second.modifiedTimeTicks !=
                                source.modifiedTimeTicks ||
                            cached->second.fingerprint.empty() ||
                            cached->second.algorithmVersion !=
                                Stack::RawWorkspace::
                                    kSourceIdentityAlgorithmVersion) {
                            return false;
                        }
                        source.fingerprint = cached->second.fingerprint;
                        source.sourceIdentityAlgorithmVersion =
                            cached->second.algorithmVersion;
                        source.captureTimestamp = cached->second.captureTimestamp;
                        source.captureMetadataChecked =
                            cached->second.captureMetadataChecked;
                        source.groupingMetadata = cached->second.groupingMetadata;
                        return true;
                    };

                    std::function<void(const std::vector<Stack::RawWorkspace::SourceRecord>&)> publishListing;
                    std::function<void(std::vector<Stack::RawWorkspace::SourceRecord>)> publishListingBatch;
                    if (galleryBrowse) publishListingBatch = [this, generation](auto batch) {
                        if (!ProjectTasks().PostToMain([this, generation, batch = std::move(batch)]() mutable {
                            {
                                std::lock_guard<std::mutex> lock(m_RawWorkspaceScanMutex);
                                if (generation != m_RawWorkspaceScanGeneration) return;
                                m_RawWorkspaceScanSnapshot.sourcesPublished = true;
                            }
                            // Append discoveries without dropping warm entries that the
                            // scanner has not reached. Reconcile removals only when the
                            // complete listing arrives. Index per batch, not per tile.
                            std::unordered_map<std::string, std::size_t> indices;
                            indices.reserve(m_RawWorkspace.sources.size() + batch.size());
                            for (std::size_t index = 0; index < m_RawWorkspace.sources.size(); ++index)
                                indices.emplace(m_RawWorkspace.sources[index].relativePathKey, index);
                            bool changed = false;
                            for (auto& source : batch) {
                                const auto found = indices.find(source.relativePathKey);
                                if (found == indices.end()) {
                                    indices.emplace(source.relativePathKey, m_RawWorkspace.sources.size());
                                    m_RawWorkspace.sources.push_back(std::move(source));
                                    changed = true;
                                } else {
                                    auto& previous = m_RawWorkspace.sources[found->second];
                                    if (previous.absolutePath != source.absolutePath ||
                                        previous.fileSizeBytes != source.fileSizeBytes ||
                                        previous.modifiedTimeTicks != source.modifiedTimeTicks) {
                                        previous = std::move(source);
                                        changed = true;
                                    } else if (previous.modifiedUnixSeconds == 0 && source.modifiedUnixSeconds != 0) {
                                        previous.modifiedUnixSeconds = source.modifiedUnixSeconds;
                                        changed = true;
                                    }
                                }
                            }
                            if (changed) InvalidateRawWorkspaceGalleryPresentation();
                        })) throw std::runtime_error("Could not publish discovered Gallery images.");
                    };
                    if (galleryBrowse) publishListing = [this, generation, workspaceRoot, &isScanCancelled](const auto& sources) {
                        // Discover manifests before hashing every original. These
                        // path/size associations are browsing hints, not asset
                        // verification or permission to process a source.
                        auto listed = sources;
                        std::vector<Stack::RawWorkspace::SourceSetProjectCatalogEntry> projects;
                        if (!Stack::RawWorkspace::DiscoverWorkspaceProjects(
                                Stack::RawWorkspace::BuildGalleryLayout(workspaceRoot),
                                listed, projects, isScanCancelled, nullptr,
                                Stack::RawWorkspace::ProjectDiscoveryMode::BrowseListing)) {
                            if (!isScanCancelled())
                                throw std::runtime_error("Could not discover saved projects.");
                            return;
                        }
                        if (!ProjectTasks().PostToMain([this, generation, listed = std::move(listed),
                                projects = std::move(projects)]() mutable {
                            {
                                std::lock_guard<std::mutex> lock(m_RawWorkspaceScanMutex);
                                if (generation != m_RawWorkspaceScanGeneration) return;
                                m_RawWorkspaceScanSnapshot.sourcesPublished = true;
                            }
                            // Keep warm metadata and completed textures while exposing newly added paths immediately.
                            std::unordered_map<std::string, Stack::RawWorkspace::SourceRecord*> previous;
                            previous.reserve(m_RawWorkspace.sources.size());
                            for (auto& source : m_RawWorkspace.sources) previous.emplace(source.relativePathKey, &source);
                            for (auto& source : listed) {
                                const auto old = previous.find(source.relativePathKey);
                                if (old != previous.end() && old->second->absolutePath == source.absolutePath &&
                                    old->second->fileSizeBytes == source.fileSizeBytes && old->second->modifiedTimeTicks == source.modifiedTimeTicks)
                                {
                                    auto memberships = std::move(source.sourceSetProjectMemberships);
                                    source = std::move(*old->second);
                                    source.sourceSetProjectMemberships = std::move(memberships);
                                }
                            }
                            m_RawWorkspace.sources = std::move(listed);
                            m_RawWorkspace.sourceSetProjects = std::move(projects);
                            InvalidateRawWorkspaceGalleryPresentation();
                        })) throw std::runtime_error("Could not publish the Gallery file list.");
                    };
                    Stack::RawWorkspace::ScanResult result =
                        Stack::RawWorkspace::ScanWorkspace(
                            workspaceRoot,
                            isRawPath,
                            updateProgress,
                            isScanCancelled,
                            sourceReady,
                            reuseSourceIdentity, galleryBrowse, std::move(publishListing), std::move(publishListingBatch));

                    if (!flushProgressiveBatch(result.layout) &&
                        !isScanCancelled()) {
                        markScanFailed(
                            "Could not queue progressive RAW previews.");
                        return;
                    }
                    if (result.success) {
                        std::unique_lock<std::mutex> previewLock(
                            previewSession->mutex);
                        previewSession->completed.wait(
                            previewLock,
                            [&]() {
                                return previewSession->activeBatches == 0;
                            });
                    }

                    if (result.success) {
                        {
                            std::lock_guard<std::mutex> lock(
                                m_RawWorkspaceScanMutex);
                            if (generation == m_RawWorkspaceScanGeneration) {
                                m_RawWorkspaceScanSnapshot.state =
                                    Async::TaskState::Applying;
                                m_RawWorkspaceScanSnapshot.progress =
                                    result.progress;
                                m_RawWorkspaceScanSnapshot.progress.stage =
                                    Stack::RawWorkspace::ScanProgress::Stage::
                                        DiscoveringProjects;
                                m_RawWorkspaceScanSnapshot.statusText =
                                    "Discovering saved projects...";
                            }
                        }
                        if (!Stack::RawWorkspace::DiscoverWorkspaceProjects(
                                result.layout,
                                result.sources,
                                result.sourceSetProjects,
                                isScanCancelled, &result.bracketMasters)) {
                            if (!isScanCancelled()) {
                                markScanFailed(
                                    "Could not discover saved projects.");
                            }
                            return;
                        }
                    }

                    if (isScanCancelled()) {
                        return;
                    }

                    const bool published = ProjectTasks().PostToMain([
                        this,
                        generation,
                        result = std::move(result)
                    ]() mutable {
                        try {
                            {
                                std::lock_guard<std::mutex> lock(
                                    m_RawWorkspaceScanMutex);
                                if (generation != m_RawWorkspaceScanGeneration) {
                                    return;
                                }
                                m_RawWorkspaceScanSnapshot.state =
                                    Async::TaskState::Applying;
                                m_RawWorkspaceScanSnapshot.progress =
                                    result.progress;
                                m_RawWorkspaceScanSnapshot.progress.stage =
                                    Stack::RawWorkspace::ScanProgress::Stage::
                                        ApplyingCatalog;
                                m_RawWorkspaceScanSnapshot.statusText =
                                    "Applying Workspace scan...";
                            }

                            if (!result.success) {
                                std::lock_guard<std::mutex> lock(
                                    m_RawWorkspaceScanMutex);
                                m_RawWorkspaceScanSnapshot.state =
                                    Async::TaskState::Failed;
                                m_RawWorkspaceScanSnapshot.errorMessage =
                                    result.errorMessage.empty()
                                    ? "Failed to scan Workspace."
                                    : result.errorMessage;
                                m_RawWorkspaceScanSnapshot.statusText =
                                    m_RawWorkspaceScanSnapshot.errorMessage;
                                return;
                            }

                            m_RawWorkspace.workspaceRoot =
                                result.layout.workspaceRoot;
                            std::unordered_map<
                                std::string,
                                const Stack::RawWorkspace::SourceRecord*>
                                publishedSources;
                            publishedSources.reserve(
                                m_RawWorkspace.sources.size());
                            for (const Stack::RawWorkspace::SourceRecord& source :
                                 m_RawWorkspace.sources) {
                                publishedSources.emplace(source.relativePathKey, &source);
                            }
                            for (Stack::RawWorkspace::SourceRecord& source :
                                 result.sources) {
                                const auto published = publishedSources.find(source.relativePathKey);
                                if (published != publishedSources.end()) {
                                    const Stack::RawWorkspace::SourceRecord* previous =
                                        m_PinnedRawWorkspaceSource.has_value() &&
                                                m_PinnedRawWorkspaceSource->relativePathKey == source.relativePathKey
                                            ? &*m_PinnedRawWorkspaceSource : published->second;
                                    const bool samePublishedSource = !source.fingerprint.empty() &&
                                        published->second->fingerprint == source.fingerprint;
                                    if (samePublishedSource && !source.thumbnail.camera.bytes &&
                                        std::max(
                                            published->second->thumbnail.width,
                                            published->second->thumbnail.height) ==
                                            Stack::RawWorkspace::
                                                kNeutralThumbnailMaxDimension) {
                                        source.thumbnail = published->second->thumbnail;
                                    }
                                    if (samePublishedSource &&
                                        !(source.thumbnail.camera.bytes && source.thumbnail.similarityDescriptor.IsValid())) {
                                        source.transientThumbnail =
                                            published->second->transientThumbnail;
                                    }
                                    if (previous != nullptr && !source.fingerprint.empty() && previous->fingerprint == source.fingerprint &&
                                        previous->project.status !=
                                            Stack::RawWorkspace::ProjectStatus::
                                                NoProject &&
                                        source.project.status ==
                                            Stack::RawWorkspace::ProjectStatus::
                                                NoProject) {
                                        source.project = previous->project;
                                    }
                                    // Project discovery owns these derived
                                    // relationships and verified output flags.
                                    // Warm memberships cannot override it. A
                                    // later save publishes another refresh.
                                }
                            }
                            m_RawWorkspace.nestedClosets = std::move(result.nestedClosets);
                            m_RawWorkspace.sources = std::move(result.sources);
                            m_RawWorkspace.sourceSetProjects =
                                std::move(result.sourceSetProjects);
                            RememberRawWorkspaceFolderCards(true);
                            NormalizeRawWorkspaceFilmstripOrganization();
                            {
                                std::lock_guard<std::mutex> lock(
                                    m_RawWorkspaceScanMutex);
                                m_RawWorkspaceScanSnapshot.sourcesPublished = true;
                            }
                            const auto projectStillExists = [&](const std::filesystem::path& path) {
                                return !path.empty() && std::any_of(
                                    m_RawWorkspace.sourceSetProjects.begin(),
                                    m_RawWorkspace.sourceSetProjects.end(),
                                    [&](const Stack::RawWorkspace::SourceSetProjectCatalogEntry& project) {
                                        return project.absolutePath.lexically_normal() ==
                                            path.lexically_normal();
                                    });
                            };
                            m_RawWorkspaceLabSelectedProjectPaths.erase(
                                std::remove_if(
                                    m_RawWorkspaceLabSelectedProjectPaths.begin(),
                                    m_RawWorkspaceLabSelectedProjectPaths.end(),
                                    [&](const std::filesystem::path& path) {
                                        return !projectStillExists(path);
                                    }),
                                m_RawWorkspaceLabSelectedProjectPaths.end());
                            if (!projectStillExists(
                                    m_RawWorkspaceLabFocusedProjectPath)) {
                                m_RawWorkspaceLabFocusedProjectPath.clear();
                                m_RawWorkspaceLabFocusedProjectName.clear();
                            }
                            if (!projectStillExists(
                                    m_RawWorkspaceLabProjectSelectionAnchor)) {
                                m_RawWorkspaceLabProjectSelectionAnchor.clear();
                            }
                            m_RawWorkspace.selectedSourceKeys.erase(
                                std::remove_if(
                                    m_RawWorkspace.selectedSourceKeys.begin(),
                                    m_RawWorkspace.selectedSourceKeys.end(),
                                    [&](const std::string& selectedKey) {
                                    return std::none_of(
                                        m_RawWorkspace.sources.begin(),
                                        m_RawWorkspace.sources.end(),
                                        [&](const Stack::RawWorkspace::SourceRecord& source) {
                                            return source.relativePathKey == selectedKey;
                                        });
                                    }),
                                m_RawWorkspace.selectedSourceKeys.end());
                            Stack::RawWorkspace::AddRecentWorkspace(
                                m_RawWorkspace,
                                m_RawWorkspace.workspaceRoot);

                            // Navigation during the scan owns focus, including an explicit
                            // clear when selecting a project. Never revive launch-time focus.
                            const std::string latestSelection =
                                m_RawWorkspace.selectedSourceKey;
                            bool restoredSelection =
                                !latestSelection.empty() &&
                                Stack::RawWorkspace::SelectSourceByKey(
                                    m_RawWorkspace,
                                    latestSelection);
                            if (!restoredSelection &&
                                IsRawWorkspaceProjectActive() &&
                                !m_Project->rawSourceKey.empty() &&
                                FindRawWorkspaceSourceByKey(
                                    m_Project->rawSourceKey) != nullptr) {
                                // The active project may now be backed only by
                                // its immutable managed asset. Folder rescans
                                // must not clear the selection that owns the
                                // live editing surface.
                                m_RawWorkspace.selectedSourceKey =
                                    m_Project->rawSourceKey;
                                restoredSelection = true;
                            }
                            if (!restoredSelection) {
                                m_RawWorkspace.selectedSourceKey.clear();
                            }
                            m_RawWorkspacePreviewStageFailureSourceKey.clear();
                            InvalidateRawWorkspaceGalleryPresentation();
                            RequestRawWorkspaceSimilarityRebuild();

                            PersistRawWorkspaceCatalog();
                            SaveRawWorkspaceAppState();
                            if (!m_PermanentGalleryWorkspace) RequestRawWorkspaceThumbnailGeneration();

                            std::lock_guard<std::mutex> lock(
                                m_RawWorkspaceScanMutex);
                            m_RawWorkspaceScanSnapshot.state =
                                Async::TaskState::Idle;
                            m_RawWorkspaceScanSnapshot.completedSuccessfully =
                                true;
                            m_RawWorkspaceScanSnapshot.progress =
                                result.progress;
                            m_RawWorkspaceScanSnapshot.statusText =
                                result.progress.statusText.empty()
                                ? "Workspace ready."
                                : result.progress.statusText;
                        } catch (...) {
                            std::lock_guard<std::mutex> lock(
                                m_RawWorkspaceScanMutex);
                            if (generation == m_RawWorkspaceScanGeneration) {
                                m_RawWorkspaceScanSnapshot.state =
                                    Async::TaskState::Failed;
                                SetRawWorkspaceStatusNoThrow(
                                    m_RawWorkspaceScanSnapshot.errorMessage,
                                    "Failed to apply the Workspace scan.");
                                SetRawWorkspaceStatusNoThrow(
                                    m_RawWorkspaceScanSnapshot.statusText,
                                    "Failed to apply the Workspace scan.");
                            }
                        }
                    });
                    if (!published) {
                        markScanFailed(
                            "Could not publish the completed Workspace scan.");
                    }
                } catch (...) {
                    markScanFailed("Failed to scan Workspace.");
                }
            });
    } catch (...) {
        submitted = false;
    }
    if (!submitted) {
        std::lock_guard<std::mutex> lock(m_RawWorkspaceScanMutex);
        if (generation == m_RawWorkspaceScanGeneration) {
            m_RawWorkspaceScanSnapshot.state = Async::TaskState::Failed;
            SetRawWorkspaceStatusNoThrow(
                m_RawWorkspaceScanSnapshot.errorMessage,
                "Could not queue the Workspace scan.");
            SetRawWorkspaceStatusNoThrow(
                m_RawWorkspaceScanSnapshot.statusText,
                "Could not queue the Workspace scan.");
        }
    }
}

void EditorModule::RequestRawWorkspaceThumbnailGeneration() {
    try {
        RequestRawWorkspaceThumbnailGenerationImpl();
    } catch (...) {
        for (Stack::RawWorkspace::SourceRecord& source : m_RawWorkspace.sources) {
            if (source.thumbnail.status == Stack::RawWorkspace::ThumbnailStatus::Queued ||
                source.thumbnail.status == Stack::RawWorkspace::ThumbnailStatus::Generating) {
                source.thumbnail.status = Stack::RawWorkspace::ThumbnailStatus::Failed;
            }
            if (source.browsePreview || source.thumbnail.camera.bytes) source.transientThumbnail.similarityDescriptor = {};
        }
        RequestRawWorkspaceSimilarityRebuild();
        std::lock_guard<std::mutex> lock(m_RawWorkspaceThumbnailMutex);
        const std::uint64_t generation = ++m_RawWorkspaceThumbnailGeneration;
        m_RawWorkspaceThumbnailSnapshot = {};
        m_RawWorkspaceThumbnailSnapshot.generation = generation;
        m_RawWorkspaceThumbnailSnapshot.state = Async::TaskState::Failed;
        m_RawWorkspaceThumbnailScheduler.Clear();
        m_RawWorkspaceThumbnailWorkerActive = false;
        SetRawWorkspaceStatusNoThrow(
            m_RawWorkspaceThumbnailSnapshot.statusText,
            "Could not prepare RAW thumbnail generation.");
    }
}

void EditorModule::FailRawWorkspaceThumbnailGeneration(
    std::uint64_t generation,
    const std::vector<std::pair<std::size_t, std::string>>& pendingSources,
    const char* message) {
    {
        std::lock_guard<std::mutex> lock(m_RawWorkspaceThumbnailMutex);
        if (generation != m_RawWorkspaceThumbnailGeneration) {
            return;
        }
    }
    for (const auto& [sourceIndex, sourceKey] : pendingSources) {
        (void)sourceIndex;
        auto found = std::find_if(
            m_RawWorkspace.sources.begin(),
            m_RawWorkspace.sources.end(),
            [&](const auto& source) {
                return source.relativePathKey == sourceKey;
            });
        if (found == m_RawWorkspace.sources.end()) continue;
        Stack::RawWorkspace::SourceRecord& source = *found;
        if (
            (source.thumbnail.status !=
                 Stack::RawWorkspace::ThumbnailStatus::Queued &&
             source.thumbnail.status !=
                 Stack::RawWorkspace::ThumbnailStatus::Generating)) {
            continue;
        }
        source.thumbnail.status = Stack::RawWorkspace::ThumbnailStatus::Failed;
        if (source.browsePreview || source.thumbnail.camera.bytes) source.transientThumbnail.similarityDescriptor = {};
        SetRawWorkspaceStatusNoThrow(source.thumbnail.errorMessage, message);
    }

    Stack::RawWorkspace::ThumbnailProgress failedProgress;
    try {
        failedProgress =
            Stack::RawWorkspace::BuildThumbnailProgress(m_RawWorkspace.sources);
    } catch (...) {
    }
    {
        std::lock_guard<std::mutex> lock(m_RawWorkspaceThumbnailMutex);
        if (generation != m_RawWorkspaceThumbnailGeneration) {
            return;
        }
        m_RawWorkspaceThumbnailScheduler.Clear();
        m_RawWorkspaceThumbnailWorkerActive = false;
        m_RawWorkspaceThumbnailSnapshot.state = Async::TaskState::Failed;
        m_RawWorkspaceThumbnailSnapshot.progress = std::move(failedProgress);
        SetRawWorkspaceStatusNoThrow(
            m_RawWorkspaceThumbnailSnapshot.statusText,
            message);
    }
    InvalidateRawWorkspaceGalleryPresentation(false);
    RequestRawWorkspaceSimilarityRebuild();
    try {
        PersistRawWorkspaceCatalog();
    } catch (...) {
    }
}

void EditorModule::RequestRawWorkspaceThumbnailGenerationImpl() {
    // Permanent Gallery pixels are demand-driven and use the bounded local
    // tile cache. Never start a second catalog-wide RAW generation pass.
    if(m_PermanentGalleryWorkspace)return;
    if (m_RawWorkspace.workspaceRoot.empty() || m_RawWorkspace.sources.empty()) {
        std::lock_guard<std::mutex> lock(m_RawWorkspaceThumbnailMutex);
        ++m_RawWorkspaceThumbnailGeneration;
        m_RawWorkspaceThumbnailSnapshot = {};
        m_RawWorkspaceThumbnailSnapshot.progress = Stack::RawWorkspace::BuildThumbnailProgress(m_RawWorkspace.sources);
        m_RawWorkspaceThumbnailSnapshot.statusText = m_RawWorkspaceThumbnailSnapshot.progress.statusText;
        m_RawWorkspaceThumbnailScheduler.Clear();
        m_RawWorkspaceThumbnailWorkerActive = false;
        InvalidateRawWorkspaceGalleryPresentation(false);
        return;
    }

    const Stack::RawWorkspace::ManagedLayout layout =
        Stack::RawWorkspace::BuildGalleryLayout(m_RawWorkspace.workspaceRoot);
    std::vector<RawWorkspaceThumbnailWorkItem> pending;
    std::vector<RawWorkspaceThumbnailWorkItem> quickPending;
    pending.reserve(m_RawWorkspace.sources.size());
    for (std::size_t sourceIndex = 0; sourceIndex < m_RawWorkspace.sources.size(); ++sourceIndex) {
        Stack::RawWorkspace::SourceRecord& source = m_RawWorkspace.sources[sourceIndex];
        if (source.thumbnail.status == Stack::RawWorkspace::ThumbnailStatus::Missing ||
            source.thumbnail.status == Stack::RawWorkspace::ThumbnailStatus::Stale ||
            source.thumbnail.status == Stack::RawWorkspace::ThumbnailStatus::Queued ||
            source.thumbnail.status == Stack::RawWorkspace::ThumbnailStatus::Generating) {
            source.thumbnail.status = Stack::RawWorkspace::ThumbnailStatus::Queued;
            source.thumbnail.errorMessage.clear();
            RawWorkspaceThumbnailWorkItem workItem{
                sourceIndex,
                source.absolutePath,
                source.relativePath,
                source.relativePathKey,
                source.fileName,
                source.stem,
                source.extension,
                source.parentFolderKey,
                source.fileSizeBytes,
                source.modifiedTimeTicks,
                source.fingerprint,
                Stack::RawWorkspace::ResolveSourceWorkspaceRoot(source, m_RawWorkspace.workspaceRoot),
                source.sourceRelativePathKey,
                source.thumbnail.camera,
            };
            pending.push_back(workItem);
            if (!m_PermanentGalleryWorkspace && !source.browsePreview && !source.thumbnail.camera.bytes && source.transientThumbnail.status !=
                Stack::RawWorkspace::ThumbnailStatus::Ready) {
                source.transientThumbnail = {};
                quickPending.push_back(std::move(workItem));
            }
        }
    }
    if (!pending.empty()) {
        InvalidateRawWorkspaceGalleryPresentation(false);
    }

    Stack::RawWorkspace::ThumbnailProgress initialProgress =
        Stack::RawWorkspace::BuildThumbnailProgress(m_RawWorkspace.sources);
    initialProgress.intakeComplete = true;

    std::uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(m_RawWorkspaceThumbnailMutex);
        generation = ++m_RawWorkspaceThumbnailGeneration;
        m_RawWorkspaceThumbnailSnapshot = {};
        m_RawWorkspaceThumbnailSnapshot.generation = generation;
        m_RawWorkspaceThumbnailSnapshot.progress = initialProgress;
        m_RawWorkspaceThumbnailSnapshot.statusText = initialProgress.statusText;
        m_RawWorkspaceThumbnailSnapshot.state = pending.empty()
            ? Async::TaskState::Idle
            : Async::TaskState::Queued;
    }

    if (pending.empty()) {
        if (!m_RawWorkspace.allSourceFolders)
            Stack::RawWorkspace::RemoveTransientThumbnailCache(layout);
        for (Stack::RawWorkspace::SourceRecord& source : m_RawWorkspace.sources) {
            source.transientThumbnail = {};
        }
        PersistRawWorkspaceCatalog();
        return;
    }

    std::vector<std::pair<std::size_t, std::string>> pendingSources;
    pendingSources.reserve(pending.size());
    for (const RawWorkspaceThumbnailWorkItem& item : pending) {
        pendingSources.emplace_back(item.sourceIndex, item.sourceKey);
    }

    PersistRawWorkspaceCatalog();

    {
        std::lock_guard<std::mutex> lock(m_RawWorkspaceThumbnailMutex);
        m_RawWorkspaceThumbnailScheduler.Reset(std::move(quickPending));
        m_RawWorkspaceThumbnailWorkerActive = true;
    }

    bool submitted = false;
    try {
        submitted = ProjectTasks().Submit("Building previews", 
            [
                this,
                generation,
                layout,
                initialProgress,
                pendingSources,
                finalWorkItems = std::move(pending)
            ]() mutable {
        auto markWorkerFailed = [this, generation](const char* message) noexcept {
            try {
                std::lock_guard<std::mutex> lock(m_RawWorkspaceThumbnailMutex);
                if (generation != m_RawWorkspaceThumbnailGeneration) {
                    return;
                }
                m_RawWorkspaceThumbnailScheduler.Clear();
                m_RawWorkspaceThumbnailWorkerActive = false;
                m_RawWorkspaceThumbnailSnapshot.state = Async::TaskState::Failed;
                SetRawWorkspaceStatusNoThrow(
                    m_RawWorkspaceThumbnailSnapshot.statusText,
                    message);
            } catch (...) {
            }
        };
        auto publishFailure = [this, generation, &pendingSources](
                                  const char* message) {
            return ProjectTasks().PostToMain([
                this,
                generation,
                pendingSources,
                message
            ]() {
                FailRawWorkspaceThumbnailGeneration(
                    generation,
                    pendingSources,
                    message);
            });
        };
        try {
        const int pendingTotal = static_cast<int>(pendingSources.size());
        Stack::RawWorkspace::ThumbnailProgress progress = initialProgress;
        progress.completed = 0;
        progress.failed = 0;
        progress.queued = pendingTotal;
        std::vector<RawWorkspaceThumbnailUpdate> thumbnailUpdates;
        thumbnailUpdates.reserve(kRawWorkspaceThumbnailApplyBatchSize);
        auto lastThumbnailPublication = std::chrono::steady_clock::now();

        auto updateProgress = [&](const std::string& item, bool transientPreview) {
            progress.currentItem = item;
            progress.statusText = item.empty()
                ? (transientPreview
                    ? "Preparing quick RAW previews..."
                    : "Rendering high-quality RAW thumbnails...")
                : (transientPreview
                    ? "Preparing quick preview for " + item
                    : "Rendering high-quality thumbnail for " + item);
            std::lock_guard<std::mutex> lock(m_RawWorkspaceThumbnailMutex);
            if (generation != m_RawWorkspaceThumbnailGeneration) {
                return;
            }
            m_RawWorkspaceThumbnailSnapshot.state = Async::TaskState::Running;
            m_RawWorkspaceThumbnailSnapshot.progress = progress;
            m_RawWorkspaceThumbnailSnapshot.statusText = progress.statusText;
        };
        auto flushThumbnailUpdates = [&]() {
            if (thumbnailUpdates.empty()) {
                return true;
            }
            std::vector<RawWorkspaceThumbnailUpdate> updates = std::move(thumbnailUpdates);
            thumbnailUpdates.clear();
            thumbnailUpdates.reserve(kRawWorkspaceThumbnailApplyBatchSize);
            lastThumbnailPublication = std::chrono::steady_clock::now();

            return ProjectTasks().PostToMain([
                this,
                generation,
                updates = std::move(updates)
            ]() mutable {
                {
                    std::lock_guard<std::mutex> lock(m_RawWorkspaceThumbnailMutex);
                    if (generation != m_RawWorkspaceThumbnailGeneration) {
                        return;
                    }
                }

                bool anyThumbnailUpdated = false;
                bool anyPersistentThumbnailUpdated = false;
                for (RawWorkspaceThumbnailUpdate& update : updates) {
                    auto& sources = m_RawWorkspace.sources;
                    const bool indexMatches = update.sourceIndex < sources.size() &&
                        sources[update.sourceIndex].relativePathKey == update.sourceKey;
                    auto source = indexMatches ? sources.begin() + update.sourceIndex :
                        std::find_if(sources.begin(), sources.end(),
                            [&](const auto& candidate) { return candidate.relativePathKey == update.sourceKey; });
                    if (source != sources.end()) {
                        if (update.transientPreview) {
                            source->transientThumbnail =
                                std::move(update.thumbnail);
                        } else {
                            if (source->browsePreview || source->thumbnail.camera.bytes)
                                source->transientThumbnail.similarityDescriptor = {};
                            source->thumbnail =
                                std::move(update.thumbnail);
                            anyPersistentThumbnailUpdated = true;
                        }
                        UpdateRawWorkspaceFolderCardThumbnail(*source);
                        anyThumbnailUpdated = true;
                    }
                }
                if (anyThumbnailUpdated) {
                    InvalidateRawWorkspaceGalleryPresentation(false);
                    RequestRawWorkspaceSimilarityRebuild();
                }
                if (anyPersistentThumbnailUpdated && !m_RawWorkspace.allSourceFolders) {
                    m_RawWorkspaceCatalogPersistGeneration.fetch_add(1, std::memory_order_relaxed);
                    m_RawWorkspaceCatalogPersistDirty = true;
                    m_RawWorkspaceCatalogPersistDirtyTime = RawWorkspaceClockSeconds();
                }
                });
        };

        auto makeSourceRecord = [](
                                    const RawWorkspaceThumbnailWorkItem& item) {
            Stack::RawWorkspace::SourceRecord source;
            source.absolutePath = item.absolutePath;
            source.relativePath = item.relativePath;
            source.relativePathKey = item.sourceKey;
            source.fileName = item.fileName;
            source.stem = item.stem;
            source.extension = item.extension;
            source.parentFolderKey = item.parentFolderKey;
            source.fileSizeBytes = item.fileSizeBytes;
            source.modifiedTimeTicks = item.modifiedTimeTicks;
            source.fingerprint = item.fingerprint;
            source.sourceWorkspaceRoot = item.sourceWorkspaceRoot;
            source.sourceRelativePathKey = item.sourceRelativePathKey;
            source.thumbnail.camera = item.camera;
            return Stack::RawWorkspace::NativeSourceRecord(source);
        };

        bool generationStillCurrent = true;
        auto runThumbnailPass = [&](bool transientPreview) {
            while (true) {
                RawWorkspaceThumbnailWorkItem item;
                {
                    std::lock_guard<std::mutex> lock(
                        m_RawWorkspaceThumbnailMutex);
                    if (generation != m_RawWorkspaceThumbnailGeneration) {
                        generationStillCurrent = false;
                        break;
                    }
                    if (m_RawWorkspaceThumbnailScheduler.Empty() ||
                        !m_RawWorkspaceThumbnailScheduler.TryTakeNext(item)) {
                        break;
                    }
                }

                const Stack::RawWorkspace::SourceRecord source =
                    makeSourceRecord(item);
                updateProgress(source.fileName, transientPreview);
                const auto canceled = [this, generation]() {
                    std::lock_guard<std::mutex> lock(
                        m_RawWorkspaceThumbnailMutex);
                    return generation != m_RawWorkspaceThumbnailGeneration;
                };
                const auto sourceLayout = item.sourceWorkspaceRoot.empty() || item.sourceWorkspaceRoot == layout.workspaceRoot
                    ? layout : Stack::RawWorkspace::BuildGalleryLayout(item.sourceWorkspaceRoot);
                Stack::RawWorkspace::ThumbnailGenerationResult result =
                    transientPreview
                    ? Stack::RawWorkspace::GenerateFastNeutralThumbnail(
                          sourceLayout,
                          source,
                          Stack::RawWorkspace::kFastNeutralThumbnailMaxDimension,
                          canceled)
                    : Stack::RawWorkspace::GenerateNeutralThumbnail(
                          sourceLayout,
                          source,
                          Stack::RawWorkspace::kNeutralThumbnailMaxDimension,
                          canceled);
                {
                    std::lock_guard<std::mutex> lock(
                        m_RawWorkspaceThumbnailMutex);
                    if (generation != m_RawWorkspaceThumbnailGeneration) {
                        generationStillCurrent = false;
                        break;
                    }
                }
                if (!transientPreview) {
                    if (result.success) {
                        ++progress.completed;
                    } else {
                        ++progress.failed;
                    }
                    progress.queued = std::max(
                        0,
                        pendingTotal - progress.completed - progress.failed);
                }

                thumbnailUpdates.push_back(RawWorkspaceThumbnailUpdate{
                    item.sourceIndex,
                    item.sourceKey,
                    std::move(result.thumbnail),
                    transientPreview,
                });
                if (thumbnailUpdates.size() >= kRawWorkspaceThumbnailApplyBatchSize ||
                    std::chrono::steady_clock::now() - lastThumbnailPublication >= std::chrono::milliseconds(200)) {
                    if (!flushThumbnailUpdates()) {
                        return false;
                    }
                }
            }
            return !generationStillCurrent || flushThumbnailUpdates();
        };

        // Complete the lightweight pass for the folder before beginning the
        // more expensive area-sampled render. This keeps the filmstrip useful
        // while the durable high-quality cache is filled in the background.
        if (!runThumbnailPass(true)) {
            markWorkerFailed("Could not publish quick RAW previews.");
            return;
        }
        if (!generationStillCurrent) {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(m_RawWorkspaceThumbnailMutex);
            if (generation != m_RawWorkspaceThumbnailGeneration) {
                return;
            }
            m_RawWorkspaceThumbnailScheduler.Reset(
                std::move(finalWorkItems));
        }
        if (!runThumbnailPass(false)) {
            markWorkerFailed(
                "Could not publish high-quality RAW thumbnails.");
            return;
        }
        if (!generationStillCurrent) {
            return;
        }

        {
            std::lock_guard<std::mutex> lock(m_RawWorkspaceThumbnailMutex);
            if (generation == m_RawWorkspaceThumbnailGeneration) {
                m_RawWorkspaceThumbnailScheduler.Clear();
                m_RawWorkspaceThumbnailWorkerActive = false;
            }
        }

        progress.currentItem.clear();
        const bool highQualityPassComplete = progress.failed == 0;
        progress.statusText = highQualityPassComplete
            ? "High-quality RAW thumbnails are ready."
            : "RAW thumbnails finished with errors; quick previews were kept.";
        if (!ProjectTasks().PostToMain(
                [
                    this,
                    generation,
                    progress,
                    highQualityPassComplete,
                    layout
                ]() mutable {
            {
                std::lock_guard<std::mutex> lock(m_RawWorkspaceThumbnailMutex);
                if (generation != m_RawWorkspaceThumbnailGeneration) {
                    return;
                }
                m_RawWorkspaceThumbnailSnapshot.state = Async::TaskState::Idle;
                m_RawWorkspaceThumbnailSnapshot.progress = progress;
                m_RawWorkspaceThumbnailSnapshot.statusText = progress.statusText;
            }
            if (highQualityPassComplete && !m_RawWorkspace.allSourceFolders &&
                Stack::RawWorkspace::RemoveTransientThumbnailCache(layout)) {
                for (Stack::RawWorkspace::SourceRecord& source :
                     m_RawWorkspace.sources) {
                    source.transientThumbnail = {};
                }
            }
            PersistRawWorkspaceCatalog();
        })) {
            markWorkerFailed(
                "Could not publish RAW thumbnail generation completion.");
        }
        } catch (...) {
            markWorkerFailed("RAW thumbnail generation failed.");
            try {
                publishFailure("RAW thumbnail generation failed.");
            } catch (...) {
            }
        }
            });
    } catch (...) {
        submitted = false;
    }
    if (!submitted) {
        {
            std::lock_guard<std::mutex> lock(m_RawWorkspaceThumbnailMutex);
            m_RawWorkspaceThumbnailScheduler.Clear();
            m_RawWorkspaceThumbnailWorkerActive = false;
        }
        FailRawWorkspaceThumbnailGeneration(
            generation,
            pendingSources,
            "Could not queue RAW thumbnail generation.");
    }
}

void EditorModule::ClearRawWorkspace() {
    m_GalleryDiscoveryGeneration = 0;
    ++m_RawWorkspaceFolderOpenGeneration;
    RememberRawWorkspaceFolderCards();
    m_RawWorkspace.allSourceFolders = false;
    PreserveActiveRawProjectSourceForLibraryNavigation();
    ResetRawWorkspaceSimilarityStacks();
    m_RawWorkspace.workspaceRoot.clear();
    if (m_RawWorkspaceFolderChangedHandler) m_RawWorkspaceFolderChangedHandler({});
    m_RawWorkspace.sources.clear();
    m_RawWorkspace.selectedSourceKey.clear();
    m_RawWorkspace.selectedSourceKeys.clear();
    m_RawWorkspace.sourceSetProjects.clear();
    m_RawWorkspaceLabSelectedProjectPaths.clear();
    m_RawWorkspaceLabFocusedProjectPath.clear();
    m_RawWorkspaceLabFocusedProjectName.clear();
    m_RawWorkspaceLabProjectSelectionAnchor.clear();
    InvalidateRawWorkspaceGalleryPresentation();
    m_RawWorkspacePreviewStageFailureSourceKey.clear();
    m_RawWorkspaceRecipePreviewCache.clear();
    m_RawWorkspacePreviewStageQueued = false;
    m_RawWorkspacePreviewStageSourceKey.clear();
    m_RawWorkspacePreviewStageQueuedFrame = -1;
    if (!IsRawWorkspaceProjectActive()) {
        ResetRawWorkspaceAutoBaseState();
    }
    ClearRawWorkspaceThumbnailTextures();
    ResetRawWorkspaceCatalogPersistState();
    SaveRawWorkspaceAppState();

    std::lock_guard<std::mutex> lock(m_RawWorkspaceScanMutex);
    ++m_RawWorkspaceScanGeneration;
    m_RawWorkspaceScanSnapshot = {};
    {
        std::lock_guard<std::mutex> thumbnailLock(m_RawWorkspaceThumbnailMutex);
        ++m_RawWorkspaceThumbnailGeneration;
        m_RawWorkspaceThumbnailSnapshot = {};
    }
}

void EditorModule::SelectRawWorkspaceSource(const std::string& sourceKey) {
    const bool explicitReplacement =
        sourceKey == m_RawWorkspaceExplicitReplacementSourceKey;
    if (!m_RawWorkspaceRootTabActive ||
        (m_RawWorkspaceLockedByEditorProject && !explicitReplacement)) {
        return;
    }
    // Gallery browsing is selection-only while an editing project is active.
    // It must never unload, replace, or implicitly switch the project session.
    if (IsRawWorkspaceProjectActive() &&
        sourceKey != m_Project->rawSourceKey &&
        !explicitReplacement) {
        if (Stack::RawWorkspace::SelectSourceByKey(m_RawWorkspace, sourceKey)) {
            InvalidateRawWorkspaceGalleryPresentation(false);
            PersistRawWorkspaceCatalog();
            SaveRawWorkspaceAppState();
        }
        return;
    }
    if (IsDeferredLoadedProjectApplyActive()) {
        m_RawWorkspaceExplicitReplacementSourceKey.clear();
        PostNotification(
            UiNotificationSeverity::Warning,
            "Finish loading the current RAW selection before choosing another image.",
            "raw-workspace-selection-load-busy");
        return;
    }
    const bool selectionChanged = sourceKey != m_RawWorkspace.selectedSourceKey;
    if (selectionChanged && !FlushActiveRawWorkspaceProjectIfDirty()) {
        return;
    }
    if (selectionChanged) {
        ClearRawWorkspaceLivePreviewState();
        ResetRawWorkspaceAutoBaseState();
        m_RawWorkspacePreviewStageFailureSourceKey.clear();
        m_RawWorkspaceProjectLoadGeneration.fetch_add(1, std::memory_order_relaxed);
        m_RawWorkspaceProjectLoadTaskState = Async::TaskState::Idle;
        m_RawWorkspaceProjectLoadSourceKey.clear();
        m_RawWorkspaceProjectLoadStatusText.clear();
        m_PendingRawWorkspaceDeferredProjectFinalize = false;
        m_PendingRawWorkspaceDeferredProjectFinalizeSourceKey.clear();
        m_PendingRawWorkspaceOpenGraphAfterProjectLoad = false;
        m_PendingRawWorkspaceOpenGraphSourceKey.clear();
        m_RawWorkspacePreviewStageQueued = false;
        m_RawWorkspacePreviewStageSourceKey.clear();
        m_RawWorkspacePreviewStageQueuedFrame = -1;
    } else if (m_RawWorkspacePreviewStageFailureSourceKey == sourceKey) {
        m_RawWorkspacePreviewStageFailureSourceKey.clear();
        if (m_RawWorkspaceProjectLoadTaskState == Async::TaskState::Failed &&
            m_RawWorkspaceProjectLoadSourceKey == sourceKey) {
            m_RawWorkspaceProjectLoadTaskState = Async::TaskState::Idle;
            m_RawWorkspaceProjectLoadSourceKey.clear();
            m_RawWorkspaceProjectLoadStatusText.clear();
        }
    } else if (m_RawWorkspaceProjectLoadTaskState == Async::TaskState::Failed &&
        m_RawWorkspaceProjectLoadSourceKey == sourceKey) {
        m_RawWorkspaceProjectLoadTaskState = Async::TaskState::Idle;
        m_RawWorkspaceProjectLoadSourceKey.clear();
        m_RawWorkspaceProjectLoadStatusText.clear();
    }
    if (!Stack::RawWorkspace::SelectSourceByKey(m_RawWorkspace, sourceKey)) {
        if (explicitReplacement) {
            m_RawWorkspaceExplicitReplacementSourceKey.clear();
        }
        return;
    }
    if (selectionChanged) {
        InvalidateRawWorkspaceGalleryPresentation(false);
    }
    QueueSelectedRawWorkspaceSourcePreviewStaging();
    m_RawWorkspaceExplicitReplacementSourceKey.clear();
    PersistRawWorkspaceCatalog();
    SaveRawWorkspaceAppState();
}

void EditorModule::QueueSelectedRawWorkspaceSourcePreviewStaging() {
    if (!m_RawWorkspaceRootTabActive || m_RawWorkspaceLockedByEditorProject) {
        m_RawWorkspacePreviewStageQueued = false;
        m_RawWorkspacePreviewStageSourceKey.clear();
        m_RawWorkspacePreviewStageQueuedFrame = -1;
        return;
    }
    if (m_RawWorkspace.workspaceRoot.empty() || m_RawWorkspace.selectedSourceKey.empty()) {
        m_RawWorkspacePreviewStageQueued = false;
        m_RawWorkspacePreviewStageSourceKey.clear();
        m_RawWorkspacePreviewStageQueuedFrame = -1;
        return;
    }

    Stack::RawWorkspace::SourceRecord* source =
        FindRawWorkspaceSourceByKey(m_RawWorkspace.selectedSourceKey);
    if (!source) {
        m_RawWorkspacePreviewStageQueued = false;
        m_RawWorkspacePreviewStageSourceKey.clear();
        m_RawWorkspacePreviewStageQueuedFrame = -1;
        return;
    }

    if (IsRawWorkspaceProjectActive() &&
        m_Project->rawSourceKey == source->relativePathKey) {
        if (m_RawWorkspacePreviewStageSourceKey == source->relativePathKey) {
            m_RawWorkspacePreviewStageQueued = false;
            m_RawWorkspacePreviewStageSourceKey.clear();
            m_RawWorkspacePreviewStageQueuedFrame = -1;
        }
        m_RawWorkspacePreviewStageFailureSourceKey.clear();
        return;
    }

    if (Async::IsBusy(m_RawWorkspaceProjectLoadTaskState) &&
        m_RawWorkspaceProjectLoadSourceKey == source->relativePathKey) {
        return;
    }
    if (m_RawWorkspaceProjectLoadTaskState == Async::TaskState::Failed &&
        m_RawWorkspaceProjectLoadSourceKey == source->relativePathKey) {
        return;
    }
    if (m_RawWorkspacePreviewStageFailureSourceKey == source->relativePathKey) {
        return;
    }

    const bool createNewProject =
        m_RawWorkspaceLabUi.galleryNavigationMode ==
            RawGalleryNavigationMode::ProjectRoot &&
        m_RawWorkspaceGalleryContentMode ==
            Stack::RawWorkspace::GalleryContentMode::Gallery;
    const bool storedProject = !createNewProject &&
        (source->project.status == Stack::RawWorkspace::ProjectStatus::Existing ||
         source->project.status == Stack::RawWorkspace::ProjectStatus::Embedded);
    m_RawWorkspacePreviewStageQueued = true;
    m_RawWorkspacePreviewStageSourceKey = source->relativePathKey;
    m_RawWorkspacePreviewStageQueuedFrame =
        ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : -1;
    m_RawWorkspaceProjectLoadStatusText =
        storedProject ? "Loading RAW project..." : "Preparing RAW preview...";
}

void EditorModule::TickRawWorkspacePreviewStaging() {
    if (!m_RawWorkspaceRootTabActive || m_RawWorkspaceLockedByEditorProject) {
        m_RawWorkspacePreviewStageQueued = false;
        m_RawWorkspacePreviewStageSourceKey.clear();
        m_RawWorkspacePreviewStageQueuedFrame = -1;
        return;
    }
    if (!m_RawWorkspacePreviewStageQueued) {
        return;
    }
    if (ImGui::GetCurrentContext() &&
        m_RawWorkspacePreviewStageQueuedFrame >= 0 &&
        ImGui::GetFrameCount() <= m_RawWorkspacePreviewStageQueuedFrame) {
        return;
    }

    const std::string queuedSourceKey = m_RawWorkspacePreviewStageSourceKey;
    if (queuedSourceKey.empty() ||
        queuedSourceKey != m_RawWorkspace.selectedSourceKey) {
        m_RawWorkspacePreviewStageQueued = false;
        m_RawWorkspacePreviewStageSourceKey.clear();
        m_RawWorkspacePreviewStageQueuedFrame = -1;
        return;
    }

    Stack::RawWorkspace::SourceRecord* source =
        FindRawWorkspaceSourceByKey(queuedSourceKey);
    if (!source) {
        m_RawWorkspacePreviewStageQueued = false;
        m_RawWorkspacePreviewStageSourceKey.clear();
        m_RawWorkspacePreviewStageQueuedFrame = -1;
        return;
    }

    const bool createNewProject =
        m_RawWorkspaceLabUi.galleryNavigationMode ==
            RawGalleryNavigationMode::ProjectRoot &&
        m_RawWorkspaceGalleryContentMode ==
            Stack::RawWorkspace::GalleryContentMode::Gallery;
    const bool storedProject = !createNewProject &&
        (source->project.status == Stack::RawWorkspace::ProjectStatus::Existing ||
         source->project.status == Stack::RawWorkspace::ProjectStatus::Embedded);
    m_RawWorkspacePreviewStageQueued = false;
    m_RawWorkspacePreviewStageSourceKey.clear();
    m_RawWorkspacePreviewStageQueuedFrame = -1;

    const bool staged = EnsureSelectedRawWorkspaceSourcePreviewStaged();
    if (!storedProject && !staged) {
        m_RawWorkspaceProjectLoadSourceKey = queuedSourceKey;
        m_RawWorkspaceProjectLoadTaskState = Async::TaskState::Failed;
        m_RawWorkspaceProjectLoadStatusText = "Failed to prepare the RAW preview.";
    }
}

bool EditorModule::EnsureSelectedRawWorkspaceSourcePreviewStaged() {
    if (!m_RawWorkspaceRootTabActive ||
        m_RawWorkspaceLockedByEditorProject ||
        m_RawWorkspace.workspaceRoot.empty() ||
        m_RawWorkspace.selectedSourceKey.empty()) {
        return false;
    }

    Stack::RawWorkspace::SourceRecord* source =
        FindRawWorkspaceSourceByKey(m_RawWorkspace.selectedSourceKey);
    if (!source) {
        return false;
    }

    const bool createNewProject =
        m_RawWorkspaceLabUi.galleryNavigationMode ==
            RawGalleryNavigationMode::ProjectRoot &&
        m_RawWorkspaceGalleryContentMode ==
            Stack::RawWorkspace::GalleryContentMode::Gallery;
    if (!createNewProject &&
        IsRawWorkspaceProjectActive() &&
        m_Project->rawSourceKey == source->relativePathKey) {
        m_RawWorkspacePreviewStageFailureSourceKey.clear();
        return true;
    }
    if (Async::IsBusy(m_RawWorkspaceProjectLoadTaskState) &&
        m_RawWorkspaceProjectLoadSourceKey == source->relativePathKey) {
        return true;
    }

    if (m_RawWorkspacePreviewStageFailureSourceKey == source->relativePathKey) {
        return false;
    }

    const bool discardCurrentForReplacement =
        source->relativePathKey == m_RawWorkspaceReplacementSkipSaveSourceKey;
    if (!discardCurrentForReplacement &&
        !FlushActiveRawWorkspaceProjectIfDirty()) {
        m_RawWorkspacePreviewStageFailureSourceKey = source->relativePathKey;
        return false;
    }

    ClearRawWorkspaceLivePreviewState();
    const bool staged = StageRawWorkspaceProjectForSourcePreview(
        *source,
        createNewProject);
    if (discardCurrentForReplacement) {
        m_RawWorkspaceReplacementSkipSaveSourceKey.clear();
    }
    if (!staged) {
        m_RawWorkspacePreviewStageFailureSourceKey = source->relativePathKey;
        return false;
    }

    m_RawWorkspacePreviewStageFailureSourceKey.clear();
    return true;
}

void EditorModule::PersistRawWorkspaceCatalog() {
    if (m_RawWorkspace.allSourceFolders || m_RawWorkspace.workspaceRoot.empty()) {
        return;
    }
    // A document opened directly from Originals owns only its selected file.
    // Leave folder-wide persistence to editors which actually ran discovery.
    const auto scan = GetRawWorkspaceScanSnapshot();
    if (!scan.completedSuccessfully && !Async::IsBusy(scan.state)) return;

    m_RawWorkspaceCatalogPersistGeneration.fetch_add(1, std::memory_order_relaxed);
    m_RawWorkspaceCatalogPersistDirty = true;
    m_RawWorkspaceCatalogPersistDirtyTime = RawWorkspaceClockSeconds();
    StartRawWorkspaceCatalogPersistIfNeeded();
}

void EditorModule::StartRawWorkspaceCatalogPersistIfNeeded() {
    if (m_RawWorkspace.allSourceFolders || m_RawWorkspace.workspaceRoot.empty()) {
        m_RawWorkspaceCatalogPersistDirty = false;
        m_RawWorkspaceCatalogPersistInFlight = false;
        m_RawWorkspaceCatalogPersistInFlightGeneration = 0;
        m_RawWorkspaceCatalogPersistDirtyTime = -1.0;
        m_RawWorkspaceCatalogPersistTaskState = Async::TaskState::Idle;
        m_RawWorkspaceCatalogPersistStatusText.clear();
        return;
    }
    if (!m_RawWorkspaceCatalogPersistDirty || m_RawWorkspaceCatalogPersistInFlight) {
        return;
    }
    const RawWorkspaceScanSnapshot scan = GetRawWorkspaceScanSnapshot();
    if (Async::IsBusy(scan.state) || !scan.completedSuccessfully) {
        // Progressive sources are usable before the scan is authoritative,
        // but an incomplete catalog must never replace the last good one.
        return;
    }
    if (!RawWorkspaceDebounceElapsed(m_RawWorkspaceCatalogPersistDirtyTime)) {
        m_RawWorkspaceCatalogPersistTaskState = Async::TaskState::Queued;
        m_RawWorkspaceCatalogPersistStatusText = "Saving RAW Workspace catalog...";
        return;
    }

    const Stack::RawWorkspace::ManagedLayout layout =
        Stack::RawWorkspace::BuildGalleryLayout(m_RawWorkspace.workspaceRoot);
    std::vector<Stack::RawWorkspace::CatalogSourceRecord> sources =
        Stack::RawWorkspace::BuildCatalogSourceRecords(m_RawWorkspace.sources);
    const std::string selectedSourceKey = m_PinnedRawWorkspaceSource.has_value()
        ? m_RawWorkspaceSelectedSourceBeforePinnedProject
        : m_RawWorkspace.selectedSourceKey;
    const std::uint64_t generation =
        m_RawWorkspaceCatalogPersistGeneration.load(std::memory_order_relaxed);
    m_RawWorkspaceCatalogPersistDirty = false;
    m_RawWorkspaceCatalogPersistDirtyTime = -1.0;
    m_RawWorkspaceCatalogPersistInFlight = true;
    m_RawWorkspaceCatalogPersistInFlightGeneration = generation;
    m_RawWorkspaceCatalogPersistTaskState = Async::TaskState::Queued;
    m_RawWorkspaceCatalogPersistStatusText = "Saving RAW Workspace catalog...";

    bool submitted = false;
    try {
        submitted = ProjectTasks().Submit("Saving workspace", [
            this,
            generation,
            layout,
            sources = std::move(sources),
            selectedSourceKey
        ]() mutable {
            std::string error;
            bool success = false;
            try {
                success = Stack::RawWorkspace::WriteCatalogSkeletonIfCurrent(
                    layout,
                    sources,
                    selectedSourceKey,
                    [this, generation]() {
                        return generation ==
                            m_RawWorkspaceCatalogPersistGeneration.load(
                                std::memory_order_relaxed);
                    },
                    &error);
            } catch (...) {
                SetRawWorkspaceStatusNoThrow(
                    error,
                    "RAW Workspace catalog could not be saved.");
            }

            ProjectTasks().PostToMain([
                this,
                generation,
                success,
                error = std::move(error)
            ]() mutable {
                if (generation != m_RawWorkspaceCatalogPersistInFlightGeneration) {
                    return;
                }

                m_RawWorkspaceCatalogPersistInFlight = false;
                m_RawWorkspaceCatalogPersistInFlightGeneration = 0;
                if (generation != m_RawWorkspaceCatalogPersistGeneration.load(std::memory_order_relaxed)) {
                    m_RawWorkspaceCatalogPersistTaskState = m_RawWorkspaceCatalogPersistDirty
                        ? Async::TaskState::Queued
                        : Async::TaskState::Idle;
                    m_RawWorkspaceCatalogPersistStatusText = m_RawWorkspaceCatalogPersistDirty
                        ? "Saving RAW Workspace catalog..."
                        : std::string();
                    StartRawWorkspaceCatalogPersistIfNeeded();
                    return;
                }
                if (success) {
                    m_RawWorkspaceCatalogPersistTaskState = m_RawWorkspaceCatalogPersistDirty
                        ? Async::TaskState::Queued
                        : Async::TaskState::Idle;
                    m_RawWorkspaceCatalogPersistStatusText = m_RawWorkspaceCatalogPersistDirty
                        ? "Saving RAW Workspace catalog..."
                        : std::string();
                } else {
                    m_RawWorkspaceCatalogPersistTaskState = Async::TaskState::Failed;
                    m_RawWorkspaceCatalogPersistStatusText = error.empty()
                        ? "RAW Workspace catalog could not be saved."
                        : error;
                    PostNotification(
                        UiNotificationSeverity::Error,
                        m_RawWorkspaceCatalogPersistStatusText,
                        "raw-workspace-catalog-save");
                }
                StartRawWorkspaceCatalogPersistIfNeeded();
            });
        });
    } catch (...) {
        submitted = false;
    }
    if (!submitted &&
        generation == m_RawWorkspaceCatalogPersistInFlightGeneration) {
        m_RawWorkspaceCatalogPersistInFlight = false;
        m_RawWorkspaceCatalogPersistInFlightGeneration = 0;
        m_RawWorkspaceCatalogPersistDirty = true;
        m_RawWorkspaceCatalogPersistDirtyTime = RawWorkspaceClockSeconds();
        m_RawWorkspaceCatalogPersistTaskState = Async::TaskState::Failed;
        m_RawWorkspaceCatalogPersistStatusText =
            "RAW Workspace catalog save could not be queued; it will retry.";
    }
}

void EditorModule::ResetRawWorkspaceCatalogPersistState() {
    m_RawWorkspaceCatalogPersistGeneration.fetch_add(1, std::memory_order_relaxed);
    m_RawWorkspaceCatalogPersistTaskState = Async::TaskState::Idle;
    m_RawWorkspaceCatalogPersistDirty = false;
    m_RawWorkspaceCatalogPersistInFlight = false;
    m_RawWorkspaceCatalogPersistInFlightGeneration = 0;
    m_RawWorkspaceCatalogPersistDirtyTime = -1.0;
    m_RawWorkspaceCatalogPersistStatusText.clear();
}

void EditorModule::TickRawWorkspacePersistence() {
    StartRawWorkspaceAppStatePersistIfNeeded();
    StartRawWorkspaceCatalogPersistIfNeeded();
}
