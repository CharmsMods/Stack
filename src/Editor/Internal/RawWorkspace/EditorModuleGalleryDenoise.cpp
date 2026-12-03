#include "Editor/EditorModule.h"
#include "Editor/Internal/RawLab/OnlineDenoisePicker.h"
#include "Editor/Internal/RawLab/RawLabUiSupport.h"
#include "Editor/NodeGraph/EditorNodeGraphSerializer.h"
#include "App/WorkspacePanelTab.h"
#include "App/WorkspacePresentation.h"
#include "Library/LibraryManager.h"
#include "OnlineDenoise/OnlineDenoiseModels.h"
#include "Persistence/ManagedAssetPaths.h"
#include "Raw/RawCaptureCompatibility.h"
#include "Raw/RawGalleryInputPolicy.h"
#include "Raw/RawLoader.h"
#include "Raw/RawSourceFolders.h"

using namespace Stack;
using namespace Stack::Editor::RawLabInternal;

namespace {
// Publish the native project only after the source identity, pinned recipe and
// executable graph have all committed. A failed/canceled import owns one file.
struct PendingDenoiseFile {
    std::filesystem::path path;
    Project::ProjectStoreHandle store;
    Project::ProjectStoreTransaction transaction;
    ~PendingDenoiseFile() {
        if (store && transaction) store->Abort(transaction);
        store.reset();
        if (!path.empty()) { std::error_code ignored; std::filesystem::remove(path,ignored); }
    }
};

std::filesystem::path CreateDenoiseProject(const RawWorkspace::SourceRecord& source,
    RawRecipe::RawDevelopmentRecipe recipe, const std::function<bool()>& canceled) {
    namespace P = Project;
    std::string error;
    if (!RawWorkspace::EnsureManagedFolders(source.sourceWorkspaceRoot,&error)) throw std::runtime_error(error);
    const auto directory = RawWorkspace::BuildManagedLayout(source.sourceWorkspaceRoot).projectsDirectory;
    P::RawProjectSnapshot initial;
    initial.projectId = P::GenerateStableUuid();
    initial.projectName = source.stem + " Denoise";
    initial.projectKindHint = StackBinaryFormat::kRawProjectKind;
    // The store appends its own staging directory and transaction UUID. Keep
    // this unpublished sibling short enough for nested Windows photo folders.
    const auto staging = directory / ("." + initial.projectId);
    PendingDenoiseFile cleanup;
    auto created = P::CreateProjectStore(staging,P::ProjectStorageKind::WorkingFile,initial);
    if (!created) throw std::runtime_error(created.message);
    cleanup.path = staging;
    const auto transaction = created.store->BeginTransaction(created.snapshot.persistedStorageRevision);
    if (!transaction) throw std::runtime_error("Could not start the denoise project transaction.");
    cleanup.store = created.store;
    cleanup.transaction = transaction;
    Raw::RawMetadata metadata;
    if (!Raw::RawLoader::LoadMetadata(source.absolutePath.u8string(),metadata))
        throw std::runtime_error("Could not read the camera RAW header.");
    P::EmbeddedAssetRecord asset;
    if (!created.store->StageAssetFile(transaction,source.absolutePath,P::MultiFrameInputFamily::Raw,
            P::SerializeRawCaptureCompatibilitySummary(P::BuildRawCaptureCompatibilitySummary(metadata)),asset,&error))
        throw std::runtime_error(error);
    if (canceled()) throw std::runtime_error("Canceled.");
    auto& snapshot = created.snapshot;
    asset.workspaceRelativeSourcePath = source.relativePath.generic_u8string();
    snapshot.embeddedAssets.push_back(asset);
    snapshot.lifecycle.initialAssetIds.push_back(asset.assetId);
    snapshot.dirtyRevision = 1;
    recipe.source.fingerprint = asset.originalFileFingerprint;
    recipe.source.fileSizeBytes = asset.byteLength;
    EditorNodeGraph::Graph graph;
    EditorNodeGraph::RawDevelopmentPayload preparation;
    preparation.recipe = recipe;
    preparation.edited = true;
    preparation.projectStatus = "Denoise";
    const auto* input = graph.AddRawDevelopmentNode(std::move(preparation),{0,0});
    const auto sourceId = input->id;
    const auto sourceUuid = input->instanceUuid;
    const auto* output = graph.AddOutputNode({280,0},true);
    if (!graph.TryConnectSockets(sourceId,"imageOut",output->id,"imageIn",&error)) throw std::runtime_error(error);
    snapshot.pipelineData = EditorNodeGraph::SerializeGraphPayload(nlohmann::json::array(),graph);
    P::RawLayerStackState layers;
    layers.background = P::MakeRawLayer(P::kRawBackgroundId,"Background",false);
    layers.denoiseEditor = P::DenoiseEditor::Compact;
    snapshot.pipelineData["rawLayerStack"] = P::SerializeRawLayerStack(layers);
    snapshot.pipelineData["rawLayerSourceNodeUuid"] = sourceUuid;
    StackBinaryFormat::ProjectDocument document;
    RawWorkspace::ApplyRawWorkspaceDataToProjectDocument(source,recipe,snapshot.pipelineData,document,
        RawWorkspace::RawProjectMode::UnifiedLayers,false);
    snapshot.rawWorkspaceData = std::move(document.rawWorkspaceData);
    snapshot.rawWorkspaceData["managedAssetId"] = asset.assetId;
    snapshot.rawWorkspaceData["originalSourcePath"] = asset.originalSourcePath;
    snapshot.rawWorkspaceData["originalFileFingerprint"] = asset.originalFileFingerprint;
    const auto committed = created.store->Commit(transaction,snapshot);
    if (!committed) throw std::runtime_error(committed.message);
    cleanup.transaction = {};
    cleanup.store.reset();
    created.store.reset();
    if (canceled()) throw std::runtime_error("Canceled.");
    for (;;) {
        const auto destination = P::UniqueWorkingProjectPath(directory,initial.projectName);
        // Another tab can create this suggested name between the lookup and
        // the move. Windows rename claims the destination without replacing it.
        std::error_code moveError;
        std::filesystem::rename(staging,destination,moveError);
        if (!moveError) { cleanup.path.clear(); return destination; }
        if (moveError != std::errc::file_exists || canceled())
            throw std::filesystem::filesystem_error("Could not publish the denoise project",destination,moveError);
    }
}
}

