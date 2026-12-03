#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace Raw::Bracketing {
struct CaptureTimeAndLens {
    std::int64_t timestamp;
    double focalLength;
};

// Missing tags and exposure differences are never contradictory evidence.
template<class Report>
void FindCaptureWarnings(const std::vector<CaptureTimeAndLens>& members, Report report) {
    std::vector<std::size_t> timed;
    for (std::size_t i = 0; i < members.size(); ++i)
        if (members[i].timestamp > 0) timed.push_back(i);
    if (timed.size() < 2) return;
    std::stable_sort(timed.begin(), timed.end(), [&](auto a, auto b) {
        return members[a].timestamp < members[b].timestamp;
    });
    std::size_t start = 0, bestStart = 0, bestCount = 0;
    for (std::size_t end = 0; end < timed.size(); ++end) {
        while (members[timed[end]].timestamp - members[timed[start]].timestamp > 120) ++start;
        if (end + 1 - start > bestCount) {
            bestStart = start;
            bestCount = end + 1 - start;
        }
    }
    const auto reference = timed[bestStart + bestCount / 2];
    const auto& anchor = members[reference];
    const bool tightMajority = bestCount >= 2 && bestCount > members.size() / 2;
    for (const auto index : timed) {
        const auto& member = members[index];
        if (std::abs(member.timestamp - anchor.timestamp) < 24 * 60 * 60) continue;
        const auto shortLens = std::min(member.focalLength, anchor.focalLength);
        const auto longLens = std::max(member.focalLength, anchor.focalLength);
        if (tightMajority || (shortLens > 0 && longLens >= 2 * shortLens))
            report(index, reference, tightMajority
                ? "Recorded at least a day from a majority of frames captured within two minutes."
                : "The recorded times differ by at least a day and the focal lengths by at least twofold.");
    }
}
}
