#pragma once

#include <onnxruntime_cxx_api.h>
#include <d3d12.h>
#include <DirectML.h>
#include <wrl/client.h>
#include <string>

namespace Stack::DenoiseHost {
struct DirectMlDevice {
    Ort::SessionOptions options;
    std::string adapter;
    Microsoft::WRL::ComPtr<IDMLDevice> device;
};

// Options own a DirectML provider on the verified hardware adapter.
DirectMlDevice OpenDirectMlDevice();
bool OutOfGpuMemory(const char* diagnostic,IDMLDevice* device=nullptr);
}
