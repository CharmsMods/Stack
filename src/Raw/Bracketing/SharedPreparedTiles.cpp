#include "SharedPreparedTiles.h"
#include <algorithm>

namespace Raw::Bracketing {
namespace {
std::uint64_t TileBytes(const Mfd::PreparedRawTile& t, const std::string& key) {
    // Include the tile, both keys, index/list nodes and allocation overhead.
    return sizeof(t) + 512 + 2*key.size() +
        (t.normalizedMosaic.capacity()+t.comparisonGain.capacity())*sizeof(float) + t.sampleFlags.capacity();
}
}

SharedPreparedTiles::Job::Job(SharedPreparedTiles& cache) : cache_(cache), operation_(cache.operationMutex_) {
    std::lock_guard lock(cache_.mutex_);
    cache_.peak_=cache_.hits_=cache_.loads_=cache_.writes_=cache_.evictions_=0;
}

SharedPreparedTiles::Job::~Job() { cache_.SetLimit(0); }

std::mutex& SharedPreparedTiles::TileMutex(const std::string& key, std::uint32_t x, std::uint32_t y) {
    return tileLocks_[(std::hash<std::string>{}(key)+x+17ull*y)%tileLocks_.size()];
}

void SharedPreparedTiles::TrimLocked(std::uint64_t target) {
    while (bytes_>target) {
        auto item=entries_.find(recency_.front());
        bytes_-=item->second.bytes;
        entries_.erase(item);
        recency_.pop_front();
        ++evictions_;
    }
}

void SharedPreparedTiles::SetLimit(std::uint64_t bytes) {
    std::lock_guard lock(mutex_);
    limit_=bytes;
    TrimLocked(limit_);
}

void SharedPreparedTiles::ReserveAlongside(std::uint64_t budget,std::uint64_t workingBytes) {
    const auto spare=budget-std::min(budget,workingBytes);
    SetLimit(std::min<std::uint64_t>({spare,budget/3,2ull*1024*1024*1024}));
}

std::uint64_t SharedPreparedTiles::Limit() const {
    std::lock_guard lock(mutex_);
    return limit_;
}

std::uint64_t SharedPreparedTiles::Resident() const {
    std::lock_guard lock(mutex_);
    return bytes_;
}

void SharedPreparedTiles::InsertLocked(const Key& key, Tile tile, std::uint64_t bytes) {
    if (bytes>limit_) return;
    TrimLocked(limit_-bytes);
    recency_.push_back(key);
    try { entries_.emplace(key,Entry{std::move(tile),bytes,std::prev(recency_.end())}); }
    catch (...) { recency_.pop_back(); throw; }
    bytes_+=bytes;
    peak_=std::max(peak_,bytes_);
}

Mfd::TileCacheReadStatus SharedPreparedTiles::ReadShared(const std::string& source, std::uint32_t x,
    std::uint32_t y, Tile& out, std::string* error) {
    const Key key{source,x,y};
    // Only requests for the same stripe wait on disk I/O. Publishing the
    // validated tile before releasing the stripe coalesces concurrent misses.
    std::lock_guard loading(TileMutex(source,x,y));
    {
        std::lock_guard lock(mutex_);
        auto item=entries_.find(key);
        if (item!=entries_.end()) {
            recency_.splice(recency_.end(),recency_,item->second.position);
            out=item->second.tile;
            ++hits_;
            return Mfd::TileCacheReadStatus::Hit;
        }
    }
    const auto status=disk_.ReadShared(source,x,y,out,error);
    if (status==Mfd::TileCacheReadStatus::Hit) {
        std::lock_guard lock(mutex_);
        ++loads_;
        try { InsertLocked(key,out,TileBytes(*out,source)); } catch (const std::bad_alloc&) {}
    }
    return status;
}

Mfd::TileCacheReadStatus SharedPreparedTiles::Read(const std::string& source, std::uint32_t x,
    std::uint32_t y, Mfd::PreparedRawTile& out, std::string* error) {
    // Once the job releases its RAM, let the ordinary reader move its
    // decoded vectors directly into the caller's output.
    if (!Limit()) {
        std::lock_guard loading(TileMutex(source,x,y));
        const auto status=disk_.Read(source,x,y,out,error);
        if (status==Mfd::TileCacheReadStatus::Hit) {
            std::lock_guard lock(mutex_);
            ++loads_;
        }
        return status;
    }
    Tile tile;
    const auto status=ReadShared(source,x,y,tile,error);
    if (status==Mfd::TileCacheReadStatus::Hit) out=*tile;
    return status;
}

bool SharedPreparedTiles::Write(const std::string& source,const Mfd::PreparedRawTile& tile,std::string* error) {
    const Key key{source,tile.tileX,tile.tileY};
    std::lock_guard writing(TileMutex(source,tile.tileX,tile.tileY));
    if (!disk_.Write(source,tile,error)) return false;
    const auto bytes=TileBytes(tile,source);
    {
        std::lock_guard lock(mutex_);
        ++writes_;
        auto old=entries_.find(key);
        if (old!=entries_.end()) {
            bytes_-=old->second.bytes;
            recency_.erase(old->second.position);
            entries_.erase(old);
        }
        if (bytes>limit_) return true;
    }
    try {
        auto snapshot=std::make_shared<const Mfd::PreparedRawTile>(tile);
        std::lock_guard lock(mutex_);
        InsertLocked(key,snapshot,TileBytes(*snapshot,source));
    } catch (const std::bad_alloc&) {
        // The committed disk tile is sufficient when residency cannot grow.
    }
    return true;
}

std::string SharedPreparedTiles::Report() const {
    std::lock_guard lock(mutex_);
    return "Shared prepared RAW tiles: "+std::to_string(writes_)+" writes, "+
        std::to_string(hits_)+" memory hits, "+std::to_string(loads_)+" validated disk loads, "+
        std::to_string(evictions_)+" evictions, peak "+std::to_string(peak_/(1024*1024))+" MiB.";
}
}
