#pragma once

#include "Batch.h"
#include "LookProjectSummary.h"
#include "Protocol.h"

#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <optional>

namespace Stack::RawRecipe { struct RawRgbDenoiseRecipe; }
namespace Stack::BurstEngine {
struct LookProject;
class LookProjectHistory;

enum class WindowPhase { Empty, Queued, WaitingForMemory, Analyzing, Ready, Processing, Finished, Failed, Canceled, NeedsInput };

struct WindowRow {
    std::string text;
    bool warning = false;
};

struct WindowState {
    unsigned coverWidth=0, coverHeight=0;
    std::uint64_t id = 0;
    std::uint64_t assetsRevision = 1;
    std::string name;
    std::string denoiseModelSha256;
    WindowPhase phase = WindowPhase::Empty;
    std::string summary, status, retryDetail;
    std::vector<std::filesystem::path> sources, outputs;
    BatchOptions options;
    std::vector<WindowRow> rows;
    bool hasReview = false, closing = false;
    std::vector<BatchMeasurement> reviews;
    std::filesystem::path outputFolder;
    std::filesystem::path lookManifest;
    double fraction = 0.0;
};

class ProjectQueue;
struct ProjectUpdate;

// Only the window thread adopts published results and changes the selection.
// Project IDs survive collection growth and every processing/review attempt.
class WindowSession {
public:
    WindowSession();
    ~WindowSession();

    void Select(std::vector<std::filesystem::path> paths);
    void QueueSelection(std::vector<std::filesystem::path> paths, BatchOptions options);
    // Direct Gallery merge keeps every input in one job; only a problem pauses it.
    void MergeSelection(std::vector<std::filesystem::path> paths, BatchOptions options = {});
    struct MergeReview {
        const WindowState& project;
        const SelectionResult& selection;
    };
    std::optional<MergeReview> PendingMergeReview() const;
    void CancelMergeReview(std::uint64_t id);
    void AcceptMergeReview(std::uint64_t id);
    void RetryMergeReview(std::uint64_t id, const std::vector<bool>& exclude);
    void QueueSingleImageDenoise(std::vector<std::filesystem::path> paths, std::string modelSha256, BatchOptions options);
    void RetrySingleImageDenoise();
    void SelectProject(std::uint64_t id);
    const WindowState* FindProject(std::uint64_t id) const;
    bool ProjectWorking(std::uint64_t id) const;
    bool CloseProject(std::uint64_t id,bool cancelRunning=false);
    std::uint64_t ProjectForExport(const std::filesystem::path& manifest);
    bool OpenLookProject(const LookProject&); // adopt a worker-loaded document
    void OpenLookProject(const std::filesystem::path&); // queue a document open
    void RecordLookOutputs(std::uint64_t,const std::vector<std::filesystem::path>&);
    void RefreshLookSources(std::uint64_t,const std::vector<std::filesystem::path>&);
    void SetOptions(BatchOptions options);
    void Start(BatchOptions options);
    void QueueAllReady(BatchOptions options);
    std::vector<Raw::Bracketing::ReviewMark>& ReviewMarks(unsigned index);
    void Cancel();
    void CancelAll();
    void ReceiveUpdates();

    HANDLE UpdateEvent() const { return updateEvent_.Get(); }
    const WindowState& State() const;
    const std::vector<WindowState>& Projects() const { return projects_; }
    const auto& DenoiseSourcesByOutput() const { return denoiseSources_; }
    const auto& ClosedLooks() const { return closedLooks_; }
    const std::string& HistoryError() const { return historyError_; }
    std::uint64_t SelectedId() const { return selected_; }
    const std::vector<std::filesystem::path>& AllOutputs() const { return outputs_; }
    std::uint64_t AssetsRevision() const { return assetsRevision_; }
    std::size_t ReadyCount() const { return readyCount_; }
    std::size_t ActiveCount() const { return activeCount_; }
    std::size_t QueuedCount() const { return queuedCount_; }
    WindowPhase WorkPhase() const { return workPhase_; }
    bool Busy() const;
    bool OpeningSavedProject() const {return pendingLookOpens_!=0;}
    bool CanStart() const;
    bool Canceling() const;

private:
    struct Record {
        std::size_t index = 0;
        std::shared_ptr<const SelectionResult> plan;
        std::shared_ptr<const RawRecipe::RawRgbDenoiseRecipe> denoiseRecipe;
        std::shared_ptr<BatchOutputFolders> folders;
        std::shared_ptr<std::atomic_bool> cancel;
        bool autoStart = false;
        SelectionIntent intent = SelectionIntent::DiscoverBursts;
        std::unique_ptr<SelectionResult> review;
    };
    WindowState& AddProject();
    void RetireProject(std::uint64_t id);
    void AddSelection(std::vector<std::filesystem::path>, BatchOptions, bool autoStart, SelectionIntent);
    void SubmitSelection(WindowState&, Record&);
    void StartProject(std::uint64_t id, BatchOptions);
    void SubmitSingleImage(std::uint64_t id);
    void AdoptSelection(std::uint64_t id, SelectionResult);
    void AdoptBatch(std::uint64_t id, BatchResult, bool reviewOnly);
    std::uint64_t AdoptLookDocument(const LookProjectSummary&);
    void ReceiveLookHistory();
    void RecordOutputs(WindowState&,const std::vector<std::filesystem::path>&);
    void RefreshWorkPhase();

    Handle updateEvent_;
    std::unique_ptr<ProjectQueue> queue_;
    std::unique_ptr<LookProjectHistory> history_;
    std::size_t pendingLookOpens_=0;
    std::vector<WindowState> projects_;
    struct ManifestLess {
        bool operator()(const std::filesystem::path& a,const std::filesystem::path& b) const {
            return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_LESS_THAN;
        }
    };
    std::map<std::filesystem::path,LookProjectSummary,ManifestLess> closedLooks_;
    std::map<std::filesystem::path,std::filesystem::path,ManifestLess> denoiseSources_;
    std::string historyError_;
    std::map<std::uint64_t,Record> records_;
    std::deque<std::uint64_t> pendingMergeReviews_;
    std::vector<std::filesystem::path> outputs_;
    std::uint64_t nextId_ = 1, selected_ = 0, assetsRevision_ = 0;
    std::size_t readyCount_ = 0, activeCount_ = 0, queuedCount_ = 0;
    WindowPhase workPhase_ = WindowPhase::Empty;
};

} // namespace Stack::BurstEngine
