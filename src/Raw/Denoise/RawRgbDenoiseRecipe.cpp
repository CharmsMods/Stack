#include "Raw/RawDevelopmentRecipe.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace Stack::RawRecipe {
namespace {
float ClampFinite(float value, float fallback, float minimum, float maximum) {
    return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
}
} // namespace

RawRgbDenoiseRecipe SanitizeRgbDenoiseRecipe(RawRgbDenoiseRecipe rgbDenoise) {
    const RawRgbDenoiseRecipe defaults;
    if (rgbDenoise.method != RawRgbDenoiseMethod::ClassicalMultiscaleV1 &&
        rgbDenoise.method != RawRgbDenoiseMethod::RestormerRealV1 &&
        rgbDenoise.method != RawRgbDenoiseMethod::RestormerGaussianBlindV1 &&
        rgbDenoise.method != RawRgbDenoiseMethod::DownloadedRgbV1) {
        rgbDenoise.method = defaults.method;
    }
    if (rgbDenoise.mapping != RawRgbDenoiseMapping::SceneLinearSafeV1 &&
        rgbDenoise.mapping != RawRgbDenoiseMapping::ProcessedRgbMatchV1) {
        rgbDenoise.mapping = defaults.mapping;
    }
    if (rgbDenoise.packageId.empty()) {
        rgbDenoise.packageId = rgbDenoise.method == RawRgbDenoiseMethod::DownloadedRgbV1
            ? kDownloadedDenoisePackageId : kRestormerDenoisePackageId;
    }
    if (rgbDenoise.adapterVersion.empty()) {
        rgbDenoise.adapterVersion = rgbDenoise.method == RawRgbDenoiseMethod::DownloadedRgbV1
            ? kDownloadedRgbAdapterVersion : kRestormerDenoiseAdapterVersion;
    }
    rgbDenoise.colorNoise =
        ClampFinite(rgbDenoise.colorNoise, defaults.colorNoise, 0.0f, 1.0f);
    rgbDenoise.luminanceNoise =
        ClampFinite(rgbDenoise.luminanceNoise, defaults.luminanceNoise, 0.0f, 1.0f);
    rgbDenoise.detailProtection =
        ClampFinite(rgbDenoise.detailProtection, defaults.detailProtection, 0.0f, 1.0f);
    rgbDenoise.edgeSensitivity =
        ClampFinite(rgbDenoise.edgeSensitivity, defaults.edgeSensitivity, 0.0f, 1.0f);
    rgbDenoise.maximumStructureSize = ClampFinite(
        rgbDenoise.maximumStructureSize,
        defaults.maximumStructureSize,
        8.0f,
        2048.0f);
    rgbDenoise.lumaMap = SanitizeRawDenoiseControlMap(
        std::move(rgbDenoise.lumaMap),
        0.0f);
    rgbDenoise.chromaMap = SanitizeRawDenoiseControlMap(
        std::move(rgbDenoise.chromaMap),
        0.0f);
    if (rgbDenoise.diagnosticMode < RawDenoiseDiagnosticMode::None ||
        rgbDenoise.diagnosticMode > RawDenoiseDiagnosticMode::EstimatedNoise) {
        rgbDenoise.diagnosticMode = RawDenoiseDiagnosticMode::None;
    }
    if (rgbDenoise.diagnosticLayer != RawDenoiseMapLayer::Luma &&
        rgbDenoise.diagnosticLayer != RawDenoiseMapLayer::Chroma) {
        rgbDenoise.diagnosticLayer = RawDenoiseMapLayer::Luma;
    }
    std::uint64_t highestPointId = 0;
    for (const RawDenoiseControlPoint& point : rgbDenoise.lumaMap.points) {
        highestPointId = std::max(highestPointId, point.id);
    }
    for (const RawDenoiseControlPoint& point : rgbDenoise.chromaMap.points) {
        highestPointId = std::max(highestPointId, point.id);
    }
    rgbDenoise.nextControlPointId = std::max(
        std::max<std::uint64_t>(1, rgbDenoise.nextControlPointId),
        highestPointId + 1);
    return rgbDenoise;
}

bool HasRgbDenoiseEffect(const RawRgbDenoiseRecipe& input) {
    const RawRgbDenoiseRecipe rgbDenoise =
        SanitizeRgbDenoiseRecipe(input);
    if (rgbDenoise.method == RawRgbDenoiseMethod::ClassicalMultiscaleV1) {
        return HasRawDenoiseControlMapEffect(rgbDenoise.lumaMap) ||
            HasRawDenoiseControlMapEffect(rgbDenoise.chromaMap);
    }
    return rgbDenoise.colorNoise > 0.000001f ||
        rgbDenoise.luminanceNoise > 0.000001f;
}

bool IsRgbDenoiseActive(const RawRgbDenoiseRecipe& input) {
    return input.enabled && HasRgbDenoiseEffect(input);
}

} // namespace Stack::RawRecipe
