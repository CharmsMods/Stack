#include "RenderTiling.h"
#include <algorithm>

namespace RenderTiling {
ViewportTilingMode ViewportTilingModeFromString(const std::string& value) {
    if (value == "Off") {
        return ViewportTilingMode::Off;
    }
    if (value == "Always") {
        return ViewportTilingMode::Always;
    }
    return ViewportTilingMode::Auto;
}

const char* ViewportTilingModeToString(ViewportTilingMode mode) {
    switch (mode) {
        case ViewportTilingMode::Off: return "Off";
        case ViewportTilingMode::Always: return "Always";
        case ViewportTilingMode::Auto:
        default:
            return "Auto";
    }
}

const char* ViewportTilingModeLabel(ViewportTilingMode mode) {
    switch (mode) {
        case ViewportTilingMode::Off: return "Off";
        case ViewportTilingMode::Always: return "Always";
        case ViewportTilingMode::Auto:
        default:
            return "Auto";
    }
}

ViewportTilingSettings NormalizeSettings(ViewportTilingSettings settings, int maxTextureSize) {
    const int textureLimit = maxTextureSize > 0 ? std::clamp(maxTextureSize, 512, 32768) : 16384;
    settings.tileSize = std::clamp(settings.tileSize, 256, std::min(4096, textureLimit));
    settings.haloPixels = std::clamp(settings.haloPixels, 0, std::min(256, settings.tileSize / 4));
    settings.autoPixelThresholdMegapixels = std::clamp(settings.autoPixelThresholdMegapixels, 1, 512);
    if (settings.mode == ViewportTilingMode::Off) {
        settings.progressive = false;
    }
    return settings;
}

} // namespace RenderTiling