bool EditorModule::QueueGalleryDenoise(const std::filesystem::path& capture) {
    if (!m_RawGalleryOpenSelectionHandler || capture.empty() || Workspace::IsPreview()) return false;
    if (GalleryFileOperationBusy()) {
        PostNotification(UiNotificationSeverity::Error,
            "A Gallery file operation is still running. Retry this image after it finishes.","gallery-processing-file-operation");
        return false;
    }
    if (!Raw::RawLoader::IsRawPath(capture.u8string())) {
        PostNotification(UiNotificationSeverity::Warning,"Single-image denoise requires a camera RAW or DNG.","gallery-denoise-input");
        return false;
    }
    RawGalleryOpenItem item;
    item.path = capture;
    item.sourceWorkspaceRoot = ResolveRawWorkspaceSourceFolder(capture);
    item.transitionOrigin = CaptureGalleryTransitionOrigin(capture);
    item.denoiseModel = LastGalleryDenoiseModel();
    const auto* model = OnlineDenoise::FindOnlineModel(item.denoiseModel);
    if (!model) return false;
    if (OnlineDenoise::GetOnlineModelStatus(*model).state != OnlineDenoise::DownloadState::Installed) {
        for (const auto& weak : m_GalleryDenoiseAwaitingModel) {
            const auto pending = weak.lock();
            if (pending && pending->model == item.denoiseModel) {
                item.modelApproval = pending;
                break;
            }
        }
        if (!item.modelApproval) {
            item.modelApproval = std::make_shared<RawWorkspace::GalleryModelApproval>();
            item.modelApproval->model = item.denoiseModel;
            m_GalleryDenoiseAwaitingModel.push_back(item.modelApproval);
        }
        OnlineDenoise::InspectOnlineModel(*model);
    }
    // The shell can display the project and claim the original immediately.
    // Admission waits for verification without reserving processing resources.
    RawGalleryOpenSelection selection;
    selection.items.push_back(std::move(item));
    m_RawGalleryOpenSelectionHandler(std::move(selection),false);
    return true;
}

