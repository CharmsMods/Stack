#pragma once
#include <filesystem>
#include <string>
#include <vector>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace Stack::BurstEngine {
std::string RevealExport(const std::filesystem::path& path);
std::string OpenExportsWith(HWND window, const std::vector<std::filesystem::path>& paths);
enum class BurstFileDialog { OpenProject, LoadPreset, SavePreset, ExportFolder };
std::filesystem::path PickBurstFile(HWND window,BurstFileDialog);
}
