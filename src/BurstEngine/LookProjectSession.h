#pragma once
#include "LookProject.h"
#include <condition_variable>
#include <mutex>
#include <thread>

namespace Stack::BurstEngine {
struct WindowState;
// Worker-only. Includes references to closed projects and offline volumes.
struct SavedLookReferences {
    std::vector<std::filesystem::path> paths,manifests;
};
SavedLookReferences ReadSavedLookReferences();
struct LookHistoryUpdate {
    bool startup=false;
    std::uint64_t selection=0;
    std::filesystem::path opened;
    std::vector<LookProjectSummary> projects;
    std::string error;
};
// Asynchronous recent-project catalogue. Records contain thumbnail hints for
// offline projects. Their manifests remain authoritative and portable.
class LookProjectHistory {
public:
    explicit LookProjectHistory(HANDLE event);
    ~LookProjectHistory();
    void Remember(const WindowState&);
    void Open(const std::filesystem::path&,std::uint64_t selection);
    std::vector<LookHistoryUpdate> Drain();
private:
    void Run();
    void Post(LookHistoryUpdate);
    HANDLE event_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::map<std::filesystem::path,Json> entries_;
    std::vector<std::pair<std::filesystem::path,std::uint64_t>> opens_;
    std::vector<LookHistoryUpdate> updates_;
    bool stopping_=false;
    std::thread worker_;
};
}