void EditorModule::RenderPendingGalleryDenoise(bool allowPrompt) {
    using namespace OnlineDenoise;
    using Approval = RawWorkspace::GalleryModelApproval::State;
    auto& waiting = m_GalleryDenoiseAwaitingModel;
    const auto first = waiting.front().lock();
    if (!first) {
        waiting.erase(waiting.begin());
        m_GalleryDenoiseInstallPrompt = false;
        return;
    }
    const auto* model = FindOnlineModel(first->model);
    if (!model) {
        first->state = Approval::Canceled;
        waiting.erase(waiting.begin());
        m_GalleryDenoiseInstallPrompt = false;
        return;
    }
    const auto state = GetOnlineModelStatus(*model).state;
    if (state == DownloadState::Checking || state == DownloadState::Unchecked) return;
    bool ready = state == DownloadState::Installed;
    if (!allowPrompt && !ready) return;
    bool open = true;
    if (allowPrompt && (!ready || m_GalleryDenoiseInstallPrompt)) {
        RawRecipe::RawRgbDenoiseRecipe selection;
        const int request = m_GalleryDenoiseInstallPrompt ? -1 : static_cast<int>(model-Models().data());
        ready = DrawOnlineDenoiseInstall(selection,request,&open);
        m_GalleryDenoiseInstallPrompt = open;
    }
    if (!ready && open) return;
    m_GalleryDenoiseInstallPrompt = false;
    first->state = ready ? Approval::Ready : Approval::Canceled;
    waiting.erase(waiting.begin());
}

void EditorModule::StartGalleryDenoise(const std::filesystem::path& root, const std::filesystem::path& capture,
    const std::string& modelSha256) {
    const auto* model = OnlineDenoise::FindOnlineModel(modelSha256);
    if (!model) return;
    const auto generation = ++m_RawWorkspaceProjectLoadGeneration;
    const auto canceled = [this,generation] { return generation != m_RawWorkspaceProjectLoadGeneration.load(); };
    m_GalleryDenoiseOpening = true;
    m_RawWorkspaceProjectLoadTaskState = Async::TaskState::Queued;
    const auto fail = [this](const std::string& reason) {
        m_GalleryDenoiseOpening = false;
        m_RawWorkspaceProjectLoadTaskState = Async::TaskState::Failed;
        PostNotification(UiNotificationSeverity::Error,"Could not denoise this image. " + reason,"gallery-denoise-project");
    };
    if (!ProjectTasks().SubmitHighPriority("Create single-image denoise project",[this,root,capture,model,canceled,fail] {
        std::filesystem::path project;
        std::string error;
        RawWorkspace::SourceRecord source;
        try {
            if (!RawWorkspace::ReadGalleryOriginal(root,capture,source,error,canceled)) throw std::runtime_error(error);
            auto recipe = BuildRawWorkspaceDefaultRecipe(source);
            ApplyOnlineDenoiseModel(recipe.rgbDenoise,model->sha256);
            project = CreateDenoiseProject(source,std::move(recipe),canceled);
        } catch (const std::exception& failure) { error = failure.what(); }
        ProjectTasks().PostToMain([this,canceled,fail,source=std::move(source),project=std::move(project),error=std::move(error)]() mutable {
            if (canceled()) {
                if (!IsRawWorkspaceProjectLoadBusy() && !Async::IsBusy(GetProjectLoadTaskState()))
                    m_GalleryDenoiseOpening = false;
                return;
            }
            if (project.empty()) { fail(error); return; }
            m_RawWorkspace.workspaceRoot = source.sourceWorkspaceRoot;
            m_RawWorkspace.selectedSourceKey = source.relativePathKey;
            source.project.absolutePath = project;
            source.project.relativePath = project.filename();
            source.project.mode = RawWorkspace::RawProjectMode::UnifiedLayers;
            source.project.status = RawWorkspace::ProjectStatus::Existing;
            m_RawWorkspace.sources = {std::move(source)};
            m_RawWorkspaceCatalogChanged = true;
            m_RawWorkspaceProjectLoadTaskState = Async::TaskState::Idle;
            LibraryManager::Get().RequestLoadProjectFromPath(project,this,[this,fail](bool opened) {
                m_GalleryDenoiseOpening = false;
                if (!opened) { fail("The new denoise project could not be opened."); return; }
                SetViewSectionPanelOpen(true);
                RequestOpenRawLabTab();
                if (!m_GalleryDenoiseRendering) fail("The native denoise render could not be started.");
            });
        });
    })) fail("The project could not be scheduled.");
}

