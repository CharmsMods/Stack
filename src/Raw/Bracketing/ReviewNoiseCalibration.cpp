#include "ReviewNoiseCalibration.h"
#include "BurstNoise.h"
#include "PreparedTileSampler.h"
#include "Raw/RawTechnicalEvidence.h"

namespace Raw::Bracketing {
// Estimate each camera's variance separately. Agreement with another exposure on the
// block's low-frequency structure protects the fine-scale estimate from scene edges.
bool BootstrapShadowNoise(const ProcessingRequest& request, PreparedDataset& data, std::vector<std::string>& notes,
                          std::string& error) {
    for (auto& source : data.sources) {
        if (!source.enabled || !source.exposureCalibrated ||
            (&source != &data.sources[data.origin] && !source.alignmentDiagnostic.accepted) ||
            source.noise.quality == Mfd::NoiseModelQuality::EstimatedBurst)
            continue;
        const auto peer = std::find_if(data.sources.begin(), data.sources.end(), [&](const auto& p) {
            return &p != &source && p.enabled && p.exposureCalibrated &&
                   (p.alignmentDiagnostic.accepted || &p == &data.sources[data.origin]);
        });
        if (peer == data.sources.end())
            continue;
        std::array<std::vector<BurstNoiseBlock>, 4> blocks;
        Mfd::CfaLayout layout;
        Mfd::CfaLayout::TryCreate(source.frame.activeCfaPattern, layout);
        PreparedTileSampler sampler(data.OpenTileCache(), 4);
        const unsigned stride = std::max(32u, unsigned(std::sqrt(double(data.width) * data.height / 256)));
        for (unsigned y = 16; y + 16 < data.height; y += stride)
            for (unsigned x = 16; x + 16 < data.width; x += stride) {
                if (request.shouldCancel && request.shouldCancel()) {
                    error = "Canceled";
                    return false;
                }
                const auto a = source.alignment.Map({double(x), double(y)}),
                           b = peer->alignment.Map({double(x), double(y)});
                if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y))
                    continue;
                const int ax = 2 * int(std::round(a.x / 2)) - 16, ay = 2 * int(std::round(a.y / 2)) - 16;
                const int bx = 2 * int(std::round(b.x / 2)) - 16, by = 2 * int(std::round(b.y / 2)) - 16;
                if (std::min({ax, ay, bx, by}) < 0 || std::max(ax, bx) + 32 > int(data.width) ||
                    std::max(ay, by) + 32 > int(data.height))
                    continue;
                for (int c = 0; c < 4; ++c) {
                    std::vector<double> details;
                    double signal = 0, da = 0, db = 0, cross = 0, meanA = 0, meanB = 0;
                    for (int j = 0; j < 8; ++j)
                        for (int i = 0; i < 8; ++i) {
                            double ha = 0, hb = 0, sa = 0, sb = 0, nativeMean = 0;
                            bool valid = true;
                            for (int t = 0; t < 4; ++t) {
                                const int dx = i * 4 + (t % 2) * 2 + c % 2, dy = j * 4 + (t / 2) * 2 + c / 2;
                                Mfd::SameCfaTapInput va, vb;
                                if (!sampler.ReadSample(source.frame, ax + dx, ay + dy, va, &error) ||
                                    !sampler.ReadSample(peer->frame, bx + dx, by + dy, vb, &error))
                                    return false;
                                if (va.sampleFlags || vb.sampleFlags) {
                                    valid = false;
                                    break;
                                }
                                const double sign = t == 0 || t == 3 ? .5 : -.5;
                                ha += sign * va.normalizedSample;
                                hb += sign * vb.normalizedSample;
                                nativeMean += .25 * va.normalizedSample;
                                sa += .25 * va.normalizedSample * va.comparisonGain * source.scale;
                                sb += .25 * vb.normalizedSample * vb.comparisonGain * peer->scale;
                            }
                            if (valid) {
                                details.push_back(ha);
                                da += ha * ha;
                                db += hb * hb;
                                cross += ha * hb;
                                signal += nativeMean;
                                meanA += sa;
                                meanB += sb;
                            }
                        }
                    if (details.size() < 48 || cross * cross > .12 * da * db ||
                        std::abs(meanA - meanB) >
                            .2 * std::max(std::abs(meanA), std::abs(meanB)) + .001 * details.size())
                        continue;
                    BurstNoiseBlock block;
                    if (MeasureBurstNoiseBlock(details, signal / details.size(), block))
                        blocks[unsigned(layout.SiteAt(c % 2, c / 2))].push_back(block);
                }
            }
        auto fit = source.noise.sites;
        bool usable = true;
        std::array<BurstNoiseFitReport, 4> reports;
        for (unsigned c = 0; c < 4; ++c)
            usable &= FitBurstNoise(blocks[c], source.noise.sites[c], fit[c], &reports[c]);
        if (usable) {
            source.noise.sites = fit;
            source.noise.quality = Mfd::NoiseModelQuality::EstimatedBurst;
            auto& diagnostic = source.noise.diagnostics;
            diagnostic.quality = source.noise.quality;
            diagnostic.source = "paired image patch estimate";
            diagnostic.sourceRecordId = "registered-patch-haar-v1";
            diagnostic.correlatedNoiseUnmodeled = true;
            diagnostic.warnings = {
                "Fixed-pattern noise is unmeasured. Narrow signal ranges calibrate the prior shot/read ratio."};
            nlohmann::json identity = {{"frame", source.frame.cacheKey}, {"method", diagnostic.sourceRecordId}};
            for (unsigned c = 0; c < 4; ++c) {
                auto& site = diagnostic.sites[c];
                const auto& report = reports[c];
                site.valid = true;
                site.acceptedBlockCount = blocks[c].size();
                site.candidateBlockCount = blocks[c].size();
                site.signalMinimum = report.minimum;
                site.signalMaximum = report.maximum;
                site.signalCoverage = report.maximum - report.minimum;
                site.populatedSignalBins = report.bins;
                site.fitRootMeanSquareError = report.rootMeanSquareError;
                site.reason = report.limitedRange ? "Measured noise scale across a narrow signal range"
                                                  : "Measured shot and read noise across signal bins";
                identity["profiles"].push_back(
                    {fit[c].shotScale, fit[c].offsetVariance, fit[c].quantizationVariance});
            }
            const auto serialized = identity.dump();
            source.noise.identitySha256 = Stack::RawEvidence::ComputeSourceIdentity(
                                              std::vector<std::uint8_t>(serialized.begin(), serialized.end()))
                                              .sha256;
            notes.push_back(source.id + ": measured per-channel noise in corresponding image patches.");
        }
    }
    return true;
}
} // namespace Raw::Bracketing
