#include "BrowserPicker.h"
#include "ThumbnailCache.h"
#include "Editor/Internal/RawLab/GalleryFilesystemBrowser.h"

#include <windows.h>

namespace Stack::BurstEngine {
namespace {
// The independent Burst process uses its own recursive-search index. Reading
// the environment only constructs a path. The search worker owns cache I/O.
std::filesystem::path SearchCache() {
    const auto length=GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    std::wstring buffer(length, L'\0');
    if (length && GetEnvironmentVariableW(L"LOCALAPPDATA", buffer.data(), length)==length-1) {
        buffer.resize(length-1);
        return std::filesystem::path(buffer) / L"StackBurst" / L"Cache" / L"FolderSearch";
    }
    return {};
}
}
struct BrowserPicker::View : Editor::RawLabInternal::GalleryFilesystemView {
    ThumbnailCache* thumbnails = nullptr;
    View() {
        SetCapturePicker([this](const std::filesystem::path& path, bool folder) {
            if (!thumbnails) return Thumbnail{};
            auto view=thumbnails->Request(path, folder ? ThumbnailTier::Folder : ThumbnailTier::Tile);
            return Thumbnail{view.texture, view.width, view.height, std::move(view.lease)};
        });
    }
    using GalleryFilesystemView::SetSearchWake;
    void Open(const std::filesystem::path& path, bool focusSearch=false) {
        const auto initial=path.empty() ? Location() : path;
        OpenView(initial, SearchCache(),focusSearch);
    }
};
BrowserPicker::BrowserPicker() : view_(std::make_unique<View>()) {}
BrowserPicker::~BrowserPicker() = default;
void BrowserPicker::Open(const std::filesystem::path& initialFolder) { view_->Open(initialFolder); }
void BrowserPicker::OpenSearch(const std::filesystem::path& initialFolder) { view_->Open(initialFolder,true); }
void BrowserPicker::SetWake(std::function<void()> wake) {view_->SetSearchWake(std::move(wake));}
BrowserPicker::Result BrowserPicker::Draw(ThumbnailCache& thumbnails) {
    view_->thumbnails=&thumbnails;
    auto result=view_->RenderPopup();
    view_->thumbnails=nullptr;
    return {std::move(result.openFolder),std::move(result.picked)};
}
bool BrowserPicker::NeedsFrame() const { return view_->NeedsFrame(); }
}
