#include "AppShell.h"
#include "Async/TaskSystem.h"
#include "Project/ProjectPath.h"
#include "Library/LibraryManager.h"
#include "WorkspaceInputScope.h"
#include "imgui_internal.h"
#include "App/UiFrameBudget.h"

#include <algorithm>
#include <utility>

void AppShell::InitializeProjectWorkspaces() {
    auto workspace = std::make_unique<ProjectWorkspace>(m_NextProjectWorkspace++);
    workspace->rootTab = static_cast<int>(Stack::Workspace::Id::Raw);
    BindWorkspaceNotifications(*workspace);
    workspace->editor->SetPermanentGalleryWorkspace(true);
    if (m_UiPerformanceCapture) {
        workspace->editor->SetDocumentPersistenceEnabled(false);
        workspace->editor->SetWorkspaceAppStatePersistenceEnabled(false);
    }
    workspace->editor->Initialize(m_Window, m_Appearance.get());
    workspace->editor->EnterRawWorkspaceRootTab();
    m_ActiveProjectWorkspace = workspace->id;
    m_GalleryWorkspaceId = workspace->id;
    m_CurrentTabId = workspace->rootTab;
    m_RequestedTab = -1;
    m_Editor = workspace->editor.get();
    ConfigureWorkspaceEditor(*m_Editor);
    m_ProjectWorkspaces.push_back(std::move(workspace));
}

ProjectWorkspace* AppShell::FindProjectWorkspace(std::uint64_t id) const {
    for (const auto& workspace : m_ProjectWorkspaces)
        if (workspace->id == id) return workspace.get();
    return nullptr;
}

AppShell::LibraryToEditorProjectLoadPhase AppShell::ActiveProjectLoadPhase() const {
    const auto* workspace = FindProjectWorkspace(m_ActiveProjectWorkspace);
    return workspace ? workspace->loadTransition.phase : LibraryToEditorProjectLoadPhase::None;
}

std::uint64_t AppShell::CreateProjectWorkspace() {
    // An unscoped new document has no arbitrary first-folder owner in All photos.
    if (m_ActiveProjectWorkspace == m_GalleryWorkspaceId)
        return CreateProjectWorkspace(m_Editor && !m_Editor->IsRawWorkspaceAllFolders() &&
            !m_Editor->IsRawWorkspaceFolderBrowserOpen()
            ? m_Editor->GetRawWorkspaceState().workspaceRoot : std::filesystem::path{});
    const auto* owner = FindProjectWorkspace(m_ActiveProjectWorkspace);
    return CreateProjectWorkspace(owner ? owner->sourceWorkspaceRoot : std::filesystem::path{});
}

std::uint64_t AppShell::CreateProjectWorkspace(const std::filesystem::path& sourceWorkspaceRoot, bool scanFolder) {
    auto workspace = std::make_unique<ProjectWorkspace>(m_NextProjectWorkspace++);
    workspace->sourceWorkspaceRoot = sourceWorkspaceRoot;
    BindWorkspaceNotifications(*workspace);
    if (m_UiPerformanceCapture) {
        workspace->editor->SetDocumentPersistenceEnabled(false);
        workspace->editor->SetWorkspaceAppStatePersistenceEnabled(false);
    }
    workspace->editor->Initialize(m_Window, m_Appearance.get(), false, true);
    workspace->editor->SetPermanentGalleryWorkspace(false);
    workspace->editor->EnterRawWorkspaceRootTab();
    ConfigureWorkspaceEditor(*workspace->editor);
    if (scanFolder) workspace->editor->SetRawWorkspaceFolder(sourceWorkspaceRoot);
    const auto id = workspace->id;
    m_ProjectWorkspaces.push_back(std::move(workspace));
    return id;
}

