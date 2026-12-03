#include "GalleryFilesystemBrowserState.h"
#include "GalleryBrowserImageTypes.h"
#include "Async/TaskSystem.h"
#include <algorithm>
#include <cwctype>
#include <cstdio>
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>

namespace Stack::Editor::RawLabInternal {
std::wstring GalleryFilesystemView::State::Key(const std::filesystem::path& path) {
    auto key=path.lexically_normal().wstring();
    std::replace(key.begin(),key.end(),L'/',L'\\');
    while(key.size()>3 && key.back()==L'\\')key.pop_back();
    std::transform(key.begin(),key.end(),key.begin(),::towlower);
    return key;
}
std::shared_ptr<GalleryFilesystemView::State::Node> GalleryFilesystemView::State::Make(
    const std::filesystem::path& path,const std::string& name,Kind kind) {
    auto node=std::make_shared<Node>();node->path=path;node->key=Key(path);node->kind=kind;
    node->pathLabel=path.u8string();
    node->label=name.empty()?path.filename().u8string():name;
    if(node->label.empty())node->label=path.u8string();
    node->sortKey=Key(std::filesystem::u8path(node->label));
    unsigned hash=2166136261u;
    for(const auto ch:node->key)hash=(hash^static_cast<unsigned>(ch))*16777619u;
    node->branch=hash%6;
    return node;
}
void GalleryFilesystemView::State::Order(std::vector<std::shared_ptr<Node>>& items, Sort sort, bool descending) {
    std::sort(items.begin(), items.end(), [=](const auto& a, const auto& b) {
        if ((a->kind == Kind::Image) != (b->kind == Kind::Image)) return a->kind != Kind::Image;
        const auto dateA = sort == Sort::Modified ? a->modified : a->created;
        const auto dateB = sort == Sort::Modified ? b->modified : b->created;
        if (sort != Sort::Name && dateA != dateB) return descending ? dateA > dateB : dateA < dateB;
        return sort == Sort::Name && descending ? a->sortKey > b->sortKey : a->sortKey < b->sortKey;
    });
}
void GalleryFilesystemView::State::ApplyOrder(Sort next, bool reverse) {
    sort = next;
    descending = reverse;
    // The listing worker will republish a sorted snapshot. Preserve the current
    // rows until it arrives so a large folder cannot stall a menu or navigation.
    if(directory)directory->error.clear();
}
void GalleryFilesystemView::State::Merge(std::vector<std::shared_ptr<Node>>& existing,
    std::vector<std::shared_ptr<Node>> incoming) {
    for(auto& node:incoming)if(const auto found=listings.find(node->key);found!=listings.end()) {
        // Keep identity, expansion, cached children and pending requests stable.
        found->second->path = node->path;
        found->second->pathLabel = node->pathLabel;
        const auto oldKind=found->second->kind;
        const bool locationAlias=oldKind==Kind::Desktop || oldKind==Kind::Downloads || oldKind==Kind::Pictures;
        if(node->kind!=Kind::Folder || !locationAlias) {
            found->second->label=std::move(node->label);found->second->kind=node->kind;
            found->second->sortKey=std::move(node->sortKey);
        }
        found->second->created=node->created;found->second->modified=node->modified;
        if(node->drive) {
            found->second->drive=true;found->second->capacityKnown=node->capacityKnown;
            found->second->capacityLabel=std::move(node->capacityLabel);
            found->second->usedFraction=node->usedFraction;found->second->systemDrive=node->systemDrive;
        }
        node=found->second;
    } else listings.emplace(node->key,node);
    existing=std::move(incoming);
}
void GalleryFilesystemView::State::Publish(Result result) {
    std::function<void()> wake;
    {
        std::lock_guard lock(mutex);
        if (closed.load()) return;
        results.push_back(std::move(result));
        if (!ready.exchange(true)) wake = listingWake;
    }
    if (wake) wake();
}
void GalleryFilesystemView::State::ReportDirectoryError(const std::shared_ptr<Node>& node) const {
    if (node == directory && directoryErrorReporter && !node->error.empty())
        directoryErrorReporter(node->pathLabel + "\n" + node->error);
}
void GalleryFilesystemView::State::Request(const std::shared_ptr<State>& self,const std::shared_ptr<Node>& node) {
    if(closed.load() || node->pending)return;
    node->pending=true;node->error.clear();dirty=true;
    // Capture immutable inputs, not UI-owned fields that a refresh may change.
    const auto path=node->path;const auto branch=node->branch;const bool inherit=node->kind==Kind::Folder;
    const auto generation=++node->listingGeneration;
    const bool capturesOnly=capturePicker, includeImages=!foldersOnly;
    const auto order=sort;const bool reverse=descending;
    if(!Async::TaskSystem::Get().Submit("Listing folders",[self,node,path,branch,inherit,generation,capturesOnly,includeImages,order,reverse] {
        if(self->closed.load())return;
        Result result;result.node=node;result.generation=generation;
        try {
            // Windows already returns both timestamps in the directory listing.
            // Using that data avoids opening each result or issuing a second metadata query.
            WIN32_FIND_DATAW data{};
            const auto pattern=path/L"*";
            struct Listing { HANDLE value; ~Listing(){if(value!=INVALID_HANDLE_VALUE) FindClose(value);} };
            Listing listing{FindFirstFileExW(pattern.c_str(),FindExInfoBasic,&data,FindExSearchNameMatch,nullptr,0)};
            DWORD error=ERROR_SUCCESS;
            if(listing.value==INVALID_HANDLE_VALUE) error=GetLastError();
            else {
                const auto stamp=[](FILETIME t){return (std::uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;};
                do {
                    if(self->closed.load())return;
                    if(!wcscmp(data.cFileName,L".") || !wcscmp(data.cFileName,L".."))continue;
                    auto childPath=path/data.cFileName;
                    const bool folder=(data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0;
                    if(!folder && (!includeImages || !BrowserImagePath(childPath,capturesOnly)))continue;
                    auto child=Make(childPath,{},folder?Kind::Folder:Kind::Image);
                    if(folder && inherit)child->branch=branch;
                    child->created=stamp(data.ftCreationTime);
                    child->modified=stamp(data.ftLastWriteTime);
                    result.children.push_back(std::move(child));
                } while(FindNextFileW(listing.value,&data));
                error=GetLastError();
            }
            if(error!=ERROR_FILE_NOT_FOUND && error!=ERROR_NO_MORE_FILES)
                result.error="Folder unavailable or access denied. Right-click to retry.";
            Order(result.children,order,reverse);
            result.sort=order;result.descending=reverse;
        } catch(const std::exception&) {result.error="Could not read this folder. Right-click to retry.";}
        if(self->closed.load())return;
        self->Publish(std::move(result));
    })) {
        node->pending=false;
        node->error="Could not list folders. Right-click to retry.";
        ReportDirectoryError(node);
    }
    else ++pendingListings;
}
void GalleryFilesystemView::State::Start(const std::shared_ptr<State>& self) {
    if(closed.load() || started || rootsPending)return;
    started=true;rootsPending=true;locationsError.clear();
    if(!Async::TaskSystem::Get().Submit("Finding computer folders",[self] {
        if(self->closed.load())return;
        Result result;
        try {
            for(const auto& item:{std::pair{&FOLDERID_Desktop,"Desktop"},std::pair{&FOLDERID_Downloads,"Downloads"},std::pair{&FOLDERID_Pictures,"Pictures"}}) {
                PWSTR path=nullptr;
                if(SUCCEEDED(SHGetKnownFolderPath(*item.first,KF_FLAG_DONT_VERIFY,nullptr,&path))) {
                    const std::filesystem::path location(path);CoTaskMemFree(path);
                    result.children.push_back(Make(location,item.second,
                        item.first==&FOLDERID_Desktop?Kind::Desktop:item.first==&FOLDERID_Downloads?Kind::Downloads:Kind::Pictures));
                }
            }
            DWORD previousMode=0;
            SetThreadErrorMode(SEM_FAILCRITICALERRORS,&previousMode);
            struct ErrorMode {DWORD previous;~ErrorMode(){SetThreadErrorMode(previous,nullptr);}} errorMode{previousMode};
            wchar_t windows[MAX_PATH]{};GetWindowsDirectoryW(windows,MAX_PATH);
            const DWORD drives=GetLogicalDrives();
            for(int index=0;index<26;++index)if(drives&(1u<<index)) {
                if(self->closed.load())return;
                const std::wstring path={wchar_t(L'A'+index),L':',L'\\'};
                const auto type=GetDriveTypeW(path.c_str());
                wchar_t volume[MAX_PATH]{};
                // The inline folder tree has no capacity tiles. Avoid probing
                // an idle network drive or waking removable media at startup.
                if(!self->foldersOnly || type==DRIVE_FIXED)
                    GetVolumeInformationW(path.c_str(),volume,MAX_PATH,nullptr,nullptr,nullptr,nullptr,0);
                const char* fallback=type==DRIVE_REMOTE?"Network drive":type==DRIVE_REMOVABLE?"USB drive":type==DRIVE_CDROM?"DVD drive":"Local Disk";
                const auto name=volume[0]?std::filesystem::path(volume).u8string():std::string(fallback);
                auto drive=Make(path,name+" ("+char('A'+index)+":)",type==DRIVE_REMOTE?Kind::Network:
                    type==DRIVE_REMOVABLE?Kind::Removable:type==DRIVE_CDROM?Kind::Optical:Kind::Drive);
                drive->drive=true;drive->systemDrive=::towupper(windows[0])==L'A'+index;
                ULARGE_INTEGER available{},total{},free{};
                drive->capacityKnown=!self->foldersOnly && GetDiskFreeSpaceExW(path.c_str(),&available,&total,&free) && total.QuadPart>0;
                if(drive->capacityKnown) {
                    drive->usedFraction=std::clamp(1.f-float(double(free.QuadPart)/double(total.QuadPart)),0.f,1.f);
                    const auto format=[](unsigned long long bytes) {
                        char text[48];const double gib=double(bytes)/(1024.*1024.*1024.);
                        if(gib>=1024)std::snprintf(text,sizeof(text),"%.1f TB",gib/1024.);
                        else if(gib>=1)std::snprintf(text,sizeof(text),"%.1f GB",gib);
                        else std::snprintf(text,sizeof(text),"%.0f MB",gib*1024.);
                        return std::string(text);
                    };
                    drive->capacityLabel=format(free.QuadPart)+" free of "+format(total.QuadPart);
                } else drive->capacityLabel=type==DRIVE_CDROM?"No disc or unavailable":"Space unavailable";
                result.children.push_back(std::move(drive));
            }
        } catch(const std::exception&) {result.error="Could not load locations. Use Refresh locations to retry.";}
        self->Publish(std::move(result));
    })) {rootsPending=false;locationsError="Could not load locations. Use Refresh locations to retry.";}
}
void GalleryFilesystemView::State::Reveal(const std::shared_ptr<State>& self) {
    bool waiting=rootsPending;
    const auto walk=[&](const auto& recurse,const std::vector<std::shared_ptr<Node>>& nodes)->void {
        for(const auto& node:nodes) {
            const auto& path=node->key;
            if(currentKey.size()<=path.size() || currentKey.compare(0,path.size(),path)!=0)continue;
            if(path.back()!=L'\\' && currentKey[path.size()]!=L'\\')continue;
            if(!node->expanded){node->expanded=true;dirty=true;}
            if(!node->loaded && node->error.empty())Request(self,node);
            if(node->pending)waiting=true;
            else recurse(recurse,node->children);
        }
    };
    // Prefer the closest location alias (Pictures rather than also expanding
    // C:/Users/...). Do not unfold two copies of the same ancestry.
    std::shared_ptr<Node> closest;
    for(const auto& node:drives) {
        const auto& path=node->key;
        const bool contains=currentKey==path || (currentKey.size()>path.size() &&
            currentKey.compare(0,path.size(),path)==0 && (path.back()==L'\\' || currentKey[path.size()]==L'\\'));
        if(contains && (!closest || path.size()>closest->key.size()))closest=node;
    }
    if(closest)walk(walk,std::vector<std::shared_ptr<Node>>{closest});
    revealRequested=waiting;
}
void GalleryFilesystemView::State::Pump(const std::shared_ptr<State>& self,bool showTree) {
    if(ready.exchange(false)) {
        std::vector<Result> completed;
        {std::lock_guard<std::mutex> lock(mutex);completed.swap(results);}
        for(auto& result:completed) {
            if(!result.node) {
                rootsPending=false;
                if(result.error.empty()) {
                    Merge(roots,std::move(result.children));shortcuts.clear();drives.clear();
                    for(const auto& root:roots)(root->drive?drives:shortcuts).push_back(root);
                    if(!searchKey.empty() && current.empty())SearchChanged();
                }
                locationsError=std::move(result.error);
            } else {
                --pendingListings;
                auto& n=*result.node;
                if (n.listingGeneration != result.generation) continue;
                // A failed refresh must not replace a useful cached subtree.
                if(result.error.empty()) {
                    if (result.node == directory && searchKey.empty()) CancelGridInput(true);
                    Merge(n.children,std::move(result.children));
                    n.childSort=result.sort;n.childDescending=result.descending;
                    n.folderChildren=std::count_if(n.children.begin(),n.children.end(),[](const auto& child){return child->kind!=Kind::Image;});
                }
                n.error=std::move(result.error);n.loaded=true;n.pending=false;
                if (!n.error.empty()) ReportDirectoryError(result.node);
                if(n.refreshAfterListing || (result.node==directory && n.error.empty() &&
                    (n.childSort!=sort || n.childDescending!=descending))) {
                    n.refreshAfterListing=false;Request(self,result.node);
                }
                if(result.node==directory && selection &&
                    std::find(n.children.begin(),n.children.end(),selection)==n.children.end())selection.reset();
            }
        }
        dirty=true;
    }
    if(!showTree)return; // Keep tree invalidation until its pane is next visible.
    // Completion may continue an explicit reveal, but must never start one.
    if(revealRequested && dirty)Reveal(self);
    if(!dirty)return;dirty=false;rows.clear();
    const auto match=[&](const auto& recurse,const std::vector<std::shared_ptr<Node>>& nodes)->bool {
        bool any=false;
        for(const auto& node:nodes) {
            const bool descendant=recurse(recurse,node->children);
            node->matches=filterKey.empty() || node->sortKey.find(filterKey)!=std::wstring::npos || descendant;
            any|=node->matches;
        }
        return any;
    };
    // An address such as a UNC share may have no drive-letter row. Keep its
    // directory and immediate subfolders navigable in the standalone tree.
    std::vector<std::shared_ptr<Node>> extraRoots;
    if(foldersOnly && directory && currentKey.compare(0,2,L"\\\\")==0)extraRoots.push_back(directory);
    if(!filterKey.empty()){match(match,roots);match(match,extraRoots);}
    const auto append=[&](const auto& recurse,const std::vector<std::shared_ptr<Node>>& nodes,int depth)->void {
        for(const auto& node:nodes) {
            if(node->kind==Kind::Image)continue;
            if(!filterKey.empty() && !node->matches)continue;
            rows.push_back({node,depth});
            if(node->expanded || !filterKey.empty()) {
                if(node->pending || !node->error.empty() || (node->loaded && node->folderChildren==0))
                    rows.push_back({node,depth+1,true});
                recurse(recurse,node->children,depth+1);
            }
        }
    };
    append(append,drives,0);
    append(append,extraRoots,0);
    restoreRow.reset();revealRow=false;
    for(std::size_t index=0;index<rows.size();++index) {
        if(scrollToCurrent && !rows[index].message && rows[index].node->key==currentKey) {
            restoreRow=static_cast<float>(index);scrollToCurrent=false;revealRow=true;break;
        }
        if(rows[index].node==scrollAnchor && rows[index].message==anchorMessage)restoreRow=static_cast<float>(index)+anchorOffset;
    }
    if(!revealRequested)scrollToCurrent=false;
}
void GalleryFilesystemView::State::Navigate(const std::filesystem::path& path) {
    current=path;currentKey=Key(path);revealRequested=true;scrollToCurrent=true;dirty=true;
    selection.reset();directory.reset();resetGridScroll=true;addressError.clear();
    if(searchIndex) {
        if(capturePicker || foldersOnly)searchIndex->Suspend(); else searchIndex->SetScope(path);
    }
    search[0]=0;SearchChanged();
    if(!path.empty()) {
        auto& entry=listings[currentKey];
        if(!entry)entry=Make(path);
        else if (entry->path.native() != path.native()) {
            entry->path = path;
            entry->pathLabel = path.u8string();
            entry->label = path.filename().u8string();
        }
        directory=entry;
        // A fresh navigation to a previously inaccessible folder gets one fresh listing.
        if (directoryErrorReporter && !directory->error.empty()) {
            directory->error.clear();
            directory->loaded=false;
        }
        if(foldersOnly)directory->expanded=true;
    }
    // Clicking a visible row must keep it under the pointer, not align it to
    // the top of the tree. External/back navigation still reveals its target.
    for(int index=visibleFirst;index<=visibleLast && index<static_cast<int>(rows.size());++index)
        if(!rows[index].message && rows[index].node->key==currentKey) {
            revealRequested=false;scrollToCurrent=false;break;
        }
    if(requestedHistory && *requestedHistory<history.size() && Key(history[*requestedHistory])==currentKey)
        historyIndex=*requestedHistory;
    requestedHistory.reset();
    if(history.empty() || Key(history[historyIndex])!=currentKey) {
        if(!history.empty())history.resize(historyIndex+1);
        history.push_back(path);historyIndex=history.size()-1;
    }
    const auto text=path.u8string();std::snprintf(address,sizeof(address),"%s",text.c_str());
    ancestors.clear();ancestorLabels.clear();
    for(auto parent=path;!parent.empty();) {
        ancestors.push_back(parent);
        ancestorLabels.push_back((parent.filename().empty()?parent:parent.filename()).u8string());
        const auto next=parent.parent_path();if(next==parent)break;parent=next;
    }
    std::reverse(ancestors.begin(),ancestors.end());std::reverse(ancestorLabels.begin(),ancestorLabels.end());
}
void GalleryFilesystemView::State::FilterChanged() {
    filterKey=Key(std::filesystem::u8path(filter));dirty=true;
}
void GalleryFilesystemView::State::Collapse() {
    const auto collapse=[&](const auto& recurse,const std::vector<std::shared_ptr<Node>>& nodes)->void {
        for(const auto& node:nodes){node->expanded=false;recurse(recurse,node->children);}
    };
    collapse(collapse,roots);
    if(foldersOnly && directory && currentKey.compare(0,2,L"\\\\")==0) {
        directory->expanded=false;
        collapse(collapse,directory->children);
    }
    filter[0]=0;FilterChanged();revealRequested=false;scrollToCurrent=false;dirty=true;
}
}
