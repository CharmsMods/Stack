#include "LocalMotionVerification.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace Raw::Mfd::Detail {
namespace {

double SquaredNorm(RawCoordinate v) { return v.x * v.x + v.y * v.y; }
RawCoordinate Subtract(RawCoordinate a, RawCoordinate b) { return {a.x - b.x, a.y - b.y}; }
bool Finite(double value) { return std::isfinite(value); }

} // namespace

bool BetterCandidate(
    const Candidate& candidate,
    const Candidate& incumbent,
    RawCoordinate predictionRaw,
    double tolerance) {
    if (candidate.statistics.robustCost <
        incumbent.statistics.robustCost - tolerance) {
        return true;
    }
    if (candidate.statistics.robustCost >
        incumbent.statistics.robustCost + tolerance) {
        return false;
    }
    const double candidatePredictionDistance = SquaredNorm(
        Subtract(candidate.residualRaw, predictionRaw));
    const double incumbentPredictionDistance = SquaredNorm(
        Subtract(incumbent.residualRaw, predictionRaw));
    if (candidatePredictionDistance < incumbentPredictionDistance - tolerance) {
        return true;
    }
    if (candidatePredictionDistance > incumbentPredictionDistance + tolerance) {
        return false;
    }
    const double candidateMagnitude = SquaredNorm(candidate.residualRaw);
    const double incumbentMagnitude = SquaredNorm(incumbent.residualRaw);
    if (candidateMagnitude < incumbentMagnitude - tolerance) return true;
    if (candidateMagnitude > incumbentMagnitude + tolerance) return false;
    if (candidate.residualRaw.y < incumbent.residualRaw.y - tolerance) return true;
    if (candidate.residualRaw.y > incumbent.residualRaw.y + tolerance) return false;
    return candidate.residualRaw.x < incumbent.residualRaw.x - tolerance;
}

namespace {

bool SelectBestAndSecond(
    const std::vector<Candidate>& candidates,
    RawCoordinate predictionRaw,
    double tolerance,
    Candidate& best,
    Candidate& second) {
    std::size_t bestIndex = candidates.size();
    for (std::size_t index = 0u; index < candidates.size(); ++index) {
        if (!candidates[index].statistics.valid) continue;
        if (bestIndex == candidates.size() ||
            BetterCandidate(
                candidates[index], candidates[bestIndex], predictionRaw,
                tolerance)) {
            bestIndex = index;
        }
    }
    if (bestIndex == candidates.size()) return false;
    best = candidates[bestIndex];
    constexpr double minimumSecondDistanceRaw = 2.0;
    std::size_t secondIndex = candidates.size();
    for (std::size_t index = 0u; index < candidates.size(); ++index) {
        if (index == bestIndex || !candidates[index].statistics.valid ||
            std::sqrt(SquaredNorm(Subtract(
                candidates[index].residualRaw, best.residualRaw))) + 1.0e-12 <
                minimumSecondDistanceRaw) {
            continue;
        }
        if (secondIndex == candidates.size() ||
            BetterCandidate(
                candidates[index], candidates[secondIndex], predictionRaw,
                tolerance)) {
            secondIndex = index;
        }
    }
    second = {};
    second.statistics.robustCost = std::numeric_limits<double>::infinity();
    if (secondIndex != candidates.size()) second = candidates[secondIndex];
    return true;
}

} // namespace

