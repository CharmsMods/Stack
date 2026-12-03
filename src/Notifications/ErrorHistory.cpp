#include "ErrorHistory.h"
#include "ThirdParty/json.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
#include <chrono>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <windows.h>

namespace Stack::Notifications {
namespace {
using Entries = std::vector<ErrorEntry>;
using Json = nlohmann::json;
constexpr size_t MaxEntries = 128;
constexpr std::uintmax_t MaxFileBytes = 2u << 20;

std::string Clip(const std::string &value, size_t limit) {
    if (value.size() <= limit)
        return value;
    while (limit && (static_cast<unsigned char>(value[limit]) & 0xc0) == 0x80)
        --limit;
    return value.substr(0, limit);
}
void Merge(Entries &entries, ErrorEntry entry) {
    auto same = std::find_if(entries.begin(), entries.end(), [&](const auto &other) {
        return other.severity == entry.severity && other.owner == entry.owner && other.title == entry.title &&
               other.message == entry.message && other.details == entry.details;
    });
    if (same != entries.end()) {
        entry.count += std::min(same->count, std::numeric_limits<std::uint32_t>::max() - entry.count);
        entry.lastSeen = std::max(entry.lastSeen, same->lastSeen);
        entries.erase(same);
    }
    // Newest-first, including when two processes flush in a different order.
    const auto at = std::lower_bound(entries.begin(), entries.end(), entry.lastSeen,
                                     [](const auto &old, auto timestamp) { return old.lastSeen > timestamp; });
    entries.insert(at, std::move(entry));
    if (entries.size() > MaxEntries)
        entries.pop_back();
}
struct Lock {
    explicit Lock(const std::filesystem::path &file) {
        h = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        OVERLAPPED offset{};
        if (h != INVALID_HANDLE_VALUE && !LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &offset)) {
            CloseHandle(h);
            h = INVALID_HANDLE_VALUE;
        }
    }
    ~Lock() {
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
    HANDLE h = INVALID_HANDLE_VALUE;
};
Entries Read(const std::filesystem::path &path) {
    if (!std::filesystem::exists(path))
        return {};
    if (std::filesystem::file_size(path) > MaxFileBytes)
        throw std::runtime_error("The error history exceeds its size limit.");
    std::ifstream in(path, std::ios::binary);
    const auto data = Json::parse(in);
    if (data.at("version") != 1)
        throw std::runtime_error("The error history version is unsupported.");
    const auto &rows = data.at("errors");
    if (!rows.is_array() || rows.size() > MaxEntries)
        throw std::runtime_error("The error history is invalid.");
    Entries entries;
    for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
        const auto &row = *it;
        ErrorEntry entry{Clip(row.value("owner", ""), 96),         Clip(row.value("title", ""), 160),
                         Clip(row.value("message", ""), 512),      Clip(row.value("details", ""), 768),
                         Clip(row.value("severity", "error"), 16), row.at("lastSeen").get<std::int64_t>(),
                         row.at("count").get<std::uint32_t>()};
        if (entry.count)
            Merge(entries, std::move(entry));
    }
    return entries;
}
void Save(const std::filesystem::path &path, const Entries &entries) {
    auto rows = Json::array();
    for (const auto &e : entries)
        rows.push_back({{"owner", e.owner},
                        {"title", e.title},
                        {"message", e.message},
                        {"details", e.details},
                        {"severity", e.severity},
                        {"lastSeen", e.lastSeen},
                        {"count", e.count}});
    const auto tmp = std::filesystem::path(path.wstring() + L".tmp");
    const auto body =
        Json{{"version", 1}, {"errors", std::move(rows)}}.dump(1, ' ', false, Json::error_handler_t::replace);
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out.write(body.data(), static_cast<std::streamsize>(body.size()));
    out.close();
    if (!out || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        throw std::runtime_error("Could not save the error history.");
    }
}
}

ErrorHistory::ErrorHistory(std::filesystem::path path)
    : path_(std::move(path)), snapshot_(std::make_shared<ErrorSnapshot>()), worker_([this] { Run(); }) {
}
ErrorHistory::~ErrorHistory() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_one();
    worker_.join();
}
void ErrorHistory::Refresh() {
    {
        std::lock_guard lock(mutex_);
        refresh_ = true;
    }
    wake_.notify_one();
}
void ErrorHistory::Add(const std::string &owner, const NoticeSpec &content, const std::string &actionError) {
    const auto stamp =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
            .count();
    ErrorEntry entry{Clip(owner, 96),
                     Clip(content.title, 160),
                     Clip(actionError.empty() ? content.message : actionError, 512),
                     Clip(content.details, 768),
                     content.critical                      ? "Critical"
                     : content.outcome == Outcome::Partial ? "Partial"
                                                           : "Error",
                     stamp,
                     1};
    {
        std::lock_guard lock(mutex_);
        Merge(pending_, std::move(entry));
        sequence_.fetch_add(1, std::memory_order_relaxed);
    }
    wake_.notify_one();
}
void ErrorHistory::Run() {
    Entries unsaved, persisted;
    for (;;) {
        Entries batch;
        std::uint64_t seq;
        bool closing;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return refresh_ || !pending_.empty() || stopping_; });
            if (stopping_ && pending_.empty() && unsaved.empty() && !refresh_)
                return;
            if (!pending_.empty() && !stopping_)
                wake_.wait_for(lock, std::chrono::milliseconds(125), [&] { return stopping_; });
            batch.swap(pending_);
            seq = sequence_.load(std::memory_order_relaxed);
            refresh_ = false;
            closing = stopping_;
        }
        for (auto it = batch.rbegin(); it != batch.rend(); ++it)
            Merge(unsaved, std::move(*it));
        auto snapshot = std::make_shared<ErrorSnapshot>();
        try {
            std::filesystem::create_directories(path_.parent_path());
            Lock fileLock(path_.wstring() + L".lock");
            if (fileLock.h == INVALID_HANDLE_VALUE)
                throw std::runtime_error("Could not lock the error history.");
            persisted = Read(path_);
            auto merged = persisted;
            for (auto it = unsaved.rbegin(); it != unsaved.rend(); ++it)
                Merge(merged, *it);
            if (!unsaved.empty())
                Save(path_, merged);
            unsaved.clear();
            persisted = std::move(merged);
        } catch (const std::exception &) {
            snapshot->storageIssue = "History storage is unavailable. New errors are kept in this session.";
        }
        snapshot->entries = persisted;
        for (auto it = unsaved.rbegin(); it != unsaved.rend(); ++it)
            Merge(snapshot->entries, *it);
        snapshot->sequence = seq;
        std::atomic_store(&snapshot_, std::shared_ptr<const ErrorSnapshot>(std::move(snapshot)));
        if (closing)
            return;
    }
}
}
