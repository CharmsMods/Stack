#pragma once
#include "LookProject.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

namespace Stack::BurstEngine {
struct LookFrame {
    unsigned width{},height{};
    LookTarget target{};
    LookKind look{};
    bool interactive{};
    LookSettings sceneDefaults;
    bool hardwareHdr{};
    std::vector<std::uint32_t> sdr;
    std::vector<std::array<float,4>> hdr;
    std::vector<LookPoint> samples;
    LookCurve neutralToneAnchors;
};
struct LookEvent {
    enum class Action { Loaded, Preview, Export, Collect, Save, Preset, SavedPreset, Progress } action;
    std::filesystem::path path;
    std::uint64_t id{}, revision{};
    std::string message;
    std::shared_ptr<LookProject> document;
    std::shared_ptr<LookFrame> frame;
    std::vector<std::filesystem::path> outputs;
    bool failed=false;
};
// One worker retains the bounded scene, coalesces preview revisions and saves
// only the last authored snapshot per project. UI resources stay on the UI thread.
class LookPreview {
public:
    LookPreview();
    ~LookPreview();
    void SetWake(std::function<void()> wake);
    void Load(std::filesystem::path path,std::uint64_t requestId);
    void Save(const LookProject&);
    std::uint64_t Render(const LookProject&,LookTarget,bool hardwareHdr,bool interactive=false);
    void ClearPreview();
    void Export(LookProject,std::filesystem::path,std::vector<Output::Format>,bool both,std::uint64_t id);
    void Collect(LookProject,std::uint64_t id);
    void SavePreset(std::filesystem::path,const LookProject&,bool adaptive);
    void LoadPreset(std::filesystem::path,const LookProject&,LookSettings sceneDefaults,std::uint64_t revision);
    void CancelOperation() { cancelOp_=true; }
    bool Busy() const { return operation_.load(); }
    bool OperatingOn(const std::filesystem::path& path) const { return !path.empty() && operationPath_==path; }
    bool PendingFor(const std::filesystem::path& path) const { return OperatingOn(path) || pendingWrites_.count(path); }
    bool Saving() const { return writes_.load()!=0; }
    std::deque<LookEvent> Receive();
private:
    struct PreviewJob { LookProject document; LookTarget target; bool hardware,interactive; std::uint64_t revision,sourceGeneration; };
    using Work=std::function<void()>;
    void Push(Work);
    void Publish(LookEvent);
    void Persist(const LookProject&);
    void Run();
    void BuildPreview(const PreviewJob&);
    void Operate(LookEvent, std::function<void(LookEvent&)>);
    std::mutex mutex_;
    std::condition_variable cv_;
    std::function<void()> wake_;
    std::deque<Work> tasks_;
    std::optional<PreviewJob> request_;
    std::map<std::filesystem::path,LookProject> saves_;
    std::chrono::steady_clock::time_point nextSave_{};
    std::deque<LookEvent> events_;
    // Updated on submission and receipt on the window thread, including coalesced saves.
    std::map<std::filesystem::path,unsigned> pendingWrites_;
    std::filesystem::path operationPath_;
    std::filesystem::path requestedSource_, preparedSource_;
    std::unique_ptr<LookScene> scene_;
    std::atomic<std::uint64_t> revision_{0},sourceGeneration_{0};
    std::atomic<unsigned> writes_{0};
    std::atomic<bool> stop_{false}, ready_{false}, operation_{false}, cancelOp_{false};
    std::thread worker_,operationThread_;
};
}
