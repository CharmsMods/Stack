#include "Editor/EditorModule.h"
#include "Raw/RawLoader.h"

#include <imgui_internal.h>
#include <algorithm>
#include <string_view>
#include <unordered_set>

namespace {

using SourceViews = std::unordered_map<std::string, const Stack::RawWorkspace::GallerySourceView*>;
using Sources = std::vector<Stack::RawWorkspace::SourceRecord>;

const Stack::RawWorkspace::SourceRecord* PresentedSource(const SourceViews& views, const Sources& sources,
                                                        const std::string& key) {
    const auto found = views.find(key);
    if (found == views.end() || found->second->sourceIndex >= sources.size()) return nullptr;
    const auto& source = sources[found->second->sourceIndex];
    return source.relativePathKey == key ? &source : nullptr;
}

} // namespace

bool Stack::Editor::RawLabInternal::GalleryCardSelected(const std::vector<std::string>& selected,
    const std::string& key, const std::vector<std::string>* collapsedMembers) {
    if (std::find(selected.begin(), selected.end(), key) != selected.end()) return true;
    if (!collapsedMembers || selected.empty()) return false;
    const std::unordered_set<std::string_view> members(collapsedMembers->begin(), collapsedMembers->end());
    return std::any_of(selected.begin(), selected.end(), [&](const auto& member) {
        return members.count(member) != 0;
    });
}

void EditorModule::BeginGalleryThrow(const std::string& key, const std::vector<std::string>* group,
                                    bool collapsed, const ImRect& bounds) {
    auto& drag = m_RawWorkspaceGalleryGridStacks.transfer;
    if (drag.active || drag.dispatching) return;
    drag.Clear();
    const auto& selected = m_RawWorkspace.selectedSourceKeys;
    if (Stack::Editor::RawLabInternal::GalleryCardSelected(selected, key, collapsed ? group : nullptr))
        drag.keys = selected;
    else if (collapsed && group && !group->empty()) drag.keys = *group;
    else drag.keys.push_back(key);

    ResolveRawWorkspaceVisibleGalleryStacks();
    drag.paths.reserve(drag.keys.size());
    for (const auto& member : drag.keys) {
        const auto* source = PresentedSource(m_RawWorkspaceLabGalleryViewsBySource, m_RawWorkspace.sources, member);
        if (!source || source->absolutePath.empty()) {
            drag.Clear();
            return;
        }
        if (drag.cameraCapturesOnly)
            drag.cameraCapturesOnly = Raw::RawLoader::IsRawPath(source->absolutePath.u8string());
        const auto index = drag.paths.size();
        drag.paths.push_back(source->absolutePath);
        if (index < drag.photos.size())
            drag.photos[index] = CaptureGalleryTransitionOrigin(source->absolutePath, member, bounds);
    }
    drag.Start(ImGui::GetIO().MousePos);
}

bool EditorModule::UpdateGalleryThrow() {
    auto& grid = m_RawWorkspaceGalleryGridStacks;
    auto& drag = grid.transfer;
    using Drop = Stack::Editor::RawLabInternal::PhotoDrop;
    const auto action = drag.Draw();
    if (action == Drop::None) return false;

    ImGui::ClearDragDrop();
    m_RawWorkspaceLabFilmstripDragState = {};
    grid.dragged.clear();

    // A scan may publish while the pointer is held. Revalidate against the current
    // catalog in linear time without looking up paths on disk.
    ResolveRawWorkspaceVisibleGalleryStacks();
    for (size_t i = 0; i < drag.paths.size(); ++i) {
        const auto* source = PresentedSource(m_RawWorkspaceLabGalleryViewsBySource, m_RawWorkspace.sources, drag.keys[i]);
        if (!source || source->absolutePath != drag.paths[i]) {
            GetNotifier().Error("The folder changed during this drag. Select the photos again.");
            drag.Clear();
            return true;
        }
    }

    switch (action) {
    case Drop::Merge:
        QueueGalleryBurst(drag.paths);
        break;
    case Drop::Denoise:
        QueueGalleryDenoise(drag.paths.front());
        break;
    case Drop::Group: {
        std::vector<std::string> rest(drag.keys.begin() + 1, drag.keys.end());
        MergeRawWorkspaceFilmstripStackMembers(rest, {drag.keys.front()});
        break;
    }
    case Drop::Export:
    case Drop::Trash: {
        const auto context = CaptureRawGalleryActionContext(false, &drag.keys);
        if (context.items.size() == drag.keys.size()) {
            using Action = Stack::RawGalleryActions::Action;
            ExecuteRawGalleryAction(action == Drop::Export ? Action::AddToQueue : Action::MoveToTrash, context);
        } else {
            GetNotifier().Error("The Gallery could not resolve all the selected photos.");
        }
        break;
    }
    case Drop::NewFolder:
        if (GalleryFileOperationBusy() || !m_RawGalleryNavigator.RequestNewFolder(drag.paths))
            GetNotifier().Error("Choose photos in one folder and finish any open file operation first.");
        else
            m_RawSettingsPanelRequested = true;
        break;
    case Drop::None:
        break;
    }
    drag.Finish(false);
    return true;
}
