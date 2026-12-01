#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <imgui.h>

struct ID3D11Device;

namespace Stack::BurstEngine {
enum class ThumbnailTier { Tile, Preview, Folder };
struct ThumbnailView {
    ImTextureID texture = 0;
    int width = 0, height = 0;
    // A frozen folder-navigation snapshot can keep just its visible images.
    std::shared_ptr<void> lease;
};

// Worker-owned pixel decode, UI-owned DX11 publication and eviction.
class ThumbnailCache {
public:
    ThumbnailCache();
    ~ThumbnailCache();
    ThumbnailCache(const ThumbnailCache&) = delete;
    ThumbnailCache& operator=(const ThumbnailCache&) = delete;
    void SetWake(std::function<void()> wake);
    void BeginFrame(ID3D11Device* device);
    ThumbnailView Request(const std::filesystem::path& path, ThumbnailTier tier = ThumbnailTier::Tile);
    void Invalidate(const std::filesystem::path& path);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
