#include "ModelCommands.h"
#include "AlignmentModelInstall.h"
#include "OnlineDenoise/OnlineDenoiseModels.h"
#include "Raw/Bracketing/LearnedAlignment/PackagePath.h"
#include "SingleImageBatch.h"
#include <iostream>
#include <thread>

namespace Stack::BurstEngine {
namespace {
using namespace OnlineDenoise;
constexpr char alignmentId[] = "sea-raft-m";
const OnlineModel* Denoiser(std::string_view name) {
    for (const auto& model : Models())
        if (name == model.id || name == model.sha256) return &model;
    return nullptr;
}
const char* Label(DownloadState state) {
    switch (state) {
    case DownloadState::Unchecked: return "unchecked";
    case DownloadState::Checking: return "checking";
    case DownloadState::Missing: return "missing";
    case DownloadState::Downloading: return "downloading";
    case DownloadState::Verifying: return "verifying";
    case DownloadState::Installed: return "installed";
    case DownloadState::Canceled: return "canceled";
    case DownloadState::Failed: return "failed";
    }
    return "unknown";
}
bool Active(DownloadState state) {
    return state == DownloadState::Downloading || state == DownloadState::Checking || state == DownloadState::Verifying;
}

bool ModelOperation(const OnlineModel* model, bool download, const std::function<bool()>& canceled) {
    const char* id = model ? model->id : alignmentId;
    auto wait = [&] {
        auto previous = DownloadState::Unchecked;
        auto last = std::chrono::steady_clock::now();
        for (;;) {
            const auto status = model ? GetOnlineModelStatus(*model) : AlignmentModelInstall::GetStatus();
            const auto now = std::chrono::steady_clock::now();
            if (previous != status.state || now - last > std::chrono::seconds(3)) {
                const auto path = model ? InstalledModelPath(*model).parent_path()
                                        : Raw::Bracketing::LearnedAlignment::UserModelDirectory();
                std::cout << Json({{"model",id},{"state",Label(status.state)},{"downloaded",status.downloaded},
                    {"total",status.total},{"detail",status.detail},{"directory",path.u8string()}}).dump() << std::endl;
                previous = status.state;
                last = now;
            }
            if (!Active(status.state)) return status.state;
            if (canceled()) {
                if (model) CancelOnlineModelDownload(*model); else AlignmentModelInstall::Cancel();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
        }
    };
    if (model) InspectOnlineModel(*model, true); else AlignmentModelInstall::Inspect(true);
    const auto state = wait();
    if (state == DownloadState::Installed) return true;
    if (!download || canceled()) return false;
    if (model) DownloadOnlineModel(*model); else AlignmentModelInstall::Download();
    return wait() == DownloadState::Installed;
}
}

int RunModelCommand(int argc, wchar_t** argv, const std::function<bool()>& canceled) {
    if (argc == 3 && std::wstring_view(argv[2]) == L"list") {
        for (const auto& model : OnlineDenoise::Models())
            std::cout << Json({{"id",model.id},{"name",model.name},{"task","single-RAW denoise"},
                {"provider", model.provider == OnlineDenoise::ModelProvider::DirectML ? "DirectML" : "CPU"},
                {"bytes",model.bytes}}).dump() << std::endl;
        std::cout << Json({{"id",alignmentId},{"name","SEA-RAFT-M"},{"task","burst alignment"},
            {"provider","CUDA"},{"bytes",AlignmentModelInstall::GetStatus().total}}).dump() << std::endl;
        return 0;
    }
    if (argc != 4 || (std::wstring_view(argv[2]) != L"download" && std::wstring_view(argv[2]) != L"check"))
        throw std::runtime_error("Usage: StackBurst --models list | check|download <model-id|all>");
    const bool download = std::wstring_view(argv[2]) == L"download";
    const auto name = std::filesystem::path(argv[3]).u8string();
    if (name != "all" && name != alignmentId && !Denoiser(name)) throw std::runtime_error("Unknown Burst model ID.");
    bool ok = true;
    for (const auto& model : OnlineDenoise::Models()) {
        if (name == "all" || model.id == name || model.sha256 == name) ok = ModelOperation(&model, download, canceled) && ok;
        if (canceled()) return 3;
    }
    if (name == "all" || name == alignmentId) ok = ModelOperation(nullptr, download, canceled) && ok;
    return canceled() ? 3 : ok ? 0 : 1;
}

int RunDenoiseCommand(const Json& manifest, const std::vector<std::filesystem::path>& sources,
                      const BatchOptions& options, const std::function<bool()>& canceled) {
    const auto* model = Denoiser(manifest.at("model").get<std::string>());
    if (!model) throw std::runtime_error("Choose an installed single-image denoise model from --models list.");
    const auto recipe = SingleImageModelRecipe(model->sha256);
    BatchExecutionResources resources;
    resources.folders = std::make_shared<BatchOutputFolders>();
    if (manifest.contains("outputFolder")) resources.outputFolder = TextPath(manifest.at("outputFolder").get<std::string>());
    bool ok = true;
    for (const auto& path : sources) {
        if (canceled()) return 3;
        try {
            auto result = RunSingleImageBatch(InspectSingleImage(path,recipe),recipe,options,canceled,[](const BatchProgress& p) {
                std::cout << Json({{"type","progress"},{"fraction",p.fraction},{"detail",p.detail}}).dump() << std::endl;
            },resources);
            for (const auto& file : result.outputs)
                std::cout << Json({{"type","output"},{"path",PathText(file)},{"model",model->id}}).dump() << std::endl;
            for (const auto& failure : result.failures) std::cerr << Json({{"error",failure.message}}).dump() << std::endl;
            if (result.canceled) return 3;
            ok = ok && result.failures.empty() && !result.outputs.empty();
        } catch (const std::exception& e) {
            std::cerr << Json({{"source",PathText(path)},{"error",e.what()}}).dump() << std::endl;
            ok = false;
        }
    }
    return canceled() ? 3 : ok ? 0 : 1;
}

void CancelModelInstalls() {
    AlignmentModelInstall::Cancel();
    for (const auto& model : OnlineDenoise::Models()) OnlineDenoise::CancelOnlineModelDownload(model);
}
}
