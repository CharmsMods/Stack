#pragma once

#include "LocalMotionPatch.h"

namespace Raw::Mfd::Detail {

struct Candidate {
    RawCoordinate residualRaw;
    PatchStatistics statistics;
};

bool BetterCandidate(
    const Candidate& candidate,
    const Candidate& incumbent,
    RawCoordinate predictionRaw,
    double tolerance);

bool VerifyFinestCandidateAmbiguity(
    const LocalMotionDirectionRequest& request,
    RawCoordinate centerRaw,
    const std::vector<Candidate>& candidates,
    const std::vector<std::uint8_t>* originalEligibility,
    const Candidate& best,
    const Candidate& second,
    const PatchReferenceGeometry* geometry,
    double& uniqueness);

bool VerifyAcceleratedCandidates(
    const LocalMotionDirectionRequest& request,
    RawCoordinate centerRaw,
    std::uint32_t level,
    RawCoordinate predictionRaw,
    std::vector<Candidate>& candidates,
    Candidate& best,
    Candidate& second,
    double& commonUniqueness,
    std::uint64_t& prunedRivals);

} // namespace Raw::Mfd::Detail
