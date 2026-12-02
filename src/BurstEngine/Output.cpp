#include "OutputInternal.h"
#include "LookEditedDng.h"
#include "Raw/Bracketing/OutputSource.h"
#include "Raw/Demosaic/FloatDemosaic.h"
#include "Raw/RawColorTransform.h"
#include "Raw/RawProcessingMath.h"
#include "NodeMath/Uuid.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>

namespace Stack::BurstEngine::Output {
namespace {
struct TemporaryFile {
    std::filesystem::path path;
    ~TemporaryFile(){if(!path.empty()){std::error_code ignored;std::filesystem::remove(path,ignored);}}
};
std::filesystem::path ReserveTemporary(const std::filesystem::path& parent) {
    for(unsigned i=0;i<8;++i) {
        const auto path=parent/(".stack-burst-"+NodeMath::GenerateCanonicalUuid()+".tmp");
        HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(file!=INVALID_HANDLE_VALUE){CloseHandle(file);return path;}
        if(GetLastError()!=ERROR_FILE_EXISTS&&GetLastError()!=ERROR_ALREADY_EXISTS)
            throw std::runtime_error("Cannot create output in the selected folder (Windows error "+std::to_string(GetLastError())+").");
    }
    throw std::runtime_error("Cannot reserve a unique output file.");
}
std::filesystem::path Publish(const std::filesystem::path& temporary,const std::filesystem::path& desired,const Request& request) {
    for(unsigned i=0;i<10000;++i) {
        Internal::CheckCanceled(request);
        auto candidate=desired;
        if(i)candidate=desired.parent_path()/(desired.stem().wstring()+L" ("+std::to_wstring(i+1)+L")"+desired.extension().wstring());
        // No REPLACE_EXISTING: the rename is the collision check and commit.
        if(MoveFileExW(temporary.c_str(),candidate.c_str(),MOVEFILE_WRITE_THROUGH))return candidate;
        const DWORD error=GetLastError();
        if(error!=ERROR_FILE_EXISTS&&error!=ERROR_ALREADY_EXISTS)
            throw std::runtime_error("Cannot publish output (Windows error "+std::to_string(error)+").");
    }
    throw std::runtime_error("Too many existing files have this output name.");
}
std::filesystem::path Destination(const Request& request) {
    if(!std::isfinite(request.exposureStops)||std::abs(request.exposureStops)>24)
        throw std::runtime_error("Output exposure must be between -24 and +24 stops.");
    if(request.destination.filename().empty()||request.destination.stem().empty())
        throw std::runtime_error("Choose an output filename.");
    auto desired=std::filesystem::absolute(request.destination);
    desired.replace_extension(Extension(request.format));
    if(!std::filesystem::is_directory(desired.parent_path()))throw std::runtime_error("The output folder does not exist.");
    return desired;
}
std::filesystem::path WriteImage(const Internal::Image& image,const std::filesystem::path& desired,const Request& request) {
    TemporaryFile temporary{ReserveTemporary(desired.parent_path())};
    if(request.format==Format::Dng)Internal::WriteDng(temporary.path,image,request);
    else Internal::WriteFinished(temporary.path,image,request);
    Internal::Progress(request,.99,"Finishing output");
    auto path=Publish(temporary.path,desired,request);
    temporary.path.clear();
    return path;
}
}
const char* Extension(Format format) {
    switch(format){case Format::Dng:case Format::EditedDng:return ".dng";case Format::Tiff16:return ".tif";case Format::Jpeg:case Format::AdaptiveJpeg:return ".jpg";case Format::Png:case Format::HdrPng:return ".png";}
    return "";
}
float Internal::ReviewBlackGain(const Raw::DepthMask& mask,const Raw::DepthMask::Bytes& pixels,float u,float v) {
    u=std::clamp(u*mask.width-.5f,0.f,float(mask.width-1));
    v=std::clamp(v*mask.height-.5f,0.f,float(mask.height-1));
    const int ix=int(u),iy=int(v);
    float opacity=0;
    for(int j=0;j<2;++j)for(int i=0;i<2;++i) {
        const float weight=(i?u-ix:1-(u-ix))*(j?v-iy:1-(v-iy));
        opacity+=weight*mask.At(pixels,std::min(ix+i,mask.width-1),std::min(iy+j,mask.height-1))/255.f;
    }
    return 1-opacity*(1-std::exp2(Raw::Bracketing::ReviewBlackExposure));
}
std::array<float,3> Internal::Image::Pixel(unsigned x,unsigned y) const {
    if(lookRenderer) {
        auto rgb=lookRenderer->Pixel(x,y).rgb;
        for(auto& c:rgb)c=Hdr::Srgb(c);
        return rgb;
    }
    // Map display coordinates back to sensor coordinates; rendered files are
    // physically upright and carry Orientation=1. DNG retains sensor order.
    unsigned sx=x,sy=y;
    switch(metadata.orientation) {
        case 2:sx=width-1-x;break;
        case 3:sx=width-1-x;sy=height-1-y;break;
        case 4:sy=height-1-y;break;
        case 5:sx=y;sy=x;break;
        case 6:sx=y;sy=height-1-x;break;
        case 7:sx=width-1-y;sy=height-1-x;break;
        case 8:sx=width-1-y;sy=x;break;
        default:break;
    }
    const auto* camera=(reconstructed?reconstructed->data():cameraRgb.data())+(static_cast<std::size_t>(sy)*width+sx)*3;
    float localGain=exposure;
    if(blackMask&&blackPixels)
        localGain*=ReviewBlackGain(*blackMask,*blackPixels,(sx+.5f)/width,(sy+.5f)/height);
    std::array<float,3> rgb{};
    for(unsigned c=0;c<3;++c) {
        float value=0;for(unsigned k=0;k<3;++k)value+=cameraToWorking[c*3+k]*camera[k];
        rgb[c]=value*localGain;
    }
    // Match Stack's default RAW finish: retain signed scene-linear color and
    // highlight headroom until the shared tone/gamut transform, then encode.
    // Editable DNG never takes this display-development path.
    return display.Rgb(rgb);
}
Result Write(const Raw::Bracketing::BracketingResult& result,const Request& request) {
    Result out;
    try {
        Internal::CheckCanceled(request);
        if(result.status!=Raw::Bracketing::BracketingResult::Status::Completed||!result.raw||result.panorama)
            throw std::runtime_error("File output requires a completed burst.");
        const auto desired=Destination(request);
        if(request.format==Format::AdaptiveJpeg||request.format==Format::HdrPng||request.format==Format::EditedDng) {
            const auto scene=PrepareLookScene(result,0,request,request.calibratedMosaic);
            return WriteLook(scene,SceneDefaultLook(LookKind::Natural,scene),request);
        }
        const auto& metadata=result.raw->metadata;
        const bool reconstructed=result.raw->reconstructedCameraRgb;
        if(metadata.rawWidth<2||metadata.rawHeight<2||(!reconstructed&&metadata.cfaPattern==Raw::CfaPattern::Unknown))
            throw std::runtime_error("Invalid burst output geometry.");
        const auto pixels=std::uint64_t(metadata.rawWidth)*metadata.rawHeight;
        // DNG needs one calibrated CFA copy. Finished output additionally needs
        // Enhanced DCB's peak 40 bytes/pixel of reconstruction workspace.
        // Keep the reference-tile and encoder allowance separate from that peak.
        const std::uint64_t bytesPerPixel=reconstructed?1:(request.format==Format::Dng?4:44);
        if(pixels>(request.memoryBudgetBytes>32ull*1024*1024?(request.memoryBudgetBytes-32ull*1024*1024)/bytesPerPixel:0))
            throw std::runtime_error("The available output memory budget is too small for this image.");
        Internal::Image image{metadata};image.depth=result.raw->reconstructionDepth.get();image.width=metadata.rawWidth;image.height=metadata.rawHeight;
        image.outputWidth=image.width;image.outputHeight=image.height;
        if(metadata.orientation>=5&&metadata.orientation<=8)std::swap(image.outputWidth,image.outputHeight);
        if(reconstructed) {
            if(result.raw->linearFloatBuffer.size()!=pixels*3)throw std::runtime_error("Incomplete reconstructed camera RGB.");
            image.reconstructed=&result.raw->linearFloatBuffer;
        } else if(request.calibratedMosaic) {
            if(!result.raw->normalizedMosaicBuffer||result.raw->normalizedMosaicBuffer->size()!=pixels)
                throw std::runtime_error("The calibrated Burst master is incomplete.");
            image.mosaic=*result.raw->normalizedMosaicBuffer;
        } else image.mosaic=Raw::Bracketing::BuildOutputMosaic(result,request.shouldCancel,[&](double progress){Internal::Progress(request,progress*.15,"Preparing output calibration");});
        if(request.format!=Format::Dng) {
            if(image.depth)for(const auto& mask:image.depth->masks)if(mask.id==Raw::Bracketing::ReviewBlackMaskId){image.blackMask=&mask;image.blackPixels=mask.Read();break;}
            if(!metadata.hasCameraMatrix&&!(metadata.isDng&&(metadata.hasDngColorMatrix1||metadata.hasDngColorMatrix2||metadata.hasDngForwardMatrix1||metadata.hasDngForwardMatrix2)))
                throw std::runtime_error("The source has no camera color calibration for finished output.");
            Raw::RawDevelopSettings settings;settings.whiteBalanceMode=Raw::WhiteBalanceMode::AsShot;
            settings.workingSpace=Raw::RawWorkingSpace::LinearRec2020D65;
            const auto wb=Raw::ResolveRawWhiteBalance(metadata,settings);
            image.cameraToWorking=Raw::BuildRawCameraToWorkingTransform(metadata,settings,true);
            for(float value:image.cameraToWorking)if(!std::isfinite(value))throw std::runtime_error("Camera color calibration is invalid.");
            std::string error;
            if(reconstructed) {
                for(unsigned i=0;i<image.cameraToWorking.size();++i)image.cameraToWorking[i]*=wb[i%3];
            }
            else {
                if(!Raw::Processing::ApplyWhiteBalanceToCfaMosaic(metadata,wb,image.mosaic,&error))throw std::runtime_error(error);
                Internal::Progress(request,.15,"Reconstructing finished color");
                if(!Raw::Demosaic::Reconstruct(image.mosaic,image.width,image.height,
                metadata.cfaPattern,Raw::DemosaicMethod::DcbEnhanced,image.cameraRgb,error,request.shouldCancel))
                    throw std::runtime_error(error);
                std::vector<float>().swap(image.mosaic);
            }
            image.exposure=std::exp2(request.exposureStops+(metadata.hasDngBaselineExposure?metadata.dngBaselineExposure:0));
        }
        out.path=WriteImage(image,desired,request);
        out.width=request.format==Format::Dng?image.width:image.outputWidth;
        out.height=request.format==Format::Dng?image.height:image.outputHeight;
        out.status=Result::Status::Completed;out.message="Output saved.";
    } catch(const std::exception& error) {
        out.status=request.shouldCancel&&request.shouldCancel()?Result::Status::Canceled:Result::Status::Failed;
        out.message=error.what();
    }
    return out;
}
Result WriteLook(const LookScene& scene,const LookSettings& settings,const Request& request) {
    Result out;
    try {
        Internal::CheckCanceled(request);
        if(request.format==Format::Dng)throw std::runtime_error("Standard DNG export needs the calibrated raw master.");
        const auto count=std::size_t(scene.width)*scene.height;
        if(!count||scene.rgb.size()!=count||scene.evidence.size()!=count||scene.nearLuma.size()!=count||scene.broadLuma.size()!=count)
            throw std::runtime_error("The prepared look scene is incomplete.");
        if(request.format==Format::EditedDng)return WriteEditedLookDng(scene,settings,request);
        const auto desired=Destination(request);
        TemporaryFile temp{ReserveTemporary(desired.parent_path())};
        if(request.format==Format::AdaptiveJpeg||request.format==Format::HdrPng)
            Internal::WriteHdrFinished(temp.path,scene,settings,request);
        else {
            const LookRenderer renderer(scene,settings,LookTarget::Sdr);
            Internal::Image image{scene.metadata};
            image.outputWidth=scene.width;image.outputHeight=scene.height;image.lookRenderer=&renderer;
            Internal::WriteFinished(temp.path,image,request);
        }
        Internal::Progress(request,.99,"Finishing output");
        out.path=Publish(temp.path,desired,request);
        temp.path.clear();
        out.width=scene.width;out.height=scene.height;out.status=Result::Status::Completed;out.message="Look exported.";
    } catch(const std::exception& error) {
        out.status=request.shouldCancel&&request.shouldCancel()?Result::Status::Canceled:Result::Status::Failed;
        out.message=error.what();
    }
    return out;
}
Result WriteLinearDng(const Raw::RawMetadata& metadata,unsigned width,unsigned height,
    const std::vector<float>& cameraRgb,const std::string& description,const Request& request) {
    Result out;
    try {
        Internal::CheckCanceled(request);
        if(request.format!=Format::Dng)throw std::runtime_error("Single-photo denoise requires editable DNG output.");
        Internal::Image image{metadata};
        image.width=width; image.height=height; image.reconstructed=&cameraRgb; image.description=description;
        out.path=WriteImage(image,Destination(request),request);
        out.width=width; out.height=height; out.status=Result::Status::Completed; out.message="Output saved.";
    } catch(const std::exception& error) {
        out.status=request.shouldCancel&&request.shouldCancel()?Result::Status::Canceled:Result::Status::Failed;
        out.message=error.what();
    }
    return out;
}
}
