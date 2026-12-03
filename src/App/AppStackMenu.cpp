#include "AppShell.h"
#include "Utils/FileDialogs.h"
#include "App/PlatformHelpers.h"
#include <algorithm>

void AppShell::RenderStackMenu() {
    auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(300.0f, 0.0f),
        ImVec2(440.0f, viewport->Size.y * 0.85f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 12.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f, 5.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 9.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    if (ImGui::BeginPopup("GlobalFileMenu")) {
        const EditorModule::ProjectFileCommandContext context =
            m_Editor->GetProjectFileCommandContext();
        const auto drawMenuIcon = [](unsigned int texture, bool enabled = true) {
            if (texture == 0) {
                return;
            }
            const ImVec2 itemMin = ImGui::GetItemRectMin();
            const ImVec2 itemMax = ImGui::GetItemRectMax();
            const float iconSize = std::min(15.0f, itemMax.y - itemMin.y - 5.0f);
            const ImVec2 iconMin(
                itemMin.x + 6.0f,
                itemMin.y + (itemMax.y - itemMin.y - iconSize) * 0.5f);
            const ImVec2 iconMax(iconMin.x + iconSize, iconMin.y + iconSize);
            ImVec4 tint = ImGui::GetStyleColorVec4(ImGuiCol_Text);
            if (!enabled) {
                tint = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
            }
            ImGui::GetWindowDrawList()->AddImage(
                (ImTextureID)(intptr_t)texture,
                iconMin,
                iconMax,
                ImVec2(0.0f, 0.0f),
                ImVec2(1.0f, 1.0f),
                ImGui::ColorConvertFloat4ToU32(tint));
        };
        const auto fileMenuItem = [&drawMenuIcon](
                                      const char* label,
                                      const char* shortcut,
                                      unsigned int texture,
                                      bool enabled = true) {
            // Dear ImGui menu items own the text/shortcut/arrow columns, while
            // the icon is drawn over the row. Reserve a full, scale-friendly
            // icon column so the label never crosses the glyph.
            const std::string paddedLabel = std::string("        ") + label;
            const bool activated = ImGui::MenuItem(
                paddedLabel.c_str(), shortcut, false, enabled);
            drawMenuIcon(texture, enabled);
            return activated;
        };
        const auto menuSeparator = []() {
            ImGui::Dummy(ImVec2(0.0f, 2.0f));
            ImGui::Dummy(ImVec2(0.0f, 2.0f));
        };
        if (m_ActiveProjectWorkspace == m_GalleryWorkspaceId &&
            (m_CurrentTabId == 3 || m_CurrentTabId == 5)) {
            m_Editor->RenderRawWorkspaceGalleryFileMenu();
            if (fileMenuItem("Project library", nullptr, m_FileOpenProjectTexture, CanSwitchProjectWorkspace())) {
                m_NavigationRail.galleryView = false;
                QueueRailNavigation(static_cast<int>(Stack::Workspace::Id::Library));
            }
            menuSeparator();
        }
        if (fileMenuItem(
                "New Editor Project",
                "Ctrl+N",
                m_FileNewTexture,
                context.canCreateEditorProject)) {
            QueueFileAction(PendingFileAction::NewEditorProject);
        }
        if (fileMenuItem(
                "Open Project...",
                "Ctrl+O",
                m_FileOpenProjectTexture,
                context.canOpen)) {
            m_ShowOpenProjectPrompt = true;
        }

        menuSeparator();
        if (ImGui::BeginMenu("Current Project", context.sessionKind != EditorModule::ProjectSessionKind::Empty)) {
            ImGui::TextDisabled("%s", m_Editor->GetCurrentProjectName().c_str());
            if (fileMenuItem(
                    "Save Project",
                    "Ctrl+S",
                    m_FileSaveTexture,
                    context.canSave)) {
                RequestFileMenuSave();
            }
            if (fileMenuItem(
                    "Save As...",
                    "Ctrl+Shift+S",
                    m_FileSaveTexture,
                    context.canSaveAs)) {
                RequestFileMenuSaveAs();
            }
            if (fileMenuItem("Create Version", nullptr, m_FileSaveTexture, context.canSaveAs))
                m_Editor->RequestCurrentProjectVersion();
            if (fileMenuItem("Rename...", nullptr, m_FileSaveTexture, context.canSave)) {
                m_ProjectRenameWorkspace = m_ActiveProjectWorkspace;
                m_ProjectRenameDocument = m_Editor->EnsureProjectDocumentId();
                snprintf(m_ProjectRenameBuffer, sizeof(m_ProjectRenameBuffer), "%s", m_Editor->GetCurrentProjectName().c_str());
                m_ShowProjectRenamePrompt = true;
            }
            if (fileMenuItem("Show in Explorer", nullptr, m_FileOpenProjectTexture, !context.projectPath.empty()))
                PlatformHelpers::RevealPathInExplorer(context.projectPath);

            if (fileMenuItem("Pack portable project...", nullptr, m_FileSaveTexture, context.canSaveAs)) {
                const auto workspaceId = m_ActiveProjectWorkspace;
                const auto documentId = m_Editor->EnsureProjectDocumentId();
                const auto name = m_Editor->GetCurrentProjectName() + ".stack";
                const auto destination = FileDialogs::SaveProjectFileDialog("Pack Portable Project", name.c_str());
                auto* workspace = FindProjectWorkspace(workspaceId);
                if (!destination.empty() && workspace && workspace->editor->GetProjectDocumentId() == documentId)
                    workspace->editor->RequestProjectCopy(std::filesystem::u8path(destination), true, false);
            }

            menuSeparator();
            const char* closeLabel = (context.sessionKind == EditorModule::ProjectSessionKind::RawPreview ||
                context.sessionKind == EditorModule::ProjectSessionKind::RasterPreview)
                ? "Close Preview"
                : "Close Project";
            if (fileMenuItem(
                    closeLabel,
                    "Ctrl+W",
                    m_FileExitProgramTexture,
                    context.canClose)) {
                QueueFileAction(PendingFileAction::CloseCurrent);
            }
            ImGui::EndMenu();
        }
        menuSeparator();
        if (fileMenuItem(
                "Exit Stack",
                nullptr,
                m_FileExitProgramTexture)) {
            RequestMainWindowClose("file-menu-exit");
        }
        if (context.busy && !context.busyReason.empty()) {
            ImGui::Separator();
            ImGui::TextDisabled("%s", context.busyReason.c_str());
        }
        if ((m_CurrentTabId == 3 || m_CurrentTabId == 5) && !m_Editor->IsAutoBracketWorkspace()) {
            if (m_Editor->IsRawWorkspaceInfoAvailable() && !m_Editor->IsRawWorkspaceGalleryWorkspaceOpen() &&
                ImGui::MenuItem("Image information", nullptr, m_Editor->IsRawWorkspaceInfoOpen()))
                m_Editor->ToggleRawWorkspaceInfo();
            if (m_Editor->IsRawWorkspaceLockedByEditorProject() &&
                ImGui::MenuItem("Switch to RAW editing", nullptr, false, !m_RawWorkspaceSwitchSavePending)) {
                if (m_Editor->NeedsWorkspaceSaveBeforeTransition()) m_ShowRawWorkspaceSwitchPrompt = true;
                else m_Editor->CloseEditorProjectAndActivateRawWorkspace();
            }
        }
        menuSeparator();
        if (ImGui::MenuItem("Settings")) {
            m_SettingsPopupOpen = true;
            m_SettingsPopupOpenedAt = ImGui::GetTime();
        }
        if (ImGui::MenuItem("Errors")) OpenErrorCenter();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(5);
    if (m_ShowProjectRenamePrompt) {
        ImGui::OpenPopup("Rename Project");
        m_ShowProjectRenamePrompt = false;
    }
    if (ImGui::BeginPopupModal("Rename Project", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::InputText("Name", m_ProjectRenameBuffer, sizeof(m_ProjectRenameBuffer));
        if (ImGui::Button("Save name")) {
            auto* workspace = FindProjectWorkspace(m_ProjectRenameWorkspace);
            if (workspace && workspace->editor->GetProjectDocumentId() == m_ProjectRenameDocument &&
                std::string(m_ProjectRenameBuffer).find_first_not_of(" \t\r\n") != std::string::npos)
                workspace->editor->RequestSaveCurrentProject(m_ProjectRenameBuffer);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}
