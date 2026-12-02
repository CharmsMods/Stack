#include "WindowRenderer.h"

#include "imgui_impl_dx11.h"
#include "Hdr/Color.h"

#include <algorithm>
#include <stdexcept>

namespace Stack::BurstEngine {

void WindowRenderer::Initialize(HWND window)
{
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 2;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = window;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;

    constexpr D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    const auto create = [&](D3D_DRIVER_TYPE driver) {
        return D3D11CreateDeviceAndSwapChain(nullptr, driver, nullptr, 0, levels, ARRAYSIZE(levels),
            D3D11_SDK_VERSION, &desc, swapChain_.ReleaseAndGetAddressOf(), device_.ReleaseAndGetAddressOf(),
            nullptr, context_.ReleaseAndGetAddressOf());
    };
    flip_ = SUCCEEDED(create(D3D_DRIVER_TYPE_HARDWARE)) || SUCCEEDED(create(D3D_DRIVER_TYPE_WARP));
    if (!flip_) {
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        if (FAILED(create(D3D_DRIVER_TYPE_HARDWARE)) && FAILED(create(D3D_DRIVER_TYPE_WARP)))
            throw std::runtime_error("Could not start the Direct3D renderer for Stack Burst.");
    }

    Microsoft::WRL::ComPtr<IDXGIFactory> factory;
    if (SUCCEEDED(swapChain_->GetParent(IID_PPV_ARGS(&factory))))
        factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
    CreateTarget();
    window_ = window;
    DisplayChanged(true);
}

void WindowRenderer::CreateTarget()
{
    Microsoft::WRL::ComPtr<ID3D11Texture2D> buffer;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&buffer))) ||
        FAILED(device_->CreateRenderTargetView(buffer.Get(), nullptr, target_.ReleaseAndGetAddressOf())))
        throw std::runtime_error("Could not create the drawing surface for Stack Burst.");
}

void WindowRenderer::Resize(unsigned width, unsigned height)
{
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    target_.Reset();
    if (FAILED(swapChain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0)))
        throw std::runtime_error("Could not resize the Stack Burst drawing surface.");
    CreateTarget();
}

void WindowRenderer::Present(ImDrawData* drawData, const float* clearColor)
{
    context_->OMSetRenderTargets(1, target_.GetAddressOf(), nullptr);
    if (hdr_) {
        const float linear[]{Hdr::Linear(clearColor[0])*uiWhite_, Hdr::Linear(clearColor[1])*uiWhite_,
                             Hdr::Linear(clearColor[2])*uiWhite_, clearColor[3]};
        context_->ClearRenderTargetView(target_.Get(), linear);
    } else context_->ClearRenderTargetView(target_.Get(), clearColor);
    ImGui_ImplDX11_RenderDrawData(drawData);
    const auto result = swapChain_->Present(1, 0);
    occluded_ = result == DXGI_STATUS_OCCLUDED;
    if (FAILED(result))
        throw std::runtime_error("The Stack Burst renderer lost its drawing surface.");
}

} // namespace Stack::BurstEngine
