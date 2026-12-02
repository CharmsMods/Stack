#pragma once

#include "WindowSession.h"

namespace Stack::BurstEngine {

struct ProjectTask {
    std::uint64_t id = 0;
    std::shared_ptr<std::atomic_bool> cancel;
    std::vector<std::filesystem::path> paths;
    std::shared_ptr<const SelectionResult> plan;
    std::shared_ptr<const RawRecipe::RawRgbDenoiseRecipe> denoiseRecipe;
    std::shared_ptr<BatchOutputFolders> folders;
    BatchOptions options;
    SelectionIntent intent = SelectionIntent::DiscoverBursts;
};

struct ProjectUpdate {
    std::uint64_t id = 0;
    WindowPhase phase = WindowPhase::Empty;
    double fraction = 0;
    std::string detail, retryDetail;
    std::unique_ptr<SelectionResult> selection;
    std::unique_ptr<BatchResult> batch;
    unsigned coverWidth = 0, coverHeight = 0;
    std::vector<std::filesystem::path> partialOutputs;
    std::filesystem::path lookManifest;
    bool reviewOnly = false;
};

class ProjectQueue {
public:
    explicit ProjectQueue(HANDLE updateEvent);
    ~ProjectQueue();
    void Submit(ProjectTask task);
    void Wake();
    std::vector<ProjectUpdate> Drain();
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace Stack::BurstEngine
