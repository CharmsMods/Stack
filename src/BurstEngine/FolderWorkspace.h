#pragma once

#include "FolderGalleryCatalog.h"
#include "FolderFileActions.h"
#include "FolderScopePicker.h"
#include "GalleryView.h"

namespace Stack::BurstEngine {
class WindowSession;
class ThumbnailCache;
class ModelPicker;
enum class FolderAction { None, Browse, Search, ShowProject, ExportProject };

class FolderWorkspace {
public:
    void SetWake(std::function<void()> wake);
    void Open(std::filesystem::path path);
    void Restore();
    void Hide() { gallery_.CancelInteraction(); }
    bool MovingFiles() const { return files_.Busy(); }
    std::optional<std::filesystem::path> Update();
    FolderAction Draw(WindowSession&, ThumbnailCache&, ModelPicker&, const std::string& notice, bool editorBusy);
    const std::filesystem::path& Root() const;
    std::filesystem::path SearchRoot() const;
    bool Animating() const { return pendingPath_.empty() && snapshot_ && gallery_.Animating(); }

private:
    void RememberLocation();
    void Merge(WindowSession&, std::vector<std::filesystem::path>);
    std::uint64_t generation_=0;
    std::uint64_t recentMerge_=0;
    bool restoring_=false;
    std::filesystem::path pendingPath_;
    std::filesystem::path focusPath_;
    std::string focusMessage_;
    std::shared_ptr<const FolderGalleryResult> snapshot_;
    FolderScopePicker scope_;
    GalleryView gallery_;
    FolderGalleryCatalog catalog_;
    FolderFileActions files_;
};
}
