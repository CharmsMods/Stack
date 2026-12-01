#pragma once

#include <filesystem>
#include <functional>
#include <vector>

namespace Stack::BurstEngine {
enum class ThumbnailDngResult { NotApplicable, Unavailable, Ready };
ThumbnailDngResult ReadExportedDngThumbnail(const std::filesystem::path&, int edge,
    std::vector<unsigned char>& rgba, int& width, int& height, const std::function<bool()>& canceled);
}
