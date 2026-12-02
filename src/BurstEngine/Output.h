#pragma once
#include "Look.h"
#include "Raw/Bracketing/Processor.h"
#include <filesystem>
#include <functional>
#include <string>

namespace Stack::BurstEngine::Output {
enum class Format { Dng, Tiff16, Jpeg, Png, AdaptiveJpeg, HdrPng, EditedDng };
struct Request {
    Format format = Format::Dng;
    // Desired filename in an existing directory. Existing files are never
    // replaced: publication chooses a numbered sibling atomically.
    std::filesystem::path destination;
    // Finished images use as-shot WB, shared Enhanced DCB/color development,
    // explicit exposure and sRGB encoding. DNG retains editable RAW samples;
    // exposureStops is a default-rendering metadata adjustment for DNG.
    float exposureStops = 0;
    unsigned jpegQuality = 95;
    std::uint64_t memoryBudgetBytes = 1024ull * 1024 * 1024;
    std::function<bool()> shouldCancel;
    std::function<void(double, const std::string&)> reportProgress;
    bool calibratedMosaic = false; // Project loader has applied the reference calibration.
};
struct Result {
    enum class Status { Completed, Canceled, Failed };
    Status status = Status::Failed;
    std::filesystem::path path;
    std::string message;
    unsigned width = 0, height = 0;
};
// Blocking worker-only operation. Standard Bayer results need their live,
// in-process prepared analysis so reference calibration is applied exactly
// once. A process-client lease or serialized mosaic alone is insufficient.
// No project, editor, active-tab or preview image dependency.
Result Write(const Raw::Bracketing::BracketingResult&, const Request&);
// Blocking, cancelable preparation. A zero maximum dimension requests native resolution.
LookScene PrepareLookScene(const Raw::Bracketing::BracketingResult&,unsigned maxDimension,
    const Request&,bool calibratedMosaic=false,const std::vector<float>* referenceGains=nullptr);
Result WriteLook(const LookScene&,const LookSettings&,const Request&);
// Samples are calibrated camera RGB, before white balance, in sensor orientation.
Result WriteLinearDng(const Raw::RawMetadata&, unsigned width, unsigned height,
    const std::vector<float>& cameraRgb, const std::string& description, const Request&);
const char* Extension(Format);
}