void AppShell::ConfigureWorkspaceEditor(EditorModule& editor) {
    if (m_DiagnosticQueueCurrent) editor.SetDocumentPersistenceEnabled(false);
    auto* owner = &editor;
    const auto workspace=std::find_if(m_ProjectWorkspaces.begin(),m_ProjectWorkspaces.end(),
        [&](const auto& item){return item->editor.get()==owner;});
    // During construction the new workspace has not entered the collection yet.
    editor.SetGalleryNavigationTransition(m_GalleryNavigationMotion,
        workspace==m_ProjectWorkspaces.end()?m_NextProjectWorkspace-1:(*workspace)->id);
    // New tabs inherit current presentation defaults, not a stale disk copy.
    // This value-only snapshot contains no browse scope or project state.
    if (const auto* gallery = FindProjectWorkspace(m_GalleryWorkspaceId);
        gallery && gallery->editor.get() != owner) {
        auto preferences=gallery->editor->GetRawWorkspacePresentationPreferences();
        preferences.viewSectionTab=1;preferences.viewSectionOpen=true;
        editor.ApplyRawWorkspacePresentationPreferences(preferences);
    }
    editor.SetRawWorkspacePresentationPreferencesChangedHandler(
        [this, owner](const EditorModule::RawWorkspacePresentationPreferences& preferences) {
            if (m_UiPerformanceCapture || owner != m_Editor || owner->IsAutoBracketWorkspace()) return;
            const auto* gallery = FindProjectWorkspace(m_GalleryWorkspaceId);
            if (!gallery || gallery->editor.get() == owner) return;
            // Gallery remains the sole writer. Hidden editors cannot replace
            // global defaults or leak their source-folder context into them.
            gallery->editor->ApplyRawWorkspacePresentationPreferences(preferences, true);
        });
    editor.SetProjectVersionHandler([this](const std::filesystem::path& path) {
        for (const auto& workspace : m_ProjectWorkspaces) {
            if (Stack::Project::SameProjectPath(path,
                    Stack::Project::ResolveProjectStoreRoot(workspace->editor->GetCurrentProjectFileName()))) {
                workspace->editor->RequestCurrentProjectVersion();
                return true;
            }
        }
        return false;
    });
    editor.SetProjectRemovalGuard([this](const std::filesystem::path& path) {
        const auto usesPath = [&](const auto& workspace) {
            return Stack::Project::SameProjectPath(path,
                Stack::Project::ResolveProjectStoreRoot(workspace->editor->GetCurrentProjectFileName()));
        };
        return std::any_of(m_ProjectWorkspaces.begin(), m_ProjectWorkspaces.end(), usesPath) ||
            std::any_of(m_RetiredProjectWorkspaces.begin(), m_RetiredProjectWorkspaces.end(), usesPath);
    });
    editor.SetGalleryFileProtectionProvider([this] {
        std::vector<std::filesystem::path> paths;
        const auto appendOpen = [&](const GalleryTabOpen& target) {
            paths.push_back(target.path);
            paths.insert(paths.end(), target.bracketSources.begin(), target.bracketSources.end());
        };
        if (m_PendingGalleryTabOpen) appendOpen(*m_PendingGalleryTabOpen);
        for (const auto& target : m_GalleryTabOpenQueue) appendOpen(target);
        for (const auto& target : m_BackgroundGalleryTabOpens) appendOpen(target);
        const auto appendWorkspace = [&](const auto& workspace) {
            workspace->editor->AppendGalleryFileDependencies(paths);
            if (workspace->id != m_GalleryWorkspaceId) paths.push_back(workspace->sourceWorkspaceRoot);
            if (workspace->loadTransition.phase != ProjectLoadPhase::None)
                paths.emplace_back(workspace->loadTransition.projectFileName);
        };
        for (const auto& workspace : m_ProjectWorkspaces) appendWorkspace(workspace);
        for (const auto& workspace : m_RetiredProjectWorkspaces) appendWorkspace(workspace);
        m_QueueRenderer.AppendActiveFileDependencies(paths);
        for (const auto& item : m_Queue.Model().Snapshot()) {
            paths.push_back(item.path);
            if (item.projectSnapshot && item.projectSnapshot->rawProjectSnapshot)
                for (const auto& asset : item.projectSnapshot->rawProjectSnapshot->embeddedAssets)
                    if (asset.linkedSource && !asset.originalSourcePath.empty())
                        paths.push_back(std::filesystem::u8path(asset.originalSourcePath));
        }
        return paths;
    });
    editor.SetGalleryNavigationHandler([this, owner] {
        if (owner == m_Editor)
            QueueWorkspaceTabAction(WorkspaceTabAction::Select, m_GalleryWorkspaceId);
    });
    editor.SetRawGalleryQueueRequestHandler(
        [this](const Stack::RawGalleryQueue::Request& request) {
            return m_Queue.Model().AddGalleryRequest(request);
        });
    editor.SetProjectQueueRequestHandler(
        [this](const Stack::Queue::ProjectRequest& request) {
            return m_Queue.Model().AddProjectSnapshot(request);
        });
    editor.SetRawGalleryOpenSelectionHandler(
        [this, owner](EditorModule::RawGalleryOpenSelection selection,
                      bool bracket) {
            const bool processing = bracket || std::any_of(selection.items.begin(),selection.items.end(),
                [](const auto& item) { return !item.denoiseModel.empty(); });
            const bool foreground = owner == m_Editor;
            if (!foreground) {
                const auto* gallery = FindProjectWorkspace(m_GalleryWorkspaceId);
                if (!processing || !gallery || owner != gallery->editor.get()) return;
            }
            const auto fileOperation = [](const auto& workspace){return workspace->editor->GalleryFileOperationBusy();};
            if (processing && (std::any_of(m_ProjectWorkspaces.begin(),m_ProjectWorkspaces.end(),fileOperation) ||
                    std::any_of(m_RetiredProjectWorkspaces.begin(),m_RetiredProjectWorkspaces.end(),fileOperation))) {
                PostUiNotification(owner->GetNotifier(),UiNotificationSeverity::Error,
                    "A Gallery file operation is still running. Retry this selection after it finishes.", "gallery-processing-file-operation");
                return;
            }
            const auto intent=foreground ? m_GalleryNavigationMotion->NewIntent() : 0;
            if(foreground && m_PendingGalleryTabOpen) {
                m_BackgroundGalleryTabOpens.push_back(std::move(*m_PendingGalleryTabOpen));
                m_PendingGalleryTabOpen.reset();
            }
            const auto holdSources = [this](const std::vector<std::filesystem::path>& sources) {
                auto job = std::make_shared<Stack::App::GalleryWork>();
                job->captures = sources;
                job->captureCount = sources.size();
                if (auto* gallery = FindProjectWorkspace(m_GalleryWorkspaceId))
                    job->sources = gallery->editor->HoldGallerySources(sources);
                return job;
            };
            if (bracket) {
                if (selection.bracketSources.size() < 2u) return;
                GalleryTabOpen target;
                target.kind = GalleryTabOpen::Kind::Bracket;
                target.navigationGeneration=intent;
                // Brackets spanning folders use the first selected input's owner.
                // Resolve now: Gallery may navigate while this open is queued.
                target.sourceWorkspaceRoot = owner->ResolveRawWorkspaceSourceFolder(selection.bracketSources.front());
                target.transitionOrigin = owner->CaptureGalleryTransitionOrigin(selection.bracketSources.front());
                target.processing = holdSources(selection.bracketSources);
                target.bracketSources = std::move(selection.bracketSources);
                m_GalleryTabOpenQueue.push_back(std::move(target));
            } else {
                for (const auto& item : selection.items) {
                    GalleryTabOpen target;
                    target.denoiseModel = item.denoiseModel;
                    target.kind = !item.denoiseModel.empty() ? GalleryTabOpen::Kind::Denoise : item.project
                        ? GalleryTabOpen::Kind::Project
                        : GalleryTabOpen::Kind::Source;
                    target.openInSidebar = target.kind == GalleryTabOpen::Kind::Denoise || m_NavigationRail.openGalleryInSidebar;
                    target.path = item.path;
                    if (target.kind == GalleryTabOpen::Kind::Denoise) {
                        target.processing = holdSources({item.path});
                        target.processing->denoiseModel = item.denoiseModel;
                        target.processing->modelApproval = item.modelApproval;
                    }
                    target.transitionOrigin=!item.transitionOrigin.subject.empty()?item.transitionOrigin:
                        owner->CaptureGalleryTransitionOrigin(item.path);
                    target.navigationGeneration=(&item==&selection.items.back()) ? intent : 0;
                    target.sourceWorkspaceRoot = item.sourceWorkspaceRoot.empty()
                        ? owner->ResolveRawWorkspaceSourceFolder(item.path)
                        : item.sourceWorkspaceRoot;
                    if(target.kind != GalleryTabOpen::Kind::Denoise && target.navigationGeneration)m_GalleryNavigationMotion->AwaitPreview(target.transitionOrigin);
                    m_GalleryTabOpenQueue.push_back(std::move(target));
                }
                if (selection.items.size() == 1 && !selection.items.front().project && selection.items.front().denoiseModel.empty()) {
                    // The pending callback's lifetime distinguishes a yield
                    // from a dismissed prompt without polling the coordinator.
                    const auto action = std::make_shared<int>(0);
                    if (owner->RequestAutoBracketForeground("open an image", [this, intent, action] {
                        const auto open = std::find_if(m_GalleryTabOpenQueue.begin(), m_GalleryTabOpenQueue.end(),
                            [intent](const auto& target) { return target.navigationGeneration == intent; });
                        if (open != m_GalleryTabOpenQueue.end()) open->bracketYield.reset();
                    })) m_GalleryTabOpenQueue.back().bracketYield = action;
                }
            }
        });
    // Capture the owning editor, not the active tab pointer. An inspection
    // can finish after the user switches to a different project.
    editor.SetRawGalleryInspectionRequestHandler(
        [this, owner](const Stack::RawGalleryInspection::Request& request) {
            const auto inspect = [this, owner, request] {
                // A foreground request may have waited for bracketing. A
                // hidden tab must not replace or cancel the current tab's
                // inspection in the shared Queue renderer.
                if (owner != m_Editor && !request.cancel) return;
                std::string error;
                if (m_QueueRenderer.RequestInspection(request,
                        [owner, lease = owner->ProjectTasks().Retain()](Stack::RawGalleryInspection::Result result) {
                            owner->CompleteRawGalleryInspection(std::move(result));
                        }, &error, owner->GetNotifier())) return;
                Stack::RawGalleryInspection::Result result;
                result.requestId = request.requestId;
                result.error = error.empty()
                    ? "The Gallery inspection could not be started." : std::move(error);
                owner->CompleteRawGalleryInspection(std::move(result));
            };
            if (request.cancel || !owner->RequestAutoBracketForeground("inspect this image", inspect))
                inspect();
        });
}

