#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Stack::OnlineDenoise {

enum class ModelProvider { Cpu, DirectML };

// NCHW float32 sRGB photo in [0,1], restored RGB at the same resolution.
struct OnlineModel {
    const char* name;
    const char* version;
    const char* sha256;   // Canonical graph. This catalog entry also pins every external weight.
    std::uint64_t bytes; // Total network transfer.
    const char* inputName;
    const char* outputName;
    int tileSize, tileMultiple, fixedExtent; // Zero fixedExtent means dynamic spatial axes.
    const char* attribution;
    const char* source;
    const char* license;
    const char* licenseUrl;
    const char* id;
    ModelProvider provider=ModelProvider::Cpu;
    // Named dynamic axes to specialize for GPU execution: batch, height, width.
    std::array<const char*,3> gpuShapeAxes{};
    // Positive only for RGB + noise-map graphs. Append a constant fourth
    // channel in normalized sRGB code units, as required by the checkpoint.
    float noiseSigma=0.f;
};

const std::vector<OnlineModel>& Models();
const OnlineModel* FindOnlineModel(std::string_view sha256);
std::filesystem::path InstalledModelPath(const OnlineModel& model);
std::vector<std::filesystem::path> InstalledArtifactPaths(const OnlineModel& model);
// Worker-only: verifies every byte of the pinned graph and its external tensors.
bool VerifyInstalledModel(const OnlineModel& model, std::string& error);

enum class DownloadState { Unchecked, Checking, Missing, Downloading, Verifying, Installed, Canceled, Failed };
struct OnlineModelDownloadStatus {
    DownloadState state = DownloadState::Unchecked;
    std::uint64_t downloaded = 0;
    std::uint64_t total = 0;
    std::string detail;
};

// Status is in-memory. Inspect performs one offline check; force repeats it.
OnlineModelDownloadStatus GetOnlineModelStatus(const OnlineModel& model);
void InspectOnlineModel(const OnlineModel& model, bool force = false);
bool DownloadOnlineModel(const OnlineModel& model);
void CancelOnlineModelDownload(const OnlineModel& model);
std::uint64_t InstallationRevision(std::string_view sha256);

} // namespace Stack::OnlineDenoise
