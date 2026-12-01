#include "SingleImageDenoise.h"
#include "OnlineDenoise/Inference.h"
#include "OnlineDenoise/OnlineDenoiseModels.h"
#include "Raw/Demosaic/FloatDemosaic.h"
#include "Raw/LibRawDecoder.h"
#include "Raw/RawColorTransform.h"
#include "Raw/RawProcessingMath.h"
#include "Raw/RawRestormerAdapter.h"
#include <opencv2/core.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace Stack::BurstEngine {
namespace {
using Recipe = RawRecipe::RawRgbDenoiseRecipe;
using Cancel = std::function<bool()>;
void CheckCanceled(const Cancel& cancel) {
    if (cancel && cancel()) throw std::runtime_error("Single-photo denoise canceled.");
}

struct CameraImage {
    int width = 0, height = 0;
    std::vector<float> balancedRgb;
};

CameraImage Develop(Raw::RawImageData& raw, const Raw::RawDevelopSettings& settings,
    const std::array<float,3>& wb, const Cancel& cancel) {
    const auto& m = raw.metadata;
    const auto area = Raw::Processing::ResolveActiveArea(m);
    CameraImage image;
    if (m.pixelLayout == Raw::RawPixelLayout::LinearRgb) {
        image.width = m.visibleWidth;
        image.height = m.visibleHeight;
        const auto pixels = std::size_t(image.width) * image.height;
        const auto samples = pixels * m.linearChannels;
        const bool floating = !raw.linearFloatBuffer.empty();
        if (image.width < 1 || image.height < 1 || m.linearChannels != 3 ||
            (floating ? raw.linearFloatBuffer.size() : raw.linearUInt16Buffer.size()) != samples)
            throw std::runtime_error("Single-photo denoise requires three calibrated linear camera channels.");
        if (!m.dngGainMaps.empty())
            throw std::runtime_error("This linear camera file has spatial RGB gain maps that Burst cannot apply.");
        image.balancedRgb.resize(pixels*3);
        for (int y=0; y<image.height; ++y) {
            CheckCanceled(cancel);
            for (int x=0; x<image.width; ++x) for (int c=0; c<3; ++c) {
                const auto i=(std::size_t(y)*image.width+x)*3+c;
                float value;
                if (floating) value=raw.linearFloatBuffer[i];  // decoder supplies normalized camera RGB
                else {
                    const float black = Raw::Processing::BlackLevelAt(m,settings,area,x+m.leftMargin,y+m.topMargin,c);
                    const float white = Raw::Processing::WhiteLevelForColor(m,settings,c);
                    if (!(white>black)) throw std::runtime_error("The source has invalid camera black/white calibration.");
                    value=(Raw::Processing::LinearizeStoredSample(m,raw.linearUInt16Buffer[i])-black)/(white-black);
                }
                image.balancedRgb[i]=value*wb[c];
            }
        }
        return image;
    }
    image.width=area.right-area.left;
    image.height=area.bottom-area.top;
    const auto rawPixels=std::size_t(m.rawWidth)*m.rawHeight;
    const auto* floating=raw.normalizedMosaicBuffer.get();
    if (m.pixelLayout!=Raw::RawPixelLayout::MosaicBayer || m.cfaPattern==Raw::CfaPattern::Unknown ||
        image.width<2 || image.height<2 || (floating?floating->size():raw.rawBuffer.size())!=rawPixels)
        throw std::runtime_error("Single-photo denoise requires a supported Bayer or linear camera RAW.");
    std::vector<float> mosaic(std::size_t(image.width)*image.height);
    for (int y=0; y<image.height; ++y) {
        CheckCanceled(cancel);
        for (int x=0; x<image.width; ++x) {
            const int sx=area.left+x, sy=area.top+y;
            const auto i=std::size_t(sy)*m.rawWidth+sx;
            const int c=Raw::Processing::CfaColorAt(m,area,sx,sy);
            float value;
            if (floating) value=(*floating)[i];
            else {
                const float black=Raw::Processing::BlackLevelAt(m,settings,area,sx,sy,c);
                const float white=Raw::Processing::WhiteLevelForColor(m,settings,c);
                if (!(white>black)) throw std::runtime_error("The source has invalid camera black/white calibration.");
                value=(Raw::Processing::LinearizeStoredSample(m,raw.rawBuffer[i])-black)/(white-black);
            }
            for (const auto& map : m.dngGainMaps)
                value *= Raw::Processing::SampleDngGainMap(map,image.width,image.height,x,y);
            mosaic[std::size_t(y)*image.width+x]=value*wb[c];
        }
    }
    std::vector<std::uint16_t>().swap(raw.rawBuffer);
    raw.normalizedMosaicBuffer.reset();
    std::string error;
    if (!Raw::Demosaic::Reconstruct(mosaic,image.width,image.height,m.cfaPattern,
        Raw::DemosaicMethod::DcbEnhanced,image.balancedRgb,error,cancel,m.cameraToSrgb))
        throw std::runtime_error(error);
    return image;
}
}

