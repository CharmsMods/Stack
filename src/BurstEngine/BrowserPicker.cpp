#include "BrowserPicker.h"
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
    using GalleryFilesystemView::OpenNavigator;
    using GalleryFilesystemView::HideNavigator;
    using GalleryFilesystemView::NavigatorOpen;
    using GalleryFilesystemView::NavigateTo;
    using GalleryFilesystemView::RefreshLocation;
    using GalleryFilesystemView::SetSearchWake;
};
BrowserPicker::BrowserPicker() : view_(std::make_unique<View>()) {}
BrowserPicker::~BrowserPicker() = default;
void BrowserPicker::Open(const std::filesystem::path& initialFolder, bool focusSearch) {
    static const auto cache = SearchCache();
    view_->OpenNavigator(initialFolder, cache, focusSearch);
}
void BrowserPicker::Close() { view_->HideNavigator(); }
bool BrowserPicker::IsOpen() const { return view_->NavigatorOpen(); }
void BrowserPicker::SyncLocation(const std::filesystem::path& folder) { view_->NavigateTo(folder); }
void BrowserPicker::Refresh() { view_->RefreshLocation(); }
void BrowserPicker::SetWake(std::function<void()> wake) {view_->SetSearchWake(std::move(wake));}
std::optional<std::filesystem::path> BrowserPicker::Draw(ImVec2 monitorWorkSize, ImVec2 browseAnchor) {
    return view_->NavigatorOpen() ? view_->RenderPopup(monitorWorkSize,browseAnchor).folder : std::nullopt;
}
bool BrowserPicker::NeedsFrame() const { return view_->NeedsFrame(); }
}
