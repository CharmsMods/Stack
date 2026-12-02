#pragma once
#include "LookProject.h"
#include <condition_variable>
#include <mutex>
#include <thread>

namespace Stack::BurstEngine {
struct WindowState;
// Worker-only. Includes saved source and output references even while startup
// restoration is still pending or a referenced volume is offline.
struct SavedLookReferences {
    std::vector<std::filesystem::path> paths,manifests;
};
SavedLookReferences ReadSavedLookReferences();
struct LookHistoryUpdate {
    bool startup=false;
    std::uint64_t selection=0;
    std::filesystem::path selected, opened;
    std::vector<LookProject> projects;
    std::string error;
};
// Asynchronous recent-project catalogue. Records contain thumbnail hints for
// offline projects. Their manifests remain authoritative and portable.
class LookProjectHistory {
public:
    explicit LookProjectHistory(HANDLE event);
    ~LookProjectHistory();
    void Remember(const WindowState&,bool selected);
    void Select(const std::filesystem::path&);
    void Open(const std::filesystem::path&,std::uint64_t selection);
    std::vector<LookHistoryUpdate> Drain();
private:
    void Run();
    void Post(LookHistoryUpdate);
    HANDLE event_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::map<std::filesystem::path,Json> entries_;
    std::filesystem::path selected_;
    std::vector<std::pair<std::filesystem::path,std::uint64_t>> opens_;
    std::vector<LookHistoryUpdate> updates_;
    bool stopping_=false;
    std::thread worker_;
};
}
