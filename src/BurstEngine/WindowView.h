#pragma once

#include "App/NavigationRail.h"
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
        editor_.SetWake(wake);
        thumbnails_.SetWake(std::move(wake));
    }
    float CaptionLeftWidth() const { return panel_.visibleWidth + panel_.visiblePanelWidth; }
    bool NeedsFrame() const { return animating_ || rail_.Animating(); }
    bool NeedsModelRefresh() const { return models_.NeedsStatusRefresh(); }
    const std::vector<std::filesystem::path>& ActionPaths() const { return actionPaths_; }
    void OpenPaths(WindowSession&,std::vector<std::filesystem::path> paths);
    void OpenDroppedPaths(WindowSession&,std::vector<std::filesystem::path> paths);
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
    enum class EditorTab { Adjustments, Merge, LookTools };
    struct ProjectPanel { EditorTab tab; bool open; };
    std::map<std::uint64_t,ProjectPanel> projectPanels_;
    void LayoutPanel(WindowSession&,const ImGuiViewport*,float scale);
    void DrawPanel(WindowSession&,ID3D11Device*);
    void DrawSettings(WindowSession&,ID3D11Device*);
    void HandleProjectClose(WindowSession&);
    WindowAction DrawExports(WindowSession&);
    WindowAction DrawWorkspace(WindowSession&,const std::string&,WindowRenderer&);
    ThumbnailCache thumbnails_;
    FolderWorkspace folder_;
    ModelPicker models_;
    ProjectRail rail_;
    Navigation::RailState panel_;
    ProjectGallery exportGallery_;
    ReviewPanel review_;
    MergeSelectionReview mergeReview_;
    LookEditor editor_;
    bool galleryControls_=true, galleryPanelOpen_=true, projectPanelOpen_=true, panelInitialized_=false, hadLook_=false, forceClose_=false;
    std::uint64_t panelProject_=0, closeTarget_=0;
    EditorTab editorTab_=EditorTab::Adjustments;
    BurstPage panelPage_=BurstPage::Folder;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> reviewTexture_;
    BurstPage page_=BurstPage::Folder;
    bool animating_=false;
    std::vector<std::filesystem::path> actionPaths_;
};
}
