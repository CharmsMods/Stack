#include "Hdr/PhotoPreview.h"
#include "Hdr/Presentation.h"
#include "Renderer/ViewportTextureCopy.h"
#include "App/UiPerformanceTrace.h"
#include "App/UiPerformanceProbe.h"
#include "Editor/EditorModule.h"

#include "App/settings/AppearanceTheme.h"
#include "Async/TaskSystem.h"
#include "Editor/Layers/ToneLayers.h"
#include "Editor/Internal/EditorRenderWorkerScheduling.h"
#include "Editor/RawRenderPlanning.h"
#include "Editor/RawRenderGraphOverlay.h"
#include "Raw/RawAutoBase.h"
#include "Raw/RawGpuMemoryBudget.h"
#include "Raw/RawLoader.h"
#include "Raw/RawProcessingMath.h"
#include "Renderer/GLHelpers.h"
#include "Renderer/RawDevelopmentStageCachePolicy.h"
#include "Renderer/ScopedGLObjects.h"
#include "Utils/PixelBufferUtils.h"
#include "Utils/PngEncodingUtils.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <imgui.h>
#include <iostream>
#include <iterator>
#include <limits>
#include <new>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include "Editor/Internal/EditorRenderPresentationHelpers.h"
using namespace Stack::EditorRendering::Internal;

void EditorModule::SubmitRenderIfReady() noexcept {
    Stack::UiPerformance::Span timing(Stack::UiPerformance::Stage::ViewSubmission);
    try {
        SubmitRenderIfReadyImpl();
    } catch (...) {
        try {
            if (m_RawWorkspaceExportRenderRequested && m_RawWorkspaceExportRenderGeneration == 0) {
                EditorRenderWorker::Result failed;
                failed.rawRenderPurpose = RawRenderPurpose::ExplicitExport;
                failed.error = "The full-resolution export could not be prepared or submitted safely.";
                CompleteRawWorkspaceExportRender(failed, false);
            }
            FailFullQualityRenderRequest("The full-quality render could not be prepared or submitted safely.");
        } catch (...) { /* The terminal phase is recorded before its diagnostic. */ }
        ResetIncompleteCompositeOutputRequestsForRetry();
        ResetIncompletePreviewRequestsForRetry();
        m_RenderPending =
            IsAnyRenderBackendBusy();
        m_RenderDirty = true;
        m_LastSubmittedRenderRevision =
            m_RenderRevision > 0 ? m_RenderRevision - 1 : 0;
    }
}