std::uint64_t EstimateSingleRawDenoiseBytes(unsigned width,unsigned height,const Recipe& recipe) {
    const auto* model=OnlineDenoise::FindOnlineModel(recipe.modelSha256);
    // Working+camera source, two RGB proxies, corrected RGBA and the residual
    // median scratch peak at 84 bytes/pixel. Allow for allocator and decoder
    // overhead separately from the model's fixed-size tile activation arena.
    const std::uint64_t fixed=(model && model->fixedExtent ? 1536ull : 1024ull)*1024*1024;
    const auto pixels=std::uint64_t(width)*height;
    if (pixels>(UINT64_MAX-fixed)/88) return UINT64_MAX;
    return fixed+88*pixels;
}

Output::Result DenoiseSingleRaw(const std::filesystem::path& source,const Recipe& recipe,
    const Output::Request& output) {
    Output::Result result;
    const auto& cancel=output.shouldCancel;
    auto stage=[&](double progress,const std::string& message) {
        CheckCanceled(cancel);
        if (output.reportProgress) output.reportProgress(progress,message);
    };
    try {
        const auto* model=OnlineDenoise::FindOnlineModel(recipe.modelSha256);
        if (!model || recipe.method!=RawRecipe::RawRgbDenoiseMethod::DownloadedRgbV1 ||
            recipe.mapping!=RawRecipe::RawRgbDenoiseMapping::SceneLinearSafeV1 ||
            recipe.packageId!=RawRecipe::kDownloadedDenoisePackageId || recipe.packageVersion!=model->version ||
            recipe.adapterVersion!=RawRecipe::kDownloadedRgbAdapterVersion || !RawRecipe::IsRgbDenoiseActive(recipe))
            throw std::runtime_error("Choose an installed photographic denoise model with an active denoise strength.");
        if (output.format!=Output::Format::Dng || output.destination.empty())
            throw std::runtime_error("Choose a filename for the editable DNG.");
        stage(.01,"Reading camera RAW");
        Raw::RawImageData raw;
        if (!Raw::DecodeWithLibRaw(source.u8string(),raw,cancel)) throw std::runtime_error(raw.metadata.error);
        const auto& m=raw.metadata;
        if (!m.hasDngColorMatrix1 || (!m.isDng&&!m.hasCameraMatrix))
            throw std::runtime_error("The camera does not supply the color calibration required for editable DNG output.");
        const auto needed=EstimateSingleRawDenoiseBytes(m.visibleWidth,m.visibleHeight,recipe);
        if (needed>output.memoryBudgetBytes) {
            constexpr auto mib=1024ull*1024;
            throw std::runtime_error("Single-photo denoise needs an estimated "+std::to_string((needed+mib-1)/mib)+
                " MiB; the current memory budget is "+std::to_string(output.memoryBudgetBytes/mib)+" MiB.");
        }
        Raw::RawDevelopSettings settings;
        settings.workingSpace=Raw::RawWorkingSpace::LinearSrgbD65;
        if (m.isDng && !m.hasDngForwardMatrix1 && !m.hasDngForwardMatrix2 && m.hasCameraMatrix) {
            // DNG ColorMatrix maps XYZ into unbalanced camera samples. LibRaw
            // has normalized its rgb_cam for the balanced RGB we feed the model.
            const double determinant=cv::determinant(cv::Matx33f(m.cameraToSrgb.data()));
            if (std::isfinite(determinant) && std::abs(determinant)>1e-8)
                settings.cameraTransformSource=Raw::RawCameraTransformSource::LibRawRgbCam;
        }
        const auto wb=Raw::ResolveRawWhiteBalance(m,settings);
        const auto transform=Raw::BuildRawCameraToWorkingTransform(m,settings,true);
        const cv::Matx33f cameraToScene(transform.data());
        bool invertible=false;
        const auto sceneToCamera=cameraToScene.inv(cv::DECOMP_LU,&invertible);
        if (!invertible || !cv::checkRange(cv::Mat(sceneToCamera)) ||
            !std::all_of(wb.begin(),wb.end(),[](float v){return std::isfinite(v)&&v>0;}))
            throw std::runtime_error("The source has invalid camera color or white balance calibration.");
        stage(.08,"Developing calibrated camera RGB");
        auto image=Develop(raw,settings,wb,cancel);
        auto metadata=std::move(raw.metadata);
        raw={};
        // A floating DNG may reserve code headroom through WhiteLevel and
        // compensate with BaselineExposure. Keep its diffuse white in the same
        // photographic domain for the model, and undo this gain for storage.
        const float baseline=metadata.hasDngBaselineExposure?std::exp2(metadata.dngBaselineExposure):1.f;
        if (!std::isfinite(baseline) || baseline<=0.f) throw std::runtime_error("Invalid DNG baseline exposure.");
        const auto pixels=std::size_t(image.width)*image.height;
        std::vector<float> scene(4*pixels);
        for (std::size_t i=0; i<pixels; ++i) {
            if (!(i&65535)) CheckCanceled(cancel);
            const cv::Vec3f camera(image.balancedRgb.data()+3*i);
            const auto rgb=(cameraToScene*camera)*baseline;
            std::copy_n(rgb.val,3,scene.data()+4*i);
            scene[4*i+3]=1.f;
        }
        stage(.19,"Preparing the photographic model input");
        std::vector<float> proxy;
        const auto prepared=RawRestormer::BuildInputProxy(scene,image.width,image.height,settings.workingSpace,proxy,cancel);
        if (!prepared.ok) throw std::runtime_error(prepared.error);
        stage(.23,"Denoising with "+std::string(model->name));
        OnlineDenoise::TileProgress tiles;
        if (output.reportProgress) tiles=[&](unsigned done,unsigned total) {
            stage(.23+.54*done/total,std::string(model->name)+" ("+std::to_string(done)+" of "+
                std::to_string(total)+" tiles)");
        };
        auto inference=OnlineDenoise::Denoise(recipe,proxy,image.width,image.height,Restormer::Quality::Settled,0,cancel,tiles);
        if (!inference.ok) throw std::runtime_error(inference.error);
        const bool gpu=model->provider==OnlineDenoise::ModelProvider::DirectML;
        stage(.78,gpu ? "Applying denoised detail from "+inference.provider
                      : "Applying the denoised detail to the scene-linear image");
        std::vector<float> corrected;
        const auto adapted=RawRestormer::ApplyOutput(scene,proxy,inference.outputSrgbProxy,image.width,image.height,
            settings.workingSpace,recipe,corrected,cancel);
        if (!adapted.ok) throw std::runtime_error(adapted.error);
        std::vector<float>().swap(proxy);
        std::vector<float>().swap(inference.outputSrgbProxy);
        // Transform only the predicted change back to the camera primaries.
        // An untouched highlight keeps its exact original camera measurement.
        for (std::size_t i=0; i<pixels; ++i) {
            if (!(i&65535)) CheckCanceled(cancel);
            const auto delta=(sceneToCamera*(cv::Vec3f(corrected.data()+4*i)-cv::Vec3f(scene.data()+4*i)))/baseline;
            for (int c=0; c<3; ++c)
                image.balancedRgb[3*i+c]=(image.balancedRgb[3*i+c]+delta[c])/wb[c];
        }
        std::vector<float>().swap(scene);
        std::vector<float>().swap(corrected);
        stage(.9,"Writing editable linear DNG");
        auto write=output;
        write.reportProgress=[&](double f,const std::string& detail){stage(.9+.1*f,detail);};
        // TIFF ImageDescription is ASCII. Use the same stable ID as the catalog CLI.
        const std::string description="Stack Burst single-photo denoise. Model "+std::string(model->id)+
            ", version "+model->version+", SHA-256 "+model->sha256+"."+
            (gpu ? " Executed with "+inference.provider+"." : "")+" Scene-linear camera RGB.";
        return Output::WriteLinearDng(metadata,image.width,image.height,image.balancedRgb,description,write);
    } catch (const std::exception& e) {
        result.status=cancel&&cancel()?Output::Result::Status::Canceled:Output::Result::Status::Failed;
        result.message=e.what();
        return result;
    }
}
}
