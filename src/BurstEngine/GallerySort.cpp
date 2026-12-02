#include "GallerySort.h"
#include "Editor/Internal/RawLab/GalleryFileTypeFilter.h"
#include "FolderGalleryCatalog.h"
#include "GalleryOrderPreferences.h"
#include "Raw/RawGallerySimilarity.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <utility>

namespace Stack::BurstEngine {
namespace {
using namespace RawWorkspace;

bool VisibleFolder(const std::filesystem::path& parent, const GallerySortRequest& request) {
    if (!request.includeSubfolders || parent == request.scope) return parent == request.scope;
    auto component = parent.begin();
    for (const auto& required : request.scope) {
        if (component == parent.end() || required != *component) return false;
        ++component;
    }
    return true;
}

std::shared_ptr<const GalleryKeys> ApplyEdit(const GallerySortRequest& request,
                                             GalleryKeys catalogKeys) {
    const auto& edit = *request.edit;
    std::vector<RawGallerySimilarityStack> slots;
    GalleryKeys visible;
    const auto& root = request.catalog->root;
    for (std::size_t i = 0; i < edit.visible->items.size(); ++i) {
        const auto& item = edit.visible->items[i];
        RawGallerySimilarityStack slot;
        if (item.group && !item.expandedMember) {
            for (const auto& path : item.group->members)
                slot.sourceKeys.push_back(path.lexically_relative(root).generic_u8string());
        } else slot.sourceKeys.push_back(edit.visible->sourceKeys[i]);
        visible.insert(visible.end(), slot.sourceKeys.begin(), slot.sourceKeys.end());
        slots.push_back(std::move(slot));
    }
    if (!request.catalog->allDescendantsListed && request.custom) {
        // A direct listing cannot invalidate saved positions in unseen subfolders.
        for (const auto& key : *request.custom)
            if (key.find('/') != std::string::npos) catalogKeys.push_back(key);
    }
    auto order = NormalizeRawGalleryManualSourceOrder(request.custom ? *request.custom : visible, catalogKeys);
    if (!edit.moving.empty()) {
        const auto reordered = ReorderRawGalleryManualSourceOrder(slots, edit.moving, edit.insertion, visible);
        const std::unordered_set<std::string> visibleKeys(visible.begin(), visible.end());
        const std::unordered_set<std::string> present(order.begin(), order.end());
        auto next = reordered.begin();
        for (auto& key : order) {
            if (!visibleKeys.count(key)) continue;
            // Files may have disappeared since the pointer was released.
            while (next != reordered.end() && !present.count(*next)) ++next;
            if (next != reordered.end()) key = *next++;
        }
    }
    return std::make_shared<const GalleryKeys>(std::move(order));
}

GallerySortResult Build(const GallerySortRequest& request, const std::function<bool()>& obsolete) {
    const auto& entries = request.catalog->entries;
    std::vector<RawGalleryFilmstripSourceSortInfo> sources;
    std::vector<RawGallerySimilarityStack> stacks;
    GalleryKeys allKeys;
    if (request.edit) allKeys.reserve(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if ((i % 256u) == 0 && obsolete()) return {};
        const auto& file = entries[i];
        const auto parent = file.relativePath.parent_path();
        const bool visible = VisibleFolder(parent, request);
        if (!visible && !request.edit) continue;
        auto key = file.relativePath.generic_u8string();
        if (request.edit) allKeys.push_back(key);
        if (visible && Editor::RawLabInternal::GalleryFileTypeMatches(key,request.fileTypes)) {
            auto folder = parent.generic_u8string();
            sources.push_back({key, file.relativePath.filename().u8string(), folder,
                file.modifiedTicks, i, file.modified, file.captured});
            stacks.push_back({std::move(folder), i, {std::move(key)}});
        }
    }
    const auto custom = request.edit ? ApplyEdit(request, std::move(allKeys)) : request.custom;
    RawGalleryManualGrouping organization;
    organization.sortMode = request.order;
    if (custom && request.order == GalleryOrder::Manual) organization.manualSourceOrder = *custom;
    if (obsolete()) return {};
    stacks = SortRawGalleryFilmstripStacks(std::move(stacks), sources, organization);
    if (obsolete()) return {};
    auto display = std::make_shared<GalleryPresentation>();
    display->catalog=request.catalog;
    display->originalCount=std::to_string(sources.size());
    for (const auto& stack:stacks)
        display->catalogPositions.emplace(entries[stack.anchorCatalogIndex].path,stack.anchorCatalogIndex);
    display->items.reserve(stacks.size());
    display->sourceKeys.reserve(stacks.size());
    const auto rootLabel=request.catalog->root.filename().empty() ? request.catalog->root.u8string() :
        request.catalog->root.filename().u8string();
    // A scoped folder cannot implicitly select a hidden sibling. Project a
    // stack only when its complete membership is in this catalog scope.
    std::unordered_map<std::string, std::shared_ptr<GalleryManualStack>> byMember;
    if (request.groups || !request.catalog->automaticGroups.empty()) {
        std::unordered_set<std::string> visible;
        for (const auto& source : sources) visible.insert(source.sourceKey);
        const auto remember=[&](const GalleryKeys& keys) {
            if(keys.size()<2) return;
            auto group=std::make_shared<GalleryManualStack>();
            group->key=keys.front();
            group->members.reserve(keys.size());
            for(const auto& key:keys) byMember.emplace(key,group);
        };
        if(request.groups) for(const auto& keys:*request.groups) {
            if(obsolete()) return {};
            if(std::all_of(keys.begin(),keys.end(),[&](const auto& key){return visible.count(key) && !byMember.count(key);}))
                remember(keys);
        }
        for(const auto& keys:request.catalog->automaticGroups) {
            if(obsolete()) return {};
            GalleryKeys available;
            for(const auto& key:keys)
                if(visible.count(key) && !byMember.count(key) && !(request.detached && request.detached->count(key)))
                    available.push_back(key);
            remember(available);
        }
        // Keep the authored cover, but arrange expanded members in the
        // active sort, including explicit custom-order edits between members.
        for (const auto& stack : stacks) {
            const auto found = byMember.find(stack.sourceKeys.front());
            if (found != byMember.end()) found->second->members.push_back(entries[stack.anchorCatalogIndex].path);
        }
    }
    std::unordered_set<const GalleryManualStack*> emitted;
    auto append = [&](const std::filesystem::path& path,
                      std::shared_ptr<const GalleryManualStack> group, bool expanded) {
        auto relative = path.lexically_relative(request.catalog->root);
        auto folder = relative.parent_path().generic_u8string();
        display->items.push_back({path, relative.filename().u8string(), false,
            folder.empty() ? rootLabel : std::move(folder), std::move(group), expanded});
        display->sourceKeys.push_back(relative.generic_u8string());
    };
    for (auto& stack : stacks) {
        const auto& file = entries[stack.anchorCatalogIndex];
        const auto found = byMember.find(stack.sourceKeys.front());
        if (found == byMember.end()) {
            display->items.push_back({file.path, file.relativePath.filename().u8string(), false,
                stack.folderKey.empty() ? rootLabel : std::move(stack.folderKey)});
            display->sourceKeys.push_back(std::move(stack.sourceKeys.front()));
        } else if (emitted.insert(found->second.get()).second) {
            const auto& group = found->second;
            if (request.expanded && request.expanded->count(group->key)) {
                for (const auto& path : group->members) append(path, group, true);
            } else append(request.catalog->root / std::filesystem::u8path(group->key), group, false);
        }
    }
    display->Prepare();
    return {std::move(display), custom};
}
} // namespace

void GalleryPresentation::Prepare() {
    positions.reserve(items.size());
    itemIds.reserve(items.size());
    for (int i = 0; i < int(items.size()); ++i) {
        auto& item = items[i];
        if(!item.expandedMember || i==0 || items[i-1].group!=item.group) railStarts.push_back(i);
        railSlotForItem.push_back(int(railStarts.size())-1);
        if(item.group) {
            hasGroups=true;
            if(item.expandedMember) maxExpandedSize=std::max(maxExpandedSize,item.group->members.size());
        }
        if (item.label.empty()) item.label = item.path.filename().u8string();
        itemIds.push_back(static_cast<unsigned>(std::filesystem::hash_value(item.path)));
        photoCount += item.PhotoCount();
        if (item.group && !item.expandedMember) {
            for (const auto& path : item.group->members) positions.emplace(path, i);
        } else positions.emplace(item.path, i);
        if (item.finished) { lastOutput = i; ++outputCount; }
    }
}

struct GallerySort::Worker {
    std::mutex mutex;
    std::condition_variable changed;
    std::optional<GallerySortRequest> request;
    std::deque<GallerySortRequest> commits;
    std::optional<GallerySortResult> ready;
    std::vector<std::shared_ptr<const GalleryPresentation>> retired;
    std::function<void()> wake;
    std::atomic<std::uint64_t> generation{0};
    bool stop = false;
    std::thread thread;
    std::filesystem::path preferenceRoot;
    std::uint64_t preferenceGeneration=0;
    SavedGalleryOrder preference;

