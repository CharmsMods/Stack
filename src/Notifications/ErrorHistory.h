#pragma once
#include "NotificationModel.h"
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <thread>

namespace Stack::Notifications {
struct ErrorEntry {
    std::string owner, title, message, details, severity;
    std::int64_t lastSeen = 0;
    std::uint32_t count = 1;
};
struct ErrorSnapshot {
    std::vector<ErrorEntry> entries;
    std::string storageIssue;
    std::uint64_t sequence = 0;
};

// Only the worker touches the file. A viewer takes an immutable snapshot.
class ErrorHistory {
  public:
    explicit ErrorHistory(std::filesystem::path path);
    ~ErrorHistory();
    void Add(const std::string &owner, const NoticeSpec &, const std::string &actionError);
    std::shared_ptr<const ErrorSnapshot> Snapshot() const {
        return std::atomic_load(&snapshot_);
    }
    std::uint64_t Sequence() const {
        return sequence_.load(std::memory_order_relaxed);
    }
    void Refresh();

  private:
    void Run();
    std::filesystem::path path_;
    std::shared_ptr<const ErrorSnapshot> snapshot_;
    std::atomic<std::uint64_t> sequence_{0};
    std::mutex mutex_;
    std::condition_variable wake_;
    std::vector<ErrorEntry> pending_;
    bool refresh_ = false, stopping_ = false;
    std::thread worker_;
};
}