bool AppShell::CanSwitchProjectWorkspace() const {
    return m_Editor && !m_NotificationPresenter.BlocksInput() && !m_CloseRequested && !m_PendingWorkspaceRetirement &&
        !m_MainWindowCloseSavePending && !m_FileActionSavePending &&
        m_ContinueMainWindowCloseSource.empty() &&
        !m_ProjectLoadSavePending && !m_RawWorkspaceSwitchSavePending &&
        m_PendingFileAction == PendingFileAction::None &&
        m_PendingFileMenuSaveAsDestination.empty() &&
        !m_ShowEditorSavePrompt && !m_ShowEditorNamePrompt &&
        !m_ShowRawWorkspaceSwitchPrompt && !m_ShowUnnamedEditorClosePrompt &&
        !m_ShowFileDispositionPrompt && !m_ShowOpenProjectPrompt &&
        !m_RootTabBodyFadeActive && !m_WorkspaceSwitcher.Visible() &&
        !m_ToolSwitcher.Visible() && !ImGui::GetTopMostPopupModal();
}

void AppShell::QueueWorkspaceTabAction(WorkspaceTabAction action, std::uint64_t id) {
    if (!CanSwitchProjectWorkspace()) return;
    m_GalleryNavigationMotion->NewIntent();
    if ((action == WorkspaceTabAction::Close || action == WorkspaceTabAction::ForceClose) && id == m_GalleryWorkspaceId) return;
    // Explicit pill navigation supersedes a root destination waiting on a load,
    // including selecting the already-active project.
    m_NavigationRail.requestedDestination = -1;
    m_WorkspaceTabAction = action;
    m_WorkspaceTabActionId = id;
}

