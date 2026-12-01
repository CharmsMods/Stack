#include "ReviewEvidence.h"
#include "CaptureCorrespondence.h"
#include "PreparedTileSampler.h"
#include "NodeMath/ContractTypes.h"
#include "Raw/DepthMask.h"
#include <algorithm>
#include <cmath>

namespace Raw::Bracketing {
namespace {
constexpr int side = BurstReview::samples;
using Color = std::array<float, 3>;
float Light(const Color& c) { return (c[0] + 2 * c[1] + c[2]) * .25f; }
std::uint8_t Encode(float v, float gain) {
    return static_cast<std::uint8_t>(std::lround(255 * std::sqrt(std::clamp(v * gain, 0.f, 1.f))));
}
void Put(std::vector<std::uint8_t>& target, std::size_t p, const Color& c, float gain) {
    for (unsigned k = 0; k < 3; ++k)
        target[3 * p + k] = Encode(c[k], gain);
}
} // namespace
std::array<float, 4> ReviewWeights::At(float x, float y) const {
    std::array<float, 4> result{};
    if (cells.empty())
        return result;
    const float u = std::clamp(x * width - .5f, 0.f, float(width - 1)),
                v = std::clamp(y * height - .5f, 0.f, float(height - 1));
    const unsigned ix = unsigned(u), iy = unsigned(v);
    for (unsigned j = 0; j < 2; ++j)
        for (unsigned i = 0; i < 2; ++i) {
            const auto& c = cells[std::min(iy + j, height - 1) * width + std::min(ix + i, width - 1)];
            const float w = (i ? u - ix : 1 - (u - ix)) * (j ? v - iy : 1 - (v - iy));
            for (unsigned k = 0; k < result.size(); ++k)
                result[k] += w * c[k];
        }
    return result;
}
bool PrepareBurstReview(const ProcessingRequest& request, PreparedDataset& data, std::string& error) {
    if (data.sources.size() < 2)
        return true;
    auto report = std::make_shared<BurstReview>();
    const unsigned major =
        std::max(4u, std::min(24u, unsigned(std::sqrt(1500000. / (side * side * 3 * data.sources.size())))));
    const auto longest = std::max(data.width, data.height);
    report->width = std::max(1u, major * data.width / longest);
    report->height = std::max(1u, major * data.height / longest);
    const unsigned w = report->width, h = report->height, n = w * h, points = n * side * side;
    report->cells.resize(n);
    report->merged.resize(3 * points);
    report->overview.resize(n * 3 * BurstReview::overviewScale * BurstReview::overviewScale);
    std::vector<Color> sum(points), sumSquares(points);
    std::vector<float> weights(points);
    const auto& origin = data.sources[data.origin];
    std::vector<float> lights;
    for (std::size_t i = 0; i + 2 < origin.original->rgb.size(); i += 3)
        lights.push_back(origin.original->rgb[i + 1]);
    if (lights.empty())
        return true;
    const auto percentile = lights.begin() + lights.size() * 9 / 10;
    std::nth_element(lights.begin(), percentile, lights.end());
    report->gain = std::clamp(.48f / std::max(.001f, *percentile), .25f, 256.f);
    report->orientation = std::clamp(int(origin.metadata.orientation), 1, 8);
    const unsigned imageW = w * BurstReview::overviewScale, imageH = h * BurstReview::overviewScale;
    const auto& preview = *origin.original;
    for (unsigned y = 0; y < imageH; ++y)
        for (unsigned x = 0; x < imageW; ++x) {
            const auto p = 3 * ((std::size_t(y) * preview.height / imageH) * preview.width +
                                std::size_t(x) * preview.width / imageW);
            Put(report->overview, y * imageW + x, {preview.rgb[p], preview.rgb[p + 1], preview.rgb[p + 2]},
                report->gain);
        }
    for (auto& source : data.sources) {
        if (!source.enabled)
            continue;
        auto named = std::find_if(request.sources.begin(), request.sources.end(),
                                  [&](const auto& s) { return s.frameId == source.id; });
        ReviewFrame frame{source.id, named == request.sources.end() ? source.id : named->displayName, {}};
        frame.rgb.resize(points * 3);
        frame.valid.resize(n);
        Mfd::CfaLayout layout;
        Mfd::CfaLayout::TryCreate(source.frame.activeCfaPattern, layout);
        PreparedTileSampler sampler(data.OpenTileCache(), 4);
        for (unsigned cy = 0; cy < h; ++cy)
            for (unsigned cx = 0; cx < w; ++cx) {
                if (request.shouldCancel && request.shouldCancel()) {
                    error = "Canceled";
                    return false;
                }
                const unsigned cell = cy * w + cx;
                const double x = (cx + .5) * data.width / w, y = (cy + .5) * data.height / h;
                const auto mapped = &source == &origin ? EvaluateCaptureCorrespondence(source, {x, y}, true)
                                                       : EvaluateNativeCorrespondence(source, {x, y}, nullptr);
                if (!std::isfinite(mapped.sourceRaw.x) || !std::isfinite(mapped.sourceRaw.y))
                    continue;
                // Retain a crop even for an uncertain match; only verified observations vote on the signal.
                unsigned usable = 0;
                for (int j = 0; j < side; ++j)
                    for (int i = 0; i < side; ++i) {
                        const int sx = 2 * (int(std::floor(mapped.sourceRaw.x * .5)) + i - side / 2);
                        const int sy = 2 * (int(std::floor(mapped.sourceRaw.y * .5)) + j - side / 2);
                        if (sx < 0 || sy < 0 || sx + 1 >= int(data.width) || sy + 1 >= int(data.height))
                            continue;
                        Color color{};
                        bool valid = true;
                        for (int dy = 0; dy < 2; ++dy)
                            for (int dx = 0; dx < 2; ++dx) {
                                Mfd::SameCfaTapInput t;
                                if (!sampler.ReadSample(source.frame, sx + dx, sy + dy, t, &error)) {
                                    if (!error.empty())
                                        return false;
                                    valid = false;
                                    continue;
                                }
                                valid &= t.sampleFlags == 0;
                                const auto site = layout.SiteAt(sx + dx, sy + dy);
                                const unsigned c = site == Mfd::CfaSite::Red ? 0 : site == Mfd::CfaSite::Blue ? 2 : 1;
                                color[c] += float(t.normalizedSample * t.comparisonGain * source.scale) *
                                            (c == 1 ? .5f : 1.f);
                            }
                        const auto p = cell * side * side + j * side + i;
                        Put(frame.rgb, p, color, report->gain);
                        if (!valid || mapped.confidence <= 0)
                            continue;
                        for (unsigned k = 0; k < 3; ++k) {
                            sum[p][k] += color[k];
                            sumSquares[p][k] += color[k] * color[k];
                        }
                        ++weights[p];
                        ++usable;
                    }
                frame.valid[cell] = usable > side * side / 2;
            }
        report->frames.push_back(std::move(frame));
    }
    float best = -1;
    for (unsigned cell = 0; cell < n; ++cell) {
        float mean = 0, scatter = 0;
        unsigned valid = 0, repeated = 0;
        Color spatialSum{}, spatialSquares{}, meanNoise{};

        for (unsigned i = 0; i < side * side; ++i) {
            const auto p = cell * side * side + i;
            const float count = weights[p];
            if (count <= 0)
                continue;
            auto color = sum[p];
            for (unsigned k = 0; k < 3; ++k) {
                color[k] /= count;
            }
            Put(report->merged, p, color, report->gain);
            const float v = Light(color);
            mean += v;
            ++valid;
            if (count >= 2) {
                ++repeated;
                for (unsigned k = 0; k < 3; ++k) {
                    const float variance =
                        std::max(0.f, (sumSquares[p][k] - count * color[k] * color[k]) / (count - 1));
                    scatter += variance / 3;
                    meanNoise[k] += variance / count;
                    spatialSum[k] += color[k];
                    spatialSquares[k] += color[k] * color[k];
                }
            }
        }
        if (!valid)
            continue;
        mean /= valid;
        const float sigma = std::sqrt(scatter / std::max(1u, repeated)),
                    floor = std::max({1e-6f, sigma, std::abs(mean)});
        auto& out = report->cells[cell];
        float structure = 0;
        if (repeated)
            for (unsigned k = 0; k < 3; ++k) {
                const float average = spatialSum[k] / repeated;
                structure += std::max(0.f, (spatialSquares[k] - meanNoise[k]) / repeated - average * average) / 3;
            }
        out.signature = {std::log2(std::max(1e-6f, mean)), std::sqrt(structure) / floor, sigma / floor};
        out.confidence = float(repeated) / (side * side);
        const float rank = out.confidence * out.signature[2] / (1 + out.signature[1]);
        if (rank > best) {
            best = rank;
            report->candidate = cell;
        }
    }
    if (request.recipe.smoothing==BurstSmoothing::NoiseAdaptive || !request.recipe.reviewMarks.empty()) {
        auto field = std::make_shared<ReviewWeights>();
        field->width = w;
        field->height = h;
        field->cells.resize(n);
        field->authored=!request.recipe.reviewMarks.empty();
        if(request.recipe.smoothing==BurstSmoothing::NoiseAdaptive){
            for(unsigned c=0;c<n;++c){
                const auto& cell=report->cells[c];
                const float detail=cell.signature[1],scatter=cell.signature[2];
                // Repeated colour structure protects a texture even if this particular
                // merged pixel could be explained by sensor noise.
                const float flat=1.f-detail*detail/(scatter*scatter+1e-8f);
                field->cells[c][3]=cell.confidence*std::clamp(flat,0.f,1.f)*std::min(1.f,scatter/.05f);
            }
        }
        for (const auto& mark : request.recipe.reviewMarks) {
            if (mark.action == ReviewAction::IgnoreFrame) {
                for (auto& s : data.sources)
                    if (s.id == mark.frame)
                        s.reviewExclusions.push_back({mark.x * data.width, mark.y * data.height,
                                                      float(w) / data.width, float(h) / data.height});
                continue;
            }
            const auto channel = mark.action == ReviewAction::RenderBlack      ? 2
                                 : mark.action == ReviewAction::PreserveDetail ? 1
                                                                               : 0;
            for (unsigned c = 0; c < n; ++c) {
                const float weight =
                    ReviewInfluence(mark, (c % w + .5f) / w, (c / w + .5f) / h, report->cells[c], w, h);
                auto& v = field->cells[c];
                v[channel] = std::max(v[channel], weight);
            }
        }
        data.reviewWeights = field;
    }
    std::vector<std::string> hashes;
    for (const auto& s : request.sources)
        hashes.push_back(s.sha256);
    std::sort(hashes.begin(), hashes.end());
    std::string identity;
    for (const auto& s : hashes)
        identity += s;
    report->set = Stack::NodeMath::Sha256ContentIdentity(identity);
    ReadReviewSuggestions(*report, report->set);
    data.review = std::move(report);
    return true;
}
void FinishBurstReview(const ProcessingRequest& request, BracketingResult& result, const PreparedDataset& data) {
    if (!data.review || !result.raw)
        return;
    // Replace the provisional average with actual master samples at the same scene positions.
    auto report = std::make_shared<BurstReview>(*data.review);
    const auto& raw = *result.raw;
    const auto w = raw.metadata.visibleWidth, h = raw.metadata.visibleHeight;
    const bool rgb = raw.reconstructedCameraRgb;
    Mfd::CfaLayout layout;
    if (rgb || Mfd::CfaLayout::TryCreate(raw.metadata.cfaPattern, layout)) {
        PreparedTileSampler reference(data.OpenTileCache(), 2);
        for (unsigned c = 0; c < report->cells.size(); ++c) {
            const auto& frame = data.sources[data.origin].frame;
            const int centerX = 2 * int((c % report->width + .5) * data.width / report->width / 2);
            const int centerY = 2 * int((c / report->width + .5) * data.height / report->height / 2);
            std::array<float, 4> gain = {1, 1, 1, 1};
            if (!rgb)
                for (int k = 0; k < 4; ++k) {
                    Mfd::SameCfaTapInput tap;
                    if (reference.ReadSample(frame, centerX + k % 2, centerY + k / 2, tap, nullptr))
                        gain[k] = float(tap.comparisonGain);
                }
            for (int j = 0; j < side; ++j)
                for (int i = 0; i < side; ++i) {
                    const int rx =
                        2 * (int((c % report->width + .5) * data.width / report->width / 2) + i - side / 2);
                    const int ry =
                        2 * (int((c / report->width + .5) * data.height / report->height / 2) + j - side / 2);
                    if (rx < 0 || ry < 0 || rx + 1 >= int(data.width) || ry + 1 >= int(data.height))
                        continue;
                    Color v{};
                    if (rgb) {
                        const auto p = (std::size_t(ry) * h / data.height * w + std::size_t(rx) * w / data.width) * 3;
                        for (unsigned k = 0; k < 3; ++k)
                            v[k] = raw.linearFloatBuffer[p + k];
                    } else if (raw.normalizedMosaicBuffer) {
                        for (int dy = 0; dy < 2; ++dy)
                            for (int dx = 0; dx < 2; ++dx) {
                                const auto site = layout.SiteAt(rx + dx, ry + dy);
                                const int k = site == Mfd::CfaSite::Red ? 0 : site == Mfd::CfaSite::Blue ? 2 : 1;
                                v[k] += (*raw.normalizedMosaicBuffer)[std::size_t(ry + dy) * w + rx + dx] *
                                        gain[dy * 2 + dx] * (k == 1 ? .5f : 1.f);
                            }
                    } else
                        continue;
                    Put(report->merged, c * side * side + j * side + i, v, report->gain);
                }
        }
    }
    auto a = std::const_pointer_cast<BracketingAnalysis>(result.analysis);
    a->review = report;
    if (data.reviewWeights && data.reviewWeights->authored) {
        auto mask = Raw::DepthMask{};
        mask.id = ReviewBlackMaskId;
        mask.name = ReviewBlackMaskName;
        mask.width = mask.w = report->width;
        mask.height = mask.h = report->height;
        auto pixels = std::make_shared<Raw::DepthMask::Bytes>();
        pixels->reserve(report->cells.size());
        bool any = false;
        for (const auto& v : data.reviewWeights->cells) {
            const auto b = std::uint8_t(std::lround(255 * v[2]));
            pixels->push_back(b);
            any |= b != 0;
        }
        if (any) {
            mask.pixels = pixels;
            auto depth = result.raw->reconstructionDepth
                             ? std::make_shared<Raw::ReconstructionDepth>(*result.raw->reconstructionDepth)
                             : Raw::UnavailableDepth(data.width, data.height, "No geometric depth.");
            depth->masks.push_back(std::move(mask));
            result.raw->reconstructionDepth = depth;
        }
    }
    if (!RememberReviewExamples(request.recipe, report->set)) {
        const std::string warning = "Could not save the selected examples for future bursts.";
        a->diagnostics.push_back(warning);
        result.message += " " + warning;
    }
}
} // namespace Raw::Bracketing
