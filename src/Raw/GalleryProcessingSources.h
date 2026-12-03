#pragma once

#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace Stack::RawWorkspace {

// UI-thread state shared by queued photos using the same model. Closing the
// last waiting workspace also drops its request for a download prompt.
struct GalleryModelApproval {
    enum class State { Waiting, Ready, Canceled };
    std::string model;
    State state = State::Waiting;
};

struct GalleryMemoryGrant {
    std::uint64_t hostBytes = 0;
    unsigned workers = 0;
    std::string error;
};
// A zero grant with no error is queued for another capacity sample.
using GalleryMemoryReadmission = std::function<GalleryMemoryGrant(std::uint64_t)>;

// UI-thread ownership. A pending open and its eventual workspace share a claim.
// The last holder releases the originals, including abandoned opens and closes.
struct GalleryProcessingSources {
    static std::wstring Key(const std::filesystem::path& path) {
        auto key = path.lexically_normal().generic_wstring();
        std::transform(key.begin(), key.end(), key.begin(), [](wchar_t c) { return std::towlower(c); });
        return key;
    }
    bool Contains(const std::filesystem::path& path) const {
        return !counts.empty() && counts.count(Key(path)) != 0;
    }
    std::unordered_map<std::wstring, unsigned> counts;
    std::uint64_t revision = 0;
};

struct GallerySourceClaim {
    explicit GallerySourceClaim(std::shared_ptr<GalleryProcessingSources> registry,
                                const std::vector<std::filesystem::path>& sources) : owner(std::move(registry)) {
        keys.reserve(sources.size());
        for (const auto& source : sources) keys.push_back(GalleryProcessingSources::Key(source));
        for (const auto& key : keys) ++owner->counts[key];
        ++owner->revision;
    }
    GallerySourceClaim(const GallerySourceClaim&) = delete;
    GallerySourceClaim& operator=(const GallerySourceClaim&) = delete;
    ~GallerySourceClaim() {
        for (const auto& key : keys) {
            const auto i = owner->counts.find(key);
            if (i != owner->counts.end() && --i->second == 0) owner->counts.erase(i);
        }
        ++owner->revision;
    }
private:
    std::shared_ptr<GalleryProcessingSources> owner;
    std::vector<std::wstring> keys;
};
}
