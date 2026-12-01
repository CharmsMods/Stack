#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <wrl/client.h>

struct ImDrawData;

namespace Stack::BurstEngine {

// Owns the standalone window's swap chain. Burst compute uses its own context.
class WindowRenderer {
public:
    void Initialize(HWND window);
    void Resize(unsigned width, unsigned height);
    void Present(ImDrawData* drawData, const float* clearColor);

    ID3D11Device* Device() const { return device_.Get(); }
    ID3D11DeviceContext* Context() const { return context_.Get(); }

private:
    void CreateTarget();

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGISwapChain> swapChain_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target_;
};

} // namespace Stack::BurstEngine
