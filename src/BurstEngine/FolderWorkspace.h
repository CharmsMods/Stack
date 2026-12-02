#pragma once

#include "Batch.h"
#include "BrowserPicker.h"
#include "FolderFileActions.h"
#include "FolderGalleryCatalog.h"
#include "GalleryView.h"
#include "GallerySidebar.h"
#include "Editor/Internal/RawLab/RawLabGalleryDetails.h"
#include "Animation/FrameTween.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <utility>

namespace Stack::BurstEngine {
class WindowSession;
class ThumbnailCache;
class ModelPicker;
enum class FolderAction { None, ShowProject, ExportProject };

class FolderWorkspace {
public:
    void SetWake(std::function<void()> wake);
    void Open(std::filesystem::path path, bool fromExplorer=false);
    void OpenContainingFolder(const std::vector<std::filesystem::path>& paths);
    void ShowExplorer();
    void DrawSidebar(ImVec4 surface);
    const BatchOptions& MergeOptions() const { return mergeOptions_; }
    void SetMergeOptions(BatchOptions options) { mergeOptions_=std::move(options); }
    void Restore();
    void Hide();
    bool MovingFiles() const { return files_.Busy(); }
    bool HasFileDialog() const { return files_.Open(); }
    bool SettlingDrop() const { return gallery_.SettlingDrop(); }
    std::optional<std::filesystem::path> Update();
    FolderAction Draw(WindowSession&, ThumbnailCache&, ModelPicker&, const std::string& notice, bool editorBusy,
                      SIZE monitorWorkSize);
    bool Animating() const;

private:
    void DrawProperties(ThumbnailCache&);
    GallerySidebar sidebar_;
    Editor::RawLabInternal::GalleryDetails details_;
    Animation::FrameTween propertiesMotion_;
    bool propertiesChosen_=false;
    float propertiesAmount_=1.f;
    struct InspectorSource;
    std::shared_ptr<InspectorSource> inspector_;
    GalleryCommand sidebarCommand_=GalleryCommand::None;
    std::vector<std::filesystem::path> commandSources_;
    void Reload(const std::filesystem::path& path);
    void Merge(WindowSession&, std::vector<std::filesystem::path>);
    FolderAction DrawGallery(WindowSession&, ThumbnailCache&, ModelPicker&, const std::string& notice);
    std::uint64_t generation_=0, recentMerge_=0;
    bool restoring_=false, modeChosen_=false, rememberFolder_=false;
    bool openExplorer_=false, syncExplorer_=true, fromExplorer_=false;
    std::filesystem::path pendingPath_;
    std::string folderLabel_, message_;
    std::shared_ptr<const FolderGalleryResult> snapshot_;
    BrowserPicker explorer_;
    BatchOptions mergeOptions_;
    GalleryView gallery_;
    FolderGalleryCatalog catalog_;
    FolderFileActions files_;
};
}