bool AppShell::ActivateProjectWorkspace(std::uint64_t id, bool preserveNavigation) {
    if (id == m_ActiveProjectWorkspace) {
        if (id == m_GalleryWorkspaceId) {
            m_Editor->OpenRawWorkspaceGalleryWorkspace();
            RequestTabSwitch(static_cast<int>(Stack::Workspace::Id::Raw));
        }
        return true;
    }
    const auto next = std::find_if(m_ProjectWorkspaces.begin(), m_ProjectWorkspaces.end(),
        [id](const auto& workspace) { return workspace->id == id; });
    if (next == m_ProjectWorkspaces.end() || (FindProjectWorkspace(m_ActiveProjectWorkspace) && !m_Editor->FinishWorkspaceInteraction())) return false;
    if(id==m_GalleryWorkspaceId && m_GalleryNavigationMotion->Owns(m_ActiveProjectWorkspace)) {
        auto* gallery=FindProjectWorkspace(m_GalleryWorkspaceId);
        Stack::Renderer::GalleryTransitionOrigin destination;
        if(const auto* outgoing=FindProjectWorkspace(m_ActiveProjectWorkspace);gallery && outgoing)
            destination=gallery->editor->CaptureGalleryTransitionOrigin(std::filesystem::u8path(outgoing->galleryOrigin.subject));
        m_GalleryNavigationMotion->ReturnImage(std::move(destination));
    } else if(m_ActiveProjectWorkspace==m_GalleryWorkspaceId && id!=m_GalleryWorkspaceId &&
        !(*next)->galleryOrigin.subject.empty()) {
        auto origin=(*next)->galleryOpening && (*next)->galleryOpenIntent==m_GalleryNavigationMotion->Intent()
            ? (*next)->galleryOrigin : m_Editor->CaptureGalleryTransitionOrigin(std::filesystem::u8path((*next)->galleryOrigin.subject));
        if(origin.Valid() && !(*next)->galleryWaitingForAdmission && !(*next)->galleryWork) {
            const auto& rail=m_NavigationRail;
            m_GalleryNavigationMotion->BeginImage(std::move(origin),id,
                {rail.bodyPosition,{rail.bodyPosition.x+rail.bodySize.x,rail.bodyPosition.y+rail.bodySize.y}});
        } else m_GalleryNavigationMotion->CancelImage();
    } else if(id!=m_GalleryWorkspaceId && !m_GalleryNavigationMotion->Owns(id) &&
        m_GalleryNavigationMotion->HasImage())m_GalleryNavigationMotion->CancelImage();
    m_NavigationRail.requestedDestination = -1;
    if (m_ActiveProjectWorkspace != m_GalleryWorkspaceId)
        m_NavigationRail.lastEditingWorkspace = m_ActiveProjectWorkspace;
    if (m_ToolSwitcher.Open() || m_ToolSwitcher.cursorCaptured) CancelToolSwitcher();
    for (auto& workspace : m_ProjectWorkspaces) {
        if (workspace->id == m_ActiveProjectWorkspace) {
            // App destinations must not become a project's editing return point.
            const bool appSurface = m_CurrentTabId == static_cast<int>(Stack::Workspace::Id::Queue) ||
                m_CurrentTabId == static_cast<int>(Stack::Workspace::Id::Library);
            workspace->rootTab = appSurface && workspace->id != m_GalleryWorkspaceId &&
                !workspace->editor->IsAutoBracketWorkspace()
                ? static_cast<int>(Stack::Workspace::Id::Graph) : m_CurrentTabId;
        }
    }
    if(m_PendingGalleryTabOpen && m_PendingGalleryTabOpen->workspaceId==m_ActiveProjectWorkspace) {
        m_BackgroundGalleryTabOpens.push_back(std::move(*m_PendingGalleryTabOpen));
        m_PendingGalleryTabOpen.reset();
    }
    m_Editor->CancelMaskAuthoring();
    m_Editor->ExitFocusedNodeEditor();
    m_Editor->EndWorkspacePreview();
    m_Editor->SetWorkspaceDetachedWindowsVisible(false);
    m_Editor->SetLibraryWindowHovered(false);
    ReleaseLockedScrubCursor(false);
    Stack::Workspace::CloseOrdinaryPopups();
    ImGui::ClearActiveID();
    m_Library.DismissPreviewsForProjectLoad();
    m_SettingsPopupOpen = false;
    m_SettingsPopupOpenedAt = 0;
    m_LibraryWindowOpen = false;
    m_ActiveSyncLayerId.clear();
    m_Editor = (*next)->editor.get();
    m_ActiveProjectWorkspace = id;
    m_CurrentTabId = (*next)->rootTab;
    if (id != m_GalleryWorkspaceId && !m_Editor->IsViewMode())
        m_Editor->SetWorkspaceMode(Stack::Project::WorkspaceMode::Graph);
    if (id == m_GalleryWorkspaceId) {
        // Re-enter the existing browsing scope through rail, direct,
        // notification and retirement switches alike.
        (*next)->rawCatalogRefreshPending = true;
        m_CurrentTabId = static_cast<int>(Stack::Workspace::Id::Raw);
        m_Editor->EnterRawWorkspaceRootTab();
        m_Editor->OpenRawWorkspaceGalleryWorkspace();
    }
    m_Editor->SetWorkspaceDetachedWindowsVisible(true);
    if (!preserveNavigation) {
        m_RequestedTab = -1;
        m_RootTabBodyFadeActive = false;
        m_RootTabBodyFadeQueuedTab = -1;
        m_WorkspaceFinishPending = false;
        m_WorkspaceSwitcher.progress = 0;
        CancelToolSwitcher();
        const bool altWasDown = m_ToolSwitcher.wasDown;
        m_ToolSwitcher = {};
        m_ToolSwitcher.wasDown = altWasDown;
        m_ToolSwitcher.suppressed = altWasDown;
    }
    m_ScrollActiveProjectTabIntoView = true;
    UpdateWorkspacePreferencesOwner();
    return true;
}

