#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ThumbnailCache.h"
#include "ThumbnailDng.h"
#include "LookProject.h"
#include "Editor/Internal/RawLab/GalleryBrowserImageTypes.h"
#include "Raw/RawCameraThumbnail.h"

#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace Stack::BurstEngine {
namespace {
using Microsoft::WRL::ComPtr;
using Path = std::filesystem::path;
constexpr std::size_t TextureBudget=64u*1024u*1024u;
constexpr std::size_t MaxEntries=224, MaxPending=12;
struct Entry {
    Path path;
    ThumbnailTier tier{};
    std::atomic<std::uint64_t> seen{0};
    std::atomic<bool> invalid{false};
    bool pending=false, finished=false;
    ThumbnailView view;
    std::size_t Bytes() const { return std::size_t(view.width)*view.height*4; }
};
struct Decoded {
    std::shared_ptr<Entry> entry;
    std::vector<unsigned char> rgba;
    int width=0, height=0;
    bool abandoned=false;
};
bool Decode(const Path& path, int edge, bool rawFallback, Decoded& out,
            const std::function<bool()>& canceled) {
    if (canceled()) return false;
    if (rawFallback && _wcsicmp(path.extension().c_str(),L".burstproject")==0) {
        const auto folder=path.parent_path();
        if(RawWorkspace::DecodeRasterThumbnail(folder/L"cover.jpg",edge,out.rgba,out.width,out.height)) return true;
        // Older projects have no small merged cover. Prefer an embedded capture
        // thumbnail and leave full sensor decoding to the exports gallery.
        const auto project=ReadLookProjectSummary(path);
        if(project.sources.empty() || canceled()) return false;
        return Decode(project.sources[project.sources.size()/2],edge,false,out,canceled);
    }
    if (rawFallback && _wcsicmp(path.extension().c_str(),L".dng")==0) {
        const auto result=ReadExportedDngThumbnail(path,edge,out.rgba,out.width,out.height,canceled);
        if(result!=ThumbnailDngResult::NotApplicable)return result==ThumbnailDngResult::Ready;
    }
    if (!Editor::RawLabInternal::BrowserImagePath(path, true))
        return RawWorkspace::DecodeRasterThumbnail(path, edge, out.rgba, out.width, out.height);
    std::error_code error;
    const auto size=std::filesystem::file_size(path,error);
    if (error) return false;
    const auto jpeg=RawWorkspace::FindCameraThumbnail(path, size, edge, canceled);
    if (!rawFallback)
        return jpeg.bytes && RawWorkspace::DecodeCameraThumbnail(path, jpeg, edge, out.rgba, out.width, out.height, canceled);
    // Reuse the editor's sensor-sample fallback for DNG masters with no JPEG.
    return RawWorkspace::LoadOriginalGalleryPixels(path, jpeg, edge, false, out.rgba, out.width, out.height, canceled)
        !=RawWorkspace::GalleryPixelSource::Unavailable;
}
bool DecodeFolder(const Path& folder, Decoded& out, const std::function<bool()>& canceled) {
    std::error_code error;
    std::filesystem::directory_iterator it(folder,error), end;
    unsigned inspected=0, attempted=0;
    for (; !error && it!=end && inspected<256 && attempted<4 && !canceled(); it.increment(error),++inspected) {
        if (Editor::RawLabInternal::BrowserImagePath(it->path(),true)) {
            ++attempted;
            if (Decode(it->path(),256,false,out,canceled)) return true;
        }
    }
    return false;
}
ThumbnailView Upload(ID3D11Device* device, const Decoded& result) {
    if (!device || result.width<=0 || result.height<=0 ||
        result.rgba.size()!=std::size_t(result.width)*result.height*4) return {};
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=result.width; desc.Height=result.height; desc.MipLevels=1; desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM; desc.SampleDesc.Count=1;
    desc.Usage=D3D11_USAGE_IMMUTABLE; desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem=result.rgba.data(); init.SysMemPitch=result.width*4;
    ComPtr<ID3D11Texture2D> image;
    ComPtr<ID3D11ShaderResourceView> srv;
    if (FAILED(device->CreateTexture2D(&desc,&init,&image)) ||
        FAILED(device->CreateShaderResourceView(image.Get(),nullptr,&srv))) return {};
    const auto id=(ImTextureID)(intptr_t)srv.Get();
    std::shared_ptr<ID3D11ShaderResourceView> lease(srv.Detach(),[](ID3D11ShaderResourceView* p){p->Release();});
    return {id,result.width,result.height,std::move(lease)};
}
}

struct ThumbnailCache::Impl {
    std::array<std::unordered_map<Path,std::shared_ptr<Entry>>,3> entries;
    std::vector<ThumbnailView> retired;
    std::size_t resident=0, count=0, outstanding=0;
    std::atomic<std::uint64_t> frame{0};
    std::atomic<bool> stopping{false}, hasCompleted{false};
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<std::shared_ptr<Entry>> queue;
    std::deque<Decoded> completed;
    std::function<void()> wake;
    std::thread worker;

