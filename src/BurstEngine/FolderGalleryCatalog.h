#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Stack::BurstEngine {

struct FolderGalleryEntry {
    std::filesystem::path path, relativePath;
    std::string relativeKey;
    std::int64_t captured=0, modified=0; // Unix seconds, zero when unknown.
    std::int64_t modifiedTicks=0; // File clock, for subsecond ordering.
    unsigned width=0, height=0; // Upright dimensions from the RAW header.
};

struct FolderGalleryFolder {
    std::filesystem::path relativePath; // Empty for the selected root.
    std::size_t directCount=0, subtreeCount=0;
};

struct FolderGalleryResult {
    std::filesystem::path root;
    std::uint64_t generation=0;
    std::vector<FolderGalleryEntry> entries;
    std::vector<FolderGalleryFolder> folders;
    std::vector<std::filesystem::path> lookManifests;
    std::optional<bool> restoredFilmstrip;
    std::filesystem::path restoredScope;
    bool complete=false, regularFile=false;
    std::string error;
};

// One latest-request-wins folder browser. The initial recursive listing is
// usable before camera headers finish. Take moves the most recent snapshot.
class FolderGalleryCatalog {
public:
    FolderGalleryCatalog();
    ~FolderGalleryCatalog();
    void SetWake(std::function<void()> wake);
    std::uint64_t Open(std::filesystem::path root);
    std::uint64_t RestoreLastLocation();
    void RememberLocation(std::filesystem::path root, std::filesystem::path scope, bool filmstrip);
    void Cancel();
    std::optional<FolderGalleryResult> Take();
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace Stack::BurstEngine
