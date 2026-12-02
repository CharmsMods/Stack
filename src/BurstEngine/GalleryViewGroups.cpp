#include "GalleryViewState.h"
#include "FolderGalleryCatalog.h"
#include <utility>

namespace Stack::BurstEngine {

namespace {
bool IsDngOutput(const GalleryItem& item) {
    return item.finished && _wcsicmp(item.path.extension().c_str(),L".dng")==0;
}
}
bool GalleryView::SelectionAcceptsLooks() const { return state_->selectedDngOutputs==0; }

void GalleryView::State::IndexSelection(const GalleryPresentation& view) {
    selected.clear();
    selectedDngOutputs=0;
    partialCounts.clear();
    for (auto it = selectedSources.begin(); it != selectedSources.end();) {
        const auto found = view.positions.find(*it);
        if (found == view.positions.end()) it = selectedSources.erase(it);
        else {
            const int index = found->second;
            if(selected.insert(index).second && IsDngOutput(view.items[index])) ++selectedDngOutputs;
            if (view.items[index].PhotoCount() > 1) ++partialCounts[index];
            ++it;
        }
    }
    for (auto it = partialCounts.begin(); it != partialCounts.end();) {
        if (it->second == view.items[it->first].PhotoCount()) it = partialCounts.erase(it);
        else ++it;
    }
}

void GalleryView::State::ClearSelection() {
    selected.clear();
    selectedDngOutputs=0;
    selectedSources.clear();
    partialCounts.clear();
}

void GalleryView::State::SelectCard(int index, bool on) {
    const auto& item = display->items[index];
    partialCounts.erase(index);
    if (on) {
        if (selected.insert(index).second && IsDngOutput(item)) ++selectedDngOutputs;
    } else if (selected.erase(index) && IsDngOutput(item)) --selectedDngOutputs;
    const auto apply = [&](const auto& path) {
        if (on) selectedSources.insert(path);
        else selectedSources.erase(path);
    };
    if (item.group && !item.expandedMember) {
        for (const auto& path : item.group->members) apply(path);
    } else apply(item.path);
}

std::vector<std::filesystem::path> GalleryView::State::Paths(bool sourcesOnly) const {
    std::vector<std::filesystem::path> result;
    result.reserve(selectedSources.size());
    for (int index : selected) {
        const auto& item = display->items[index];
        if (sourcesOnly && item.finished) continue;
        if (item.group && !item.expandedMember) {
            for (const auto& path : item.group->members)
                if (selectedSources.count(path)) result.push_back(path);
        } else result.push_back(item.path);
    }
    return result;
}

GalleryKeys GalleryView::State::RelativeKeys(const std::vector<std::filesystem::path>& paths) const {
    GalleryKeys keys;
    keys.reserve(paths.size());
    for (const auto& path : paths) keys.push_back(path.lexically_relative(catalog->root).generic_u8string());
    return keys;
}

void GalleryView::State::Dispatch(GalleryAction intent, std::vector<std::filesystem::path> paths, int target) {
    if (paths.empty() || intent == GalleryAction::None) return;
    if (intent != GalleryAction::Group) {
        action = GalleryActionEvent{intent, std::move(paths)};
        return;
    }
    if (paths.size() < 2 && target < 0) return;
    auto change = std::make_shared<GalleryOrderEdit>();
    change->kind = GalleryOrderEdit::Kind::Group;
    change->moving = RelativeKeys(paths);
    if (target >= 0) {
        const auto& dest = display->items[target];
        if (dest.group) {
            change->target.push_back(dest.group->key);
            for (auto& key : RelativeKeys(dest.group->members))
                if (key != dest.group->key) change->target.push_back(std::move(key));
        } else change->target.push_back(display->sourceKeys[target]);
        // The newly created group's union is the next actionable selection.
        if (dest.group) {
            for (const auto& member : dest.group->members) {
                selectedSources.insert(member);
                selected.insert(display->positions.at(member));
            }
        } else SelectCard(target, true);
    }
    edit = std::move(change);
    RequestSort(true);
}

void GalleryView::State::ToggleGroup(int index) {
    const auto& group = display->items[index].group;
    if (!group || folderBusy) return;
    auto opened = expanded ? std::make_shared<std::unordered_set<std::string>>(*expanded) :
        std::make_shared<std::unordered_set<std::string>>();
    if (!opened->erase(group->key)) opened->insert(group->key);
    expanded = std::move(opened);
    RequestSort();
}

void GalleryView::State::Detach(std::vector<std::filesystem::path> paths) {
    auto change = std::make_shared<GalleryOrderEdit>();
    change->kind = GalleryOrderEdit::Kind::Detach;
    change->moving = RelativeKeys(paths);
    edit = std::move(change);
    RequestSort(true);
}

void GalleryView::State::SelectionMenu(int index) {
    if (index < 0 || index >= int(display->items.size()) || folderBusy) return;
    const auto& item = display->items[index];
    ImGui::TextDisabled("%zu selected", selectedSources.size());
    if (ImGui::MenuItem("Group selection", nullptr, false, selectedSources.size() >= 2))
        Dispatch(GalleryAction::Group, Paths());
    if (item.group) {
        if (ImGui::MenuItem(item.expandedMember ? "Collapse group" : "Expand group")) ToggleGroup(index);
        if (ImGui::MenuItem("Ungroup all members")) Detach(item.group->members);
        if (item.expandedMember && ImGui::MenuItem("Remove selected photos from groups")) Detach(Paths());
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Merge", nullptr, false, selectedSources.size() >= 2)) Dispatch(GalleryAction::Merge, Paths());
    if (ImGui::MenuItem("Export...")) Dispatch(GalleryAction::Export, Paths());
    if (ImGui::MenuItem("New folder...")) Dispatch(GalleryAction::NewFolder, Paths());
    if (ImGui::MenuItem("Trash...")) Dispatch(GalleryAction::Trash, Paths());
    ImGui::Separator();
    if (ImGui::MenuItem("Find bursts automatically", nullptr, false, selectedSources.size() >= 2))
        Dispatch(GalleryAction::FindBursts, Paths());
}

void GalleryView::State::CardMenu(int index) {
    if (!ImGui::IsItemHovered() || !ImGui::IsMouseClicked(ImGuiMouseButton_Right)) return;
    if (!selected.count(index)) Select(index, false, false);
    focus = menuIndex = index;
}

bool GalleryView::SelectSources(const std::vector<std::filesystem::path>& paths) {
    auto& s = *state_;
    if (paths.empty() || !s.catalog || s.folderBusy) return false;
    std::unordered_set<std::filesystem::path> sources;
    sources.reserve(paths.size());
    for (const auto& path : paths) {
        const auto found = s.display->positions.find(path);
        if (found == s.display->positions.end() || s.display->items[found->second].finished) return false;
        sources.insert(path);
    }
    const int first = s.display->positions.at(paths.front());
    s.ResetInput();
    s.pendingSourceFocus.clear();
    s.selectedSources = std::move(sources);
    s.IndexSelection(*s.display);
    s.anchor = s.focus = first;
    s.interacted = s.reveal = true;
    return true;
}

std::optional<GalleryActionEvent> GalleryView::TakeAction() {
    return std::exchange(state_->action, std::nullopt);
}

void GalleryView::CancelInteraction() {
    state_->ResetInput();
}
} // namespace Stack::BurstEngine
