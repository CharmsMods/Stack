#pragma once

#include "App/ProjectLoadTransition.h"
#include "Animation/ControlMotion.h"
#include "Renderer/GalleryTransitionOrigin.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

class EditorModule;
namespace Stack::App { struct GalleryWork; }
namespace Stack::Project { class ProjectSession; }

// A workspace owns its editor for its entire lifetime. The permanent Gallery
// uses the same lifetime without a project tab. Workers and save callbacks
// keep targeting their owner when another workspace becomes visible.
struct ProjectWorkspace {
    explicit ProjectWorkspace(std::uint64_t workspaceId);
    ~ProjectWorkspace();
    ProjectWorkspace(const ProjectWorkspace&) = delete;
    ProjectWorkspace& operator=(const ProjectWorkspace&) = delete;

    std::uint64_t id;
    Stack::Animation::ControlMotion pillMotion;
    std::shared_ptr<Stack::Project::ProjectSession> project;
    std::unique_ptr<EditorModule> editor;
    // The source owning this project, not whichever folder Gallery browses now.
    // An empty origin leaves Gallery's current scope unchanged on return.
    std::filesystem::path sourceWorkspaceRoot;
    int rootTab = 5;
    ProjectLoadTransition loadTransition;
    Stack::Renderer::GalleryTransitionOrigin galleryOrigin;
    std::uint64_t galleryOpenIntent = 0;
    std::uint64_t pendingSidebarSelection = 0;
    std::uint64_t galleryTileLoaderIntent = 0;
    bool galleryOpening = false;
    bool galleryBracket = false;
    bool galleryWaitingForAdmission = false;
    std::shared_ptr<Stack::App::GalleryWork> galleryWork;
    bool galleryArrivalPending = false;
    double galleryArrivalStarted = -1;
    bool rawCatalogRefreshPending = false;
    std::uint64_t observedProjectCatalogRevision = 0;
    std::string previewDocumentId;
    std::uint64_t previewLoadGeneration = 0;
};