bool VerifyFinestCandidateAmbiguity(
    const LocalMotionDirectionRequest& request,
    RawCoordinate centerRaw,
    const std::vector<Candidate>& candidates,
    const std::vector<std::uint8_t>* originalEligibility,
    const Candidate& best,
    const Candidate& second,
    const PatchReferenceGeometry* geometry,
    double& uniqueness) {
    uniqueness = 0.0;
    const auto& parameters = request.options.registration;
    if (!Finite(second.statistics.robustCost) || !Finite(best.statistics.robustCost)) return true;
    const double originalGap = std::max(0.0,
        (second.statistics.robustCost - best.statistics.robustCost) /
            (best.statistics.robustCost + parameters.localNumericalVarianceFloor));
    uniqueness = originalGap;
    // A rejected original gap cannot become stronger by changing the objective.
    // FlatSafe still has its separate, unchanged parent-evidence policy.
    if (uniqueness <= parameters.uniquenessTransitionMin) return true;
    if (request.shouldCancel && request.shouldCancel()) return false;

    Detail::FixedPatchSupport support;
    PatchStatistics seed;
    if (!EvaluatePatch(request, centerRaw, 0u, best.residualRaw,
            parameters.finestPatchPlanePixels, false, false, seed, geometry,
            Detail::PatchEvaluation::CaptureSupport, &support) || !seed.valid ||
        seed.validFraction < parameters.minimumTileValidFraction ||
        seed.validCount < parameters.minimumStructuredSamples) {
        uniqueness = 0.0;
        return true;
    }
    // Retain only the scalar cap. The candidate list and frozen denominators
    // remain private, bounded search workspace, never per-image node payloads.
    // GPU eligibility is captured before numerical-shortlist invalidation, so
    // lower-ranked hypotheses cannot disappear when the common domain changes.
    constexpr double minimumSecondDistanceRaw = 2.0;
    for (std::size_t index = 0u; index < candidates.size(); ++index) {
        const Candidate& candidate = candidates[index];
        const bool eligible = originalEligibility
            ? (*originalEligibility)[index] != 0u : candidate.statistics.valid;
        if (!eligible || std::sqrt(SquaredNorm(Subtract(candidate.residualRaw,
                best.residualRaw))) + 1.0e-12 < minimumSecondDistanceRaw) continue;
        if (request.shouldCancel && request.shouldCancel()) return false;
        Detail::PatchCostLimit limit;
        limit.maximumMeanCost = seed.robustCost + uniqueness *
            (seed.robustCost + parameters.localNumericalVarianceFloor);
        PatchStatistics rival;
        const bool evaluated = EvaluatePatch(request, centerRaw, 0u, candidate.residualRaw,
            parameters.finestPatchPlanePixels, false, false, rival, geometry,
            Detail::PatchEvaluation::FixedObjective, &support, &limit);
        if (request.shouldCancel && request.shouldCancel()) return false;
        // This is a nonnegative-cost lower bound, not a fully verified patch.
        // Even assigning every unseen/unavailable residual zero cannot make
        // this candidate reduce the current cap. No full score is published.
        if (limit.exceeded) continue;
        if (!evaluated || !rival.valid) {
            uniqueness = 0.0; // Incomplete evidence could still compete.
            return true;
        }
        const double gap = std::max(0.0, (rival.robustCost - seed.robustCost) /
            (seed.robustCost + parameters.localNumericalVarianceFloor));
        uniqueness = std::min(uniqueness, gap);
        if (uniqueness <= parameters.uniquenessTransitionMin) return true;
    }
    return true;
}

