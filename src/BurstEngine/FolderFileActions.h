#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <thread>
#include <string>
#include <utility>
#include <vector>

namespace Stack::BurstEngine {
class WindowSession;
struct FolderGalleryResult;
enum class FolderFileIntent { Export, NewFolder, Trash };

class FolderFileActions {
public:
    ~FolderFileActions();
    void SetWake(std::function<void()> wake) { wake_=std::move(wake); }
    void Begin(FolderFileIntent, std::vector<std::filesystem::path> paths,
               std::shared_ptr<const FolderGalleryResult>, const std::filesystem::path& scope,
               const WindowSession&);
    // A nonzero ID requests the saved look's existing export surface.
    std::uint64_t Draw(WindowSession&, bool editorBusy=false);
    std::filesystem::path TakeRefreshRoot();
    bool Busy() const { return worker_.joinable() && !done_.load(std::memory_order_acquire); }
    bool Open() const { return catalog_ != nullptr; }
private:
    void Start(const WindowSession&);
    void Receive();
    void Clear();
    std::function<void()> wake_;
    FolderFileIntent intent_=FolderFileIntent::Export;
    std::vector<std::filesystem::path> paths_;
    std::vector<std::string> pathLabels_;
    std::string destinationLabel_;
    std::shared_ptr<const FolderGalleryResult> catalog_;
    std::filesystem::path destination_,refreshRoot_;
    std::vector<std::pair<std::filesystem::path,std::string>> matches_;
    std::size_t finishedFileCount_=0;
    char name_[256]{};
    bool open_=false,finished_=false;
    std::atomic_bool done_{false};
    std::thread worker_;
    // The worker publishes these together before setting done_.
    std::string message_;
    bool changed_=false;
};
}
