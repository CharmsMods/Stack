#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

struct ImDrawData;
struct ImDrawList;

namespace Stack::BurstEngine {

// Owns the standalone window's swap chain. Burst compute uses its own context.
class WindowRenderer {
public:
    void Initialize(HWND window);
    void Resize(unsigned width, unsigned height);
    void Present(ImDrawData* drawData, const float* clearColor);
    void DisplayChanged(bool force = false);
    void BeginFrame();
    void BeginHdrImage(ImDrawList*);
    void EndHdrImage(ImDrawList*);
    // Flip-model presentation statistics for on-demand frame timing checks.
    HRESULT PresentationStatistics(DXGI_FRAME_STATISTICS& stats) const {
        return swapChain_ ? swapChain_->GetFrameStatistics(&stats) : E_UNEXPECTED;
    }
    bool Occluded() const { return occluded_; }
    bool HasHdr() const { return hdr_; }
    SIZE MonitorWorkSize() const { return monitorWorkSize_; }

    ID3D11Device* Device() const { return device_.Get(); }
    ID3D11DeviceContext* Context() const { return context_.Get(); }

private:
    void CreateTarget();
    bool PrepareHdrShaders();
    HWND window_{};
    HMONITOR monitor_{};
    SIZE monitorWorkSize_{};
    bool flip_ = false, hdr_ = false, occluded_ = false;
    float uiWhite_ = 1;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> uiShader_, photoShader_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> displayParams_;

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGISwapChain> swapChain_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target_;
};

} // namespace Stack::BurstEngine
