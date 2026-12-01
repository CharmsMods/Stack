#include "GalleryViewState.h"
#include "FolderGalleryCatalog.h"
#include "Library/LibraryControls.h"
#include "Raw/RawGallerySimilarity.h"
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
constexpr char payloadType[] = "STACK_BURST_FOLDER_ORDER";
struct DragSource {
    const void* owner;
    const GalleryPresentation* snapshot;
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
    if (s.scope != relativeScope) s.hideWhileSorting = true;
    if (!s.catalog || !catalog || s.catalog->root != catalog->root) {
        s.edit.reset();
        s.custom.reset();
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
    sorter->Request({catalog, scope, order, includeSubfolders, custom, edit, true, commit});
    if(commit)edit.reset(); // The worker now owns this committed edit.
}
void GalleryView::UpdateFolder() {
    auto& s = *state_;
    if (!s.folderBusy) return;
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
    if (reveal && s.focus >= 0) s.reveal = true;
    s.custom = std::move(result->custom);
    if(result->appliedOrder)s.order=*result->appliedOrder;
    s.preferenceWarning=std::move(result->error);
    s.edit.reset();
}
bool GalleryView::FolderBusy() const { return state_->folderBusy; }
bool GalleryView::IncludeSubfolders() const { return state_->includeSubfolders; }
std::size_t GalleryView::VisibleCount() const {
    return state_->folderBusy ? 0 : state_->display->items.size();
}
std::vector<std::filesystem::path> GalleryView::VisiblePaths() const {
    std::vector<std::filesystem::path> paths;
    if (!state_->folderBusy) {
        paths.reserve(state_->display->items.size());
        for (const auto& item : state_->display->items) paths.push_back(item.path);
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
void GalleryView::State::MoveSelection(std::size_t insertion) {
    if (folderBusy || selected.empty()) return;
    auto move = std::make_shared<GalleryOrderEdit>();
    move->visible = display;
    move->insertion = insertion;
    move->moving.reserve(selected.size());
    for (int i : selected) move->moving.push_back(display->sourceKeys[i]);
    edit = std::move(move);
    RequestSort(true);
}
void GalleryView::State::ViewOptions(float unit) {
    if (LibraryUi::IconButton("View options",LibraryUi::Icon::Sort,
                              ImGui::IsPopupOpen("##view-options"))) ImGui::OpenPopup("##view-options");
    const auto viewport = ImGui::GetWindowViewport()->WorkSize;
    const auto width = std::max(1.f, std::min(290.f * unit, viewport.x - 24.f * unit));
    ImGui::SetNextWindowSizeConstraints({width,0},{width,std::max(1.f,viewport.y-24.f*unit)});
    if (!ImGui::BeginPopup("##view-options")) return;
    ImGui::TextUnformatted("View options");
    ImGui::Separator();
    auto current = std::find_if(std::begin(choices), std::end(choices),
        [&](const OrderChoice& choice) { return choice.first == order || choice.reverse == order; });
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
        if (ImGui::BeginCombo("##Order",order == current->first ? current->firstLabel : current->reverseLabel)) {
            if (ImGui::Selectable(current->firstLabel,order == current->first)) Order(current->first);
            if (ImGui::Selectable(current->reverseLabel,order == current->reverse)) Order(current->reverse);
            ImGui::EndCombo();
        }
    } else ImGui::TextWrapped("Drag images to reorder, or use Alt+Left or Alt+Right to move the selection.");
    ImGui::Separator();
    if (ImGui::Checkbox("Include subfolders",&includeSubfolders)) {
        hideWhileSorting = true;
        RequestSort();
    }
    ImGui::TextDisabled("Thumbnail size");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderFloat("##ThumbnailSize",&thumbnailScale,.65f,1.75f,"%.1fx",ImGuiSliderFlags_AlwaysClamp))
        gridChanged = true;
    ImGui::EndPopup();
}
void GalleryView::State::DragCard(int index, ImVec2 minimum, ImVec2 maximum) {
    if (selected.count(index) && ImGui::BeginDragDropSource()) {
        const DragSource source{this,display.get()};
        ImGui::SetDragDropPayload(payloadType,&source,sizeof(source),ImGuiCond_Once);
        ImGui::Text("%zu image%s", selected.size(), selected.size() == 1 ? "" : "s");
        collapseOnRelease = -1;
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload(payloadType,
                ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
            const auto* source = static_cast<const DragSource*>(payload->Data);
            if (source->owner == this && source->snapshot == display.get()) {
                const bool after = ImGui::GetIO().MousePos.x >= (minimum.x + maximum.x) * .5f;
                const float x = after ? maximum.x : minimum.x;
                ImGui::GetWindowDrawList()->AddLine({x,minimum.y},{x,maximum.y},
                    ImGui::GetColorU32(ImGuiCol_NavCursor),std::max(2.f,ImGui::GetFontSize() * .15f));
                if (payload->IsDelivery()) MoveSelection(std::size_t(index) + after);
            }
        }
        ImGui::EndDragDropTarget();
    }
    if (collapseOnRelease == index && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        if (ImGui::IsItemHovered()) Select(index,false,false);
        collapseOnRelease = -1;
    }
}
float GalleryView::State::DragScroll(float pointer, float minimum, float maximum, float unit) {
    if (!CustomOrder() || !ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))
        return 0.f;
    const auto* payload = ImGui::GetDragDropPayload();
    if (!payload || !payload->IsDataType(payloadType)) return 0.f;
    const auto* source = static_cast<const DragSource*>(payload->Data);
    if (source->owner != this || source->snapshot != display.get()) return 0.f;
    const auto velocity = RawWorkspace::ComputeRawGalleryFilmstripAutoScrollVelocity(
        pointer,minimum,maximum,36.f*unit,620.f*unit);
    if (velocity != 0.f) redrawOnce = true;
    return velocity * std::min(.05f,ImGui::GetIO().DeltaTime);
}
} // namespace Stack::BurstEngine
