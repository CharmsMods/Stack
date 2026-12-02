#pragma once
#include "Selection.h"
#include "Output.h"
#include <mutex>

namespace Stack::BurstEngine {
enum class OutputLocation { BesideOriginals, NewFolder };
struct BatchOptions {
    std::vector<Output::Format> formats{Output::Format::Dng};
    OutputLocation location=OutputLocation::NewFolder;
    bool preferGpuCombining=true;
    bool aiAlignment=false;
    bool autoResolution=false;
    bool reviewOnly=false;
    std::map<std::string,std::vector<Raw::Bracketing::ReviewMark>> reviews;
    Raw::Bracketing::BurstSmoothing smoothing=Raw::Bracketing::BurstSmoothing::NoiseAdaptive;
    Raw::Bracketing::ClippedHighlightMode clippedHighlights=Raw::Bracketing::ClippedHighlightMode::SmoothWhite;
};
struct BatchProgress {
    std::size_t set=0, total=0, outputs=0;
    double fraction=0;
    std::string detail;
    std::filesystem::path savedPath;
    std::filesystem::path lookManifest;
};
struct BatchFailure {
    std::string set, message;
    bool waitingForMemory = false;
    std::uint64_t attemptedBudget = 0, requiredBudget = 0;
    bool graphicsMemory = false, preflightPressure = false;
};
struct BatchMeasurement {
    std::string set, resultIdentity, analysisIdentity, setIdentity;
    std::shared_ptr<const Raw::Bracketing::BurstReview> review;
    std::vector<float> reviewSupport;
    Raw::Bracketing::BracketingRecipe recipe;
    std::vector<Raw::Bracketing::Source> sources;
    std::map<std::string,double> stageSeconds;
    std::vector<std::string> diagnostics;
    std::uint64_t memoryBudgetBytes=0;
    std::uint32_t requestedWorkers=0;
    unsigned width=0,height=0;
    double processingSeconds=0,outputSeconds=0;
};
struct BatchResult {
    bool canceled=false;
    std::size_t completedSets=0;
    std::vector<std::filesystem::path> outputs;
    std::vector<Output::Format> writtenFormats;
    std::vector<std::filesystem::path> lookProjects;
    std::vector<BatchFailure> failures;
    std::vector<BatchMeasurement> measurements;
};
// Sets discovered in one selection share an export directory per source folder.
// Reservations keep a sibling job from removing a still-empty directory while
// another job is preparing its first file. Filesystem access is worker-only.
class BatchOutputFolders {
public:
    std::filesystem::path Acquire(const std::filesystem::path& parent);
    void Release(const std::filesystem::path& parent);
private:
    struct Entry { std::filesystem::path path; unsigned users = 0; };
    struct ParentLess {
        bool operator()(const std::filesystem::path&,const std::filesystem::path&) const;
    };
    std::mutex mutex_;
    std::map<std::filesystem::path, Entry, ParentLess> folders_;
};
struct BatchExecutionResources {
    std::uint64_t memoryBudgetBytes = 0;
    std::uint32_t workerLimit = 0;
    // Queue's one-worker estimate. A fresh preflight can downsize the pool or
    // yield to the queue if physical memory or commit fell after admission.
    std::uint64_t minimumMemoryBytes = 0;
    std::filesystem::path outputFolder;
    // Set by the standalone queue after a merge committed and a subsequent
    // output hit memory pressure. Reuse the same project for the retry.
    std::filesystem::path resumeLookManifest;
    std::shared_ptr<BatchOutputFolders> folders;
};
std::uint64_t EstimateBatchReservation(const SelectedBurst&, const BatchOptions&, std::uint32_t workerLimit);
// Processes each admitted set once, then writes the requested formats from
// that result. Completed files survive cancellation or a later set failure.
BatchResult RunBatch(const SelectionResult&, const BatchOptions&,
    const std::function<bool()>& shouldCancel,
    const std::function<void(const BatchProgress&)>& reportProgress,
    const BatchExecutionResources& resources = {});
}
