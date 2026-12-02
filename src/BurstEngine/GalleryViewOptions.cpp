#include "GalleryViewState.h"
#include "FolderGalleryCatalog.h"
#include "Library/LibraryControls.h"
#include "Raw/RawGallerySimilarity.h"
#include "Raw/GalleryDateLabels.h"
#include <imgui_internal.h>
#include <algorithm>
#include <utility>

namespace Stack::BurstEngine {
namespace {
using Mode = GalleryOrder;
struct OrderChoice {
    const char* category;
    Mode first, reverse;
    const char* firstLabel;
    const char* reverseLabel;
};
constexpr OrderChoice choices[] = {
    {"Date taken",Mode::TimelineAll,Mode::TimelineOldestFirst,"Newest first","Oldest first"},
    {"Folder",Mode::TimelineByFolder,Mode::TimelineByFolderOldestFirst,"Newest first","Oldest first"},
    {"File name",Mode::FileNameAscending,Mode::FileNameDescending,"A to Z","Z to A"},
    {"Date modified",Mode::ModifiedNewestFirst,Mode::ModifiedOldestFirst,"Newest first","Oldest first"},
    {"Custom order",Mode::Manual,Mode::Manual,nullptr,nullptr}
};
std::filesystem::path NormalizeScope(std::filesystem::path path) {
    path = path.lexically_normal();
    return path == "." ? std::filesystem::path{} : path;
}
}

GalleryView::State::State() : order(Mode::TimelineAll) {}

void GalleryView::SetWake(std::function<void()> wake) {
    state_->wake = std::move(wake);
    if (state_->sorter) state_->sorter->SetWake(state_->wake);
}
void GalleryView::SetFolderItems(std::shared_ptr<const FolderGalleryResult> catalog,
                                 std::filesystem::path relativeScope) {
    auto& s = *state_;
    relativeScope = NormalizeScope(std::move(relativeScope));
    if (s.catalog == catalog && s.scope == relativeScope) return;
    if (s.scope != relativeScope) { s.hideWhileSorting = true; s.ResetInput(); }
    if (!s.catalog || !catalog || s.catalog->root != catalog->root) {
        s.edit.reset();
        s.custom.reset();
        s.ResetInput();
        s.expanded.reset();
        s.pendingSourceFocus.clear();
        s.Adopt(std::make_shared<GalleryPresentation>());
        s.stripScroll = s.gridScroll = 0.f;
        s.strip.glide.Reset(0.f);
        s.gridSeen = s.stripSeen = false;
        s.sortError.clear();
        s.preferenceWarning.clear();
        s.folderBusy = false;
    }
    s.catalog = std::move(catalog);
    s.scope = std::move(relativeScope);
    if (s.catalog) {
        if (!s.sorter) {
            s.sorter = std::make_unique<GallerySort>();
            s.sorter->SetWake(s.wake);
        }
        s.RequestSort();
    }
}
void GalleryView::SetFolderScope(std::filesystem::path scope) {
    SetFolderItems(state_->catalog, std::move(scope));
}
void GalleryView::State::RequestSort(bool commit) {
    folderBusy = true;
    sortError.clear();
    sorter->Request({catalog, scope, order, includeSubfolders, custom, edit, true, commit, expanded, {}, fileTypes, bracketsOnly});
    if(commit)edit.reset(); // The worker now owns this committed edit.
}
void GalleryView::UpdateFolder() {
    auto& s = *state_;
    if (!s.folderBusy || s.PointerBusy()) return;
    auto result = s.sorter->Take();
    if (!result) return;
    s.folderBusy = false;
    s.hideWhileSorting = false;
    if (!result->display) {
        s.sortError = "Could not organize this folder. " + result->error;
        s.Adopt(std::make_shared<GalleryPresentation>());
        return;
    }
    const bool reveal = s.focus >= 0 && (s.mode == GalleryMode::Filmstrip || !s.selected.empty());
    s.Adopt(std::move(result->display));
    if (!s.pendingSourceFocus.empty()) {
        const auto found = s.display->positions.find(s.pendingSourceFocus);
        if (found != s.display->positions.end()) s.Select(found->second, false, false);
        s.pendingSourceFocus.clear();
        s.reveal = true;
    }
    if (reveal && s.focus >= 0) s.reveal = true;
    s.custom = std::move(result->custom);
    if(result->appliedOrder)s.order=*result->appliedOrder;
    s.preferenceWarning=std::move(result->error);
    s.edit.reset();
}
bool GalleryView::FolderBusy() const { return state_->folderBusy; }
bool GalleryView::IncludeSubfolders() const { return state_->includeSubfolders; }
std::size_t GalleryView::VisibleCount() const {
    return state_->display->photoCount;
}
std::vector<std::filesystem::path> GalleryView::VisiblePaths() const {
    std::vector<std::filesystem::path> paths;
    paths.reserve(VisibleCount());
    for (const auto& item : state_->display->items) {
        if (item.group && !item.expandedMember)
            paths.insert(paths.end(), item.group->members.begin(), item.group->members.end());
        else paths.push_back(item.path);
    }
    return paths;
}

bool GalleryView::State::CustomOrder() const { return catalog && order == Mode::Manual; }
void GalleryView::State::Order(GalleryOrder target) {
    if (target == order) return;
    if (target == Mode::Manual && !custom && !edit) {
        auto seed = std::make_shared<GalleryOrderEdit>();
        seed->visible = display;
        edit = std::move(seed);
    }
    order = target;
    RequestSort(true);
}
void GalleryView::State::MoveSelection(std::size_t insertion, const std::vector<std::filesystem::path>& paths) {
    if (paths.empty()) return;
    auto move = std::make_shared<GalleryOrderEdit>();
    move->visible = display;
    move->insertion = insertion;
    move->moving = RelativeKeys(paths);
    edit = std::move(move);
    RequestSort(true);
}
void GalleryView::State::ViewOptions(float unit,State* savedView) {
    const auto viewport = ImGui::GetWindowViewport()->WorkSize;
    const auto width = std::max(1.f, std::min(290.f * unit, viewport.x - 24.f * unit));
    ImGui::SetNextWindowSizeConstraints({width,0},{width,std::max(1.f,viewport.y-24.f*unit)});
    if (!ImGui::BeginPopup("##view-options")) return;
    ImGui::TextUnformatted("View options");
    ImGui::Separator();
    const bool folderName = order == Mode::FolderThenNameAscending || order == Mode::FolderThenNameDescending;
    auto current = std::find_if(std::begin(choices), std::end(choices),[&](const OrderChoice& choice) {
        return choice.first == order || choice.reverse == order || (folderName && choice.first == Mode::TimelineByFolder);
    });
    if (current == std::end(choices)) current = choices;
    ImGui::TextDisabled("Organize by");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##OrganizeBy",current->category)) {
        for (const auto& choice : choices) {
            if (ImGui::Selectable(choice.category,&choice == current) && &choice != current) Order(choice.first);
        }
        ImGui::EndCombo();
    }
    if (current->firstLabel) {
        ImGui::TextDisabled("Order");
        ImGui::SetNextItemWidth(-1);
        const char* label = folderName ? (order == Mode::FolderThenNameAscending ? "Name A to Z" : "Name Z to A") :
            (order == current->first ? current->firstLabel : current->reverseLabel);
        if (ImGui::BeginCombo("##Order",label)) {
            if (ImGui::Selectable(current->firstLabel,order == current->first)) Order(current->first);
            if (ImGui::Selectable(current->reverseLabel,order == current->reverse)) Order(current->reverse);
            if (current->first == Mode::TimelineByFolder) {
                if (ImGui::Selectable("Name A to Z",order == Mode::FolderThenNameAscending)) Order(Mode::FolderThenNameAscending);
                if (ImGui::Selectable("Name Z to A",order == Mode::FolderThenNameDescending)) Order(Mode::FolderThenNameDescending);
            }
            ImGui::EndCombo();
        }
    } else ImGui::TextWrapped("Drop on a card to group. Drop at a card edge or use Alt+Left/Right to reorder.");
    ImGui::Separator();
    if (ImGui::Checkbox("Include subfolders",&includeSubfolders) && !includeSubfolders) {
        // Immediately filter the current list while the direct directory refresh runs.
        // Enabling descendants can keep showing the existing, valid direct files.
        hideWhileSorting = true;
        RequestSort();
    }
    ImGui::TextDisabled("Thumbnail size");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderFloat("##ThumbnailSize",&thumbnailScale,.65f,1.75f,"%.1fx",ImGuiSliderFlags_AlwaysClamp))
        gridChanged = true;
    ImGui::Checkbox("Image properties",&propertiesOpen);
    ImGui::TextDisabled("Dates use your computer’s local calendar.");
    if (!savedView && (order==Mode::TimelineAll || order==Mode::TimelineOldestFirst) && !display->items.empty() &&
        ImGui::BeginMenu("Jump to date")) {
        const auto revision=RawWorkspace::GalleryCalendarRevision();
        if (!dateJumpsReady || revision!=calendarRevision) {
            dateJumps.clear();
            std::unordered_set<std::string> seen;
            for (int i=0;i<static_cast<int>(display->items.size());++i) {
                const auto it=display->catalogPositions.find(display->items[i].path);
                if(it==display->catalogPositions.end()) continue;
                const auto& source=display->catalog->entries[it->second];
                const auto& date=RawWorkspace::FriendlyGalleryDate(source.captured ? source.captured : source.modified);
                if(seen.insert(date.key).second) dateJumps.push_back({date.label,date.exact,i});
            }
            calendarRevision=revision;
            dateJumpsReady=true;
        }
        for(const auto& jump:dateJumps) {
            if(ImGui::MenuItem(jump.label.c_str())) { focus=jump.index; reveal=true; }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s",jump.detail.c_str());
        }
        ImGui::EndMenu();
    }
    if (ImGui::Button("Jump to start")) {
        auto& view=savedView ? *savedView : *this;
        if (!view.display->items.empty()) { view.focus=0; view.reveal=true; }
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
float GalleryView::State::DragScroll(float pointer, float minimum, float maximum, float unit) {
    if ((!drag.active && !marquee.active) || (drag.active && row.Hovered()) || !ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))
        return 0.f;
    const auto velocity = RawWorkspace::ComputeRawGalleryFilmstripAutoScrollVelocity(
        pointer,minimum,maximum,36.f*unit,620.f*unit);
    if (velocity != 0.f) redrawOnce = true;
    return velocity * std::min(.05f,ImGui::GetIO().DeltaTime);
}
} // namespace Stack::BurstEngine
