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
#include <map>

namespace Stack::BurstEngine {
class WindowSession;
class ThumbnailCache;
class ModelPicker;
class LookEditor;
enum class FolderAction { None, ShowProject, ExportProject };

class FolderWorkspace {
public:
    void SetWake(std::function<void()> wake);
    void Open(std::filesystem::path path, bool fromExplorer=false);
    void OpenContainingFolder(const std::vector<std::filesystem::path>& paths);
    void ShowExplorer();
    bool DrawSidebar(ImVec4 surface);
    const BatchOptions& MergeOptions() const { return mergeOptions_; }
    void SetMergeOptions(BatchOptions options) { mergeOptions_=std::move(options); }
    void Restore();
    void Hide();
    bool MovingFiles() const { return files_.Busy(); }
    bool HasFileDialog() const { return files_.Open(); }
    bool SettlingDrop() const { return gallery_.SettlingDrop(); }
    std::optional<std::filesystem::path> Update();
    FolderAction Draw(WindowSession&, ThumbnailCache&, ModelPicker&, const std::string& notice, LookEditor& editor,
                      SIZE monitorWorkSize);
    bool Animating() const;

private:
    void DrawProperties(ThumbnailCache&,LookEditor&);
    void RefreshSavedGallery(const WindowSession&);
    GalleryView savedGallery_;
    std::map<std::filesystem::path,std::filesystem::path> savedReferences_;
    std::uint64_t savedCatalogRevision_=~std::uint64_t{},savedHistoryRevision_=~std::uint64_t{},savedRevision_=0;
    std::string savedCount_="0 saved projects";
    std::array<std::string,2> projectCounts_{"0","0"};
    ProjectFilter projectFilter_=ProjectFilter::Originals;
    ProjectFilter lastProjectFilter_=ProjectFilter::Originals;
    bool ShowingProjects() const { return projectFilter_!=ProjectFilter::Originals; }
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
    FolderAction DrawGallery(WindowSession&, ThumbnailCache&, ModelPicker&, const std::string& notice,LookEditor&);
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
