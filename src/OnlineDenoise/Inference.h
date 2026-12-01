#pragma once
#include "Restormer/RestormerClient.h"

namespace Stack::OnlineDenoise {
struct GpuAdapterStatus {
    bool available=false;
    std::string adapter,error;
};
// Worker-only. Queries the installed helper and a real DirectML device.
GpuAdapterStatus ProbeGpuAdapter(const std::function<bool()>& shouldCancel = {});
using TileProgress = std::function<void(unsigned completed, unsigned total)>;
Restormer::DenoiseResult Denoise(const RawRecipe::RawRgbDenoiseRecipe& settings,
    const std::vector<float>& inputSrgbProxy,int width,int height,Restormer::Quality quality,
    std::uint64_t generation,const std::function<bool()>& shouldCancel,const TileProgress& progress = {});
}