    void LoadPreference(const FolderGalleryResult& catalog) {
        if(preferenceRoot==catalog.root&&preferenceGeneration==catalog.generation)return;
        preferenceRoot=catalog.root;
        preferenceGeneration=catalog.generation;
        try{preference=ReadGalleryOrder(catalog.root);}
        catch(const std::exception& error){preference={};preference.warning=error.what();}
    }

    void Commit(GallerySortRequest& work) {
        LoadPreference(*work.catalog);
        GalleryOrderChange manual;
        const auto* grouping = work.edit && work.edit->kind != GalleryOrderEdit::Kind::Order ? work.edit.get() : nullptr;
        if(work.edit && !grouping){
            manual=[&](std::shared_ptr<const GalleryKeys> previous){
                if(work.edit->moving.empty()&&previous)return previous;
                work.custom=std::move(previous);
                GalleryKeys keys;
                keys.reserve(work.catalog->entries.size());
                for(const auto& file:work.catalog->entries)keys.push_back(file.relativePath.generic_u8string());
                return ApplyEdit(work,std::move(keys));
            };
        }
        try{preference=WriteGalleryOrder(work.catalog->root,work.order,manual,grouping);}
        catch(const std::exception& error){
            // Keep this session usable if local settings storage is read-only.
            preference.mode=work.order;
            if(grouping)ApplyGalleryGroupEdit(preference,*grouping);
            if(manual)preference.custom=manual(preference.custom);
            preference.warning="Folder order applies for this session. "+std::string(error.what());
        }
    }

