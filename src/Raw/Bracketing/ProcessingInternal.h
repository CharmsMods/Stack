#pragma once
#include "Processor.h"
#include "BurstSpatialGuide.h"
#include "CaptureMotion.h"
#include "GroupProcessingMetrics.h"
#include "HdrExposureSet.h"
#include "HdrEdgeEvidence.h"
#include "Raw/ReconstructionDepth.h"
#include "ProcessingTimer.h"
#include "SharedPreparedTiles.h"
#include "Raw/MultiFrameDenoise/Preparation.h"
#include "Raw/MultiFrameDenoise/NoiseModel.h"
#include "Raw/MultiFrameDenoise/GlobalRegistration.h"
#include "Raw/MultiFrameDenoise/LocalMotion.h"
#include "Raw/MultiFrameDenoise/Reliability.h"
#include <optional>

namespace Raw::Bracketing {
class TemporalGpu;
struct ReviewWeights;
struct PreparedSource {
    std::string id;
    std::vector<std::array<float,4>> reviewExclusions;
    bool Excluded(double x,double y)const {
        for(const auto& r:reviewExclusions){const double dx=(x-r[0])*r[2],dy=(y-r[1])*r[3];if(dx*dx+dy*dy<=1)return true;}
        return false;
    }
    std::size_t group=0;
    bool enabled=true;
    RawMetadata metadata;
    Mfd::PreparedRawFrame frame;
    Mfd::NoiseModel noise;
    double scale=1;
    double scaleVariance=0;
    bool exposureCalibrated=false;
    double detailPreference=1;
    std::shared_ptr<CapturePreview> original;
    mutable std::weak_ptr<const ProcessingThumbnail> presentationThumbnail;
    std::vector<std::uint8_t> calibrationChannelMask;
    unsigned proxyStride=2;
    Mfd::AffineModel alignment;
    // Output-to-source search candidate only; global fallback cannot use it.
    std::optional<Mfd::AffineModel> overviewSearchWarp;
    std::optional<Mfd::AffineModel> overviewPatchWarp;
    bool overviewExposureMeasured=false;
    std::uint64_t nativeOverviewBins=0;
    CaptureAlignment alignmentDiagnostic;
    std::shared_ptr<Mfd::LocalMotionGrid> localMotion;
    bool exposureGroupMotion=false;
    bool globalAlignmentAccepted=false;
    // Provenance of the current field, before synthetic nodes/composition.
    bool localMotionHasRegisteredGeometry=false;
    std::shared_ptr<const MotionRefinementField> refinedMotion;
    std::shared_ptr<Mfd::ReliabilityStore> reliability;
    // Reliability is measured after calibration against this motion revision.
    std::uint64_t motionRevision=0,reliabilityMotionRevision=0;
    double reliabilityScale=0,reliabilityScaleVariance=-1;
    std::shared_ptr<AlignmentInspection> alignmentInspection;
    std::shared_ptr<const DepthCorrespondenceSupport> depthSupport;
};
struct PreparedDataset {
    ~PreparedDataset() {
        if(removeCacheOnRelease&&!directory.empty()) {std::error_code error;std::filesystem::remove_all(directory,error);}
    }
    bool removeCacheOnRelease=false;
    std::filesystem::path directory;
    // The directory survives with the analysis. Only an active job reserves RAM.
    std::shared_ptr<SharedPreparedTiles> sharedTiles;
    std::shared_ptr<Mfd::NormalizedTileCache> OpenTileCache() const {
        if (sharedTiles) return sharedTiles;
        return std::make_shared<Mfd::DirectoryNormalizedTileCache>(directory);
    }
    std::vector<PreparedSource> sources;
    std::size_t origin=0;
    std::string motionIdentity;
    std::string depthIdentity;
    HdrExposureSet hdrExposures;
    HdrEdges::Plan hdrEdges;
    BurstSpatialGuide spatialGuide;
    std::shared_ptr<const BurstReview> review;
    std::shared_ptr<const ReviewWeights> reviewWeights;
    std::shared_ptr<const ReconstructionDepth> depth;
    unsigned width=0,height=0;
    std::map<std::string,double> stageSeconds;
    std::shared_ptr<TemporalGpu> combiningGpu;
    mutable GroupProcessingMetrics groupMetrics;
};
struct Observation {
    double value=0,variance=0,headroom=0,support=0;
    double fallback=0,exposure=0;
    bool finite=false,clipped=false,localRejected=false,fixedReference=false;
    // Fusion weights include registration/model uncertainty. Keep it separate
    // from sensor noise for temporal detail evidence and measurement sidecars.
    double measurementVariance=-1,uncertaintyVariance=0;
    // A group may contain accepted measurements while its selected fallback
    // capture is clipped. These are separate validity decisions.
    bool fallbackClipped=false;
    // For an unsupported clipped site only, value can hold a display estimate.
    // fallback remains the actual sensor lower bound.
    ClippedReference clippedReference=ClippedReference::None;
    std::uint8_t lookHaloFraction=0;
    // Fresh group measurement only. Positive when every enabled member has
    // a registered, clipped same-CFA center. Holds their strongest observed
    // scene-linear lower bound before highlight completion and tile storage.
    float confirmedClipFloor=0;
};
struct Pixel {
    double value=0,variance=0,support=0;
    bool valid=false,clipped=false,fallback=false,localRejected=false;
    MeasurementFallbackReason fallbackReason=MeasurementFallbackReason::None;
    std::array<double,64> actual {};
    double measurementVariance=0,uncertaintyVariance=0;
};
class PreparedTileSampler;
// Shared by production fusion and native measurement diagnostics. Diagnostics
// must inspect the same registered measurements rather than another resampler.
Observation SampleAlignedCapture(const PreparedSource&,Mfd::CfaLayout&,PreparedTileSampler&,
    double,double,double,const Mfd::RawSignalGradient&,std::string&,bool native=false);
bool Prepare(const ProcessingRequest&,PreparedDataset&,std::vector<std::string>&,std::string&);
// Decode/normalize sources without computing merger-specific motion. Shared
// by reconstruction and independent GPU geometry inspection.
bool PrepareSources(const ProcessingRequest&,PreparedDataset&,std::vector<std::string>&,std::string&);
bool Align(const ProcessingRequest&,PreparedDataset&,std::vector<std::string>&,std::string&);
class AlignmentPyramidReuse;
bool AlignLocal(const ProcessingRequest&,PreparedDataset&,AlignmentPyramidReuse&,std::vector<std::string>&,std::string&);
bool Calibrate(const ProcessingRequest&,PreparedDataset&,std::vector<std::string>&,std::string&,bool allowFallback=true,bool deferUnconnected=false);
bool RefineBurstNoise(const ProcessingRequest&,PreparedDataset&,std::vector<std::string>&,std::string&);
bool ReadGroups(const ProcessingRequest&,const PreparedDataset&,unsigned,unsigned,
    std::vector<std::vector<Observation>>&,Mfd::PreparedRawTile&,std::string&);
bool ReadTemporalGroups(const ProcessingRequest&,const PreparedDataset&,unsigned,unsigned,
    std::vector<std::vector<Observation>>&,Mfd::PreparedRawTile&,std::string&);
// Retain the completed tile for immediate consumers before its bounded storage
// is released. Multi-input values already match the canonical group-cache form.
bool PrepareGroupTile(const ProcessingRequest&,const PreparedDataset&,unsigned,unsigned,
    std::vector<std::vector<Observation>>&,std::string&);
Pixel Blend(const std::vector<Observation>&,const std::vector<double>&,const BracketingRecipe&,
    const std::array<double,64>* colorHeadroom=nullptr);
// A null weight pointer with count zero requests automatic precision weights.
// Callers with bounded scratch arrays can blend without allocating per pixel.
Pixel BlendWithWeights(const std::vector<Observation>&,const double*,std::size_t,
    const BracketingRecipe&,const std::array<double,64>* colorHeadroom=nullptr);
struct LuminanceTransform {
    std::array<unsigned,4> channels{};
    std::array<float,9> cameraToSrgb{};
    float redGain=1,blueGain=1;
};
LuminanceTransform BuildLuminanceTransform(const RawMetadata&);
double Luminance(const LuminanceTransform&,const std::array<double,4>&);
double Luminance(const RawMetadata&,const std::array<double,4>&);
} // namespace Raw::Bracketing
