#pragma once
#include "Platform/BrowserFileHistory.h"
#include <filesystem>
#include <memory>
#include <optional>
#include <imgui.h>
#include "Animation/FrameTween.h"

namespace Stack::Editor::RawLabInternal {
// The listing, search and navigation surface is shared by both applications.
// The editor adds file-operation services. A capture picker only returns paths.
class GalleryFilesystemView {
public:
    struct Action {
        std::optional<std::filesystem::path> folder, image;
        std::vector<BrowserFiles::Change> changes;
        std::vector<std::filesystem::path> picked;
        std::optional<std::filesystem::path> openFolder;
    };
    struct Thumbnail {
        ImTextureID texture = 0;
        int width = 0, height = 0;
        std::shared_ptr<void> lease;
    };
    using ThumbnailProvider = std::function<Thumbnail(const std::filesystem::path&, bool folder)>;
    GalleryFilesystemView();
    virtual ~GalleryFilesystemView();
    Action RenderPopup(ImVec2 monitorWorkSize = {}, ImVec2 browseAnchor = {});
    bool NeedsFrame() const;
    const std::filesystem::path& Location() const;

protected:
    void OpenView(const std::filesystem::path& current, const std::filesystem::path& indexCache, bool focusSearch=false);
    void OpenNavigator(const std::filesystem::path& current, const std::filesystem::path& indexCache, bool focusSearch);
    void HideNavigator();
    bool NavigatorOpen() const { return navigatorVisible_; }
    void NavigateTo(const std::filesystem::path& current);
    void RefreshLocation();
    void SetSearchWake(std::function<void()> wake);
    void SetCapturePicker(ThumbnailProvider provider) { capturePreview_ = std::move(provider); }
    virtual bool FileOperationBusy() const { return false; }
    virtual void RenderFileDialogs() {}
    virtual void RenderFileStatus() {}
    virtual void RenderFileHistory() {}
    virtual void RenderFolderCommands(const std::filesystem::path&) {}
    virtual void SubmitFile(BrowserFiles::Request) {}
    virtual void PumpFiles(Action&) {}
    virtual bool FileInputAvailable() const { return false; }
    struct State;
    std::shared_ptr<State> state_;
private:
    std::optional<std::filesystem::path> Render(const std::filesystem::path& current);
    std::optional<std::filesystem::path> RenderFolderMatches();
    void RenderLocationTree(bool compact, float height, float unit, bool reduced, std::optional<std::filesystem::path>& selected);
    void RenderTiles(std::optional<std::filesystem::path>& navigate);
    void FinishGridInput();
    bool FolderDropTarget(const std::filesystem::path&, bool hovered);
    ThumbnailProvider capturePreview_;
    std::function<void()> searchWake_;
    bool openRequested_ = false;
    bool navigatorVisible_ = false;
    Animation::FrameTween popupMotion_;
    float popupAmount_=0.f;
    ImGuiID navigatorPopupId_=0;
};

class GalleryFilesystemBrowser final : public GalleryFilesystemView {
public:
    GalleryFilesystemBrowser();
    void Open(const std::filesystem::path& current);
    std::vector<std::filesystem::path> SnapshotProtectedPaths() const;
    // Construct and query this guard on the file worker.
    static BrowserFiles::Guard BuildProtectionGuard(std::vector<std::filesystem::path> paths);
    bool RequestNewFolder(const std::vector<std::filesystem::path>& sources);
    using ErrorReporter = std::function<void(const std::string&)>;
    void SetErrorReporter(ErrorReporter reporter);
    using ProtectionProvider = std::function<std::vector<std::filesystem::path>()>;
    void SetProtectionProvider(ProtectionProvider provider) { protectionProvider_ = std::move(provider); }
    bool FileOperationBusy() const override;
private:
    void RenderFileDialogs() override;
    void RenderFileStatus() override;
    void RenderFileHistory() override;
    void RenderFolderCommands(const std::filesystem::path&) override;
    void BeginFolderName(BrowserFiles::Action, const std::filesystem::path&);
    void SubmitFile(BrowserFiles::Request) override;
    void PumpFiles(Action&) override;
    bool FileInputAvailable() const override;
    struct FileSession;
    std::shared_ptr<FileSession> files_;
    ProtectionProvider protectionProvider_;
};
}
