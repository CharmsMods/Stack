#pragma once

#include "BurstEngine/QueueCapacity.h"
#include "Raw/GalleryProcessingSources.h"
#include <atomic>
#include <chrono>
#include <memory>
#include <map>
#include <vector>

namespace Async { class TaskGroup; }
namespace Stack::Notifications { class Notifier; }
namespace Stack::App {

struct GalleryWork {
    std::vector<std::filesystem::path> captures;
    std::shared_ptr<std::atomic_bool> canceled = std::make_shared<std::atomic_bool>(false);
    ~GalleryWork() { *canceled = true; }
    enum class Review { Unchecked, Asked, Keep, Remove, Cancel };
    Review review = Review::Unchecked;
    std::size_t captureCount = 0;
    std::string denoiseModel;
    std::shared_ptr<RawWorkspace::GalleryModelApproval> modelApproval;
    std::shared_ptr<RawWorkspace::GallerySourceClaim> sources;
    struct Dimensions {
        int width = 0, height = 0;
        struct Issue { std::size_t index; std::string reason; bool incompatible; };
        std::vector<Issue> issues;
        std::map<int,int> orientationOverrides;
        std::atomic_bool ready{false};
    };
    std::shared_ptr<Dimensions> dimensions;
    std::chrono::steady_clock::time_point retryAt{};
    std::uint64_t hostBytes = 0, graphicsBytes = 0;
    unsigned workers = 0;
    unsigned retryWorkerLimit = 0;
    std::uint64_t minimumHostBytes = 0;
};

// All decisions and reservations belong to the shell thread. Header reads and
// system measurements run in the permanent Gallery's owned task group.
class GalleryJobAdmission {
public:
    enum class Result { Waiting, Review, Ready, Failed };
    static void RequestReview(const std::shared_ptr<GalleryWork>& job, const Notifications::Notifier& notifier);
    Result Try(const std::shared_ptr<GalleryWork>& job, Async::TaskGroup& tasks, std::string& error);
    RawWorkspace::GalleryMemoryGrant Readmit(const std::shared_ptr<GalleryWork>& job,
        std::uint64_t minimumHostBytes, Async::TaskGroup& tasks);
private:
    struct Capacity {
        Raw::Mfd::PhysicalMemorySnapshot host;
        BurstEngine::QueueCapacity::CpuSample cpu;
        Raw::RawGpuMemoryBudgetInput graphics;
        std::chrono::steady_clock::time_point completedAt{};
        bool considered = false; // UI thread only, after ready publishes the sample.
        std::atomic_bool ready{false};
    };
    std::shared_ptr<BurstEngine::QueueCapacity::CpuMonitor> cpu_ =
        std::make_shared<BurstEngine::QueueCapacity::CpuMonitor>();
    std::shared_ptr<Capacity> capacity_;
    std::vector<std::weak_ptr<GalleryWork>> active_;
};
}
