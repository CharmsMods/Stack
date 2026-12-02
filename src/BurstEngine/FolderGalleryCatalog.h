#pragma once

#include "LookProjectSummary.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <unordered_map>

namespace Stack::BurstEngine {

struct CaptureProperties {
    std::string make, model, lens;
    float iso=0, shutter=0, aperture=0, focal=0;
};
struct FolderGalleryEntry {
    std::shared_ptr<const CaptureProperties> properties;
    std::uintmax_t bytes=0;
    std::filesystem::path path, relativePath;
    std::string relativeKey;
    std::int64_t captured=0, modified=0; // Unix seconds, zero when unknown.
    std::int64_t modifiedTicks=0; // File clock, for subsecond ordering.
    unsigned width=0, height=0; // Upright dimensions from the RAW header.
};

struct FolderGalleryResult {
    std::filesystem::path root;
    std::uint64_t generation=0;
    std::vector<FolderGalleryEntry> entries;
    std::vector<LookProjectSummary> savedProjects;
    std::vector<FolderGalleryEntry> denoisedFiles;
    std::unordered_map<std::filesystem::path,std::size_t> denoisePositions;
    std::vector<std::vector<std::string>> automaticGroups;
    std::optional<bool> restoredFilmstrip, restoredProperties;
    bool locationOnly=false; // Startup address and view are ready, listing still pending.
    bool allDescendantsListed=false;
    bool complete=false, regularFile=false;
    std::string error;
};

// The opened directory is published before optional descendants and RAW headers.
// A newer navigation supersedes all snapshots of the previous request.
class FolderGalleryCatalog {
public:
    FolderGalleryCatalog();
    ~FolderGalleryCatalog();
    void SetWake(std::function<void()> wake);
    std::uint64_t Open(std::filesystem::path root, bool includeSubfolders=false);
    std::uint64_t RestoreLastLocation();
    void RememberFolder(std::filesystem::path root);
    void RememberProperties(bool visible);
    void RememberMode(bool filmstrip);
    void Cancel();
    std::optional<FolderGalleryResult> Take();
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace Stack::BurstEngine
