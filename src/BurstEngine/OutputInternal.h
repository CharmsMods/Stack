#pragma once
#include "Output.h"
#include "Raw/ViewTransform.h"
#include <array>
#include <stdexcept>

namespace Stack::BurstEngine::Output::Internal {
inline void CheckCanceled(const Request& request) {
    if(request.shouldCancel&&request.shouldCancel())throw std::runtime_error("Output canceled.");
}
inline void Progress(const Request& request,double fraction,const char* stage) {
    CheckCanceled(request);
    if(request.reportProgress)request.reportProgress(fraction,stage);
}
struct Image {
    const Raw::RawMetadata& metadata;
    std::vector<float> mosaic;
    std::vector<float> cameraRgb;
    const std::vector<float>* reconstructed=nullptr;
    std::string description;
    std::array<float,9> cameraToWorking{};
    Raw::ViewTransform::PreparedTransform display{};
    const Raw::ReconstructionDepth* depth=nullptr;
    unsigned width=0,height=0;
    unsigned outputWidth=0,outputHeight=0;
    float exposure=1;
    const Raw::DepthMask* blackMask=nullptr;
    std::shared_ptr<const Raw::DepthMask::Bytes> blackPixels;
    const LookRenderer* lookRenderer=nullptr;
    std::array<float,3> Pixel(unsigned x,unsigned y) const;
};
float ReviewBlackGain(const Raw::DepthMask&,const Raw::DepthMask::Bytes&,float u,float v);
std::vector<float> PreviewHaloEvidence(const Raw::Bracketing::Preview&,const Request&);
void PrepareLookNeighborhoods(LookScene&,const Request&);
void WriteHdrFinished(const std::filesystem::path&,const LookScene&,const LookSettings&,const Request&);
void WriteDng(const std::filesystem::path&,const Image&,const Request&);
void WriteFinished(const std::filesystem::path&,const Image&,const Request&);
}