    void Run() {
        std::unique_lock<std::mutex> lock(mutex);
        for (;;) {
            changed.wait(lock, [&] { return stop || request.has_value() || !retired.empty() || !commits.empty(); });
            // Sort previews are replaceable. User commits must survive a
            // switch to another folder and an immediate normal shutdown.
            if(!commits.empty()){
                auto commit=std::move(commits.front());
                commits.pop_front();
                lock.unlock();
                try{Commit(commit);}catch(const std::exception& error){preference.warning=error.what();}
                lock.lock();
                continue;
            }
            if (stop) return;
            auto work = std::exchange(request, std::nullopt);
            auto release = std::move(retired);
            retired.clear();
            const auto token = generation.load();
            lock.unlock();
            release.clear();
            GallerySortResult result;
            if (work) {
                try {
                    if(work->usePreferences){
                        LoadPreference(*work->catalog);
                        work->order=preference.mode;
                        work->custom=preference.custom;
                        work->groups=preference.groups;
                        work->detached=preference.detached;
                        work->edit.reset();
                    }
                    result = Build(*work, [&] { return generation.load() != token; });
                    if(work->usePreferences){
                        result.appliedOrder=work->order;
                        result.error=preference.warning;
                    }
                } catch (const std::exception& error) {
                    result.error = error.what();
                }
            }
            const bool finished = work.has_value();
            work.reset(); // Drop superseded catalog snapshots outside the publication lock.
            lock.lock();
            if (finished && !stop && generation.load() == token) {
                ready = std::move(result);
                if (wake) wake();
            }
            lock.unlock();
            result = {};
            lock.lock();
        }
    }
};

GallerySort::GallerySort() : worker_(std::make_unique<Worker>()) {
    worker_->thread = std::thread([worker=worker_.get()] { worker->Run(); });
}
GallerySort::~GallerySort() {
    {
        std::lock_guard<std::mutex> lock(worker_->mutex);
        worker_->stop = true;
        worker_->wake = {};
        ++worker_->generation;
    }
    worker_->changed.notify_one();
    worker_->thread.join();
}
void GallerySort::SetWake(std::function<void()> wake) {
    std::lock_guard<std::mutex> lock(worker_->mutex);
    worker_->wake = std::move(wake);
}
void GallerySort::Request(GallerySortRequest request) {
    {
        std::lock_guard<std::mutex> lock(worker_->mutex);
        ++worker_->generation;
        if (worker_->ready && worker_->ready->display)
            worker_->retired.push_back(std::move(worker_->ready->display));
        worker_->ready.reset();
        if(request.commitPreferences){
            if(!request.edit&&!worker_->commits.empty()&&!worker_->commits.back().edit&&
                worker_->commits.back().catalog->root==request.catalog->root)
                worker_->commits.pop_back();
            worker_->commits.push_back(request);
        }
        worker_->request = std::move(request);
    }
    worker_->changed.notify_one();
}
void GallerySort::Retire(std::shared_ptr<const GalleryPresentation> old) {
    if (old->items.empty()) return;
    {
        std::lock_guard<std::mutex> lock(worker_->mutex);
        worker_->retired.push_back(std::move(old));
    }
    worker_->changed.notify_one();
}
std::optional<GallerySortResult> GallerySort::Take() {
    std::lock_guard<std::mutex> lock(worker_->mutex);
    return std::exchange(worker_->ready, std::nullopt);
}
} // namespace Stack::BurstEngine
