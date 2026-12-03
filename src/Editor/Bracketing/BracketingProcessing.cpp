#include "Persistence/BracketingResultStore.h"
#include "Editor/EditorModule.h"
#include "BracketingSession.h"
#include "Editor/AutoBracket/AutoBracketMemoryPriority.h"
#include "BracketingPreviewAvailability.h"
#include "Project/BracketingJobRunner.h"
#include "Project/BracketingPreparation.h"
#include "Project/BracketingDetail.h"
#include "Project/BracketGraphMasks.h"
#include "Project/BracketHdrStartingCurve.h"
#include "BurstEngine/Client.h"
#include "Editor/RawRenderService.h"
#include "BracketingGallery.h"
#include "Raw/Bracketing/SuperResolution/Reconstruction.h"
#include "Raw/Bracketing/Depth/Depth.h"
#include "Raw/Bracketing/Panorama/Panorama.h"
#include "Persistence/BracketingProject.h"
#include "App/AppPaths.h"
#include "App/WorkspacePresentation.h"
#include "Raw/MultiFrameDenoise/MemoryPolicy.h"
#include "Async/TaskSystem.h"
#include <charconv>
#include <cmath>
#include <string_view>
#include <thread>
#include <utility>

namespace {
constexpr std::uint64_t mib = 1024ull * 1024;

std::optional<std::uint64_t> ReportedMiB(std::string_view message, std::string_view label) {
    const auto at = message.find(label);
    if (at == std::string_view::npos) return {};
    const auto begin = at + label.size();
    std::uint64_t value = 0;
    const auto number = std::from_chars(message.data() + begin, message.data() + message.size(), value);
    if (number.ec != std::errc{} || value > UINT64_MAX / mib ||
        message.substr(number.ptr - message.data(), 4) != " MiB") return {};
    return value;
}

std::uint64_t GalleryRetryBytes(std::string_view message, std::uint64_t reserved, std::uint64_t attempted) {
    if (message.find("AI alignment needs at least 2 GiB of processing memory") != std::string_view::npos)
        return std::max(reserved, 2048 * mib);
    constexpr std::string_view srPrefix = "Super-resolution needs approximately ";
    constexpr std::string_view srSeparator = " GiB more memory; ";
    const auto sr = message.find(srPrefix);
    if (sr != std::string_view::npos) {
        double needed = 0, available = 0;
        const char* end = message.data() + message.size();
        const auto first = std::from_chars(message.data() + sr + srPrefix.size(), end, needed);
        if (first.ec != std::errc{} ||
            message.substr(first.ptr - message.data(),srSeparator.size()) != srSeparator) return reserved;
        const auto second = std::from_chars(first.ptr + srSeparator.size(),end,available);
        if (second.ec != std::errc{} || message.substr(second.ptr - message.data(),4) != " GiB" ||
            !std::isfinite(needed) || !std::isfinite(available) || needed < available || available < 0) return reserved;
        // The engine reports additional memory and headroom to the nearest 0.01 GiB.
        const auto extraMiB = std::ceil((needed - available + .01) * 1024);
        if (extraMiB >= static_cast<double>((UINT64_MAX - attempted) / mib)) return UINT64_MAX;
        return std::max(reserved,attempted + static_cast<std::uint64_t>(extraMiB) * mib);
    }
    const auto needed = ReportedMiB(message,"needs an estimated ");
    const auto available = ReportedMiB(message,"the current memory budget is ");
    if (!needed || !available || *needed < *available) return reserved;
    // The stage budget excludes other live buffers. Grow the total by the
    // measured shortfall, with one MiB for the engine's rounded-up diagnostics.
    const auto shortfall = *needed - *available;
    if (shortfall >= (UINT64_MAX - attempted) / mib) return UINT64_MAX;
    return std::max({reserved, *needed * mib, attempted + (shortfall + 1) * mib});
}

bool CanRetryReservedMerge(Stack::Editor::BracketingSession& ui, const Stack::Project::BracketingJob& job) {
    if (!ui.galleryBackground || !ui.galleryHostBytes) return true;
    const auto memory = Raw::Mfd::ResolveMfdProcessingMemoryBudget(0, job.memoryAtAttempt);
    const auto required = GalleryRetryBytes(ui.status, ui.galleryHostBytes, std::min(ui.galleryHostBytes, memory.budgetBytes));
    const bool needsResize = required > ui.galleryHostBytes;
    const bool retried = ui.galleryMemoryRetryRevision == job.revision;
    if ((!retried || (needsResize && !ui.galleryMemoryResizeAttempted)) &&
        (!needsResize || ui.readmitGalleryMemory)) {
        ui.galleryMemoryRetryRevision = job.revision;
        ui.galleryMemoryResizeAttempted = needsResize;
        if (needsResize) ui.galleryRequiredBytes = required;
        return true;
    }
    ui.status += " Gallery reserved " + std::to_string(ui.galleryHostBytes / mib) + " MiB for this merge. " +
        (required > ui.galleryHostBytes ? "The working set still exceeds that reservation." :
            "Memory was still unavailable after the automatic retry.");
    ui.publishRequested = false;
    ui.pending = false;
    return false;
}
}

