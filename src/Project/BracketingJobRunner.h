#pragma once
#include "Persistence/ProjectStore.h"
#include "Raw/Bracketing/Processor.h"

namespace Raw::Mfd { struct PhysicalMemorySnapshot; }

namespace Stack::Project {
struct BracketingJobRequest {
    Project::ProjectStoreHandle store;
    std::filesystem::path cacheRoot;
    Project::RawProjectSnapshot snapshot;
    std::string setId;
    Raw::Bracketing::BracketingRecipe recipe;
    std::shared_ptr<const Raw::Bracketing::BracketingAnalysis> analysis;
    Raw::OpenGlTaskExecutor executeOpenGlTask;
    std::function<bool()> shouldCancel;
    std::function<void(double,const std::string&)> reportProgress;
    std::function<void(const Raw::Bracketing::ProcessingProgress&)> reportPresentation;
    bool restoreSavedResult = true;
    bool preparationOnly = false;
    // Maintenance retains the same quality/memory plan as foreground work.
    // Responsiveness is controlled through workerLimit, not weaker alignment.
    bool backgroundProcessing = false;
    // Zero uses the normal hardware/memory policy. Background maintenance
    // requests at most half the logical CPUs to leave room for user projects.
    std::uint32_t workerLimit = 0;
    std::uint64_t memoryBudgetBytes = 0;
    std::function<void()> didRestoreResult;
};
// Open the committed measurement first. If it has disappeared, recover one
// master per root and measurement even when several editors open it together.
Raw::Bracketing::BracketingResult OpenOrRegenerateBracket(const BracketingJobRequest&);

// Worker-only execution. No editor state, selection, or document adoption.
Raw::Bracketing::BracketingResult RunBracketingJob(const BracketingJobRequest&,
    const Raw::Mfd::PhysicalMemorySnapshot* attemptMemory = nullptr);

}
