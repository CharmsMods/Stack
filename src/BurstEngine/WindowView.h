#pragma once

#include "BrowserPicker.h"
#include "FolderWorkspace.h"
#include "GalleryView.h"
#include "ModelPicker.h"
#include "MergeSelectionReview.h"
#include "ReviewPanel.h"
#include "ThumbnailCache.h"
#include "WindowRenderer.h"
#include "WindowProjectRail.h"
#include "LookEditor.h"
#include <map>

namespace Stack::BurstEngine {
class WindowSession;
struct WindowState;
enum class WindowAction { None, Minimize, ToggleMaximize, ShowOutputFolder, RevealFile, OpenWith, HideToTray };
inline constexpr int CaptionHeight=44, CaptionButtonWidth=44;

class WindowView {
public:
    WindowAction Draw(WindowSession&, const std::string& notice, bool maximized, WindowRenderer&);
    void SetWake(std::function<void()> wake) {
        folder_.SetWake(wake);
        browser_.SetWake(wake);
        editor_.SetWake(wake);
        thumbnails_.SetWake(std::move(wake));
    }
    bool NeedsFrame() const { return animating_ || rail_.Animating() || browser_.NeedsFrame(); }
    bool NeedsModelRefresh() const { return models_.NeedsStatusRefresh(); }
    const std::vector<std::filesystem::path>& ActionPaths() const { return actionPaths_; }
    void OpenPaths(WindowSession&,std::vector<std::filesystem::path> paths);
    void OpenPickedPaths(WindowSession&,std::vector<std::filesystem::path> paths);
    bool MovingFiles() const { return folder_.MovingFiles(); }
    bool HasFileDialog() const { return folder_.HasFileDialog(); }
    void HideGallery() { folder_.Hide(); }
    bool EditorBusy() const {return editor_.Busy();}
    bool EditorSaving() const {return editor_.Saving();}
    bool EditorSaveFailed() const {return editor_.SaveFailed();}
    void ReceiveEditorWork(WindowSession&);
    void CancelEditorOperation() {editor_.CancelOperation();}
private:
    struct ProjectGallery {
        GalleryView view;
        std::uint64_t revision=0;
        std::size_t dngCount=0;
    };
    void DrawReview(WindowSession&, ID3D11Device*);
    void DrawSettings(WindowSession&, ID3D11Device*);
    WindowAction DrawWorkspace(WindowSession&,const std::string&,WindowRenderer&);
    ThumbnailCache thumbnails_;
    BrowserPicker browser_;
    FolderWorkspace folder_;
    ModelPicker models_;
    ProjectRail rail_;
    std::map<std::uint64_t,ProjectGallery> galleries_;
    ProjectGallery exportGallery_;
    ReviewPanel review_;
    MergeSelectionReview mergeReview_;
    LookEditor editor_;
    bool showProjectFiles_=false;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> reviewTexture_;
    BurstPage page_=BurstPage::Folder;
    bool animating_=false;
    std::vector<std::filesystem::path> actionPaths_;
};
}