void EditorModule::OfferBracketGraphMasks(const Raw::RawImageData& raw) {
    if((!raw.reconstructionDepth || raw.reconstructionDepth->masks.empty()) &&
        m_Project->rawLayers.State().offeredDepthMasks.empty())return;
    auto candidate=m_Project->rawLayers.State();
    if(Stack::Project::OfferBracketMasks(candidate,raw) && !ApplyRawLayerStackEdit(std::move(candidate),true))
        PostNotification(UiNotificationSeverity::Error,m_RawLayerStatus,"bracket-depth-masks");
}

void EditorModule::ResetBracketingForProjectLoad(const std::filesystem::path& projectPath) {
    // A newly created bracket has a draft waiting for its own initial import.
    // Every other open, including the same document after Discard, is a new
    // session whose draft must come from the loaded snapshot.
    if (m_Bracketing && m_Bracketing->newProject &&
        !m_Bracketing->awaitingProject.empty() &&
        m_Bracketing->awaitingProject.lexically_normal() == projectPath.lexically_normal()) return;
    if (m_Bracketing) {
        auto completion = std::exchange(m_Bracketing->saveBeforeCloseCompletion, {});
        if (completion) completion(false);
    }
    m_Bracketing.reset();
    m_HdrAdoptedRawResult.reset();
    m_BracketingPresentedSourceHash = 0;
}

