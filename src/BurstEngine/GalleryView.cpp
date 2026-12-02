#include "GalleryViewState.h"
#include "FolderGalleryCatalog.h"
#include "Library/LibraryControls.h"
#include <algorithm>
#include <utility>

namespace Stack::BurstEngine {

GalleryView::GalleryView() : state_(std::make_unique<State>()) {}
GalleryView::~GalleryView() = default;
GalleryView::GalleryView(GalleryView&&) noexcept = default;
GalleryView& GalleryView::operator=(GalleryView&&) noexcept = default;

void GalleryView::SetItems(std::vector<GalleryItem> items, std::uint64_t revision) {
    auto& s = *state_;
    if (s.revision == revision) return;
    auto next = std::make_shared<GalleryPresentation>();
    next->items = std::move(items);
    next->Prepare();
    s.revision = revision;
    s.Adopt(std::move(next));
}

void GalleryView::State::Adopt(std::shared_ptr<const GalleryPresentation> next) {
    const auto remap = [&](int index) {
        if (index < 0) return -1;
        const auto found = next->positions.find(display->items[index].path);
        return found == next->positions.end() ? -1 : found->second;
    };
    ++presentationRevision;
    dateJumpsReady=false;
    hoveredCard=-1;
    IndexSelection(*next);
    const int oldFocus = focus;
    focus = remap(focus);
    anchor = remap(anchor);
    auto previous = std::exchange(display, std::move(next));
    if (sorter) sorter->Retire(std::move(previous));
    if (display->items.empty()) ResetInput();
    gridChanged = true;
    collapseOnRelease = -1;
    if (focus < 0 && !display->items.empty()) focus = std::clamp(oldFocus, 0, int(display->items.size()) - 1);
    if (anchor < 0) anchor = focus;
    if (!hadOutput && display->outputCount == 1 && !interacted && selected.empty()) {
        focus = anchor = display->lastOutput;
        SetMode(GalleryMode::Filmstrip);
        focusNext = false;
        reveal = true;
    }
    hadOutput = display->outputCount != 0;
}

void GalleryView::State::SetMode(GalleryMode target) {
    if (mode == target) return;
    hoveredCard=-1;
    mode = target;
    strip.glide.Reset(stripScroll);
    reveal = mode == GalleryMode::Grid ? !gridSeen : !stripSeen;
    focusNext = true;
}
void GalleryView::SetMode(GalleryMode mode) { state_->interacted = true; state_->SetMode(mode); }
GalleryMode GalleryView::Mode() const { return state_->mode; }
std::size_t GalleryView::SelectedCount() const { return state_->selectedSources.size(); }
bool GalleryView::FocusSource(const std::filesystem::path& path) {
    auto& s = *state_;
    if (s.folderBusy) return false;
    const auto found = s.display->positions.find(path);
    if (found == s.display->positions.end() || s.display->items[found->second].finished) return false;
    const auto& item = s.display->items[found->second];
    if (item.group && !item.expandedMember) {
        s.pendingSourceFocus = path;
        s.ToggleGroup(found->second);
    } else s.Select(found->second, false, false);
    s.SetMode(GalleryMode::Filmstrip);
    s.reveal = true;
    return true;
}
void GalleryView::SetPropertiesOpen(bool open) { state_->propertiesOpen=open; }
bool GalleryView::PropertiesOpen() const { return state_->propertiesOpen; }
const std::filesystem::path* GalleryView::FocusedPath() const {
    const auto& s=*state_;
    if(s.selectedSources.size()==1) return &*s.selectedSources.begin();
    int i=s.focus;
    if (!s.selected.empty() && !s.selected.count(i)) i=*s.selected.begin();
    if(i<0 || (s.selected.empty() && s.mode==GalleryMode::Grid)) return nullptr;
    return &s.display->items[i].path;
}
const FolderGalleryEntry* GalleryView::InspectorEntry() const {
    const auto* item=InspectedItem();
    return item ? SourceEntry(item->path) : nullptr;
}
std::uint64_t GalleryView::PresentationRevision() const { return state_->presentationRevision; }
bool GalleryView::MatchesFileType(const std::filesystem::path& path) const {
    return Editor::RawLabInternal::GalleryFileTypeMatches(path.u8string(),state_->fileTypes);
}
int GalleryView::Position(const std::filesystem::path& path) const {
    const auto& index=state_->display->positions;
    const auto found=index.find(path);
    return found==index.end() ? -1 : found->second;
}
const GalleryItem* GalleryView::InspectedItem() const {
    const auto& s=*state_;
    if (s.hoveredCard>=0) return &s.display->items[s.hoveredCard];
    const auto* path=FocusedPath();
    const int index=path ? Position(*path) : -1;
    return index<0 ? nullptr : &s.display->items[index];
}
const FolderGalleryEntry* GalleryView::SourceEntry(const std::filesystem::path& path) const {
    const auto& s=*state_;
    if(!s.display->catalog) return nullptr;
    const auto found=s.display->catalogPositions.find(path);
    return found==s.display->catalogPositions.end() ? nullptr : &s.display->catalog->entries[found->second];
}
bool GalleryView::Animating() const {
    return state_->focusNext || state_->reveal || state_->redrawOnce || state_->row.Animating() || state_->drag.settling ||
        (state_->mode == GalleryMode::Filmstrip && state_->strip.glide.Active());
}
bool GalleryView::SettlingDrop() const { return state_->drag.settling; }

std::vector<std::filesystem::path> GalleryView::SelectedPaths(bool sourcesOnly) const {
    return state_->Paths(sourcesOnly);
}

void GalleryView::State::Select(int index, bool extend, bool toggle) {
    const auto& items = display->items;
    if (index < 0 || index >= int(items.size())) return;
    interacted = true;
    if (extend && anchor >= 0) {
        if (!toggle) ClearSelection();
        for (int i = std::min(index, anchor); i <= std::max(index, anchor); ++i)
            SelectCard(i, true);
    } else {
        if (!toggle) ClearSelection();
        SelectCard(index, !toggle || !selected.count(index));
        anchor = index;
    }
    focus = index;
}

void GalleryView::State::Activate(int index) {
    const auto& items = display->items;
    if (index < 0 || index >= int(items.size())) return;
    if (items[index].group && !items[index].expandedMember) { ToggleGroup(index); return; }
    if (items[index].finished) {
        activated = items[index].path;
    } else {
        SetMode(GalleryMode::Filmstrip);
        reveal = true;
    }
}

void GalleryView::State::Keys(int columns, int page) {
    const auto& items = display->items;
    auto& io = ImGui::GetIO();
    if (keysHandledFrame == ImGui::GetFrameCount() ||
        !ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) || io.WantTextInput ||
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) ||
        items.empty() || folderBusy || PointerBusy() || drag.settling) return;
    if (catalog && (ImGui::IsKeyPressed(ImGuiKey_Menu, false) || (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_F10, false)))) {
        menuIndex = focus;
        if (focus >= 0 && !selected.count(focus)) Select(focus, false, false);
        return;
    }
    if (io.KeyAlt && CustomOrder() && !selected.empty()) {
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) && *selected.begin() > 0)
            MoveSelection(std::size_t(*selected.begin() - 1), Paths());
        else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) && *selected.rbegin() + 1 < int(items.size()))
            MoveSelection(std::size_t(*selected.rbegin() + 2), Paths());
        return;
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false)) {
        interacted = true;
        for (int i = 0; i < int(items.size()); ++i) SelectCard(i, true);
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false)) { Activate(focus); return; }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && mode==GalleryMode::Filmstrip) {
        SetMode(GalleryMode::Grid);
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
        Select(focus, io.KeyShift, io.KeyCtrl);
        return;
    }
    int next = focus;
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) ++next;
    else if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) --next;
    else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) next += columns;
    else if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) next -= columns;
    else if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) next += page;
    else if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) next -= page;
    else if (ImGui::IsKeyPressed(ImGuiKey_Home)) next = 0;
    else if (ImGui::IsKeyPressed(ImGuiKey_End)) next = int(items.size()) - 1;
    else return;
    interacted = true;
    hoveredCard=-1;
    next = std::clamp(next, 0, int(items.size()) - 1);
    if (io.KeyCtrl && !io.KeyShift) focus = next;
    else Select(next, io.KeyShift, io.KeyCtrl);
    reveal = true;
}

