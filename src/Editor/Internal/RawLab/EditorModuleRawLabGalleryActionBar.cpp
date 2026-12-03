#include "App/UiPerformanceProbe.h"
#include "Editor/EditorModule.h"
#include "App/AppHeaderStyle.h"
#include "App/WorkspacePresentation.h"
#include "Library/LibraryControls.h"
#include "RawLabUiSupport.h"

#include <algorithm>
#include <array>
#include <string>

#include <imgui_internal.h>

namespace {
using Action = Stack::RawGalleryActions::Action;
using SortMode = Stack::RawWorkspace::RawGalleryFilmstripSortMode;
namespace Ui = Stack::LibraryUi;
}

void EditorModule::SetRawGalleryGridView(bool grid) {
    if (m_RawWorkspaceLabUi.galleryWorkspaceGrid == grid) return;
    Stack::UiPerformance::Probe::Accepted(Stack::UiPerformance::Probe::Visual::GalleryMode);
    const auto& browse = m_RawWorkspaceGalleryGridStacks;
    const auto& destination = grid ? browse.gridPosition : browse.filmstripPosition;
    auto& layout = m_RawWorkspaceGalleryLayoutAnimation;
    if (destination.HasPosition()) {
        layout.AnchorApplied();
    } else {
        std::string preferred = m_RawWorkspaceLabFilmstripHoverSourceKey;
        if (!m_RawWorkspaceLabFilmstripHoverProjectPath.empty()) {
            for (const auto& project : GetRawWorkspaceGalleryPresentation().projects) {
                if (project.projectPath.lexically_normal() ==
                    m_RawWorkspaceLabFilmstripHoverProjectPath.lexically_normal()) {
                    preferred = project.projectCoverKey;
                    break;
                }
            }
        }
        if (preferred.empty()) preferred = m_RawWorkspace.selectedSourceKey;
        layout.PrepareSwitch(preferred);
    }
    m_RawWorkspaceLabUi.galleryWorkspaceGrid = grid;
    if (grid) m_RawWorkspaceGalleryDisplayMode = Stack::RawWorkspace::GalleryDisplayMode::Grid;
    if (m_PermanentGalleryWorkspace) QueueRawWorkspaceAppStateSave();
}

bool EditorModule::RenderRawWorkspaceGalleryActionBar(bool nativeWindow) {
    // The permanent Gallery exposes actions only while a source selection is dragged.
    if(m_PermanentGalleryWorkspace)return false;
    const auto count = m_RawWorkspace.selectedSourceKeys.size() + m_RawWorkspaceLabSelectedProjectPaths.size();
    // Queue eligibility needs only selection and the connected service. Resolve
    // full action targets only on a click; do not rebuild indexes on every draw.
    const bool canQueue = count > 0 && m_RawGalleryQueueRequestHandler && !Stack::Workspace::IsPreview();
    const bool canCreate = m_RawWorkspace.selectedSourceKeys.size() >= 2 &&
        m_RawGalleryOpenSelectionHandler && !Stack::Workspace::IsPreview();
    const float unit = ImGui::GetFontSize() / 13.f;
    ImGui::PushID(nativeWindow ? "RawNativeGalleryActions" : "RawGalleryActions");
    float& amount=m_RawGallerySelectionAmount[nativeWindow ? 1 : 0];
    const float target = (canQueue || canCreate) ? 1.f : 0.f;
    m_RawGallerySelectionMotion[nativeWindow ? 1 : 0].Update(amount,target,.20f,
        ImGui::GetTime(),ImGui::GetFrameCount(),Ui::ReducedMotion());
    if (amount == 0.f) { ImGui::PopID(); return false; }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.f * unit, 6.f * unit));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.f * unit, 5.f * unit));
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * amount);
    ImGui::BeginChild("SelectionActions", ImVec2(0, (ImGui::GetFrameHeight() + 12.f * unit) * amount),
        ImGuiChildFlags_AlwaysUseWindowPadding,
        ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (canCreate && Ui::TextButton("Bracket"))
        ExecuteRawGalleryAction(Action::CreateCaptureSet, CaptureRawGalleryActionContext());
    if (canQueue) {
        const float queueWidth = ImGui::CalcTextSize("Queue").x + ImGui::GetStyle().FramePadding.x * 2.f;
        if (canCreate) ImGui::SameLine();
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - queueWidth));
        if (Ui::TextButton("Queue")) ExecuteRawGalleryAction(Action::AddToQueue, CaptureRawGalleryActionContext());
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::PopID();
    return false;
}