bool EditorModule::IsBracketingActive() const {
    if(!m_Project->snapshot) return false;
    const auto* set=Stack::Project::FindSourceSet(*m_Project->snapshot,m_Project->snapshot->activeSourceSetId);
    return set&&Stack::Project::IsBracketing(*set);
}
bool EditorModule::GetActiveBracketingProcessingDiagnostic(
    double& progress,std::string& stage) const {
    progress=0;stage.clear();
    if(!m_Bracketing||!m_Bracketing->job) return false;
    const auto job=m_Bracketing->job;
    progress=job->progress.load();
    std::lock_guard<std::mutex> lock(job->mutex);
    stage=job->message;
    return true;
}
void EditorModule::CommitBracketingEdit() {
    if(!m_Bracketing||Stack::Workspace::IsPreview())return;
    auto& ui=*m_Bracketing;
    const auto outcome=Stack::Project::CommitBracketingEdit(ui,
        IsBracketingActive()?m_Project->snapshot.get():nullptr,
        ImGui::IsAnyItemActive(),ImGui::GetTime());
    if(!outcome.changed)return;
    if(ui.waitingForMemory && !ui.galleryRequiredBytes) {
        ui.waitingForMemory=false;
        ui.activityNotifier.CancelActivity(ui.activity,"Bracket inputs changed while waiting for memory.");
        ui.activityLease.reset();
    }
    ++ui.controlsRevision;
    ui.requestDetail=false;
    ui.textureIdentity.clear();
    if(outcome.invalidatedInteractiveRaw)MarkRenderDirty();
    if(outcome.documentChanged)MarkDirty();
}
bool EditorModule::StartBracketingProcessing(bool publish,std::string* error) {
    if(RequestAutoBracketForeground("process this bracket",[this,publish]{StartBracketingProcessing(publish,nullptr);}))return true;
    if(!IsBracketingActive()||Stack::Workspace::IsPreview()) return false;
    TickBracketing();
    if(!m_Bracketing) return false;
    auto& ui=*m_Bracketing;
    if (ui.galleryRequiredBytes || ui.galleryRecipeSaves) return !ui.failed;
    if(ui.processRequired) {if(error)*error="The bracket has pending input changes. Press Process or discard them first.";return false;}
    ui.publishRequested|=publish;
    if(ui.job&&!ui.job->done) return true;
    if(ui.result&&ui.completedRecipe==ui.storedRecipe&&ui.completedRevision==m_Project->snapshot->hdrInputRevision&&!ui.pending&&!ui.failed) {
        if(publish) EnterBracketingRaw();return true;
    }
    const auto snapshot=*m_Project->snapshot;
    const auto* set=Stack::Project::FindSourceSet(snapshot,snapshot.activeSourceSetId);
    if(!set||!m_Project->store) return false;
    auto job=std::make_shared<Stack::Editor::BracketingJob>();
    job->projectId=snapshot.projectId;job->setId=set->sourceSetId;job->revision=snapshot.hdrInputRevision;
    job->recipeIdentity=ui.storedRecipe;
    Stack::Project::BracketingJobRequest request;
    request.store=m_Project->store;request.snapshot=snapshot;request.setId=set->sourceSetId;
    request.memoryBudgetBytes=ui.galleryHostBytes;
    request.workerLimit=ui.galleryWorkerLimit;
    request.cacheRoot=AppPaths::GetCacheDirectory();
    request.recipe=ui.recipe;
    if(ui.result&&!ui.failed)request.analysis=ui.result->analysis;
    if(ui.recipe.reconstruction==Raw::Bracketing::ReconstructionMode::Panorama&&ui.panoramaAnalysis)request.analysis=ui.panoramaAnalysis;
    bool meaningful = !ui.result || ui.failed;
    if (!meaningful && !ui.completedRecipe.empty()) {
        Raw::Bracketing::BracketingRecipe completed;
        std::string recipeError;
        meaningful = !Raw::Bracketing::Deserialize(nlohmann::json::parse(ui.completedRecipe), completed, recipeError, true) ||
            Stack::Project::BracketingInputsChanged(completed, ui.recipe);
    }
    const bool resumingMemoryWait=ui.waitingForMemory;
    const auto notifier = GetNotifier();
    const auto activity = resumingMemoryWait ? ui.activity : notifier.BeginActivity("Processing frames", meaningful);
    m_MultiFrameProcessingActivity = activity;
    ui.activityNotifier = notifier; ui.activity = activity; ui.activityMeaningful = meaningful;
    const auto completionLease = resumingMemoryWait ? ui.activityLease : Stack::Notifications::RetainAsyncActivity(notifier, activity);
    ui.activityLease = completionLease;
    const auto activityMetadata = Stack::Notifications::ForAsyncActivity(notifier, activity, "Processing frames");
    if(m_RawRenderClientId!=0)request.executeOpenGlTask=[](Raw::OpenGlTask task,std::string& taskError) {
        return Stack::EditorRendering::RawRenderService::Get().ExecuteOpenGlTaskBlocking(std::move(task),taskError);
    };
    if (!ui.result && !ui.galleryBackground && IsBracketingToolActive()) {
        BindBracketingSourceNodeEditor();
        RequestRawSettingsPanel();
        SetWorkspaceMode(Stack::Project::WorkspaceMode::View);
        RequestOpenRawLabTab();
    }
    m_BracketingImageMin=m_BracketingImageMax=ImVec2{};
    request.didRestoreResult=[job]{job->restoredFromProject=true;};
    request.shouldCancel=[job]{return job->canceled.load();};
    request.reportProgress=[job,notifier,activity](double p,const std::string& message){
        job->progress=p;
        {std::lock_guard<std::mutex> lock(job->mutex);job->message=message;}
        notifier.UpdateActivity(activity, message);
    };
    ui.job=job;ui.pending=false;ui.failed=false;ui.waitingForMemory=false;ui.status="Preparing bracket...";
    m_MultiFrameGraphProcessingTaskState=Async::TaskState::Running;
    const bool submitted=ProjectTasks().SubmitHighPriority(activityMetadata,[request=std::move(request),job,notifier,activity,completionLease]() mutable {
        job->result = Stack::AutoBracket::RunForegroundBurst(
            [&] {
                job->memoryAtAttempt=Raw::Mfd::QueryPhysicalMemorySnapshot();
                job->memoryCompletionGeneration=Stack::AutoBracket::ForegroundBurstCompletionGeneration();
                return Stack::Project::RunBracketingJob(request, request.memoryBudgetBytes ? &job->memoryAtAttempt : nullptr);
            }, request.shouldCancel,
            [&](const char* message) { request.reportProgress(0, message); });
        Raw::Bracketing::ProcessingProgress terminal;
        terminal.stage=job->canceled?Raw::Bracketing::ProcessingStage::Canceled:
            job->result.status==Raw::Bracketing::BracketingResult::Status::Completed?Raw::Bracketing::ProcessingStage::Completed:Raw::Bracketing::ProcessingStage::Failed;
        if(job->presentation)job->presentation->Publish(terminal);
        job->done.store(true);
    });
    if(!submitted) {if(ui.presentation)ui.presentation->active=false;ui.job.reset();ui.failed=true;ui.status="Could not schedule bracketing.";m_MultiFrameGraphProcessingTaskState=Async::TaskState::Failed;
        notifier.FailActivity(activity,ui.status);ui.activityLease.reset();}
    return submitted;
}
void EditorModule::TickBracketing(bool foreground) {
    if(Stack::Workspace::IsPreview()) return;
    if(m_Bracketing&&!m_Bracketing->awaitingProject.empty()) {
        auto state=m_Bracketing;
        if(IsDeferredLoadedProjectApplyActive())return;
        if(HasDeferredLoadedProjectApplyFailed()) {
            state->awaitingProject.clear();state->failed=true;
            state->status=GetDeferredLoadedProjectStatusText();
            auto completion = std::exchange(state->saveBeforeCloseCompletion, {});
            if (completion) completion(false);
            return;
        }
        if(IsBracketingActive()&&std::filesystem::path(GetCurrentProjectFileName()).lexically_normal()==state->awaitingProject.lexically_normal()) {
            state->awaitingProject.clear();state->newProject=false;
            state->projectId=m_Project->snapshot->projectId;
            state->setId=m_Project->snapshot->activeSourceSetId;
            if (state->galleryBackground) {
                m_RawWorkspaceLabUi.activeTool=RawLabTool::View;
                m_Project->nodeEditor.reset();
                SetWorkspaceMode(Stack::Project::WorkspaceMode::View);
            }
            const bool saved = CommitBracketingDraft(state->processAfterImport,nullptr);
            auto completion = std::exchange(state->saveBeforeCloseCompletion, {});
            if (completion) completion(saved);
            return;
        }
        return;
    }
    if(m_Bracketing&&m_Bracketing->newProject) {
        // A first save or Save As may change the path without replacing the
        // document that owns these selected captures.
        if(m_Bracketing->boundDocument==GetProjectDocumentId()){TickBracketingDraft();return;}
        m_Bracketing.reset();
    }
    if(!IsBracketingActive()) {
        if(m_Bracketing&&m_Bracketing->job) m_Bracketing->job->canceled=true;
        if(m_Bracketing) m_MultiFrameGraphProcessingTaskState=Async::TaskState::Idle;
        m_Bracketing.reset();return;
    }
    const auto& snapshot=*m_Project->snapshot;
    const auto* set=Stack::Project::FindSourceSet(snapshot,snapshot.activeSourceSetId);
    if(!m_Bracketing||m_Bracketing->projectId!=snapshot.projectId||m_Bracketing->setId!=set->sourceSetId) {
        if(m_Bracketing&&m_Bracketing->job) m_Bracketing->job->canceled=true;
        m_Bracketing=std::make_shared<Stack::Editor::BracketingSession>();
        m_Bracketing->projectId=snapshot.projectId;m_Bracketing->setId=set->sourceSetId;
    }
    auto& ui=*m_Bracketing;
    // The immutable identity is needed by jobs and result adoption, but JSON
    // formatting is not drawing work. Supported project edits advance one of
    // these document revisions; replacement creates a fresh session above.
    if(ui.observedDocumentRevision!=snapshot.dirtyRevision||ui.observedInputRevision!=snapshot.hdrInputRevision) {
        ui.observedStoredRecipe=set->settings["bracketing"].dump();
        ui.observedDocumentRevision=snapshot.dirtyRevision;
        ui.observedInputRevision=snapshot.hdrInputRevision;
    }
    const auto& stored=ui.observedStoredRecipe;
    if(ui.storedRecipe!=stored) {
        ++ui.previewRevision;
        if (ui.previewJob) ui.previewJob->canceled = true;
        if(!Raw::Bracketing::Deserialize(set->settings["bracketing"],ui.recipe,ui.status)) {ui.failed=true;return;}
        ui.storedRecipe=stored;ui.pending=true;ui.changedAt=ImGui::GetTime();
        ui.processRequired=set->settings.contains("bracketingDraft");
        if(ui.processRequired) {
            if(!Raw::Bracketing::Deserialize(set->settings["bracketingDraft"],ui.recipe,ui.status,true)){ui.failed=true;return;}
            ui.pending=false;ui.status="Saved changes pending. Press Process to update the result.";
        }
        ui.editedRecipe=Raw::Bracketing::Serialize(ui.recipe).dump();
        ++ui.controlsRevision;
        if(!ui.result&&!ui.job&&Stack::Project::HasSavedBracketingResult(snapshot,*set)) {
            auto job=std::make_shared<Stack::Editor::BracketingJob>();
            job->projectId=snapshot.projectId;job->setId=set->sourceSetId;
            job->revision=snapshot.hdrInputRevision;job->recipeIdentity=stored;
            ui.job=job;ui.pending=false;ui.publishRequested=true;
            ui.status="Opening saved bracket...";
            m_MultiFrameGraphProcessingTaskState=Async::TaskState::Running;
            const auto notifier = GetNotifier();
            const auto activity = notifier.BeginActivity("Processing frames", false);
            m_MultiFrameProcessingActivity = activity;
            notifier.UpdateActivity(activity,"Opening saved bracket...");
            ui.activityNotifier=notifier;ui.activity=activity;ui.activityMeaningful=false;
            const auto completionLease=Stack::Notifications::RetainAsyncActivity(notifier,activity);
            ui.activityLease=completionLease;
            Stack::Project::BracketingJobRequest request;
            request.store = m_Project->store;
            request.snapshot = snapshot;
            request.setId = job->setId;
            request.cacheRoot = AppPaths::GetCacheDirectory();
            // A pending draft is separate from the recipe that produced this master.
            std::string recipeError;
            if (!Raw::Bracketing::Deserialize(set->settings.at("bracketing"), request.recipe, recipeError)) {
                ui.job.reset(); ui.failed=true; ui.status=recipeError;
                notifier.FailActivity(activity,ui.status); ui.activityLease.reset();
                m_MultiFrameGraphProcessingTaskState=Async::TaskState::Failed;
                return;
            }
            request.didRestoreResult = [job] { job->restoredFromProject = true; };
            request.shouldCancel = [job] { return job->canceled.load(); };
            request.reportProgress = [notifier,activity](double,const std::string& message) {
                notifier.UpdateActivity(activity,message);
            };
            if(!ProjectTasks().SubmitHighPriority(Stack::Notifications::ForAsyncActivity(notifier,activity,"Processing frames"),
                [job,request=std::move(request),completionLease] {
                job->result = Stack::Project::OpenOrRegenerateBracket(request);
                job->done=true;
            })) {
                ui.job.reset();ui.failed=true;ui.status="Could not schedule opening the saved bracket.";
                m_MultiFrameGraphProcessingTaskState=Async::TaskState::Failed;
                notifier.FailActivity(activity,ui.status);ui.activityLease.reset();
            }
        }
    }
    TickBracketingDraft();
    if(Stack::Project::ShouldTickBracketingPreparation(ui)) {
        Stack::Project::BracketingJobRequest preparation;
        preparation.store=m_Project->store;preparation.snapshot=snapshot;preparation.setId=ui.setId;
        preparation.cacheRoot=AppPaths::GetCacheDirectory();
        if(m_RawRenderClientId!=0)preparation.executeOpenGlTask=[](Raw::OpenGlTask task,std::string& error) {
            return Stack::EditorRendering::RawRenderService::Get().ExecuteOpenGlTaskBlocking(std::move(task),error);
        };
        auto inspectionActivity=Stack::Notifications::ForAsyncActivity(GetNotifier(),{},"Preparing bracket inspection");
        inspectionActivity.maintenance=true;
        if(Stack::Project::TickBracketingPreparation(ui,std::move(preparation),std::move(inspectionActivity)))ui.textureIdentity.clear();
    }
    if(ui.job&&ui.job->done) {
        auto job=ui.job;ui.job.reset();
        const bool current=Stack::Project::CanAdoptBracketingJob(ui,*job,snapshot,*set);
        if(ui.presentation && ui.presentation->mailbox==job->presentation) {
            ui.presentation->waitingForRaw=current && job->result.status==Raw::Bracketing::BracketingResult::Status::Completed && bool(job->result.raw);
            if(ui.presentation->waitingForRaw) {
                ui.presentation->expectedHash=job->result.raw->contentIdentityHash;
                Raw::Bracketing::ProcessingProgress event;event.stage=Raw::Bracketing::ProcessingStage::RawPreview;
                ui.presentation->mailbox->Publish(event);
            }else ui.presentation->active=false;
        }
        if(current) {
            if(Stack::Project::AdoptBracketingJob(ui,*job)) {
                ui.gradedResult=true;
                auto* sourceSet=Stack::Project::FindSourceSet(*m_Project->snapshot,ui.setId);
                if (!job->restoredFromProject && sourceSet &&
                    !sourceSet->settings.value(Stack::Project::kBracketToneFitConsidered,false)) {
                    sourceSet->settings[Stack::Project::kBracketToneFitConsidered]=true;
                    if (!m_Project->rawLayers.GestureActive() && m_Project->layers.empty() &&
                        Stack::RawRecipe::IsViewTransformEnabled(m_Project->rawRecipe) &&
                        m_Project->rawRecipe.viewTransform.layerJson==Stack::RawRecipe::DefaultViewTransformJson()) {
                        auto candidate=m_Project->rawLayers.State();
                        if (Stack::Project::FitBracketStartingAdjustments(candidate,*ui.result,ui.recipe) &&
                            ApplyRawLayerStackEdit(std::move(candidate),true,false))
                            PostNotification(UiNotificationSeverity::Info,
                                "HDR starting adjustments are ready in Light. Undo restores the previous values.","hdr-starting-curve");
                    }
                }
                if(m_DocumentPersistenceEnabled && !job->restoredFromProject)MarkDirty();
                ui.textureIdentity.clear();
                if(ui.interactiveRaw){ui.interactiveRaw.reset();ClearRawWorkspaceGraphScopeReadbackCaches();MarkRenderRefreshDirty();}
                if(ui.detailMode&&ui.detail.width&&ui.detail.height) {
                    const double scale=ui.result->reconstructionInspection?ui.result->reconstructionInspection->scale:1.;
                    ui.probeX=static_cast<float>(std::clamp((ui.detail.sensorOriginX+ui.detail.width*ui.detail.sensorStepX*.5)*scale/
                        ui.result->raw->metadata.visibleWidth,0.,.99999));
                    ui.probeY=static_cast<float>(std::clamp((ui.detail.sensorOriginY+ui.detail.height*ui.detail.sensorStepY*.5)*scale/
                        ui.result->raw->metadata.visibleHeight,0.,.99999));
                    ui.requestDetail=true;
                }
                m_MultiFrameGraphProcessingTaskState=Async::TaskState::Ready;
                if (ui.galleryBackground && !job->restoredFromProject && m_DocumentPersistenceEnabled) {
                    ++ui.galleryResultSaves;
                    ui.activityNotifier.UpdateActivity(ui.activity,"Saving merged project");
                    const std::weak_ptr<Stack::Editor::BracketingSession> state=m_Bracketing;
                    // The normal managed save stages the immutable result on a worker
                    // and merges its result record only into a still-matching revision.
                    // An interactive edit can continue while that snapshot is written.
                    EnqueueCurrentProjectSave(Stack::Project::ProjectSaveReason::Autosave,{},[this,state,
                        revision=ui.completedRevision,recipe=ui.completedRecipe,activity=ui.activity,
                        notifier=ui.activityNotifier,lease=ui.activityLease](bool saved) {
                        const auto session=state.lock();
                        if (session && session->galleryResultSaves) --session->galleryResultSaves;
                        const bool current=session && session==m_Bracketing && m_Project->snapshot &&
                            m_Project->snapshot->hdrInputRevision==revision && session->completedRecipe==recipe;
                        const auto* set=current ? Stack::Project::FindSourceSet(*m_Project->snapshot,session->setId) : nullptr;
                        if (!saved || (current && (!set || !Stack::Project::HasSavedBracketingResult(*m_Project->snapshot,*set)))) {
                            const std::string message="The merge finished, but its result could not be saved in the project.";
                            if (current) session->status=message;
                            if (activity) notifier.FailActivity(activity,message);
                            else notifier.Error(message);
                        } else notifier.CompleteActivity(activity,"Merged project saved.",false);
                    });
                } else {
                    ui.activityNotifier.CompleteActivity(ui.activity,
                        ui.recipe.reconstruction==Raw::Bracketing::ReconstructionMode::Panorama ? "Panorama RAW result ready." : "Bracket RAW result ready.",
                        ui.activityMeaningful && !job->restoredFromProject);
                }
            } else if(job->result.status==Raw::Bracketing::BracketingResult::Status::Failed &&
                Stack::AutoBracket::IsBurstMemoryFailure(ui.status) && CanRetryReservedMerge(ui,*job)) {
                ui.waitingForMemory=true;ui.failed=false;ui.pending=true;
                ui.nextMemoryRetryCheck=ui.galleryRequiredBytes ? 0. : ImGui::GetTime()+1.;
                ui.memoryAtFailure=job->memoryAtAttempt;
                const bool graphicsMemory=ui.status.find("GL_OUT_OF_MEMORY")!=std::string::npos ||
                    ui.status.find("GPU")!=std::string::npos;
                // Estimates are advisory: a smaller gain or device-only
                // recovery can be sufficient even without a headroom trigger.
                ui.memoryRetryProbeAt=ImGui::GetTime()+30.;
                ui.memoryCompletionGeneration=job->memoryCompletionGeneration;
                ui.status=graphicsMemory ? "Waiting for graphics memory. Processing will retry automatically.":
                    "Waiting for memory. Processing will resume when other work releases memory.";
                if (ui.galleryRequiredBytes)
                    ui.status="Queued for " + std::to_string(ui.galleryRequiredBytes / mib) + " MiB of working memory.";
                ui.activityNotifier.UpdateActivity(ui.activity,ui.status);
                m_MultiFrameGraphProcessingTaskState=Async::TaskState::Running;
            } else {
                m_MultiFrameGraphProcessingTaskState=Async::TaskState::Failed;
                ui.activityNotifier.FailActivity(ui.activity,
                    ui.recipe.reconstruction==Raw::Bracketing::ReconstructionMode::Panorama ? "Panorama processing failed." : "Bracket processing failed.",ui.status);
                if(ui.interactiveRaw){ui.interactiveRaw.reset();ClearRawWorkspaceGraphScopeReadbackCaches();MarkRenderRefreshDirty();}
            }
            m_MultiFrameGraphProcessingStatusText=ui.status;
        } else {
            ui.activityNotifier.CancelActivity(ui.activity,
                job->canceled ? "Bracket processing cancelled." : "Bracket inputs changed. The result was not adopted.");
            m_MultiFrameGraphProcessingTaskState=Async::TaskState::Idle;
            if(ui.presentation)ui.presentation->active=false;
            // A superseded worker is expected to cancel. Only explicit
            // cancellation ends the session; a newer edit must still run.
            if(job->canceled&&!(ui.pending&&ui.publishRequested)) {
                ui.status="Canceled. Previous result retained.";ui.failed=true;ui.previewDirty=false;
                if(ui.interactiveRaw){ui.interactiveRaw.reset();ClearRawWorkspaceGraphScopeReadbackCaches();MarkRenderRefreshDirty();}
            }
        }
        if(!ui.waitingForMemory)ui.activityLease.reset();
    }
    if(Stack::Project::RefreshBracketingInteractivePreview(ui)) {
        ui.textureIdentity.clear();
        ClearRawWorkspaceGraphScopeReadbackCaches();
        NoteRawWorkspaceRecipePreviewEdit(false);
        MarkRenderRefreshDirty();
    }
    if(ui.detailJob&&ui.detailJob->done) {
        if(Stack::Project::CanAdoptBracketingDetail(ui,*ui.detailJob,snapshot.hdrInputRevision)) {
            if(ui.detailJob->error.empty()&&ui.detailJob->preview.width) {
                // SR keeps a zero-initialized display plane when old saved
                // sidecars are absent. Do not present it as historical evidence.
                if(ui.detailJob->mode==Stack::Project::BracketingDetailMode::Completed&&
                    !Stack::Editor::HasSavedBracketingDiagnostics(*ui.detailJob->source))
                    ui.detailJob->preview.diagnostics.clear();
                ui.detail=std::move(ui.detailJob->preview);ui.detailMode=true;
                ui.detailContentMode=ui.detailJob->mode;
                ui.detailPreparedEstimates=ui.detailJob->mode==Stack::Project::BracketingDetailMode::Completed&&
                    bool(ui.detailJob->source->reconstructionInspection);
                ui.zoom=1;ui.panX=ui.panY=0;ui.textureIdentity.clear();
                ui.probeX=ui.probeY=.5f;
            } else ui.status=ui.detailJob->error;
        }
        ui.detailJob.reset();
    }
    if(ui.requestDetail&&ui.result&&ui.result->raw&&(ui.result->analysis||ui.result->panorama)&&!ui.detailJob) {
        ui.requestDetail=false;
        auto job=std::make_shared<Stack::Editor::BracketingSession::DetailJob>();
        Raw::Bracketing::ProcessingRequest request;
        // A malformed completed recipe cannot safely borrow the current draft.
        if(Stack::Project::CaptureBracketingDetail(ui,snapshot.hdrInputRevision,*job,request.recipe,ui.status)) {
            ui.detailJob=job;request.analysis=job->source->analysis;
            const auto budget=Raw::Mfd::ResolveMfdProcessingMemoryBudget(0,Raw::Mfd::QueryPhysicalMemorySnapshot());
            request.memoryBudgetBytes=budget.valid?budget.budgetBytes:0;
            request.shouldCancel=[job]{return job->canceled.load();};
            const unsigned x=static_cast<unsigned>(ui.probeX*job->source->raw->metadata.visibleWidth);
            const unsigned y=static_cast<unsigned>(ui.probeY*job->source->raw->metadata.visibleHeight);
            if(!ProjectTasks().SubmitHighPriority([job,request,x,y] {
                try {
                    if(!job->canceled)job->preview=job->mode==Stack::Project::BracketingDetailMode::Proposed
                        ?Stack::BurstEngine::RenderNativeDetail(request,x,y,512)
                        :Stack::BurstEngine::RenderResultDetail(request,*job->source,x,y,512);
                }
                catch(const std::exception& e) {job->error=e.what();}
                job->done=true;
            })) {job->error="Could not schedule native detail.";job->done=true;}
        }
    }
    if(ui.publishRequested&&ui.result&&ui.completedRecipe==stored&&ui.completedRevision==snapshot.hdrInputRevision&&!ui.pending&&!ui.job&&!ui.failed) {
        if(m_HdrAdoptedRawResult&&m_HdrAdoptedRawResult->projectId==snapshot.projectId&&
           m_HdrAdoptedRawResult->sourceSetId==set->sourceSetId&&m_HdrAdoptedRawResult->inputRevision==snapshot.hdrInputRevision&&
           m_HdrAdoptedRawResult->contentHash==ui.result->raw->contentIdentityHash) {
            ui.publishRequested=false;
            if(ui.interactiveRaw) {
                ui.interactiveRaw.reset();
                ClearRawWorkspaceGraphScopeReadbackCaches();
                NoteRawWorkspaceRecipePreviewEdit(false);
                MarkRenderRefreshDirty();
            }
            return;
        }
        HdrAdoptedRawResult adopted;adopted.projectId=snapshot.projectId;adopted.sourceSetId=set->sourceSetId;
        adopted.inputRevision=snapshot.hdrInputRevision;adopted.rawData=ui.result->raw;
        adopted.contentHash=ui.result->raw->contentIdentityHash;
        m_BracketingPresentedSourceHash=0;
        m_HdrAdoptedRawResult=std::move(adopted);ui.publishRequested=false;
        OfferBracketGraphMasks(*ui.result->raw);
        ClearRawWorkspaceGraphScopeReadbackCaches();
        NoteRawWorkspaceRecipePreviewEdit(false);
        Stack::Editor::UpdateBracketingGalleryProject(m_RawWorkspace,snapshot,GetCurrentProjectFileName(),m_Project->store);
        m_RawWorkspaceCatalogChanged = true;
        InvalidateRawWorkspaceGalleryPresentation();
        for(auto& node:m_Project->graph.EditNodes()) if(node.kind==EditorNodeGraph::NodeKind::MultiFrameHdr&&node.multiFrameHdr.sourceSetId==set->sourceSetId) {
            node.multiFrameHdr.resultState="ready";node.multiFrameHdr.presentationStatus="Bracket result ready.";
        }
        m_RawWorkspaceStaleRenderStatusText.clear();m_MultiFrameProjectCoverRefreshPending=true;MarkRenderDirty();
    }
    // A superseded job can finish after navigation has left Bracketing. RAW
    // must start the requested revision without depending on that tab drawing.
    if (ui.processRequired && ui.pending && !ui.newProject && !ui.job && !ui.metadataJob &&
        !ui.failed && ui.awaitingProject.empty() && ImGui::GetTime()-ui.changedAt>.4 &&
        !(foreground && ImGui::IsAnyItemActive())) {
        ui.pending=false;
        CommitBracketingDraft(true,nullptr);
        return;
    }
    if(ui.waitingForMemory) {
        const auto now=ImGui::GetTime();
        if(now<ui.nextMemoryRetryCheck)return;
        ui.nextMemoryRetryCheck=now+1.;
        if (ui.galleryRequiredBytes) {
            auto grant = ui.readmitGalleryMemory(ui.galleryRequiredBytes);
            if (!grant.error.empty()) {
                ui.status = std::move(grant.error);
                ui.galleryRequiredBytes = 0;
                ui.waitingForMemory = ui.publishRequested = ui.pending = false;
                ui.failed = true;
                ui.activityNotifier.FailActivity(ui.activity,"Bracket processing failed.",ui.status);
                ui.activityLease.reset();
                m_MultiFrameGraphProcessingTaskState = Async::TaskState::Failed;
                m_MultiFrameGraphProcessingStatusText = ui.status;
                return;
            }
            if (!grant.hostBytes) return;
            ui.galleryRequiredBytes = 0;
            ui.galleryHostBytes = grant.hostBytes;
            ui.galleryWorkerLimit = grant.workers;
            // A granted retry can be deferred briefly by a live control gesture.
            ui.memoryRetryProbeAt = now;
        } else {
            const auto memory=Raw::Mfd::QueryPhysicalMemorySnapshot();
            const auto gained=[](std::uint64_t before,std::uint64_t after) {
                return after>before && after-before>=256ull*1024*1024;
            };
            const bool anotherCompleted=Stack::AutoBracket::ForegroundBurstCompletionGeneration()>ui.memoryCompletionGeneration;
            const bool gainedPhysical=memory.valid && (!ui.memoryAtFailure.valid ||
                gained(ui.memoryAtFailure.availablePhysicalBytes,memory.availablePhysicalBytes));
            const bool gainedCommit=memory.commitLimitKnown && (!ui.memoryAtFailure.commitLimitKnown ||
                gained(ui.memoryAtFailure.availableCommitBytes,memory.availableCommitBytes));
            const bool probeReady=ui.memoryRetryProbeAt>0 && now>=ui.memoryRetryProbeAt;
            const bool physicalReady=gainedPhysical || gainedCommit || anotherCompleted || probeReady;
            const bool commitReady=!memory.commitLimitKnown || memory.availableCommitBytes>=512ull*1024*1024;
            if(!physicalReady || !commitReady)return;
        }
    }
    if(!ui.galleryRecipeSaves &&
        Stack::Project::ShouldStartPendingBracketing(ui,ImGui::GetTime(),foreground && ImGui::IsAnyItemActive())) {
        ui.pending=false;
        StartBracketingProcessing(true,nullptr);
    }
}
void EditorModule::EnterBracketingRaw() {
    if(!IsBracketingActive()||Stack::Workspace::IsPreview()) return;
    TickBracketing();if(!m_Bracketing) return;
    if(m_Bracketing->failed||m_Bracketing->processRequired) return;
    if(!m_Bracketing->pending&&!m_Bracketing->job&&m_HdrAdoptedRawResult&&
       m_HdrAdoptedRawResult->projectId==m_Bracketing->projectId&&
       m_HdrAdoptedRawResult->sourceSetId==m_Bracketing->setId&&
       m_HdrAdoptedRawResult->inputRevision==m_Project->snapshot->hdrInputRevision) return;
    m_Bracketing->publishRequested=true;
    if(m_Bracketing->pending||(!m_Bracketing->result&&!m_Bracketing->job)) StartBracketingProcessing(true,nullptr);
    else TickBracketing();
}