bool VerifyAcceleratedCandidates(
    const LocalMotionDirectionRequest& request,
    RawCoordinate centerRaw,
    std::uint32_t level,
    RawCoordinate predictionRaw,
    std::vector<Candidate>& candidates,
    Candidate& best,
    Candidate& second,
    double& commonUniqueness,
    std::uint64_t& prunedRivals) {
    commonUniqueness = 0.0;
    std::vector<std::uint8_t> originalEligibility;
    if (level == 0u) {
        originalEligibility.resize(candidates.size(), 0u);
        for (std::size_t index = 0u; index < candidates.size(); ++index) {
            const auto& score = candidates[index].statistics;
            originalEligibility[index] = score.valid && Finite(score.robustCost) &&
                score.nominalCount > 0u && score.validCount <= score.nominalCount &&
                static_cast<double>(score.validCount) / static_cast<double>(score.nominalCount) >=
                    request.options.registration.minimumTileValidFraction;
        }
    }
    std::vector<std::size_t> ranked;
    ranked.reserve(candidates.size());
    for (std::size_t index = 0u; index < candidates.size(); ++index) {
        if (candidates[index].statistics.valid &&
            Finite(candidates[index].statistics.robustCost)) {
            ranked.push_back(index);
        }
    }
    if (ranked.empty()) return false;
    std::stable_sort(
        ranked.begin(), ranked.end(),
        [&](std::size_t left, std::size_t right) {
            return BetterCandidate(
                candidates[left], candidates[right], predictionRaw,
                request.options.registration.candidateTieTolerance);
        });

    // FP32 GPU scores only form a shortlist.  Re-evaluate a minimum rank
    // window, every numerically close candidate, and enough spatially distinct
    // candidates in the normative FP64 implementation.  Ambiguous/flat cost
    // surfaces deliberately verify more work rather than trading safety for
    // speed.
    constexpr std::size_t minimumRankedVerification = 16u;
    constexpr std::size_t minimumSeparatedVerification = 12u;
    const double acceleratedBest =
        candidates[ranked.front()].statistics.robustCost;
    const double guard = std::max(
        5.0e-4, 5.0e-3 * std::abs(acceleratedBest));
    std::vector<std::uint8_t> verify(candidates.size(), 0u);
    std::size_t separated = 0u;
    const RawCoordinate acceleratedBestResidual =
        candidates[ranked.front()].residualRaw;
    for (std::size_t rank = 0u; rank < ranked.size(); ++rank) {
        const std::size_t index = ranked[rank];
        const bool isSeparated = std::sqrt(SquaredNorm(Subtract(
            candidates[index].residualRaw, acceleratedBestResidual))) +
                1.0e-12 >=
            2.0;
        const bool close =
            candidates[index].statistics.robustCost <= acceleratedBest + guard;
        if (rank < minimumRankedVerification || close ||
            (isSeparated && separated < minimumSeparatedVerification)) {
            verify[index] = 1u;
            if (isSeparated) ++separated;
        }
    }

    const std::uint32_t patch = level == 0u
        ? request.options.registration.finestPatchPlanePixels
        : request.options.registration.coarsePatchLevelPixels;
    PatchReferenceGeometry referenceGeometry;
    const auto* geometry = referenceGeometry.Prepare(request, centerRaw, level, patch)
        ? &referenceGeometry : nullptr;
    const auto& parameters = request.options.registration;
    if (geometry && double(geometry->validSampleCount) / double(geometry->samples.size()) <
            parameters.minimumTileValidFraction) return false;

    // Start with the GPU's best displacement and a spatially distinct rival.
    // Only complete native scores can set the ceiling for the remaining work.
    const auto score = [&](std::size_t index, PatchCostLimit* limit) {
        PatchStatistics authoritative;
        const bool complete = EvaluatePatch(request, centerRaw, level, candidates[index].residualRaw,
            patch, false, false, authoritative, geometry, PatchEvaluation::Native, nullptr, limit);
        authoritative.valid = complete && authoritative.valid &&
            authoritative.validFraction >= parameters.minimumTileValidFraction;
        if (level == 0u) originalEligibility[index] = authoritative.valid || (limit && limit->exceeded);
        candidates[index].statistics = std::move(authoritative);
    };
    const auto first = ranked.front();
    const auto separatedRank = std::find_if(ranked.begin() + 1, ranked.end(), [&](std::size_t index) {
        return std::sqrt(SquaredNorm(Subtract(candidates[index].residualRaw,
            candidates[first].residualRaw))) + 1.0e-12 >= 2.0;
    });
    score(first, nullptr);
    const auto rival = separatedRank == ranked.end() ? first : *separatedRank;
    if (rival != first) score(rival, nullptr);
    const bool bounded = rival != first && candidates[first].statistics.valid && candidates[rival].statistics.valid;
    const double ceiling = std::max(candidates[first].statistics.robustCost, candidates[rival].statistics.robustCost);
    PatchCostLimit limit;
    // Leave a strict gap on both sides of BetterCandidate's rounded tie comparisons.
    limit.maximumMeanCost = std::nextafter(ceiling + 2.0 * parameters.candidateTieTolerance,
        std::numeric_limits<double>::infinity());
    limit.requireNativeCoverage = level == 0u;
    std::vector<std::size_t> partial;
    bool nearBoundary = false;
    for (std::size_t index = 0u; index < candidates.size(); ++index) {
        if (verify[index] == 0u) {
            candidates[index].statistics.valid = false;
        } else if (index != first && index != rival) {
            score(index, bounded ? &limit : nullptr);
            const auto& measured = candidates[index].statistics;
            if (bounded && limit.exceeded) partial.push_back(index);
            if (measured.valid && measured.robustCost > ceiling && measured.robustCost <= limit.maximumMeanCost)
                nearBoundary = true;
        }
    }
    if (!SelectBestAndSecond(candidates, predictionRaw, parameters.candidateTieTolerance, best, second)) return false;
    // With a clear gap, every member at or below the ceiling strictly defeats
    // every pruned rival, regardless of traversal order. The exact in-band tie
    // order and spatially separated runner-up still come from the original scan.
    // A new winner between the two seeds can disqualify both as its runner-up.
    if (!partial.empty() && (nearBoundary || !(second.statistics.robustCost <= ceiling))) {
        for (const auto index : partial) score(index, nullptr);
        if (!SelectBestAndSecond(candidates, predictionRaw, parameters.candidateTieTolerance, best, second)) return false;
    } else {
        prunedRivals += partial.size();
    }
    return level != 0u || VerifyFinestCandidateAmbiguity(request, centerRaw,
        candidates, &originalEligibility, best, second, geometry, commonUniqueness);
}

} // namespace Raw::Mfd::Detail
