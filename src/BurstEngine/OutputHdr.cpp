#include "OutputInternal.h"
#include "Hdr/ImageFile.h"
#include "Hdr/Color.h"
#include <fstream>
#include <ppl.h>

namespace Stack::BurstEngine::Output::Internal {
void WriteHdrFinished(const std::filesystem::path& path,const LookScene& scene,const LookSettings& look,const Request& request) {
    const bool adaptive=request.format==Format::AdaptiveJpeg;
    const std::size_t pixels=std::size_t(scene.width)*scene.height;
    // Both intents and the codec's working rasters must coexist while encoding.
    const auto bytesPerPixel=adaptive?42u:46u;
    if(request.memoryBudgetBytes && pixels>request.memoryBudgetBytes/bytesPerPixel)
        throw std::runtime_error("The available export memory budget is too small for this HDR image.");
    Hdr::Image image;
    image.width=int(scene.width);image.height=int(scene.height);
    image.rgba.resize(pixels*4);
    std::vector<unsigned char> base(adaptive?pixels*4:0);
    const LookRenderer hdr(scene,look,LookTarget::Hdr),sdr(scene,look,LookTarget::Sdr);
    for(unsigned first=0;first<scene.height;first+=32) {
        Progress(request,.8*first/scene.height,"Rendering HDR output");
        concurrency::parallel_for(first,std::min(scene.height,first+32),[&](unsigned y) {
            for(unsigned x=0;x<scene.width;++x) {
                const auto offset=(std::size_t(y)*scene.width+x)*4;
                const auto bright=hdr.Pixel(x,y).rgb;
                std::copy(bright.begin(),bright.end(),image.rgba.data()+offset);
                image.rgba[offset+3]=1;
                if(adaptive) {
                    const auto rgb=sdr.Pixel(x,y).rgb;
                    for(unsigned c=0;c<3;++c)
                        base[offset+c]=static_cast<unsigned char>(std::lround(255*Hdr::Srgb(std::clamp(rgb[c],0.f,1.f))));
                    base[offset+3]=255;
                }
            }
        });
    }
    Progress(request,.82,adaptive?"Encoding adaptive JPEG":"Encoding HDR PNG");
    const auto bytes=adaptive?Hdr::EncodeGainMapJpeg(image,base):Hdr::EncodePqPng(image);
    CheckCanceled(request);
    std::ofstream stream(path,std::ios::binary|std::ios::trunc);
    stream.exceptions(std::ios::failbit|std::ios::badbit);
    stream.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
    stream.close();
}
}
