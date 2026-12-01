#pragma once

#include "Raw/MultiFrameDenoise/Preparation.h"
#include <list>
#include <map>
#include <tuple>

namespace Raw::Bracketing {

// One active processing job. Disk remains authoritative across job lifetimes.
class SharedPreparedTiles final : public Mfd::NormalizedTileCache {
public:
    explicit SharedPreparedTiles(const std::filesystem::path& directory) : disk_(directory) {}
    struct Job {
        explicit Job(SharedPreparedTiles& cache);
        ~Job();
    private:
        SharedPreparedTiles& cache_;
        std::unique_lock<std::mutex> operation_;
    };
    void SetLimit(std::uint64_t bytes);
    void ReserveAlongside(std::uint64_t budget,std::uint64_t workingBytes);
    std::uint64_t Limit() const;
    std::uint64_t Resident() const;
    std::string Report() const;
    Mfd::TileCacheReadStatus Read(const std::string&, std::uint32_t, std::uint32_t,
        Mfd::PreparedRawTile&, std::string*) override;
    Mfd::TileCacheReadStatus ReadShared(const std::string&, std::uint32_t, std::uint32_t,
        std::shared_ptr<const Mfd::PreparedRawTile>&, std::string*) override;
    bool Write(const std::string&, const Mfd::PreparedRawTile&, std::string*) override;
private:
    using Key = std::tuple<std::string,std::uint32_t,std::uint32_t>;
    using Tile = std::shared_ptr<const Mfd::PreparedRawTile>;
    struct Entry { Tile tile; std::uint64_t bytes; std::list<Key>::iterator position; };
    void TrimLocked(std::uint64_t target);
    void InsertLocked(const Key&, Tile, std::uint64_t);
    std::mutex& TileMutex(const std::string&, std::uint32_t, std::uint32_t);
    Mfd::DirectoryNormalizedTileCache disk_;
    std::mutex operationMutex_;
    mutable std::mutex mutex_;
    std::array<std::mutex,32> tileLocks_;
    std::list<Key> recency_;
    std::map<Key,Entry> entries_;
    std::uint64_t limit_=0, bytes_=0, peak_=0, hits_=0, loads_=0, writes_=0, evictions_=0;
};
}