void EditorModule::RenderRawGallerySidebarControls(bool nativeWindow) {
    const float unit = ImGui::GetFontSize() / 13.f;
    ImGui::PushID(nativeWindow ? "NativeGallerySidebar" : "GallerySidebar");
    const bool canSort = !nativeWindow && m_RawWorkspaceGalleryContentMode ==
        Stack::RawWorkspace::GalleryContentMode::Gallery &&
        !m_RawWorkspace.workspaceRoot.empty() && CanEditRawWorkspaceFilmstripOrganization();
    const bool canChooseScope = !nativeWindow && m_PermanentGalleryWorkspace &&
        !GetRawWorkspaceSourceFolders().empty();
    const bool canChooseNativeSort = canSort || (canChooseScope && IsRawWorkspaceAllFolders());
    const bool navigator = !nativeWindow && m_PermanentGalleryWorkspace;
    using FooterAction = Stack::Editor::RawLabInternal::GalleryNavigatorFooterAction;
    FooterAction requested = FooterAction::None;
    if (navigator) {
        const auto organization = m_RawWorkspaceManualGroupings.find(GetRawWorkspaceGalleryScopeKey());
        const auto sort = organization != m_RawWorkspaceManualGroupings.end()
            ? organization->second.sortMode : SortMode::TimelineAll;
        const char* label = IsRawWorkspaceAllFolders() ? "All Folders" : sort == SortMode::TimelineAll ? "Capture time" :
            sort == SortMode::TimelineByFolder ? "Capture time by folder" :
            Stack::RawWorkspace::RawGalleryFilmstripSortModeLabel(sort);
        requested = m_RawGalleryNavigator.RenderFooter(m_RawWorkspaceLabUi.galleryWorkspaceGrid,
            m_RawWorkspaceLabUi.galleryPropertiesOpen, true, label);
        if (requested == FooterAction::Grid || requested == FooterAction::Filmstrip) {
            m_RawGallerySourceFoldersOpen = false;
            SetRawGalleryGridView(requested == FooterAction::Grid);
        }
    }
    // Layout children have zero padding/spacing. Menus retain useful native
    // gutters and row targets rather than inheriting the folder-body layout.
    if (navigator) {
        const float scale = ImGui::GetFontSize() / 14.f;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8 * scale, 6 * scale));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * scale, 12 * scale));
    }
    if (requested == FooterAction::Sort || (!navigator && Ui::IconButton("Sort", Ui::Icon::Sort, false, canSort || canChooseScope))) ImGui::OpenPopup("Sort");
    const auto workSize = ImGui::GetWindowViewport()->WorkSize;
    const float optionsWidth = std::max(1.f, std::min(290.f * unit, workSize.x - 24.f * unit));
    ImGui::SetNextWindowSizeConstraints(ImVec2(optionsWidth, 0),
        ImVec2(optionsWidth, std::max(1.f, workSize.y - 24.f * unit)));
    if (ImGui::BeginPopup("Sort")) {
        const auto workspaceKey = GetRawWorkspaceGalleryScopeKey();
        const auto organization = m_RawWorkspaceManualGroupings.find(workspaceKey);
        const auto current = organization != m_RawWorkspaceManualGroupings.end()
            ? organization->second.sortMode : SortMode::TimelineAll;
        ImGui::TextUnformatted("View options");
        ImGui::Separator();
        const bool folder=current==SortMode::TimelineByFolder || current==SortMode::TimelineByFolderOldestFirst ||
            current==SortMode::FolderThenNameAscending || current==SortMode::FolderThenNameDescending;
        const bool folderName=current==SortMode::FolderThenNameAscending || current==SortMode::FolderThenNameDescending;
        const bool name=current==SortMode::FileNameAscending || current==SortMode::FileNameDescending;
        const bool modified=current==SortMode::ModifiedNewestFirst || current==SortMode::ModifiedOldestFirst;
        const bool manual=current==SortMode::Manual;
        const bool oldest=current==SortMode::TimelineOldestFirst || current==SortMode::TimelineByFolderOldestFirst ||
            current==SortMode::ModifiedOldestFirst || current==SortMode::FileNameDescending;
        ImGui::BeginDisabled(!canChooseNativeSort);
        ImGui::TextDisabled("Organize by");
        ImGui::SetNextItemWidth(-1);
        if(ImGui::BeginCombo("##OrganizeBy",manual?"Custom order":folder?"Folder":name?"File name":modified?"Date modified":"Date taken")) {
            for(const auto mode:{SortMode::TimelineAll,SortMode::TimelineByFolder,SortMode::FileNameAscending,SortMode::ModifiedNewestFirst,SortMode::Manual}) {
                const char* title=mode==SortMode::TimelineAll?"Date taken":mode==SortMode::TimelineByFolder?"Folder":
                    mode==SortMode::FileNameAscending?"File name":mode==SortMode::ModifiedNewestFirst?"Date modified":"Custom order";
                if(ImGui::Selectable(title))SetRawWorkspaceFilmstripSortMode(mode);
            }
            ImGui::EndCombo();
        }
        if(!manual) {
            ImGui::TextDisabled("Order");
            ImGui::SetNextItemWidth(-1);
            if(ImGui::BeginCombo("##Order",folderName?(current==SortMode::FolderThenNameDescending?"Name Z to A":"Name A to Z"):name?(oldest?"Z to A":"A to Z"):(oldest?"Oldest first":"Newest first"))) {
                for(int reverse=0;reverse<2;++reverse) {
                    if(ImGui::Selectable(name?(reverse?"Z to A":"A to Z"):(reverse?"Oldest first":"Newest first"),oldest==bool(reverse))) {
                        SetRawWorkspaceFilmstripSortMode(folder?(reverse?SortMode::TimelineByFolderOldestFirst:SortMode::TimelineByFolder):
                            name?(reverse?SortMode::FileNameDescending:SortMode::FileNameAscending):
                            modified?(reverse?SortMode::ModifiedOldestFirst:SortMode::ModifiedNewestFirst):
                            (reverse?SortMode::TimelineOldestFirst:SortMode::TimelineAll));
                    }
                }
                ImGui::EndCombo();
            }
        }
        ImGui::EndDisabled();
        ImGui::Separator();
        if(ImGui::Checkbox("Include subfolders",&m_RawGalleryIncludeSubfolders)) {
            m_RawWorkspace.selectedSourceKeys.clear();
            m_RawWorkspace.selectedSourceKey.clear();
            m_RawWorkspaceLabSelectedProjectPaths.clear();
            m_RawWorkspaceLabProjectSelectionAnchor.clear();
            m_RawGalleryFilteredRevision=std::numeric_limits<std::uint64_t>::max();
            m_RawWorkspaceLabVisibleGalleryContentRevision=std::numeric_limits<std::uint64_t>::max();
            InvalidateRawWorkspaceGalleryPresentation(false);
            SaveRawWorkspaceAppState();
        }
        ImGui::TextDisabled("Thumbnail size");
        ImGui::SetNextItemWidth(-1);
        if(ImGui::SliderFloat("##ThumbnailSize",&m_RawWorkspaceLabUi.galleryThumbnailScale,.65f,1.75f,"%.1fx"))SaveRawWorkspaceAppState();
        if(ImGui::Checkbox("Image properties",&m_RawWorkspaceLabUi.galleryPropertiesOpen))SaveRawWorkspaceAppState();
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+ImGui::GetContentRegionAvail().x);
        ImGui::TextUnformatted("Dates use your computer's local calendar.");
        ImGui::PopTextWrapPos();ImGui::PopStyleColor();
        if(canSort && !folder && !name && !manual && !m_RawWorkspaceLabVisibleGallerySections.empty() && ImGui::BeginMenu("Jump to date")) {
            const auto& stacks=ResolveRawWorkspaceVisibleGalleryStacks();
            for(const auto& section:m_RawWorkspaceLabVisibleGallerySections) {
                if(section.dateLabel.empty() || section.firstStack>=stacks.size())continue;
                ImGui::PushID(section.dateKey.c_str());
                if(ImGui::MenuItem(section.dateLabel.c_str())) {
                    const auto& members=stacks[section.firstStack].sourceKeys;
                    if(!members.empty())m_RawLabGalleryScrollToSourceKey=m_RawWorkspaceLabUi.galleryWorkspaceGrid?
                        m_RawWorkspaceGalleryGridStacks.Cover(members,{}):members.front();
                    m_RawWorkspaceLabCollapsedGalleryGroups.erase("date:"+section.dateKey);
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopID();
            }
            ImGui::EndMenu();
        }
        if(ImGui::Button("Jump to start")) {
            m_RawWorkspaceLabGalleryScrollTargetY=0;
            m_RawWorkspaceLabGalleryScrollCurrentY=0;
            m_RawWorkspaceLabFilmstripScrollTargetX=0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (!navigator) {
        ImGui::SameLine(0, 8.f * unit);
        if (Ui::IconButton("View", Ui::Icon::View)) ImGui::OpenPopup("View");
    }
    if (ImGui::BeginPopup("View")) {
        if (nativeWindow) {
            for (const auto mode : {Stack::RawWorkspace::GalleryDisplayMode::Grid,
                    Stack::RawWorkspace::GalleryDisplayMode::List}) {
                if (ImGui::MenuItem(mode == Stack::RawWorkspace::GalleryDisplayMode::Grid ? "Grid" : "List",
                        nullptr, m_RawWorkspaceGalleryDisplayMode == mode)) {
                    m_RawWorkspaceGalleryDisplayMode = mode;
                    SaveRawWorkspaceAppState();
                }
            }
        } else {
            if (ImGui::MenuItem("Grid", nullptr, m_RawWorkspaceLabUi.galleryWorkspaceGrid)) SetRawGalleryGridView(true);
            if (ImGui::MenuItem("Filmstrip", nullptr, !m_RawWorkspaceLabUi.galleryWorkspaceGrid)) SetRawGalleryGridView(false);
        }
        ImGui::Separator();
        bool& properties = nativeWindow ? m_RawWorkspaceLabGalleryPanelsOpen : m_RawWorkspaceLabUi.galleryPropertiesOpen;
        if (ImGui::MenuItem("Image properties", nullptr, properties)) {
            properties = !properties;
            if (nativeWindow && !properties) CancelRawWorkspaceLabGalleryImagePreview();
        }
        ImGui::EndPopup();
    }
    if (!navigator) ImGui::SameLine(0, 8.f * unit);
    const bool properties = nativeWindow ? m_RawWorkspaceLabGalleryPanelsOpen : m_RawWorkspaceLabUi.galleryPropertiesOpen;
    if (requested == FooterAction::Properties || (!navigator && Ui::IconButton("Image properties", Ui::Icon::Details, properties))) {
        Stack::UiPerformance::Probe::Accepted(Stack::UiPerformance::Probe::Visual::Controls);
        if (nativeWindow) {
            m_RawWorkspaceLabGalleryPanelsOpen = !properties;
            if (properties) CancelRawWorkspaceLabGalleryImagePreview();
        } else m_RawWorkspaceLabUi.galleryPropertiesOpen = !properties;
    }
    if (!navigator) {
        ImGui::SameLine(0, 8.f * unit);
        const float moreX = ImGui::GetWindowContentRegionMax().x - 34.f * unit;
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), moreX));
    }
    if (requested == FooterAction::More || (!navigator && Ui::IconButton("More", Ui::Icon::More))) ImGui::OpenPopup("More");
    if (ImGui::BeginPopup("More")) {
        if (navigator && ImGui::MenuItem("Saved projects", nullptr,
                m_RawWorkspaceGalleryContentMode == Stack::RawWorkspace::GalleryContentMode::Projects)) {
            m_RawWorkspace.selectedSourceKeys.clear();
            m_RawWorkspaceLabSelectedProjectPaths.clear();
            m_RawWorkspaceGalleryContentMode = Stack::RawWorkspace::GalleryContentMode::Projects;
            InvalidateRawWorkspaceGalleryPresentation(false);
            SaveRawWorkspaceAppState();
        }
        RenderAutoBracketControls(true);
        ImGui::Separator();
        RenderRawWorkspaceGalleryFileMenu(false);
        // Menus resolve their selection only while open. Execution retains the
        // existing catalog, project-protection and owner checks.
        const auto context = CaptureRawGalleryActionContext();
        const auto item = [&](Action action) {
            const auto availability = Stack::RawGalleryActions::GetAvailability(context, action);
            if (!availability.enabled) return;
            if (ImGui::MenuItem(Stack::RawGalleryActions::Label(action))) ExecuteRawGalleryAction(action, context);
        };
        if (!IsRawWorkspaceFolderBrowserOpen() && !context.items.empty()) {
            ImGui::Separator();
            item(Action::CreateCaptureSet);
            item(Action::NewSavedVersion);
            item(Action::CopyPath);
            item(Action::MoveToTrash);
            item(Action::RevertProjects);
        }
        ImGui::EndPopup();
    }
    if (navigator) ImGui::PopStyleVar(2);
    ImGui::PopID();
}

