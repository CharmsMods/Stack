#pragma once

#include <filesystem>
#include <memory>

namespace Stack::BurstEngine {
struct FolderGalleryResult;
class FolderScopePicker {
public:
    FolderScopePicker();
    ~FolderScopePicker();
    FolderScopePicker(FolderScopePicker&&) noexcept;
    FolderScopePicker& operator=(FolderScopePicker&&) noexcept;
    void SetCatalog(const FolderGalleryResult&);
    void SelectRoot();
    void RestoreScope(const std::filesystem::path& relativePath);
    bool Draw(bool includeSubfolders);
    bool Includes(const std::filesystem::path& relativePhotoPath, bool includeSubfolders) const;
    const std::filesystem::path& RelativeFolder() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