void AppShell::TickProjectWorkspaces(Stack::App::UiFrameWorkBudget& workBudget) {
    m_GalleryNavigationMotion->Tick(ImGui::GetTime(),ImGui::GetFrameCount(),Stack::Notifications::SystemReducedMotion());
    SynchronizeRawWorkspaceFolder();
    if (auto* gallery = FindProjectWorkspace(m_GalleryWorkspaceId)) gallery->editor->RefreshGalleryProcessingVisibility();
    const auto openPendingGalleryTab = [this]() {
        if (!m_PendingGalleryTabOpen) return;
        auto* workspace = FindProjectWorkspace(m_PendingGalleryTabOpen->workspaceId);
        if (!workspace) {
            m_GalleryNavigationMotion->FinishWaiting(m_PendingGalleryTabOpen->navigationGeneration);
            m_PendingGalleryTabOpen.reset();
            return;
        }
        auto* editor = workspace->editor.get();
        GalleryTabOpen& target = *m_PendingGalleryTabOpen;
        if (target.processing) {
            if (m_PendingWorkspaceRetirement == workspace->id ||
                ((m_WorkspaceTabAction == WorkspaceTabAction::Close || m_WorkspaceTabAction == WorkspaceTabAction::ForceClose) &&
                 m_WorkspaceTabActionId == workspace->id)) return;
            auto* gallery = FindProjectWorkspace(m_GalleryWorkspaceId);
            if (!gallery) { m_PendingGalleryTabOpen.reset(); return; }
            std::string error;
            using Admission = Stack::App::GalleryJobAdmission;
            using Review = Stack::App::GalleryWork::Review;
            auto& job = *target.processing;
            if (job.review == Review::Remove) {
                std::vector<bool> flagged(job.captureCount);
                for (const auto& issue : job.dimensions->issues) flagged[issue.index] = true;
                std::vector<std::filesystem::path> kept;
                for (std::size_t i=0; i<flagged.size(); ++i)
                    if (!flagged[i]) kept.push_back(job.captures[i]);
                job.captures = kept;
                job.captureCount = kept.size();
                job.sources = gallery->editor->HoldGallerySources(kept);
                job.dimensions.reset();
                job.review = Review::Unchecked;
                target.sourceWorkspaceRoot = gallery->editor->ResolveRawWorkspaceSourceFolder(kept.front());
                workspace->sourceWorkspaceRoot = target.sourceWorkspaceRoot;
                target.bracketSources = std::move(kept);
            }
            const bool projectChanged = editor->IsDirty() || editor->IsRawWorkspaceProjectActive() ||
                !editor->GetCurrentProjectFileName().empty() || editor->IsDeferredLoadedProjectApplyActive();
            if (projectChanged) error = "The waiting project was edited. Queue these originals again from Gallery.";
            auto decision = job.review == Review::Cancel || projectChanged ? Admission::Result::Failed :
                m_GalleryJobAdmission.Try(target.processing, gallery->editor->ProjectTasks(), error);
            if (decision == Admission::Result::Failed && !projectChanged && m_PendingWorkspaceRetirement &&
                    m_PendingWorkspaceRetirement != workspace->id) decision = Admission::Result::Waiting;
            if (decision == Admission::Result::Review) {
                if (job.review == Review::Unchecked) Admission::RequestReview(target.processing,editor->GetNotifier());
                decision = Admission::Result::Waiting;
            }
            if (decision == Admission::Result::Waiting) {
                // Park this open so browsing and subsequent drops remain responsive.
                m_BackgroundGalleryTabOpens.push_back(std::move(*m_PendingGalleryTabOpen));
                m_PendingGalleryTabOpen.reset();
                return;
            }
            workspace->galleryWaitingForAdmission = false;
            if (decision == Stack::App::GalleryJobAdmission::Result::Failed) {
                if (!error.empty()) PostUiNotification(gallery->editor->GetNotifier(),
                    UiNotificationSeverity::Error, error, "gallery-processing-capacity");
                workspace->galleryOpening = false;
                m_GalleryNavigationMotion->FinishWaiting(workspace->pendingSidebarSelection);
                workspace->pendingSidebarSelection = 0;
                m_GalleryNavigationMotion->FinishWaiting(target.navigationGeneration);
                m_PendingGalleryTabOpen.reset();
                if (!projectChanged) m_PendingWorkspaceRetirement = workspace->id;
                return;
            }
            workspace->galleryWork = target.processing;
        }
        if (target.kind == GalleryTabOpen::Kind::Bracket) {
            editor->CreateBracketingCaptureSet(target.bracketSources, true,
                target.processing->hostBytes, target.processing->workers, target.sourceWorkspaceRoot,
                target.processing->dimensions->orientationOverrides,
                [this, weak = std::weak_ptr<Stack::App::GalleryWork>(target.processing)](std::uint64_t required) {
                    const auto job = weak.lock();
                    const auto* gallery = FindProjectWorkspace(m_GalleryWorkspaceId);
                    if (!job || !gallery) return Stack::RawWorkspace::GalleryMemoryGrant{0,0,"The Gallery job was closed."};
                    return m_GalleryJobAdmission.Readmit(job,required,gallery->editor->ProjectTasks());
                });
        } else if (target.kind == GalleryTabOpen::Kind::Denoise) {
            editor->StartGalleryDenoise(target.sourceWorkspaceRoot, target.path, target.denoiseModel);
        } else if (target.kind == GalleryTabOpen::Kind::Project) {
            // The queue releases this file before its editor reads a snapshot.
            // Other bracket jobs and tabs continue while this one cancels.
            const auto writing = [&](const auto& other) {
                return other->editor->IsAutoBracketProjectBusy(target.path);
            };
            if (std::any_of(m_ProjectWorkspaces.begin(), m_ProjectWorkspaces.end(), writing) ||
                std::any_of(m_RetiredProjectWorkspaces.begin(), m_RetiredProjectWorkspaces.end(), writing)) return;
            if (target.path.extension() != ".stack" && editor->IsRawWorkspaceScanBusy()) return;
            if (!editor->RequestOpenRawWorkspaceProjectFromGallery(target.path)) {
                workspace->galleryOpening=false;
                m_GalleryNavigationMotion->FinishWaiting(target.navigationGeneration);
                if(workspace->id==m_ActiveProjectWorkspace && m_GalleryNavigationMotion->Waiting(workspace->id))
                    QueueWorkspaceTabAction(WorkspaceTabAction::Select,m_GalleryWorkspaceId);
                PostUiNotification(editor->GetNotifier(), UiNotificationSeverity::Error,
                    "Could not open " + target.path.filename().string() + ".",
                    "gallery-project-open");
            }
        } else {
            editor->OpenGalleryOriginalInNewTab(target.sourceWorkspaceRoot, target.path);
        }
        m_PendingGalleryTabOpen.reset();
    };
    openPendingGalleryTab();
    if(!m_PendingGalleryTabOpen && !m_BackgroundGalleryTabOpens.empty() &&
        (!m_BackgroundGalleryTabOpens.front().processing ||
         m_BackgroundGalleryTabOpens.front().processing->retryAt <= std::chrono::steady_clock::now())) {
        m_PendingGalleryTabOpen=std::move(m_BackgroundGalleryTabOpens.front());
        m_BackgroundGalleryTabOpens.pop_front();
        openPendingGalleryTab();
        if(m_PendingGalleryTabOpen) {
            m_BackgroundGalleryTabOpens.push_back(std::move(*m_PendingGalleryTabOpen));
            m_PendingGalleryTabOpen.reset();
        }
    }
    while (!m_GalleryTabOpenQueue.empty()) {
        const auto& next = m_GalleryTabOpenQueue.front();
        if (!next.bracketYield || !next.bracketYield->expired()) break;
        m_GalleryNavigationMotion->FinishWaiting(next.navigationGeneration);
        m_GalleryTabOpenQueue.pop_front();
    }
    if (!m_PendingGalleryTabOpen && !m_GalleryTabOpenQueue.empty() &&
        !m_GalleryTabOpenQueue.front().bracketYield &&
        m_WorkspaceTabAction == WorkspaceTabAction::None &&
        CanSwitchProjectWorkspace()) {
        m_WorkspaceTabAction = WorkspaceTabAction::Create;
    }
    // Mutate the tab collection only between frames of workspace UI. No
    // button callback can delete an editor while its RenderUI is on the stack.
    if (m_PendingWorkspaceRetirement) FinishProjectWorkspaceRetirement();
    if (m_WorkspaceTabAction != WorkspaceTabAction::None && CanSwitchProjectWorkspace()) {
        const auto action = std::exchange(m_WorkspaceTabAction, WorkspaceTabAction::None);
        const auto id = std::exchange(m_WorkspaceTabActionId, 0);
        if (action == WorkspaceTabAction::ForceClose) {
            ConfirmForceCloseWorkspace(id);
            return;
        }
        if (action == WorkspaceTabAction::Select && id != m_ActiveProjectWorkspace) {
            auto* selected = FindProjectWorkspace(id);
            if (selected && !selected->galleryBracket &&
                (selected->galleryWaitingForAdmission || selected->galleryWork || selected->galleryOpening)) {
                // Brackets have a progress view even while queued.
                // Other projects need a drawable preview first.
                m_GalleryNavigationMotion->AwaitPreview({});
                selected->pendingSidebarSelection = m_GalleryNavigationMotion->Intent();
                selected->galleryOpenIntent = 0;
                return;
            }
        }
        if (action == WorkspaceTabAction::Close && CloseAutoBracketWorkspace(id)) return;
        if (action == WorkspaceTabAction::Close && id != m_ActiveProjectWorkspace) {
            const auto closing = std::find_if(m_ProjectWorkspaces.begin(), m_ProjectWorkspaces.end(),
                [id](const auto& workspace) { return workspace->id == id; });
            if (closing != m_ProjectWorkspaces.end()) {
                auto& editor = *(*closing)->editor;
                if (editor.FinishWorkspaceInteraction() && !editor.GetProjectFileCommandContext().busy &&
                    !editor.NeedsWorkspaceSaveBeforeTransition() &&
                    !editor.HasUnsavedBracketingDraft()) {
                    m_PendingWorkspaceRetirement = id;
                    return;
                }
            }
        }
        const bool leavingCurrent = action == WorkspaceTabAction::Create || id != m_ActiveProjectWorkspace;
        if (leavingCurrent && !m_Editor->FinishWorkspaceInteraction()) return;
        if (action == WorkspaceTabAction::Create && !m_GalleryTabOpenQueue.empty() &&
            !m_GalleryTabOpenQueue.front().bracketYield) {
            const auto& target = m_GalleryTabOpenQueue.front();
            const auto createdId = CreateProjectWorkspace(target.sourceWorkspaceRoot,
                target.kind == GalleryTabOpen::Kind::Project);
            // Tile bounds control the animation only. Even keyboard and offscreen
            // opens wait for a usable preview before taking over the Gallery.
            const bool staged = !target.processing && target.navigationGeneration;
            m_PendingGalleryTabOpen =
                std::move(m_GalleryTabOpenQueue.front());
            m_GalleryTabOpenQueue.pop_front();
            m_PendingGalleryTabOpen->workspaceId = createdId;
            if(auto* created=FindProjectWorkspace(createdId)) {
                created->galleryWaitingForAdmission = bool(m_PendingGalleryTabOpen->processing);
                created->galleryOrigin=m_PendingGalleryTabOpen->transitionOrigin;
                created->galleryOpening=staged || created->galleryWaitingForAdmission || m_PendingGalleryTabOpen->openInSidebar;
                created->galleryOpenIntent=created->galleryWaitingForAdmission || m_PendingGalleryTabOpen->openInSidebar
                    ? 0 : m_PendingGalleryTabOpen->navigationGeneration;
                created->galleryTileLoaderIntent=m_PendingGalleryTabOpen->navigationGeneration;
                created->galleryBracket=m_PendingGalleryTabOpen->kind==GalleryTabOpen::Kind::Bracket;
                created->galleryArrivalPending=(created->galleryBracket || m_PendingGalleryTabOpen->openInSidebar) && created->galleryOrigin.Valid();
                if (created->galleryBracket) {
                    created->rootTab=static_cast<int>(Stack::Workspace::Id::Graph);
                    created->editor->SetWorkspaceMode(Stack::Project::WorkspaceMode::View);
                }
                if (created->galleryBracket || m_PendingGalleryTabOpen->openInSidebar) {
                    m_NavigationRail.visibleUntil=ImGui::GetTime()+2.;
                    m_ScrollActiveProjectTabIntoView=true;
                }
            }
            openPendingGalleryTab();
        } else if (action == WorkspaceTabAction::Create) {
            ActivateProjectWorkspace(CreateProjectWorkspace());
        } else if (ActivateProjectWorkspace(id)) {
            if (action == WorkspaceTabAction::Close) {
                QueueFileAction(PendingFileAction::CloseWorkspace);
            } else if (action == WorkspaceTabAction::Select && id != m_GalleryWorkspaceId &&
                !m_Editor->IsAutoBracketWorkspace() && m_Editor->FinishWorkspaceInteraction()) {
                // Selecting even the already-active pill means returning to its
                // editor. Its project-owned View/Graph mode remains untouched.
                RequestTabSwitch(static_cast<int>(Stack::Workspace::Id::Graph));
            }
        }
    }
    if (m_PendingWorkspaceRetirement) FinishProjectWorkspaceRetirement();
    const auto pumpWorkspace = [&](ProjectWorkspace& workspace, bool foreground) {
        const auto started = std::chrono::steady_clock::now();
        // Selecting a running bracket changes presentation, not its loading policy.
        const bool interactive = foreground && !(workspace.galleryBracket && workspace.galleryOpening);
        workspace.editor->PumpNonRenderingWork(workBudget.ProgressSliceMs(
            interactive ? workBudget.Limits().projectApplyMs : 0.5), interactive);
        TickLibraryToEditorProjectLoadTransition(workspace);
        if (workspace.galleryOpening && workspace.galleryBracket && workspace.galleryWork &&
            workspace.editor->GalleryOpeningPreviewReady()) {
            // Keep the job and source claims until persistence finishes.
            workspace.galleryOpening = false;
        }
        if(workspace.galleryOpening && !workspace.galleryWaitingForAdmission && !workspace.galleryWork) {
            const bool requested=workspace.galleryOpenIntent && workspace.galleryOpenIntent==m_GalleryNavigationMotion->Intent() &&
                m_ActiveProjectWorkspace==m_GalleryWorkspaceId;
            if(!requested && workspace.galleryOpenIntent) {
                workspace.galleryOpenIntent=0;
                workspace.galleryArrivalPending=!foreground && m_ActiveProjectWorkspace==m_GalleryWorkspaceId;
                if(workspace.galleryArrivalPending) {
                    m_NavigationRail.visibleUntil=ImGui::GetTime()+2.;
                    m_ScrollActiveProjectTabIntoView=true;
                }
            }
            if(workspace.editor->GalleryLoadFailed() || (foreground && !workspace.galleryBracket)) {
                workspace.galleryOpening=false;
                m_GalleryNavigationMotion->FinishWaiting(workspace.galleryTileLoaderIntent);
            } else if(workspace.editor->GalleryOpeningPreviewReady() &&
                      (!requested || (CanSwitchProjectWorkspace() && ActivateProjectWorkspace(workspace.id)))) {
                workspace.galleryOpening=false;
                m_GalleryNavigationMotion->FinishWaiting(workspace.galleryTileLoaderIntent);
            }
        }
        if(foreground && !workspace.galleryBracket && m_GalleryNavigationMotion->Waiting(workspace.id) &&
            workspace.editor->GalleryLoadFailed())
            QueueWorkspaceTabAction(WorkspaceTabAction::Select,m_GalleryWorkspaceId);
        if (workspace.id!=m_ActiveProjectWorkspace) {
            // Allow already-running work to finish without starting another
            // automatic batch in every inactive tab.
            workspace.editor->TickBracketing(false);
            workspace.editor->UpdateBracketingPresentation(false);
        }
        if (workspace.galleryWork && !workspace.editor->IsGalleryBracketProcessing() &&
                !workspace.editor->IsGalleryDenoiseProcessing()) workspace.galleryWork.reset();
        if (workspace.pendingSidebarSelection) {
            if (workspace.pendingSidebarSelection != m_GalleryNavigationMotion->Intent() ||
                foreground || (!workspace.galleryOpening && workspace.editor->GalleryLoadFailed())) {
                m_GalleryNavigationMotion->FinishWaiting(workspace.pendingSidebarSelection);
                workspace.pendingSidebarSelection = 0;
            } else if (!workspace.galleryWaitingForAdmission && !workspace.galleryWork && !workspace.galleryOpening &&
                m_WorkspaceTabAction == WorkspaceTabAction::None && CanSwitchProjectWorkspace() &&
                ActivateProjectWorkspace(workspace.id)) {
                m_GalleryNavigationMotion->FinishWaiting(workspace.pendingSidebarSelection);
                workspace.pendingSidebarSelection = 0;
                RequestTabSwitch(static_cast<int>(Stack::Workspace::Id::Graph));
            }
        }
        workBudget.Charge(std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count());
    };
    // The visible document must not wait behind every open background tab.
    if (auto* foreground = FindProjectWorkspace(m_ActiveProjectWorkspace))
        pumpWorkspace(*foreground, true);

    // A count cap also bounds cheap-but-numerous pumps. Give one hidden owner a
    // turn even after an overrun, then rotate fairly on the next UI frame.
    std::size_t pumped = 0;
    for (std::size_t inspected = 0; inspected < m_ProjectWorkspaces.size() &&
            pumped < workBudget.Limits().backgroundProjects; ++inspected) {
        const auto index = m_BackgroundWorkspacePumpCursor % m_ProjectWorkspaces.size();
        auto& workspace = *m_ProjectWorkspaces[index];
        if (workspace.id != m_ActiveProjectWorkspace && pumped > 0 &&
            workBudget.RemainingMs() <= 0.0) break;
        m_BackgroundWorkspacePumpCursor = (index + 1) % m_ProjectWorkspaces.size();
        if (workspace.id == m_ActiveProjectWorkspace) continue;
        pumpWorkspace(workspace, false);
        ++pumped;
    }
    TickAutoBracketWorkspaces();
    // A retired editor waits only for its own tasks, external callbacks and
    // render clients. Another project's work cannot keep it alive indefinitely.
    {
        m_RetiredProjectWorkspaces.erase(std::remove_if(
            m_RetiredProjectWorkspaces.begin(), m_RetiredProjectWorkspaces.end(), [&](auto& workspace) {
            if (workspace->editor->AutoBracketWorkActive()) return false;
            if (!workspace->editor->IsWorkerShutdownReadyForAppClose()) return false;
            workspace->editor->Shutdown();
            return true;
        }), m_RetiredProjectWorkspaces.end());
    }
    if (!m_ContinueMainWindowCloseSource.empty() && !ImGui::GetTopMostPopupModal()) {
        const auto source = std::exchange(m_ContinueMainWindowCloseSource, {});
        RequestMainWindowClose(source.c_str());
    }
}

