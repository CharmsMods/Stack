#include "GalleryFilesystemBrowserState.h"
#include "GalleryBrowserImageTypes.h"

namespace Stack::Editor::RawLabInternal {
void GalleryFilesystemView::State::SearchChanged() {
    if(searchIndex)searchRequest=searchIndex->Search(L"");
    searchKey=std::filesystem::u8path(search).wstring();
    CancelGridInput(true);
    searchResults.clear();selection.reset();searchLimited=false;searchPending=false;
    searchRefreshing=false;searchStatus.clear();
    if((capturePicker || foldersOnly) && searchKey.empty() && searchIndex)searchIndex->Suspend();
    searchScheduled=!searchKey.empty();
    // The worker cancels obsolete requests. Coalesce quick keystrokes without
    // adding a noticeable delay to a warm index hit.
    if(searchScheduled)searchAt=ImGui::GetTime()+.035;
    resetGridScroll=true;
    if(current.empty()) {
        const auto folded=Key(std::filesystem::u8path(search));
        for(const auto& drive:drives)if(drive->sortKey.find(folded)!=std::wstring::npos)searchResults.push_back(drive);
        searchScheduled=false;
    }
}
void GalleryFilesystemView::State::PumpSearch(const std::shared_ptr<State>&) {
    if(closed.load())return;
    if(searchScheduled && ImGui::GetTime()>=searchAt) {
        if(foldersOnly && !searchIndex) {
            searchIndex=std::make_shared<Search::FolderIndex>(searchCache);
            searchIndex->SetWake(listingWake);
        }
        if(!searchIndex)return;
        if (capturePicker || foldersOnly) searchIndex->SetScope(current);
        searchScheduled=false;searchPending=true;
        searchRequest=foldersOnly ? searchIndex->Search(searchKey,{},true)
            : searchIndex->Search(searchKey,BrowserImageExtensions(capturePicker));
    }
    if(!searchIndex)return;
    Search::FolderIndex::Result result;
    if(!searchIndex->TryTakeResult(result) || result.request!=searchRequest || searchKey.empty())return;
    std::vector<std::shared_ptr<Node>> found;found.reserve(result.items.size());
    // Search-only nodes must not accumulate in the tree's persistent listing map.
    // Keep unchanged hits (and their previews) when the index refreshes.
    std::unordered_map<std::wstring_view,std::shared_ptr<Node>> previous;
    previous.reserve(searchResults.size());
    for (const auto& node : searchResults) previous.emplace(node->path.native(), node);
    for (const auto& item : result.items) {
        const auto old = previous.find(item.path.native());
        const auto kind = item.directory ? Kind::Folder : Kind::Image;
        if (old != previous.end() && old->second->kind == kind) found.push_back(old->second);
        else found.push_back(Make(item.path, {}, kind));
    }
    const bool changed = found.size() != searchResults.size() ||
        !std::equal(found.begin(), found.end(), searchResults.begin());
    if (changed) CancelGridInput(true);
    searchResults=std::move(found);searchLimited=result.partial;searchRefreshing=result.refreshing;
    searchStatus=std::move(result.status);searchPending=false;
}
}