void EditorModule::SubmitRenderIfReadyImpl() {
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_RawCurveDragCleanupPending = true;
    else if (m_RawCurveDragCleanupPending && !ImGui::IsAnyItemActive())
        ClearRawCurveDragState();
    // An export owns one captured, full-resolution render. Edits remain dirty
    // for the next preview, rather than replacing the capture every frame or
    // turning optional scope work into another export submission.
    if (m_RawWorkspaceExportRenderRequested &&
        m_RawWorkspaceExportRenderGeneration != 0) return;
    // A newly imported bracket has an output socket before it has pixels.
    // Keep the dirty request intact until reconstruction publishes a source.
    // Existing results and live intermediate previews can still render.
    if (IsGalleryBracketProcessing() && !GetActiveRawWorkspacePreviewSourceHash() &&
        !m_FullQualityRenderRequest.Pending() && !m_RawWorkspaceExportRenderRequested) return;
    const bool rawWorkspaceActive = IsRawWorkspaceProjectActive();
    // A newly opened photo tab can be waiting for its first source. Keep its
    // dirty revision for when an output is attached and a worker is needed.
    if (m_DeferredGraphWorkers && !rawWorkspaceActive && !m_Project->graph.IsOutputConnected()) {
        if (m_FullQualityRenderRequest.Pending())
            FailFullQualityRenderRequest("Full-quality rendering requires a connected image output.");
        return;
    }
    // A dead worker cannot satisfy automatic preview/refinement retries.
    // Explicit dirty requests and captures still pass through once so their
    // ordinary failed result releases the caller's expected-completion state.
    const bool explicitCaptureRequested = m_MaskSession.pendingSource || m_RawAssetCapture.pending ||
        (m_RawAssetCapture.armed && m_RawAssetCapture.feedbackNeeded);
    if (rawWorkspaceActive && !m_RenderDirty && !explicitCaptureRequested &&
        Stack::EditorRendering::RawRenderService::Get().HasWorkerFailure(m_RawRenderClientId)) return;
    if ((!m_RawWorkspaceRootTabActive || !rawWorkspaceActive) && !GraphRenderBackendReady()) {
        if(!m_RenderWorker.IsInitializing())
            FailFullQualityRenderRequest("The render worker is unavailable for full-quality rendering.");
        return;
    }
    const bool compositeMode = Stack::EditorRenderScheduling::
        ShouldUseCompositeRenderPath(
            GetViewportMode() == ViewportMode::CompositeCanvas,
            rawWorkspaceActive,
            m_RawWorkspaceRootTabActive);
    m_Pipeline.SetRawRgbDenoiseAsyncEnabled(rawWorkspaceActive);
    if (rawWorkspaceActive &&
        m_Pipeline.ConsumeRawRgbDenoiseAsyncCompletion()) {
        // The recipe did not change, but its external model result did. Force
        // one follow-up graph evaluation so the provisional before-state is
        // replaced by the accepted denoised pixels.
        MarkRenderRefreshDirty();
    }
    const bool allowBackgroundRenderWorker =
        rawWorkspaceActive
            ? m_RawRenderClientId != 0
            : m_RenderWorkerAvailable;
    const auto submitPreviewOnlyRequests = [&](std::vector<EditorRenderWorker::PreviewRequest>& requests) {
        if (requests.empty() || !allowBackgroundRenderWorker) {
            m_RenderPending = false;
            return false;
        }
        m_RenderGeneration =
            Stack::EditorRenderScheduling::NextGlobalGeneration();
        const auto snapshotBuildBegin = std::chrono::steady_clock::now();
        EditorRenderWorker::Snapshot snapshot;
        if (!TryBuildRenderSnapshot(
                m_RenderGeneration,
                snapshot)) {
            m_RenderPending = false;
            return false;
        }
        m_GraphPerformanceStats.lastSnapshotBuildMs =
            MillisecondsBetween(snapshotBuildBegin, std::chrono::steady_clock::now());
        if (Stack::UiPerformance::Probe::Active() && m_GraphPerformanceStats.lastSnapshotBuildMs > 5.0)
            std::clog << "Viewport snapshot build ms=" << m_GraphPerformanceStats.lastSnapshotBuildMs << '\n';
        snapshot.outputConnected = false;
        if(std::none_of(requests.begin(),requests.end(),[](const auto& request){return request.maskAuthoring;}))
            snapshot.sourcePixels = {};
        if (!snapshot.rawWorkspace.sourceKey.empty()) {
            snapshot.rawRenderPurpose = RawRenderPurpose::Thumbnail;
            snapshot.rawWorkspace.analysisRequested = false;
        }
        snapshot.developCandidateRenders.clear();
        snapshot.previews = std::move(requests);
        m_GraphPerformanceStats.lastSubmittedPreviewCount = static_cast<int>(snapshot.previews.size());
        m_GraphPerformanceStats.lastSubmittedCompositeCount = 0;
        m_GraphPerformanceStats.lastSubmissionIncludedMainOutput = false;
        m_GraphPerformanceStats.lastSubmittedGeneration = m_RenderGeneration;
        m_RenderPending = true;
        if (!SubmitRenderSnapshot(std::move(snapshot))) {
            m_RenderPending = false;
            return false;
        }
        return true;
    };
    // Mask authoring is a user action. Submit it as soon as its image is
    // available, before background scope analysis and viewport refinements.
    if(m_MaskSession.pendingSource && m_MaskSession.sourceReady){
        if(!MaskOwnerCurrent()){CancelMaskAuthoring();return;}
        if(m_RenderPending || IsAnyRenderBackendBusy())return;
        std::vector<EditorRenderWorker::PreviewRequest> requests;
        AppendMaskAuthoringRequest(requests);
        if(!submitPreviewOnlyRequests(requests)){
            m_MaskSession.pendingSource=false;
            m_MaskSession.phase=Stack::Editor::MaskAuthoringSession::Phase::Drawing;
            m_MaskSession.status="The mask source could not be submitted for rendering.";
        }
        return;
    }
    const double now = ImGui::GetTime();
    if (m_ActiveSubWindow == EditorSubWindow::NodeGraph &&
        m_Sidebar.GetNodeGraphUI().IsGraphMiddlePanActive()) {
        return;
    }
    if (!m_RawWorkspaceExportRenderRequested && UsesGraphViewportPreview()) {
        if (TrySubmitGraphViewportAnalysis(now)) return;
        UpdateViewportPreviewRefinement(now);
    }
    else if (!m_RawWorkspaceExportRenderRequested && m_RawWorkspaceRootTabActive) UpdateRawWorkspaceSettledPreviewRender(now);
    const bool allowMaintenance = !m_MaskSession.pendingSource && !m_RawAssetCapture.pending && !m_RawAssetCapture.armed;
    if (rawWorkspaceActive &&
        allowBackgroundRenderWorker &&
        allowMaintenance && TrySubmitRawWorkspaceCachePrewarm(now)) {
        return;
    }
    if (rawWorkspaceActive && !UsesGraphViewportPreview() && allowBackgroundRenderWorker && allowMaintenance &&
        TrySubmitRawViewportMaintenance(now)) return;
    if (rawWorkspaceActive && !UsesGraphViewportPreview() && allowBackgroundRenderWorker && allowMaintenance &&
        TrySubmitRawViewportCalibration(now)) return;
    if (!allowBackgroundRenderWorker && !m_RenderDirty) {
        return;
    }
    RefreshDeferredDevelopCandidateFeedbackIfReady(now);
    // The UI frame already coalesces input. A quiet-period debounce here can
    // starve Graph rendering while a control changes every frame; the worker
    // instead keeps useful active work and replaces its single pending request.
    const bool workerBusy = allowBackgroundRenderWorker &&
        (m_RenderPending || IsAnyRenderBackendBusy());
    if (!compositeMode && m_RenderDirty) {
        auto& view = ActiveViewportPreviewState();
        // Coalesce edits in the document while a useful interactive frame is
        // running. Do not serialize, hash and region-plan another full graph
        // on every UI frame merely to replace a pending snapshot.
        // A context switch or an edit interrupting native refinement is still
        // allowed to reach the worker's cancellation boundary promptly.
        const bool snapshotWorkPending = m_RawRenderClientId != 0
            ? Stack::EditorRendering::RawRenderService::Get().HasSnapshotWorkFor(m_RawRenderClientId)
            : m_RenderWorker.HasSnapshotWorkFor(0);
        const bool graphPreview = UsesGraphViewportPreview();
        const bool sameContext = graphPreview &&
            Stack::GraphRendering::SameContext(view.submittedTag, CurrentGraphRenderTag());
        if (graphPreview && (snapshotWorkPending || !m_DeferredRenderResults.empty()) &&
            view.submittedPurpose == RawRenderPurpose::InteractivePresentation && sameContext) return;
        // The FPS setting limits preparation/submission as well as resolution.
        // This is a cadence limit, not a quiet-period debounce: continuous
        // input keeps producing frames at the configured rate.
        if (graphPreview && !sameContext)
            view.submissionPacer.Reset();
        if (!view.submissionPacer.Ready(now, GetRawViewportTargetFps())) return;
    }
    m_GraphPerformanceStats.lastPreviewRequestBuildMs = 0.0f;
    m_GraphPerformanceStats.lastCompositeRequestBuildMs = 0.0f;
    std::vector<EditorRenderWorker::PreviewRequest> previewRequests;
    if (allowBackgroundRenderWorker && !workerBusy && !ShouldDeferPreviewLikeWork(now)) {
        const auto previewBuildBegin = std::chrono::steady_clock::now();
        try {
            previewRequests = BuildPreviewRequests();
        } catch (const std::bad_alloc&) {
            ResetIncompletePreviewRequestsForRetry();
            return;
        } catch (const std::length_error&) {
            ResetIncompletePreviewRequestsForRetry();
            return;
        }
        m_GraphPerformanceStats.lastPreviewRequestBuildMs =
            MillisecondsBetween(previewBuildBegin, std::chrono::steady_clock::now());
    }
    if (!m_RenderDirty && previewRequests.empty()) {
        return;
    }
    // A newer single-output edit should be allowed to replace stale in-flight
    // background Develop feedback instead of waiting for every old probe to
    // drain. The worker checks the pending generation at safe GL boundaries.
    if (!compositeMode && m_RenderPending && !m_RenderDirty) {
        return;
    }

    const bool rawStage = UsesRawWorkspaceStageRender();
    const int activeOutputNodeId = rawStage
        ? ResolveRawWorkspaceStageOutputNodeId() : m_Project->graph.ResolvePreviewOutputNodeId();


    if (compositeMode) {
        FailFullQualityRenderRequest("Full-quality rendering requires a connected single image output.");
        const auto compositeBuildBegin = std::chrono::steady_clock::now();
        std::vector<EditorRenderWorker::CompositeOutputRequest> requests;
        try {
            requests = BuildCompositeOutputRequests();
        } catch (const std::bad_alloc&) {
            ResetIncompleteCompositeOutputRequestsForRetry();
            m_RenderDirty = true;
            return;
        } catch (const std::length_error&) {
            ResetIncompleteCompositeOutputRequestsForRetry();
            m_RenderDirty = true;
            return;
        }
        m_GraphPerformanceStats.lastCompositeRequestBuildMs =
            MillisecondsBetween(compositeBuildBegin, std::chrono::steady_clock::now());
        if (requests.empty() && previewRequests.empty()) {
            m_RenderDirty = false;
            if (!allowBackgroundRenderWorker || !IsAnyRenderBackendBusy()) {
                m_RenderPending = false;
            }
            return;
        }

        m_RenderGeneration =
            Stack::EditorRenderScheduling::NextGlobalGeneration();
        m_LastSubmittedRenderRevision = m_RenderRevision;
        m_RenderDirty = false;
        m_GraphPerformanceStats.lastSubmittedPreviewCount = static_cast<int>(previewRequests.size());
        m_GraphPerformanceStats.lastSubmittedCompositeCount = static_cast<int>(requests.size());
        m_GraphPerformanceStats.lastSubmissionIncludedMainOutput = false;
        m_GraphPerformanceStats.lastSubmittedGeneration = m_RenderGeneration;

        if (allowBackgroundRenderWorker) {
            const auto snapshotBuildBegin = std::chrono::steady_clock::now();
            EditorRenderWorker::Snapshot snapshot;
            if (!TryBuildRenderSnapshot(
                    m_RenderGeneration,
                    snapshot)) {
                m_RenderPending = false;
                m_RenderDirty = true;
                m_LastSubmittedRenderRevision =
                    m_RenderRevision > 0 ? m_RenderRevision - 1 : 0;
                return;
            }
            m_GraphPerformanceStats.lastSnapshotBuildMs =
                MillisecondsBetween(snapshotBuildBegin, std::chrono::steady_clock::now());
            snapshot.outputConnected = false;
            snapshot.compositeOutputs = std::move(requests);
            snapshot.previews = std::move(previewRequests);
            m_GraphPerformanceStats.lastSubmittedPreviewCount = static_cast<int>(snapshot.previews.size());
            m_GraphPerformanceStats.lastSubmittedCompositeCount = static_cast<int>(snapshot.compositeOutputs.size());
            m_GraphPerformanceStats.lastSubmissionIncludedMainOutput = false;
            m_GraphPerformanceStats.lastSubmittedGeneration = m_RenderGeneration;
            m_RenderPending = true;
            if (!SubmitRenderSnapshot(std::move(snapshot))) {
                m_RenderPending = false;
                m_RenderDirty = true;
                m_LastSubmittedRenderRevision =
                    m_RenderRevision > 0 ? m_RenderRevision - 1 : 0;
                ResetIncompleteCompositeOutputRequestsForRetry();
            }
        } else {
            m_RenderPending = false;
            for (const EditorRenderWorker::CompositeOutputRequest& request : requests) {
                int texW = 0;
                int texH = 0;
                std::vector<unsigned char> pixels;
                try {
                    pixels = GetCompositePixelsForOutputNode(
                        request.outputNodeId,
                        texW,
                        texH);
                } catch (const std::bad_alloc&) {
                    ResetCompositeOutputRequestForRetry(
                        request.outputNodeId);
                    continue;
                } catch (const std::length_error&) {
                    ResetCompositeOutputRequestForRetry(
                        request.outputNodeId);
                    continue;
                }
                (void)PublishCompositeOutputPixels(
                    request.outputNodeId,
                    std::move(pixels),
                    texW,
                    texH,
                    request.dirtyGeneration,
                    request.chainFingerprint);
            }
        }
        return;
    }
    if (!m_RenderDirty && !previewRequests.empty()) {
        submitPreviewOnlyRequests(previewRequests);
        return;
    }
    if (rawStage && activeOutputNodeId <= 0) {
        m_RawWorkspaceStaleRenderStatusText = "The project's RAW development stage is unavailable.";
        FailFullQualityRenderRequest(m_RawWorkspaceStaleRenderStatusText);
        m_RenderDirty = false;
        m_RenderPending = false;
        return;
    }
    if (!rawStage && !m_Project->graph.IsOutputConnected()) {
        FailFullQualityRenderRequest("The project's output is no longer connected.");
        InvalidateRenderSnapshotsBefore(m_RenderGeneration + 1);
        const std::string outputDiagnostic = m_Project->graph.GetOutputConnectionDiagnostic();
        if (!outputDiagnostic.empty() && outputDiagnostic != m_LastOutputConnectionDiagnostic) {
            PostNotification(
                UiNotificationSeverity::Error,
                outputDiagnostic,
                "graph-output-compound-unresolved");
        }
        m_LastOutputConnectionDiagnostic = outputDiagnostic;
        m_RenderDirty = false;
        ClearViewportOutputTiles();
        m_Pipeline.ClearOutput();
        submitPreviewOnlyRequests(previewRequests);
        return;
    }
    m_LastOutputConnectionDiagnostic.clear();
    if (m_RenderRevision <= m_LastSubmittedRenderRevision) {
        // Visible layer thumbnails become eligible after the main image has
        // settled. Their refresh must not require another document edit.
        submitPreviewOnlyRequests(previewRequests);
        return;
    }

    ActiveViewportPreviewState().submissionPacer.Submitted(now, GetRawViewportTargetFps());
    m_RenderGeneration =
        Stack::EditorRenderScheduling::NextGlobalGeneration();
    m_LastSubmittedRenderRevision = m_RenderRevision;
    m_RenderDirty = false;
    m_GraphPerformanceStats.lastSubmittedPreviewCount = static_cast<int>(previewRequests.size());
    m_GraphPerformanceStats.lastSubmittedCompositeCount = 0;
    m_GraphPerformanceStats.lastSubmissionIncludedMainOutput = true;
    m_GraphPerformanceStats.lastSubmittedGeneration = m_RenderGeneration;

    if (allowBackgroundRenderWorker &&
        rawWorkspaceActive &&
        m_RawWorkspaceRootTabActive &&
        !UsesGraphViewportPreview() &&
        !m_RawWorkspaceExplicitFullQualityRenderRequested &&
        TrySubmitRawRenderCommand(
            m_RenderGeneration,
            previewRequests)) {
        m_RenderPending = true;
        m_GraphPerformanceStats.lastSnapshotBuildMs = 0.0;
        return;
    }

    if (allowBackgroundRenderWorker) {
        m_RenderPending = true;
        const auto snapshotBuildBegin = std::chrono::steady_clock::now();
        EditorRenderWorker::Snapshot snapshot;
        if (!TryBuildRenderSnapshot(
                m_RenderGeneration,
                snapshot)) {
            m_RenderPending = false;
            m_RenderDirty = true;
            m_LastSubmittedRenderRevision =
                m_RenderRevision > 0 ? m_RenderRevision - 1 : 0;
            return;
        }
        m_GraphPerformanceStats.lastSnapshotBuildMs =
            MillisecondsBetween(snapshotBuildBegin, std::chrono::steady_clock::now());
        snapshot.previews = std::move(previewRequests);
        m_GraphPerformanceStats.lastSubmittedPreviewCount = static_cast<int>(snapshot.previews.size());
        m_GraphPerformanceStats.lastSubmittedCompositeCount = 0;
        m_GraphPerformanceStats.lastSubmissionIncludedMainOutput = true;
        m_GraphPerformanceStats.lastSubmittedGeneration = m_RenderGeneration;
        if (!SubmitRenderSnapshot(std::move(snapshot))) {
            m_RenderPending = false;
            m_RenderDirty = true;
            m_LastSubmittedRenderRevision =
                m_RenderRevision > 0 ? m_RenderRevision - 1 : 0;
        }
    } else {
        if (rawWorkspaceActive &&
            (IsAnyRenderBackendBusy() ||
             (m_NodeBrowserRenderWorkerAvailable && m_NodeBrowserRenderWorker.IsBusy()))) {
            InvalidateRenderSnapshotsBefore(m_RenderGeneration);
            m_NodeBrowserRenderWorker.InvalidateSnapshotsBefore(m_RenderGeneration);
            m_RenderPending = true;
            m_RenderDirty = true;
            m_LastSubmittedRenderRevision = m_RenderRevision > 0 ? m_RenderRevision - 1 : 0;
            return;
        }

        const auto snapshotBuildBegin = std::chrono::steady_clock::now();
        EditorRenderWorker::Snapshot snapshot;
        if (!TryBuildRenderSnapshot(
                m_RenderGeneration,
                snapshot)) {
            m_RenderDirty = true;
            m_LastSubmittedRenderRevision =
                m_RenderRevision > 0 ? m_RenderRevision - 1 : 0;
            return;
        }
        if (snapshot.rawRenderPurpose ==
                RawRenderPurpose::ViewportRefinement) {
            m_RawWorkspaceFullResolutionPreviewRequestGeneration =
                snapshot.generation;
        }
        // Direct execution publishes this exact local context; worker RAW
        // snapshots may intentionally use a different (non-regional) mode.
        snapshot.graphRequest = CurrentGraphRenderTag();
        TrackFullQualityRenderSnapshot(snapshot);
        const bool authoritativeOutput =
            snapshot.rawRenderPurpose == RawRenderPurpose::ExplicitExport ||
            snapshot.rawRenderPurpose == RawRenderPurpose::ExplicitInspection;
        m_Pipeline.SetRawRgbDenoiseAsyncEnabled(rawWorkspaceActive && !authoritativeOutput);
        m_GraphPerformanceStats.lastSnapshotBuildMs =
            MillisecondsBetween(snapshotBuildBegin, std::chrono::steady_clock::now());
        m_Pipeline.SetPreviewMaxDimension(snapshot.previewMaxDimension);
        m_Pipeline.SetRawDevelopmentInteractivePreview(
            snapshot.rawRenderPurpose ==
                RawRenderPurpose::InteractivePresentation &&
            snapshot.telemetry.interactionActive);
        m_Pipeline.SetRawDevelopmentColorWarpMaskPolicy(
            snapshot.rawRenderPurpose == RawRenderPurpose::ExplicitExport ||
                    snapshot.rawRenderPurpose == RawRenderPurpose::ExplicitInspection
                ? 2048
                : (snapshot.telemetry.interactionActive ? 384 : 1024),
            snapshot.rawRenderPurpose == RawRenderPurpose::ExplicitExport);
        m_Pipeline.SetRawDevelopmentViewportValidationEnabled(
            snapshot.rawRenderPurpose == RawRenderPurpose::ExplicitExport ||
            snapshot.rawRenderPurpose == RawRenderPurpose::ExplicitInspection ||
            snapshot.rawWorkspace.analysisRequested);
        m_Pipeline.SetRawDevelopmentPreferredCacheInputStage(
            snapshot.rawWorkspace.preferredCacheInputStage);
        m_Pipeline.SetRawDevelopmentGlobalExposureInteraction(
            snapshot.rawWorkspace.globalExposureInteractionActive);
        m_Pipeline.SetRawDevelopmentAnalysisEnabled(snapshot.rawWorkspace.analysisRequested);
        m_Pipeline.SetRawDevelopmentGraphScopeReadbackRequest(
            snapshot.rawWorkspace.graphScopeStage,
            snapshot.rawWorkspace.graphScopeStage == RawDevelopmentGraphScopeStage::None
                ? 0
                : std::clamp(
                    snapshot.rawWorkspace.graphScopeMaxDimension,
                    kRawWorkspaceGraphScopeMaxDimension,
                    2048));
        m_Pipeline.SetRawDevelopmentGradingScopeReadbackRequest(
            snapshot.rawWorkspace.gradingScopeSource,
            snapshot.rawWorkspace.gradingScopeSource ==
                    RawDevelopmentGradingScopeSource::None
                ? 0
                : kRawWorkspaceGradingScopeMaxDimension,
            snapshot.generation,
            snapshot.rawWorkspace.sourceKey);
        const auto mainRenderBegin = std::chrono::steady_clock::now();
        Raw::RawGpuImageLease hdrPhoto;
        std::string hdrError;
        const auto& overlayMode = snapshot.rawWorkspace.localRangeOverlayMode;
        if (Stack::Hdr::AnyPreviewActive() &&
            RawRenderPurposeMayPublishPresentation(snapshot.rawRenderPurpose) &&
            snapshot.rawRenderPurpose != RawRenderPurpose::ExplicitInspection &&
            (overlayMode.empty() || overlayMode == "none") &&
            snapshot.rawWorkspace.recipe.rgbDenoise.diagnosticMode == Stack::RawRecipe::RawDenoiseDiagnosticMode::None) {
            hdrPhoto = Stack::Hdr::RenderCompanion(m_Pipeline, snapshot.graph, hdrError);
        }
        if (hdrError.empty()) m_Pipeline.ExecuteGraph(snapshot.graph);
        else {
            // The synchronous graph uses the pipeline's own output. Withhold
            // the failed result; RAW retains its separately owned presentation.
            m_Pipeline.ClearOutput();
            if (!rawWorkspaceActive)
                PostNotification(UiNotificationSeverity::Error, hdrError, "hdr-preview-failed");
        }
        if (!rawWorkspaceActive && hdrError.empty()) {
            m_HdrGraphOutput = std::move(hdrPhoto);
            m_HdrGraphBase = m_Pipeline.GetOutputTexture();
        }
        const auto graphExecuteEnd = std::chrono::steady_clock::now();
        const GraphExecutionStats& graphExecutionStats =
            m_Pipeline.GetLastGraphExecutionStats();
        const std::string rawRgbDenoiseError =
            rawWorkspaceActive
                ? m_Pipeline.GetLastRawRgbDenoiseError()
                : std::string();
        const bool preserveRawPresentationForTargetHover =
            rawWorkspaceActive &&
            Stack::RawLocalRangeTargetInteraction::
                ShouldPreserveBasePresentation(
                    snapshot.rawWorkspace.localRangeTargetSampleRequested &&
                        snapshot.rawWorkspace.localRangeTargetHoverSample,
                    snapshot.rawWorkspace.localRangeOverlayMode ==
                        "target-outline",
                    snapshot.rawWorkspace.localRangeTargetPreview.enabled,
                    snapshot.rawWorkspace.localRangeTargetPreview
                        .interactionEditing);
        Stack::EditorRenderScheduling::RawPresentationExtent
            expectedRawPresentationExtent;
        if (rawWorkspaceActive && snapshot.rawWorkspace.hasRecipe) {
            const Stack::RawRecipe::RawCropRotationRecipe& crop =
                snapshot.rawWorkspace.recipe.cropRotation;
            expectedRawPresentationExtent =
                Stack::EditorRenderScheduling::
                    ResolveExpectedRawPresentationExtent(
                        snapshot.rawWorkspace.fullFrameWidth,
                        snapshot.rawWorkspace.fullFrameHeight,
                        crop.rotationDegrees,
                        crop.cropEnabled,
                        crop.cropX,
                        crop.cropY,
                        crop.cropWidth,
                        crop.cropHeight);
        }
        bool publishedRawPresentation = false;
        if (rawWorkspaceActive &&
            !preserveRawPresentationForTargetHover &&
            m_Pipeline.GetOutputTexture() != 0) {
            EditorRenderWorker::SharedTextureResult publishedTexture;
            publishedTexture.hdr = std::move(hdrPhoto);
            publishedTexture.texture =
                m_Pipeline.PublishSharedOutputTexture(
                    publishedTexture.width,
                    publishedTexture.height,
                    true);
            if (AdoptRawWorkspacePresentationTexture(publishedTexture)) {
                // The presentation copy is owned by EditorModule rather than
                // RenderPipeline. Graph execution can now invalidate or
                // recycle its internal output without touching a texture
                // already referenced by the current ImGui draw list.
                QueueViewportOutputTileSetRelease(m_ViewportOutputTiles);
                publishedRawPresentation = true;
                if (snapshot.rawWorkspace.localRangeTargetPreview
                        .interactionEditing) {
                    m_RawWorkspaceLocalRangeTargetPreview.interactionEditing =
                        false;
                }
            }
        } else if (rawWorkspaceActive &&
                   m_Pipeline.GetOutputTexture() == 0) {
            m_RawWorkspaceStaleRenderStatusText =
                !hdrError.empty() ? hdrError : !rawRgbDenoiseError.empty()
                    ? rawRgbDenoiseError
                    : (!graphExecutionStats.lastSpecializedFailure.empty()
                        ? graphExecutionStats.lastSpecializedFailure
                        : "The RAW graph produced no displayable image.");
            PostNotification(
                UiNotificationSeverity::Error,
                "Preview retained as stale: " +
                    m_RawWorkspaceStaleRenderStatusText,
                "raw-workspace-render-stale");
        }
        if (rawWorkspaceActive) {
            int overlayWidth = 0;
            int overlayHeight = 0;
            Stack::Renderer::ScopedGLTexture renderedOverlay(
                m_Pipeline.TakeRawDevelopmentLocalRangeOverlayTexture(
                    overlayWidth,
                    overlayHeight));

            const bool renderedOverlayMatches =
                renderedOverlay &&
                overlayWidth > 0 &&
                overlayHeight > 0 &&
                !snapshot.rawWorkspace.localRangeOverlayMode.empty() &&
                snapshot.rawWorkspace.localRangeOverlayMode != "none" &&
                snapshot.rawWorkspace.localRangeOverlayMode ==
                    m_RawWorkspaceLocalRangeOverlayMode &&
                (snapshot.rawWorkspace.localRangeOverlayMode != "target-outline" ||
                    snapshot.rawWorkspace.localRangeTargetPreview.generation ==
                        m_RawWorkspaceLocalRangeTargetPreview.generation);
            if (renderedOverlayMatches) {
                std::string acceptedSourceKey =
                    snapshot.rawWorkspace.sourceKey;
                std::string acceptedMode =
                    snapshot.rawWorkspace.localRangeOverlayMode;
                ClearRawWorkspaceLocalRangeOverlayState();
                m_RawWorkspaceLocalRangeOverlayTexture =
                    renderedOverlay.Release();
                m_RawWorkspaceLocalRangeOverlayWidth = overlayWidth;
                m_RawWorkspaceLocalRangeOverlayHeight = overlayHeight;
                m_RawWorkspaceLocalRangeOverlaySourceKey =
                    std::move(acceptedSourceKey);
                m_RawWorkspaceLocalRangeOverlayAcceptedMode =
                    std::move(acceptedMode);
                m_RawWorkspaceLocalRangeOverlayGeneration =
                    m_RenderGeneration;
                m_RawWorkspaceLocalRangeOverlayTargetPreviewGeneration =
                    snapshot.rawWorkspace.localRangeTargetPreview.generation;
                if (snapshot.rawWorkspace.localRangeOverlayMode ==
                    "target-outline") {
                    m_RawWorkspaceLocalRangeTargetPreviewRefined =
                        m_Pipeline
                            .IsRawDevelopmentLocalRangeTargetPreviewRefined();
                    m_RawWorkspaceLocalRangeTargetPreviewRefinementPending =
                        m_Pipeline
                            .IsRawDevelopmentLocalRangeTargetPreviewRefinementPending();
                }
            } else if (!preserveRawPresentationForTargetHover) {
                ClearRawWorkspaceLocalRangeOverlayState();
            }
        }
        if (((rawWorkspaceActive && publishedRawPresentation) || !snapshot.rawWorkspace.graphScopeOwnerKey.empty()) && !snapshot.rawWorkspace.analysisRequested &&
            snapshot.rawWorkspace.graphScopeStage != RawDevelopmentGraphScopeStage::None) {
            CacheRawWorkspaceGraphScopeReadback(snapshot.rawWorkspace.graphScopeOwnerKey.empty() ? snapshot.rawWorkspace.sourceKey : snapshot.rawWorkspace.graphScopeOwnerKey,
                snapshot.rawWorkspace.graphScopeInputFingerprint, m_Pipeline.GetRawDevelopmentGraphScopeReadback());
            RestoreRawWorkspaceGraphScopeReadbackForActiveLabTool();
        }
        if (rawWorkspaceActive && snapshot.rawWorkspace.analysisRequested) {
            m_RawWorkspaceViewTransformInputStats = m_Pipeline.GetRawDevelopmentViewTransformInputStats();
            m_RawWorkspaceFinalDisplayStats = m_Pipeline.GetRawDevelopmentFinalDisplayStats();
            m_RawWorkspaceStageStatsReadbacks = m_Pipeline.GetRawDevelopmentStageStatsReadbacks();
            m_RawWorkspaceGraphScopeReadback =
                m_Pipeline.GetRawDevelopmentGraphScopeReadback();
            m_RawWorkspaceGraphScopeReadbackRevision = 0;
            if (publishedRawPresentation) {
                m_BracketingPresentedSourceHash=snapshot.rawWorkspace.sourceHash;
                CacheRawWorkspaceGraphScopeReadback(
                    snapshot.rawWorkspace.graphScopeOwnerKey.empty() ? snapshot.rawWorkspace.sourceKey : snapshot.rawWorkspace.graphScopeOwnerKey,
                    snapshot.rawWorkspace.graphScopeInputFingerprint,
                    m_RawWorkspaceGraphScopeReadback);
            }
            m_RawWorkspaceStartPointDiagnostics =
                m_Pipeline.BuildRawDevelopmentStartPointDiagnostics(
                    snapshot.rawWorkspace.sourceKey);
            m_RawWorkspaceAnalysis =
                Stack::RawAnalysis::BuildCurrentFrameAnalysisFromCurrentFrameStats(
                    ToRawCurrentFrameInputStats(m_RawWorkspaceViewTransformInputStats),
                    snapshot.rawWorkspace.sourceKey);
            // The automatic starting-point UI is archived. Keep its backend
            // callable for explicit validation/precise jobs, but ordinary
            // manual renders must not synthesize recommendations or render
            // hidden candidates after every edit.
            Stack::EditorModuleTypes::ClearRawStartingPointCandidateRenderQueue(
                m_RawWorkspaceStartPointCandidateRenderQueue);
            m_RawWorkspaceStartPointCandidateRenderResults.clear();
            AdoptRawWorkspacePreciseAppliedRender();
        } else if (!rawWorkspaceActive) {
            m_RawWorkspaceViewTransformInputStats = {};
            m_RawWorkspaceFinalDisplayStats = {};
            m_RawWorkspaceStageStatsReadbacks.clear();
            m_RawWorkspaceGraphScopeReadback = {};
            m_RawWorkspaceStartPointDiagnostics =
                Stack::RawAutoStartPoint::RawAutoStartPointDiagnostics();
            Stack::EditorModuleTypes::ClearRawStartingPointCandidateRenderQueue(
                m_RawWorkspaceStartPointCandidateRenderQueue);
            m_RawWorkspaceStartPointCandidateRenderResults.clear();
            m_RawWorkspaceAnalysis = Stack::RawAnalysis::RawImageAnalysis();
        }
        if (rawWorkspaceActive && snapshot.rawWorkspace.localRangeTargetSampleRequested) {
            EditorRenderWorker::Result targetSampleResult;
            targetSampleResult.generation = m_RenderGeneration;
            targetSampleResult.previewMaxDimension = snapshot.previewMaxDimension;
            targetSampleResult.rawWorkspace.sourceKey =
                snapshot.rawWorkspace.sourceKey;
            targetSampleResult.rawWorkspace.localRangeTargetSample.u =
                snapshot.rawWorkspace.localRangeTargetSampleU;
            targetSampleResult.rawWorkspace.localRangeTargetSample.v =
                snapshot.rawWorkspace.localRangeTargetSampleV;
            float sceneEv = 0.0f;
            float sceneLuma = 0.0f;
            float sampleU = 0.0f;
            float sampleV = 0.0f;
            std::array<float, 3> sceneRgb = { 0.0f, 0.0f, 0.0f };
            std::uint32_t authoredZoneHitBits = 0;
            float strongestAuthoredZoneWeight = 0.0f;
            if (m_Pipeline.GetRawDevelopmentLocalRangeTargetSample(
                    sceneEv,
                    sceneLuma,
                    sampleU,
                    sampleV,
                    &sceneRgb,
                    &authoredZoneHitBits,
                    &strongestAuthoredZoneWeight)) {
                targetSampleResult.rawWorkspace.localRangeTargetSample.valid = true;
                targetSampleResult.rawWorkspace.localRangeTargetSample.sceneEv = sceneEv;
                targetSampleResult.rawWorkspace.localRangeTargetSample.sceneLuma = sceneLuma;
                targetSampleResult.rawWorkspace.localRangeTargetSample.sceneR = sceneRgb[0];
                targetSampleResult.rawWorkspace.localRangeTargetSample.sceneG = sceneRgb[1];
                targetSampleResult.rawWorkspace.localRangeTargetSample.sceneB = sceneRgb[2];
                targetSampleResult.rawWorkspace.localRangeTargetSample.u = sampleU;
                targetSampleResult.rawWorkspace.localRangeTargetSample.v = sampleV;
                targetSampleResult.rawWorkspace.localRangeTargetSample
                    .authoredZoneHitBits = authoredZoneHitBits;
                targetSampleResult.rawWorkspace.localRangeTargetSample
                    .strongestAuthoredZoneWeight =
                    strongestAuthoredZoneWeight;
            }
            AdoptRawWorkspaceLocalRangeTargetSampleFromResult(targetSampleResult);
        }
        const auto mainRenderEnd = std::chrono::steady_clock::now();
        m_GraphPerformanceStats.lastMainRenderMs =
            MillisecondsBetween(mainRenderBegin, mainRenderEnd);
        m_GraphPerformanceStats.lastMainGraphExecuteMs =
            MillisecondsBetween(mainRenderBegin, graphExecuteEnd);
        m_GraphPerformanceStats.lastMainPostExecuteMs =
            MillisecondsBetween(graphExecuteEnd, mainRenderEnd);
        m_GraphPerformanceStats.lastRawWorkspaceRender = rawWorkspaceActive;
        m_GraphPerformanceStats.lastRawInteractivePreview =
            rawWorkspaceActive && snapshot.previewMaxDimension > 0;
        m_GraphPerformanceStats.lastRawAnalysisCaptured =
            rawWorkspaceActive && snapshot.rawWorkspace.analysisRequested;
        m_GraphPerformanceStats.lastRawPreviewMaxDimension =
            snapshot.previewMaxDimension;
        m_GraphPerformanceStats.lastMainGraphStats = graphExecutionStats;
        PublishUniformParameterFeedback(graphExecutionStats);
        m_GraphPerformanceStats.lastPreviewRenderMs = 0.0f;
        m_GraphPerformanceStats.lastCompositeRenderMs = 0.0f;
        m_GraphPerformanceStats.lastRenderedPreviewCount = 0;
        m_GraphPerformanceStats.lastRenderedCompositeCount = 0;
        m_GraphPerformanceStats.lastMainOutputTiled = false;
        m_GraphPerformanceStats.lastMainOutputTileCount = 0;
        m_GraphPerformanceStats.lastMainRegionPlanAvailable = false;
        m_GraphPerformanceStats.lastMainRegionPlanTileable = false;
        m_GraphPerformanceStats.lastMainRegionPlanHaloX = 0;
        m_GraphPerformanceStats.lastMainRegionPlanHaloY = 0;
        m_GraphPerformanceStats.lastMainRegionPlanReason.clear();
        m_RenderPending = false;
        EditorRenderWorker::Result synchronousResult;
        synchronousResult.ownerId = snapshot.rawWorkspace.sourceKey.empty() ? 0 : m_RawRenderClientId;
        synchronousResult.generation = snapshot.generation;
        synchronousResult.graphRequest = CurrentGraphRenderTag();
        synchronousResult.rawRenderPurpose = snapshot.rawRenderPurpose;
        synchronousResult.rawWorkspace.sourceKey = snapshot.rawWorkspace.sourceKey;
        synchronousResult.rawWorkspace.sourceHash = snapshot.rawWorkspace.sourceHash;
        synchronousResult.rawWorkspace.recipeRevision = snapshot.rawWorkspace.recipeRevision;
        synchronousResult.previewMaxDimension = snapshot.previewMaxDimension;
        synchronousResult.denoisePending = m_Pipeline.IsOutputDenoisePending();
        synchronousResult.success = rawWorkspaceActive ? publishedRawPresentation : m_Pipeline.GetOutputTexture() != 0;
        synchronousResult.error = !hdrError.empty() ? hdrError :
            !rawRgbDenoiseError.empty() ? rawRgbDenoiseError : graphExecutionStats.lastSpecializedFailure;
        if (rawWorkspaceActive) {
            if (publishedRawPresentation) {
                m_RawWorkspacePreviewOutputKind =
                    RawWorkspacePreviewOutputKind::SingleTexture;
                m_ViewportOutputRawWorkspaceSourceKey =
                    snapshot.rawWorkspace.sourceKey;
                m_ViewportOutputExpectedNativeWidth =
                    expectedRawPresentationExtent.width;
                m_ViewportOutputExpectedNativeHeight =
                    expectedRawPresentationExtent.height;
                m_ViewportOutputNativeExtentVerified =
                    Stack::EditorRenderScheduling::
                        IsRawPresentationNativeExtent(
                            m_RawWorkspacePresentationTexture.width,
                            m_RawWorkspacePresentationTexture.height,
                            m_ViewportOutputExpectedNativeWidth,
                            m_ViewportOutputExpectedNativeHeight);
                m_ViewportOutputPreviewMaxDimension =
                    Stack::EditorRenderScheduling::
                        ResolveRawPresentationPreviewMaxDimension(
                            snapshot.previewMaxDimension,
                            m_RawWorkspacePresentationTexture.width,
                            m_RawWorkspacePresentationTexture.height,
                            m_ViewportOutputExpectedNativeWidth,
                            m_ViewportOutputExpectedNativeHeight);
                m_ViewportOutputRenderGeneration = m_RenderGeneration;
            }
            const bool settledRenderBlocked =
                m_RenderDirty ||
                m_Pipeline.IsRawRgbDenoiseAsyncPending() ||
                !rawRgbDenoiseError.empty();
            const auto nativeRefinementCompletion =
                Stack::EditorRenderScheduling::
                    ClassifyRawNativeRefinementCompletion(
                        snapshot.rawRenderPurpose,
                        snapshot.previewMaxDimension,
                        snapshot.telemetry.fullFrameRefinementRequested,
                        snapshot.telemetry.fullFrameEstimatedWorkingSetBytes > 0,
                        snapshot.telemetry.fullFrameRefinementBudgetAllowed,
                        publishedRawPresentation &&
                            (snapshot.rawRenderPurpose ==
                                 RawRenderPurpose::ExplicitInspection ||
                             Stack::EditorRenderScheduling::
                                 RawRenderResultOwnsTrackedRequest(
                                     RawRenderPurpose::ViewportRefinement,
                                     snapshot.rawRenderPurpose,
                                     snapshot.generation,
                                     m_RawWorkspaceFullResolutionPreviewRequestGeneration)),
                        m_ViewportOutputNativeExtentVerified,
                        settledRenderBlocked);
            const bool completedSettledDisplayPreview =
                nativeRefinementCompletion ==
                    Stack::EditorRenderScheduling::
                        RawNativeRefinementCompletion::NativePresentation;
            const bool completedBudgetFallback =
                nativeRefinementCompletion ==
                    Stack::EditorRenderScheduling::
                        RawNativeRefinementCompletion::BudgetFallback;
            const bool completedExtentMismatch =
                nativeRefinementCompletion ==
                    Stack::EditorRenderScheduling::
                        RawNativeRefinementCompletion::ExtentMismatch;
            const bool completedExplicitFullQuality =
                publishedRawPresentation &&
                m_ViewportOutputNativeExtentVerified &&
                m_ViewportOutputPreviewMaxDimension == 0 &&
                snapshot.rawRenderPurpose !=
                    RawRenderPurpose::ViewportRefinement;
            const bool rearmNativeAfterProxy =
                Stack::EditorRenderScheduling::
                    ShouldRearmRawNativeRefinementAfterAcceptedPresentation(
                        m_ViewportOutputPreviewMaxDimension,
                        nativeRefinementCompletion,
                        publishedRawPresentation);
            if (completedBudgetFallback &&
                !settledRenderBlocked) {
                m_RawWorkspaceFullResolutionPreviewPending = true;
                m_RawWorkspaceFullResolutionPreviewRequested = false;
                m_RawWorkspaceFullResolutionPreviewDeferredByBudget = true;
                m_RawWorkspaceFullResolutionPreviewDeferredBudgetBytes =
                    m_RawWorkspaceVramWorkingBudgetBytes;
                m_RawWorkspaceFullResolutionPreviewRequestGeneration = 0;
                m_RawWorkspaceFullResolutionPreviewRetryCount = 0;
                m_RawWorkspaceFastPreviewUntilTime = -1.0;
            } else if ((completedExplicitFullQuality ||
                        completedSettledDisplayPreview) &&
                       !settledRenderBlocked) {
                m_RawWorkspaceFullResolutionPreviewPending = false;
                m_RawWorkspaceFullResolutionPreviewRequested = false;
                m_RawWorkspaceFullResolutionPreviewDeferredByBudget = false;
                m_RawWorkspaceFullResolutionPreviewDeferredBudgetBytes = 0;
                m_RawWorkspaceFullResolutionPreviewRequestGeneration = 0;
                m_RawWorkspaceFullResolutionPreviewRetryCount = 0;
                m_RawWorkspaceFastPreviewUntilTime = -1.0;
                if (completedExplicitFullQuality) {
                    m_RawWorkspaceExplicitFullQualityRenderRequested = false;
                }
            } else if (completedExtentMismatch &&
                       !settledRenderBlocked) {
                const bool retryNative = Stack::EditorRenderScheduling::
                    ShouldRetryRawNativeRefinementAfterFailure(
                        m_RawWorkspaceFullResolutionPreviewRetryCount,
                        kRawNativeRefinementMaximumRetryCount);
                if (retryNative) {
                    ++m_RawWorkspaceFullResolutionPreviewRetryCount;
                }
                m_RawWorkspaceFullResolutionPreviewPending = retryNative;
                m_RawWorkspaceFullResolutionPreviewRequested = false;
                m_RawWorkspaceFullResolutionPreviewDeferredByBudget = false;
                m_RawWorkspaceFullResolutionPreviewDeferredBudgetBytes = 0;
                m_RawWorkspaceFullResolutionPreviewRequestGeneration = 0;
                m_RawWorkspaceFastPreviewUntilTime = retryNative &&
                    ImGui::GetCurrentContext() != nullptr
                    ? ImGui::GetTime() + 0.50
                    : -1.0;
            } else if (rearmNativeAfterProxy) {
                m_RawWorkspaceFullResolutionPreviewPending = true;
                m_RawWorkspaceFullResolutionPreviewRequested = false;
                m_RawWorkspaceFullResolutionPreviewDeferredByBudget = false;
                m_RawWorkspaceFullResolutionPreviewDeferredBudgetBytes = 0;
                m_RawWorkspaceFullResolutionPreviewRequestGeneration = 0;
                m_RawWorkspaceFullResolutionPreviewRetryCount = 0;
            }
            if (Stack::EditorRenderScheduling::ShouldRefreshRawProjectCover(
                    completedExplicitFullQuality,
                    completedSettledDisplayPreview,
                    m_RenderDirty)) {
                RefreshPendingMultiFrameProjectCover();
            }
        }
        if (synchronousResult.success && synchronousResult.error.empty()) {
            if (rawWorkspaceActive) {
                m_LatestRawPresentationGeneration = snapshot.generation;
                m_LatestRawPresentationRecipeRevision = snapshot.rawWorkspace.recipeRevision;
            }
            if (!rawWorkspaceActive) {
                m_ViewportOutputRenderGeneration = snapshot.generation;
                m_ViewportOutputPreviewMaxDimension = snapshot.previewMaxDimension;
                m_ViewportOutputExpectedNativeWidth = m_Pipeline.GetCanvasWidth();
                m_ViewportOutputExpectedNativeHeight = m_Pipeline.GetCanvasHeight();
            }
            synchronousResult.rawWorkspace.expectedNativeOutputWidth = m_ViewportOutputExpectedNativeWidth;
            synchronousResult.rawWorkspace.expectedNativeOutputHeight = m_ViewportOutputExpectedNativeHeight;
            AdoptViewportPreviewState(synchronousResult);
            AdoptRenderPresentationState(synchronousResult);
        }
        CompleteFullQualityRenderRequest(synchronousResult, synchronousResult.success && synchronousResult.error.empty());
        if (m_Pipeline.GetOutputTexture()!=0 && m_Pipeline.GetLastGraphExecutionStats().lastSpecializedFailure.empty())
            ApplyToneCurveAutoRewriteFeedback(m_Pipeline.GetToneCurveAutoRewriteFeedback());
        m_LastCompletedRenderGeneration = m_RenderGeneration;
    }
}