void AppShell::RetireCurrentProjectWorkspace() {
    if (m_ActiveProjectWorkspace == m_GalleryWorkspaceId) return;
    m_PendingWorkspaceRetirement = m_ActiveProjectWorkspace;
}

void AppShell::FinishProjectWorkspaceRetirement() {
    const auto retiringId = m_PendingWorkspaceRetirement;
    const auto current = std::find_if(m_ProjectWorkspaces.begin(), m_ProjectWorkspaces.end(),
        [retiringId](const auto& workspace) { return workspace->id == retiringId; });
    if (current == m_ProjectWorkspaces.end() || retiringId == m_GalleryWorkspaceId) {
        m_PendingWorkspaceRetirement = 0;
        m_ForceWorkspaceRetirement = false;
        return;
    }
    // Do not remove the active editor until it can safely relinquish input.
    if (!m_ForceWorkspaceRetirement &&
        ((*current)->editor->IsWorkspaceTransitionPending() || !(*current)->editor->FinishWorkspaceInteraction())) return;
    m_ForceWorkspaceRetirement = false;
    if (m_PendingGalleryTabOpen && m_PendingGalleryTabOpen->workspaceId == retiringId) m_PendingGalleryTabOpen.reset();
    m_BackgroundGalleryTabOpens.erase(std::remove_if(m_BackgroundGalleryTabOpens.begin(), m_BackgroundGalleryTabOpens.end(),
        [retiringId](const auto& open) { return open.workspaceId == retiringId; }), m_BackgroundGalleryTabOpens.end());
    m_PendingWorkspaceRetirement = 0;
    const auto index = static_cast<std::size_t>(current - m_ProjectWorkspaces.begin());
    const bool wasActive = retiringId == m_ActiveProjectWorkspace;
    if (wasActive && !m_UiPerformanceCapture && !(*current)->editor->IsAutoBracketWorkspace()) {
        if (const auto* gallery = FindProjectWorkspace(m_GalleryWorkspaceId))
            gallery->editor->ApplyRawWorkspacePresentationPreferences(
                (*current)->editor->GetRawWorkspacePresentationPreferences(), true);
    }
    m_GalleryNavigationMotion->Retire(retiringId);
    m_GalleryNavigationMotion->FinishWaiting((*current)->pendingSidebarSelection);
    m_GalleryNavigationMotion->FinishWaiting((*current)->galleryTileLoaderIntent);
    m_WorkspaceCompositor.ForgetProjectPreview(retiringId);
    auto retiring = std::move(*current);
    m_NotificationStore->InvalidateOwner(retiring->id);
    auto* retiringEditor = retiring->editor.get();
    retiring->loadTransition.Reset();
    retiringEditor->SetRawWorkspacePresentationPreferencesChangedHandler({});
    retiringEditor->SetWorkspaceAppStatePersistenceEnabled(false);
    m_ProjectWorkspaces.erase(current);
    retiring->editor->SetWorkspaceDetachedWindowsVisible(false);
    if (!retiring->editor->IsAutoBracketWorkspace()) retiring->editor->SetDocumentPersistenceEnabled(false);
    m_RetiredProjectWorkspaces.push_back(std::move(retiring));
    if (wasActive) ActivateProjectWorkspace(m_ProjectWorkspaces[std::min(index, m_ProjectWorkspaces.size() - 1)]->id);
    UpdateWorkspacePreferencesOwner();
    retiringEditor->RequestWorkerShutdownForAppClose();
}

void AppShell::ContinueMainWindowClose(const std::string& source) {
    m_CloseApprovedWorkspaces.push_back(m_ActiveProjectWorkspace);
    m_ContinueMainWindowCloseSource = source;
    Stack::Workspace::CloseOrdinaryPopups();
}

bool AppShell::AllWorkspaceWorkersReadyForClose() const {
    const auto ready = [](const auto& workspace) {
        return workspace->editor->IsWorkerShutdownReadyForAppClose();
    };
    return std::all_of(m_ProjectWorkspaces.begin(), m_ProjectWorkspaces.end(), ready) &&
        std::all_of(m_RetiredProjectWorkspaces.begin(), m_RetiredProjectWorkspaces.end(), ready);
}
