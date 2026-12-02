#include "WindowRenderer.h"
#include "Hdr/DisplayInfo.h"
#include <d3dcompiler.h>
#include <imgui.h>
#include <algorithm>
#include <stdexcept>

namespace Stack::BurstEngine {
namespace {
constexpr char DisplayShader[] = R"(
cbuffer Display : register(b0) { float whiteScale; float headroom; float2 padding; };
struct Input { float4 pos:SV_POSITION; float4 color:COLOR0; float2 uv:TEXCOORD0; };
Texture2D image : register(t0); SamplerState sampler0 : register(s0);
float decode(float c) { return c<=0.04045 ? c/12.92 : pow((c+0.055)/1.055,2.4); }
float4 Ui(Input input):SV_Target {
    float4 c = image.Sample(sampler0,input.uv)*input.color;
    return float4(float3(decode(c.r),decode(c.g),decode(c.b))*whiteScale,c.a);
}
float4 Photo(Input input):SV_Target {
    float3 rgb = image.Sample(sampler0,input.uv).rgb;
    float y = dot(rgb,float3(0.2126,0.7152,0.0722));
    if(y>headroom) rgb *= headroom/y;
    return float4(rgb*whiteScale,1);
}
)";
}
bool WindowRenderer::PrepareHdrShaders() {
    using Microsoft::WRL::ComPtr;
    if (displayParams_) return true;
    auto compile=[&](const char* entry,ComPtr<ID3D11PixelShader>& shader){
        ComPtr<ID3DBlob> bytes;
        return SUCCEEDED(D3DCompile(DisplayShader,sizeof(DisplayShader)-1,nullptr,nullptr,nullptr,
            entry,"ps_4_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&bytes,nullptr)) &&
            SUCCEEDED(device_->CreatePixelShader(bytes->GetBufferPointer(),bytes->GetBufferSize(),nullptr,
                shader.ReleaseAndGetAddressOf()));
    };
    D3D11_BUFFER_DESC buffer{};
    buffer.ByteWidth=16;
    buffer.Usage=D3D11_USAGE_DEFAULT;
    buffer.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    return compile("Ui",uiShader_) && compile("Photo",photoShader_) &&
        SUCCEEDED(device_->CreateBuffer(&buffer,nullptr,&displayParams_));
}
void WindowRenderer::DisplayChanged(bool force) {
    if (!window_) return;
    auto current=MonitorFromWindow(window_,MONITOR_DEFAULTTONEAREST);
    if (!force && current==monitor_) return;
    monitor_=current;
    MONITORINFO info{sizeof(info)};
    if (GetMonitorInfoW(current,&info))
        monitorWorkSize_={info.rcWork.right-info.rcWork.left, info.rcWork.bottom-info.rcWork.top};
    if (!flip_) return;
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return;
    const auto display=Hdr::ReadDisplay(window_,factory.Get());
    Microsoft::WRL::ComPtr<IDXGISwapChain3> advanced;
    const bool wantHdr=display.hdr && SUCCEEDED(swapChain_.As(&advanced)) && PrepareHdrShaders();
    if (wantHdr!=hdr_) {
        context_->OMSetRenderTargets(0,nullptr,nullptr);
        target_.Reset();
        if (wantHdr && SUCCEEDED(swapChain_->ResizeBuffers(0,0,0,DXGI_FORMAT_R16G16B16A16_FLOAT,0))
            && SUCCEEDED(advanced->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709))) {
            hdr_=true;
        } else {
            if (FAILED(swapChain_->ResizeBuffers(0,0,0,DXGI_FORMAT_R8G8B8A8_UNORM,0)))
                throw std::runtime_error("Could not restore the SDR drawing surface.");
            if (!advanced) swapChain_.As(&advanced);
            if (advanced) advanced->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
            hdr_=false;
        }
        CreateTarget();
    }
    if (hdr_) {
        uiWhite_=display.white/80.f;
        const float values[]{uiWhite_,std::max(1.f,display.peak/display.white),0,0};
        context_->UpdateSubresource(displayParams_.Get(),0,nullptr,values,0,0);
    }
}
void WindowRenderer::BeginFrame() {
    if (hdr_) EndHdrImage(ImGui::GetBackgroundDrawList());
}
void WindowRenderer::BeginHdrImage(ImDrawList* list) {
    if (hdr_) list->AddCallback([](const ImDrawList*,const ImDrawCmd* cmd){
        const auto* self=static_cast<const WindowRenderer*>(cmd->UserCallbackData);
        self->context_->PSSetShader(self->photoShader_.Get(),nullptr,0);
        self->context_->PSSetConstantBuffers(0,1,self->displayParams_.GetAddressOf());
    },this);
}
void WindowRenderer::EndHdrImage(ImDrawList* list) {
    if (hdr_) list->AddCallback([](const ImDrawList*,const ImDrawCmd* cmd){
        const auto* self=static_cast<const WindowRenderer*>(cmd->UserCallbackData);
        self->context_->PSSetShader(self->uiShader_.Get(),nullptr,0);
        self->context_->PSSetConstantBuffers(0,1,self->displayParams_.GetAddressOf());
    },this);
}
}