void EditorModule::RenderRawGalleryPropertyActions(const Stack::RawWorkspace::SourceRecord* source,
    const std::filesystem::path& projectPath) {
    const bool selected = !m_RawWorkspace.selectedSourceKeys.empty() || !m_RawWorkspaceLabSelectedProjectPaths.empty();
    auto context = selected ? CaptureRawGalleryActionContext() : Stack::RawGalleryActions::Context{};
    if (!selected) {
        if (!source && projectPath.empty()) return;
        context.workspaceRoot = m_RawWorkspace.workspaceRoot;
        context.catalogGeneration = m_RawWorkspaceScanGeneration;
        context.previewOnly = Stack::Workspace::IsPreview();
        Stack::RawGalleryActions::Item item;
        item.kind = projectPath.empty() ? Stack::RawGalleryActions::ItemKind::Source : Stack::RawGalleryActions::ItemKind::Project;
        item.path = projectPath.empty() ? source->absolutePath : projectPath;
        context.items.push_back(std::move(item));
    }
    if (context.items.empty()) return;
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    if (context.items.size() > 1) ImGui::TextDisabled("%zu selected", context.items.size());
    else if (selected) {
        const auto& target = context.items.front();
        const auto displayedPath = projectPath.empty() && source ? source->absolutePath : projectPath;
        if (target.path != displayedPath) {
            ImGui::TextDisabled("Actions for selected image");
            ImGui::TextWrapped("%s", target.path.filename().u8string().c_str());
        }
    }
    const auto button = [&](const char* label, Action action, bool fullWidth = false) {
        const auto availability = Stack::RawGalleryActions::GetAvailability(context, action);
        if (Ui::TextButton(label, availability.enabled, fullWidth ? ImVec2(-1, 0) : ImVec2()))
            ExecuteRawGalleryAction(action, context);
    };
    if (selected) {
        const bool showCopy = m_RawWorkspaceGalleryContentMode != Stack::RawWorkspace::GalleryContentMode::Gallery &&
            context.focusedIndex < context.items.size() &&
            context.items[context.focusedIndex].kind == Stack::RawGalleryActions::ItemKind::Project;
        if (showCopy) {
            button("Copy edits", Action::CopyEdits);
            Stack::Editor::RawLabInternal::ContinueRawLabControlRow("Paste edits", 6.f);
        }
        button(m_GalleryApplyChooseTarget ? "Apply to selection" : "Paste edits", Action::PasteEdits, !showCopy);
        if (showCopy && UsesGalleryPresetPreviews()) button("Apply project...", Action::ApplyProject, true);
    }
    if (m_RawWorkspaceGalleryContentMode == Stack::RawWorkspace::GalleryContentMode::Unlinked)
        button("Locate folder...", Action::Relink, true);
    button("Open location", Action::ShowInExplorer, true);
}
