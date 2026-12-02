#pragma once

#include "Batch.h"
#include "Raw/RawDevelopmentRecipe.h"
#include <string_view>

namespace Stack::BurstEngine {

struct SingleImageInspection {
    std::filesystem::path source;
    unsigned width = 0, height = 0;
    std::uint64_t requiredBytes = 0;
    bool usesDirectMl = false;
};

RawRecipe::RawRgbDenoiseRecipe SingleImageModelRecipe(std::string_view modelSha256);
// Worker-only header read. Width and height are the upright display dimensions.
SingleImageInspection InspectSingleImage(const std::filesystem::path& source,
    const RawRecipe::RawRgbDenoiseRecipe& recipe);
BatchResult RunSingleImageBatch(const SingleImageInspection&, const RawRecipe::RawRgbDenoiseRecipe&,
    const BatchOptions&, const std::function<bool()>& shouldCancel,
    const std::function<void(const BatchProgress&)>& reportProgress,
    const BatchExecutionResources& resources = {});

} // namespace Stack::BurstEngine