bool EditorModule::IsGalleryDenoiseProcessing() const {
    return (m_GalleryDenoiseOpening && (IsRawWorkspaceProjectLoadBusy() ||
            Async::IsBusy(GetProjectLoadTaskState()) || m_DeferredLoadedProjectApply.active)) ||
        (m_GalleryDenoiseRendering && m_FullQualityRenderRequest.Pending());
}

bool EditorModule::OpenFullDenoiseEditor() {
    if (m_Project->rawLayers.State().denoiseEditor == Project::DenoiseEditor::None) return false;
    if (m_Project->rawLayers.State().denoiseEditor == Project::DenoiseEditor::Compact) {
        if (!FinishWorkspaceInteraction()) return false;
        auto expanded = m_Project->rawLayers.State();
        expanded.denoiseEditor = Project::DenoiseEditor::Full;
        if (!Project::InsertDefaultRawAdjustments(expanded.background,m_RawLayerStatus) ||
            !ApplyRawLayerStackEdit(std::move(expanded),true,true)) {
            PostNotification(UiNotificationSeverity::Error,m_RawLayerStatus,"denoise-open-full-editor");
            return false;
        }
    }
    m_GalleryDenoiseControlsOpen = false;
    SetViewSectionTab(0);
    return true;
}

void EditorModule::RenderGalleryDenoiseControls() {
    const bool compact = m_Project->rawLayers.State().denoiseEditor == Project::DenoiseEditor::Compact;
    if (Navigation::PanelTab(compact ? "Open Full Editor" : "Back to Editor",false,ImGui::GetContentRegionAvail().x,0)) {
        OpenFullDenoiseEditor();
        return;
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Denoise model");
    // The full recipe and transaction are acquired only when a control changes.
    const auto& draft = m_Project->rawInteractionDraft;
    const auto& denoise = draft.active ? draft.recipe.rgbDenoise : m_Project->rawRecipe.rgbDenoise;
    int requested = -1;
    ImGui::SetNextItemWidth(-1.f);
    if (ImGui::BeginCombo("##DenoiseModel",OnlineDenoiseMethodLabel(denoise))) {
        requested = DrawOnlineDenoiseChoices(denoise);
        ImGui::EndCombo();
    }
    const auto* chosen = DrawOnlineDenoiseModelChoice(denoise,requested);
    float chroma = denoise.colorNoise, luma = denoise.luminanceNoise;
    bool changed = BareSliderFloat("Color noise","SingleDenoiseColor",&chroma,0,1,"%.2f");
    changed |= BareSliderFloat("Luminance noise","SingleDenoiseLuma",&luma,0,1,"%.2f");
    changed |= chosen != nullptr;
    if (changed || draft.active) {
        RawWorkspaceEditContext context;
        if (!BeginRawWorkspaceEditContext(FindRawWorkspaceSourceByKey(m_Project->rawSourceKey),context,false) || !context.canEdit) return;
        if (changed) {
            context.recipe = ReadRawControlRecipe();
            context.recipe.rgbDenoise = denoise;
            if (chosen) {
                ApplyOnlineDenoiseModel(context.recipe.rgbDenoise,chosen);
                RememberGalleryDenoiseModel(chosen);
            }
            context.recipe.rgbDenoise.colorNoise = chroma;
            context.recipe.rgbDenoise.luminanceNoise = luma;
        }
        CommitRawWorkspaceEditContext(context,changed,ImGui::IsAnyItemActive());
    }
}
