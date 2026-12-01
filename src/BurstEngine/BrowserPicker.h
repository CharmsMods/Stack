#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace Stack::BurstEngine {
class ThumbnailCache;
class BrowserPicker {
public:
    BrowserPicker();
    ~BrowserPicker();
    void Open(const std::filesystem::path& initialFolder = {});
    void OpenSearch(const std::filesystem::path& initialFolder = {});
    void SetWake(std::function<void()> wake);
    struct Result {
        std::optional<std::filesystem::path> openFolder;
        std::vector<std::filesystem::path> selectedPaths;
    };
    Result Draw(ThumbnailCache& thumbnails);
    bool NeedsFrame() const;
private:
    struct View;
    std::unique_ptr<View> view_;
};
}
