#include "SingleImageBatch.h"
#include "BatchInternal.h"
#include "SingleImageDenoise.h"
#include "OnlineDenoise/OnlineDenoiseModels.h"
#include "Raw/MultiFrameDenoise/MemoryPolicy.h"
#include "Raw/RawGalleryInputPolicy.h"
#include "Raw/RawLoader.h"
#include <algorithm>
#include <stdexcept>

namespace Stack::BurstEngine {

RawRecipe::RawRgbDenoiseRecipe SingleImageModelRecipe(std::string_view modelSha256) {
    const auto* model = OnlineDenoise::FindOnlineModel(modelSha256);
    if (!model) throw std::invalid_argument("The selected single-image denoising model is unknown.");
    RawRecipe::RawRgbDenoiseRecipe recipe;
    recipe.method = RawRecipe::RawRgbDenoiseMethod::DownloadedRgbV1;
    recipe.packageId = RawRecipe::kDownloadedDenoisePackageId;
    recipe.adapterVersion = RawRecipe::kDownloadedRgbAdapterVersion;
    recipe.packageVersion = model->version;
    recipe.modelSha256 = model->sha256;
    return recipe;
}

SingleImageInspection InspectSingleImage(const std::filesystem::path& source,
    const RawRecipe::RawRgbDenoiseRecipe& recipe) {
    if (!RawWorkspace::IsGalleryRawPath(source))
        throw std::invalid_argument("Select a supported camera RAW or DNG for single-image denoising.");
    const auto path = std::filesystem::absolute(source).lexically_normal();
    Raw::RawMetadata meta;
    if (!Raw::RawLoader::LoadMetadata(path.u8string(), meta))
        throw std::runtime_error(meta.error.empty() ? "Could not read the source RAW header." : meta.error);
    if (meta.visibleWidth <= 0 || meta.visibleHeight <= 0)
        throw std::runtime_error("The selected RAW has no usable image dimensions.");
    SingleImageInspection result;
    result.source = path;
    result.width = Raw::DisplayWidth(meta);
    result.height = Raw::DisplayHeight(meta);
    // The decoder can retain sensor margins even when the finished DNG is smaller.
    result.requiredBytes = EstimateSingleRawDenoiseBytes(std::max(meta.rawWidth, meta.visibleWidth),
        std::max(meta.rawHeight, meta.visibleHeight), recipe);
    if (const auto* model=OnlineDenoise::FindOnlineModel(recipe.modelSha256))
        result.usesDirectMl=model->provider==OnlineDenoise::ModelProvider::DirectML;
    return result;
}

BatchResult RunSingleImageBatch(const SingleImageInspection& input, const RawRecipe::RawRgbDenoiseRecipe& recipe,
    const BatchOptions& options, const std::function<bool()>& shouldCancel,
    const std::function<void(const BatchProgress&)>& reportProgress, const BatchExecutionResources& resources) {
    BatchResult batch;
    const auto name = input.source.filename().u8string();
    std::uint64_t budget = resources.memoryBudgetBytes;
    try {
        if (shouldCancel && shouldCancel()) { batch.canceled = true; return batch; }
        const auto memory = Raw::Mfd::QueryPhysicalMemorySnapshot();
        auto decision = Raw::Mfd::ResolveMfdProcessingMemoryBudget(double(budget) / Raw::Mfd::kMemoryPolicyGibibyte, memory);
        budget = decision.budgetBytes;
        if (memory.totalPhysicalBytes && !memory.availablePhysicalBytes) budget = 0;
        if (memory.commitLimitKnown) budget = std::min(budget, memory.availableCommitBytes);
        if (input.requiredBytes > budget || !decision.valid) {
            BatchFailure failure{name, "Insufficient processing memory to denoise this RAW (needs " +
                std::to_string(input.requiredBytes / (1024 * 1024)) + " MiB)."};
            failure.waitingForMemory = true;
            failure.preflightPressure = true;
            failure.requiredBudget = input.requiredBytes;
            failure.attemptedBudget = budget;
            batch.failures.push_back(std::move(failure));
            return batch;
        }
        auto directory = resources.outputFolder;
        BatchInternal::FolderLease lease;
        if (directory.empty()) {
            directory = input.source.parent_path();
            if (options.location == OutputLocation::NewFolder) {
                auto folders = resources.folders ? resources.folders : std::make_shared<BatchOutputFolders>();
                lease.parent = directory;
                directory = folders->Acquire(directory);
                lease.owner = std::move(folders);
            }
        }
        Output::Request request;
        request.destination = directory / (input.source.stem().wstring() + L"_denoised.dng");
        request.memoryBudgetBytes = budget;
        request.shouldCancel = shouldCancel;
        request.reportProgress = [&](double fraction, const std::string& detail) {
            if (reportProgress) reportProgress({1, 1, 0, std::clamp(fraction, 0., 1.), detail});
        };
        auto result = DenoiseSingleRaw(input.source, recipe, request);
        if (result.status == Output::Result::Status::Completed) {
            batch.completedSets = 1;
            batch.outputs.push_back(result.path);
            if (reportProgress) reportProgress({1, 1, 1, 1., "Saved " + result.path.filename().u8string(), result.path});
        } else if (result.status == Output::Result::Status::Canceled) {
            batch.canceled = true;
        } else {
            batch.failures.push_back(BatchInternal::Failure(name, std::move(result.message), budget));
        }
    } catch (const std::exception& ex) {
        batch.failures.push_back(BatchInternal::Failure(name, ex, budget));
    }
    return batch;
}

} // namespace Stack::BurstEngine
