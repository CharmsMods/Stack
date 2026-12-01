#pragma once

#include "Output.h"
#include "Raw/RawDevelopmentRecipe.h"

namespace Stack::BurstEngine {

std::uint64_t EstimateSingleRawDenoiseBytes(unsigned width, unsigned height,
    const RawRecipe::RawRgbDenoiseRecipe& recipe);

// Worker-only. Reads one camera original and atomically publishes a floating
// point linear DNG. The recipe selects a locally installed, pinned model.
Output::Result DenoiseSingleRaw(const std::filesystem::path& source,
    const RawRecipe::RawRgbDenoiseRecipe& recipe, const Output::Request& output);

}