std::optional<std::filesystem::path> GalleryView::DrawOutputs(ThumbnailCache& cache) {
    auto& s=*state_;
    if (s.lastFrame!=ImGui::GetFrameCount()-1) s.ResetInput();
    s.lastFrame=ImGui::GetFrameCount();
    s.SetMode(GalleryMode::Grid);
    s.redrawOnce=false;
    s.BeginInput();
    ImGui::PushID(&s);
    if (!s.display->items.empty()) s.DrawGrid(cache);
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) s.collapseOnRelease=-1;
    ImGui::PopID();
    return std::exchange(s.activated,std::nullopt);
}

std::optional<std::filesystem::path> GalleryView::Draw(ThumbnailCache& cache, const char* emptyMessage,const InspectorLane* lane) {
    auto& s = *state_;
    if (s.lastFrame != ImGui::GetFrameCount() - 1) s.ResetInput();
    s.lastFrame = ImGui::GetFrameCount();
    UpdateFolder();
    s.redrawOnce = false;
    s.BeginInput();
    ImGui::PushID(&s);
    const float unit=ImGui::GetFontSize()/16.f;
    const float available=std::max(1.f,ImGui::GetContentRegionAvail().x);
    if(!s.preferenceWarning.empty())ImGui::TextWrapped("%s",s.preferenceWarning.c_str());
    if ((s.folderBusy && s.hideWhileSorting) || !s.sortError.empty() || s.display->items.empty()) {
        if (!s.sortError.empty()) ImGui::TextWrapped("%s",s.sortError.c_str());
        else {
            const char* message=emptyMessage ? emptyMessage : "No images in this folder.";
            if (s.folderBusy) message="Organizing images…";
            else if (s.catalog && s.bracketsOnly) message="No complete brackets match this view.";
            else if (s.catalog && s.fileTypes!=Editor::RawLabInternal::AllGalleryFileTypes)
                message="No photos match the selected image formats.";
            ImGui::TextDisabled("%s",message);
        }
        s.reveal = s.focusNext = false;
    } else {
        const auto canvas = ImGui::GetCursorScreenPos();
        const auto height = ImGui::GetContentRegionAvail().y;
        ImGui::BeginDisabled(s.folderBusy && !s.PointerBusy());
        if (s.mode == GalleryMode::Grid) s.DrawGrid(cache);
        else s.DrawFilmstrip(cache,lane);
        ImGui::EndDisabled();
        if (s.catalog) {
            s.FinishDrag({canvas.x, canvas.y + std::min(8.f*unit, std::max(0.f,height-64.f*unit))}, available);
            if (s.menuIndex >= 0) {
                ImGui::OpenPopup("##capture-menu");
                s.menuIndex = -1;
            }
            if (ImGui::BeginPopup("##capture-menu")) {
                s.SelectionMenu(s.focus);
                ImGui::EndPopup();
            }
        } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) s.collapseOnRelease = -1;
    }
    ImGui::PopID();
    return std::exchange(s.activated, std::nullopt);
}

} // namespace Stack::BurstEngine
