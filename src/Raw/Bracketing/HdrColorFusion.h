#pragma once
#include "ProcessingInternal.h"

namespace Raw::Bracketing {
inline constexpr const char* kHdrColorFusionRevision = "color-supported-hdr-v8-exposure-ownership";
inline constexpr const char* kNativeHighlightRevision = "native-reference-highlight-v9-connected-shoulder";
bool PrepareHighlightFallback(const ProcessingRequest&,const PreparedDataset&,const Mfd::PreparedRawTile&,
    std::vector<std::vector<Observation>>&,std::string&);
using ColorObservations = std::array<std::vector<Observation>,4>;
void ApplyHdrExposureEvidence(const std::vector<Observation>* samples,unsigned sites,const HdrExposureSet&,
    const std::array<double,64>& headroom,const std::array<double,64>& precision,
    std::array<double,64>& weights);
bool RecoverClippedBayerFallback(const ColorObservations&,const BracketingRecipe&,std::array<Pixel,4>&);

// Estimate how much of the accepted fused light still carries the measured halo.
std::uint8_t RemainingLookHalo(const ColorObservations&, const std::array<Pixel,4>&, unsigned sites);

// Bayer cells use four sites; reconstructed RGB uses three. Source validity and
// scene values stay per channel, while exposure transitions share color support.
std::array<Pixel,4> BlendColor(const ColorObservations&,const std::vector<double>& requested,
    const BracketingRecipe&,unsigned sites=4,const HdrExposureSet* exposures=nullptr);
void GatherColorCell(const std::vector<std::vector<Observation>>& groups,
    std::size_t topLeft,std::size_t rowStride,ColorObservations&);
}
