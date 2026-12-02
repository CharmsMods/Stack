#pragma once
#include "Look.h"
#include <filesystem>

namespace Stack::BurstEngine {
void SaveLookPreset(const std::filesystem::path&, const LookSettings&, bool sceneAdaptive);
LookSettings LoadLookPreset(const std::filesystem::path&, const LookSettings& sceneDefaults);
}
