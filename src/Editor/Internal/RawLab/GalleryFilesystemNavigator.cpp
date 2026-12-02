#include "GalleryFilesystemBrowserState.h"
#include "GalleryBrowserScroll.h"
#include "Library/LibraryControls.h"

namespace Stack::Editor::RawLabInternal {

void GalleryFilesystemView::OpenNavigator(const std::filesystem::path& current,
                                         const std::filesystem::path& indexCache, bool focusSearch) {
    auto& s=*state_;
    if(!navigatorVisible_) {
        navigatorVisible_=true;
        const bool first=!s.foldersOnly;
        s.foldersOnly=true;
        s.searchCache=indexCache;
        SetSearchWake(searchWake_);
        if(first || (!current.empty() && State::Key(current)!=s.currentKey)) {
            s.Navigate(current);
            if(s.directory && s.directory->loaded)RefreshLocation();
        }
        else {
            RefreshLocation();
            if(!s.searchKey.empty())s.SearchChanged();
        }
    }
    s.focusSearch|=focusSearch;
}

void GalleryFilesystemView::HideNavigator() {
    if(!navigatorVisible_)return;
    navigatorVisible_=false;
    SetSearchWake(searchWake_);
    if(state_->searchIndex)state_->searchIndex->Suspend();
}

void GalleryFilesystemView::NavigateTo(const std::filesystem::path& folder) {
    if(navigatorVisible_ && State::Key(folder)!=state_->currentKey)state_->Navigate(folder);
}

void GalleryFilesystemView::RefreshLocation() {
    auto& s=*state_;
    if(!navigatorVisible_ || !s.directory)return;
    if(s.directory->pending)s.directory->refreshAfterListing=true;
    else s.Request(state_,s.directory);
    if(s.searchIndex)s.searchIndex->Refresh();
}

std::optional<std::filesystem::path> GalleryFilesystemView::RenderNavigator() {
    if(!navigatorVisible_)return {};
    auto& s=*state_;
    const auto selected=Render(s.current);
    if(selected && State::Key(*selected)!=s.currentKey) {
        s.Navigate(*selected);
        s.refreshRequested=false;
        return selected;
    }
    // An explicit click on This PC also supersedes an in-flight external open
    // when the tree was already at its virtual root during startup.
    if(selected && selected->empty())return selected;
    if(s.refreshRequested) {
        s.refreshRequested=false;
        if(!s.current.empty())return s.current;
    }
    return {};
}

std::optional<std::filesystem::path> GalleryFilesystemView::RenderFolderMatches() {
    auto& s=*state_;
    std::optional<std::filesystem::path> selected;
    if(ImGui::BeginChild("FolderSearchResults",{0,0},false,ImGuiWindowFlags_NoScrollbar)) {
        if(s.searchScheduled || s.searchPending)ImGui::TextDisabled("Searching...");
        else {
            if(!s.searchStatus.empty())ImGui::TextWrapped("%s",s.searchStatus.c_str());
            else if(s.searchRefreshing)ImGui::TextDisabled("Updating folder index...");
            else if(s.searchLimited)ImGui::TextDisabled("Partial results");
            else if(s.searchResults.empty())ImGui::TextDisabled("No matching folders");
            const float unit=ImGui::GetFontSize()/14.f;
            const float height=44*unit;
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{0,0});
            ImGuiListClipper clip;
            clip.Begin(static_cast<int>(s.searchResults.size()),height);
            while(clip.Step())for(int i=clip.DisplayStart;i<clip.DisplayEnd;++i) {
                const auto& node=*s.searchResults[i];
                const auto pos=ImGui::GetCursorScreenPos();
                const float right=pos.x+ImGui::GetContentRegionAvail().x;
                ImGui::PushID(i);
                if(ImGui::Selectable("##FolderMatch",false,0,{0,height}))selected=node.path;
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))ImGui::SetTooltip("%s",node.pathLabel.c_str());
                const auto muted=ImGui::GetColorU32(ImGuiCol_TextDisabled);
                LibraryUi::DrawIcon(LibraryUi::Icon::Folder,{pos.x+4*unit,pos.y+9*unit},16*unit,muted);
                auto* draw=ImGui::GetWindowDrawList();
                ImGui::RenderTextEllipsis(draw,{pos.x+26*unit,pos.y+3*unit},{right,pos.y+21*unit},right,node.label.c_str(),nullptr,nullptr);
                ImGui::PushStyleColor(ImGuiCol_Text,muted);
                ImGui::RenderTextEllipsis(draw,{pos.x+26*unit,pos.y+21*unit},{right,pos.y+height},right,node.pathLabel.c_str(),nullptr,nullptr);
                ImGui::PopStyleColor();
                ImGui::PopID();
            }
            ImGui::PopStyleVar();
            RenderGalleryBrowserScroll(unit);
        }
    }
    ImGui::EndChild();
    return selected;
}

}
