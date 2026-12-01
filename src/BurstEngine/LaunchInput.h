#pragma once
#include <filesystem>
#include <vector>
namespace Stack::BurstEngine {
std::vector<std::filesystem::path> ReadSelectionManifest(const std::filesystem::path&);
}
