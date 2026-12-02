#pragma once

#include <imgui.h>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

namespace Stack::BurstEngine {
class BrowserPicker {
public:
    BrowserPicker();
    ~BrowserPicker();
    void Open(const std::filesystem::path& initialFolder = {}, bool focusSearch = false);
    void Close();
    bool IsOpen() const;
    void SyncLocation(const std::filesystem::path& folder);
    void Refresh();
    void SetWake(std::function<void()> wake);
    // No value while idle. An empty path means the user explicitly chose This PC.
    std::optional<std::filesystem::path> Draw(ImVec2 monitorWorkSize, ImVec2 browseAnchor = {});
    bool NeedsFrame() const;
private:
    struct View;
    std::unique_ptr<View> view_;
};
}