    ~Impl() {
        { std::lock_guard lock(mutex); stopping=true; queue.clear(); wake={}; }
        ready.notify_one();
        if (worker.joinable()) {
            CancelSynchronousIo(worker.native_handle());
            worker.join();
        }
    }
    bool OutOfView(const Entry& entry) const {
        return entry.seen.load(std::memory_order_relaxed)+2<frame.load(std::memory_order_relaxed);
    }
    void Work() {
        for (;;) {
            Decoded next;
            {
                std::unique_lock lock(mutex);
                ready.wait(lock,[this]{return stopping || !queue.empty();});
                if (stopping) return;
                next.entry=std::move(queue.front()); queue.pop_front();
            }
            const auto& e=*next.entry;
            const auto canceled=[&]{return stopping.load() || e.invalid.load() || OutOfView(e);};
            try {
                if (!canceled()) {
                    const bool decoded=e.tier==ThumbnailTier::Folder ? DecodeFolder(e.path,next,canceled)
                        : Decode(e.path,e.tier==ThumbnailTier::Preview?1280:256,true,next,canceled);
                    if (!decoded) next.rgba.clear();
                }
            } catch(const std::exception&) { next.rgba.clear(); }
            next.abandoned=canceled();
            std::function<void()> notify;
            {
                std::lock_guard lock(mutex);
                if (stopping) return;
                completed.push_back(std::move(next));
                if (!hasCompleted.exchange(true)) notify=wake;
            }
            if (notify) notify();
        }
    }
    // Only scan this bounded cache on admission/eviction. Protect textures
    // used by the previous frame, plus the current frame's ImGui draw list.
    bool EvictOne() {
        std::shared_ptr<Entry> oldest;
        for (const auto& tier : entries) for (const auto& item : tier) {
            const auto& e=item.second;
            if (e->pending || !OutOfView(*e)) continue;
            if (!oldest || oldest->seen.load()>e->seen.load()) oldest=e;
        }
        if (!oldest) return false;
        resident-=oldest->Bytes(); --count;
        entries[static_cast<unsigned>(oldest->tier)].erase(oldest->path);
        return true;
    }
};

ThumbnailCache::ThumbnailCache() : impl_(std::make_unique<Impl>()) {}
ThumbnailCache::~ThumbnailCache() = default;
void ThumbnailCache::SetWake(std::function<void()> wake) {
    std::lock_guard lock(impl_->mutex);
    impl_->wake=std::move(wake);
}
void ThumbnailCache::BeginFrame(ID3D11Device* device) {
    auto& s=*impl_;
    s.retired.clear();
    ++s.frame;
    if (!s.hasCompleted.load()) return;
    std::deque<Decoded> results;
    std::function<void()> again;
    {
        std::lock_guard lock(s.mutex);
        // Bound driver uploads and transfer any large CPU buffers out of the
        // mailbox before releasing them. More completions get their own wake.
        while (!s.completed.empty() && results.size()<2) {
            results.push_back(std::move(s.completed.front()));
            s.completed.pop_front();
        }
        s.hasCompleted.store(!s.completed.empty());
        if (!s.completed.empty()) again=s.wake;
    }
    for (auto& r:results) {
        --s.outstanding;
        auto& e=*r.entry;
        e.pending=false;
        if (r.abandoned || e.invalid || s.OutOfView(e)) continue;
        e.finished=true;
        while (s.resident+r.rgba.size()>TextureBudget && s.EvictOne()) {}
        if (s.resident+r.rgba.size()<=TextureBudget) {
            e.view=Upload(device,r);
            s.resident+=e.Bytes();
        } else e.finished=false;
    }
    if (again) again();
}
ThumbnailView ThumbnailCache::Request(const Path& path, ThumbnailTier tier) {
    auto& s=*impl_;
    if (path.empty()) return {};
    auto& entries=s.entries[static_cast<unsigned>(tier)];
    auto found=entries.find(path);
    // A visible filmstrip hero can also supply its rail/grid image. Keep an
    // existing fast tile while the larger view develops, without queuing a
    // second full sensor decode for a DNG with no embedded JPEG.
    if (tier==ThumbnailTier::Tile && (found==entries.end() || !found->second->view.texture)) {
        auto& previews=s.entries[static_cast<unsigned>(ThumbnailTier::Preview)];
        const auto hero=previews.find(path);
        if (hero!=previews.end()) {
            if (hero->second->view.texture) {
                hero->second->seen.store(s.frame.load(std::memory_order_relaxed),std::memory_order_relaxed);
                return hero->second->view;
            }
            if (hero->second->pending && !s.OutOfView(*hero->second)) return {};
        }
    }
    const auto limit=tier==ThumbnailTier::Preview ? MaxPending : MaxPending-1;
    if (found==entries.end()) {
        if (s.outstanding>=limit || (s.count>=MaxEntries && !s.EvictOne())) return {};
        auto entry=std::make_shared<Entry>();
        entry->path=path; entry->tier=tier;
        found=entries.emplace(path,std::move(entry)).first;
        ++s.count;
    }
    const auto& e=found->second;
    e->seen.store(s.frame.load(std::memory_order_relaxed),std::memory_order_relaxed);
    if (!e->finished && !e->pending && s.outstanding<limit) {
        std::lock_guard lock(s.mutex);
        if (!s.worker.joinable()) s.worker=std::thread([&s]{s.Work();});
        if (tier==ThumbnailTier::Preview) s.queue.push_front(e); else s.queue.push_back(e);
        ++s.outstanding;
        e->pending=true;
        s.ready.notify_one();
    }
    return e->view;
}
void ThumbnailCache::Invalidate(const Path& path) {
    auto& s=*impl_;
    for (auto& entries:s.entries) {
        const auto found=entries.find(path);
        if (found==entries.end()) continue;
        auto& e=*found->second;
        e.invalid=true;
        s.resident-=e.Bytes(); --s.count;
        if (e.view.texture) s.retired.push_back(std::move(e.view));
        entries.erase(found);
    }
}
}
