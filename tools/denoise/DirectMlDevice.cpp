#include "DirectMlDevice.h"
#include <dml_provider_factory.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace Stack::DenoiseHost {
namespace {
using Microsoft::WRL::ComPtr;
struct Adapter {
    UINT index;
    DXGI_ADAPTER_DESC1 desc;
};
bool SameDevice(LUID a,LUID b) { return a.LowPart==b.LowPart && a.HighPart==b.HighPart; }

std::vector<Adapter> HardwareAdapters() {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf()))))
        throw std::runtime_error("Windows could not enumerate graphics adapters.");
    std::vector<Adapter> adapters;
    for (UINT index=0;;++index) {
        ComPtr<IDXGIAdapter1> device;
        const HRESULT status=factory->EnumAdapters1(index,device.GetAddressOf());
        if (status==DXGI_ERROR_NOT_FOUND) break;
        if (FAILED(status)) throw std::runtime_error("Windows could not read the graphics adapter list.");
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(device->GetDesc1(&desc)) && !(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE))
            adapters.push_back({index,desc});
    }
    // DXGI's high-performance order can differ from the index order used by
    // the ORT factory. Preserve the original index when reordering the list.
    std::stable_sort(adapters.begin(),adapters.end(),[](const Adapter& a,const Adapter& b) {
        return a.desc.DedicatedVideoMemory>b.desc.DedicatedVideoMemory;
    });
    ComPtr<IDXGIFactory6> modern;
    ComPtr<IDXGIAdapter1> preferred;
    if (SUCCEEDED(factory.As(&modern)) && SUCCEEDED(modern->EnumAdapterByGpuPreference(
            0,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,IID_PPV_ARGS(preferred.GetAddressOf())))) {
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(preferred->GetDesc1(&desc))) {
            const auto found=std::find_if(adapters.begin(),adapters.end(),[&](const Adapter& a) {
                return SameDevice(a.desc.AdapterLuid,desc.AdapterLuid);
            });
            if (found!=adapters.end()) std::rotate(adapters.begin(),found,found+1);
        }
    }
    return adapters;
}
}

DirectMlDevice OpenDirectMlDevice() {
    const OrtDmlApi* api=nullptr;
    Ort::ThrowOnError(Ort::GetApi().GetExecutionProviderApi("DML",ORT_API_VERSION,
        reinterpret_cast<const void**>(&api)));
    std::string reason;
    for (const auto& adapter:HardwareAdapters()) {
        try {
            DirectMlDevice result;
            result.options.SetExecutionMode(ORT_SEQUENTIAL);
            result.options.DisableMemPattern();
            result.options.SetGraphOptimizationLevel(ORT_ENABLE_ALL);
            result.options.AddConfigEntry("session.disable_cpu_ep_fallback","1");
            Ort::ThrowOnError(api->SessionOptionsAppendExecutionProvider_DML(result.options,adapter.index));
            // ORT's provider factory returns its borrowed device pointer.
            // The session options continue to own that reference.
            IDMLDevice* device=nullptr;
            Ort::ThrowOnError(api->GetDMLDevice(result.options,&device));
            ComPtr<ID3D12Device> parent;
            if (!device || FAILED(device->GetParentDevice(IID_PPV_ARGS(parent.GetAddressOf()))) ||
                !SameDevice(parent->GetAdapterLuid(),adapter.desc.AdapterLuid))
                throw std::runtime_error("DirectML did not select the requested hardware adapter.");
            result.adapter=std::filesystem::path(adapter.desc.Description).u8string();
            result.device=device; // Own one additional reference for device-removal diagnostics.
            return result;
        } catch (const std::exception& error) {
            if (reason.empty()) reason=error.what();
        }
    }
    throw std::runtime_error("No supported hardware DirectML GPU is available."+
        (reason.empty()?std::string{}:" "+reason));
}

bool OutOfGpuMemory(const char* diagnostic,IDMLDevice* device) {
    constexpr HRESULT videoMemory=static_cast<HRESULT>(0x8876017c); // D3DERR_OUTOFVIDEOMEMORY
    if (device) {
        const auto reason=device->GetDeviceRemovedReason();
        if (reason==E_OUTOFMEMORY || reason==HRESULT_FROM_WIN32(ERROR_COMMITMENT_LIMIT) || reason==videoMemory)
            return true;
    }
    // ORT wraps D3D HRESULTs in its diagnostic (OrtErrorCode has no OOM value).
    const std::string_view text(diagnostic);
    for (const std::string_view marker:{"8007000e","800705af","8876017c","e_outofmemory",
             "out of memory","failed to allocate memory for requested buffer"}) {
        if (std::search(text.begin(),text.end(),marker.begin(),marker.end(),[](unsigned char a,unsigned char b) {
                return std::tolower(a)==b;
            })!=text.end()) return true;
    }
    return false;
}
}
