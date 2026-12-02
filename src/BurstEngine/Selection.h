#pragma once

#include "Raw/Bracketing/Processor.h"
#include <functional>

namespace Stack::BurstEngine {

enum class SelectionIntent { DiscoverBursts, MergeAsOne };
enum class SelectionIssue { Duplicate, Unsupported, Singleton, Unreadable, Incompatible, CaptureMismatch };
struct SelectionDiagnostic {
    std::filesystem::path path;
    SelectionIssue issue = SelectionIssue::Unreadable;
    std::string message;
    std::filesystem::path relatedPath;
};
struct SelectedBurst {
    std::string identity, name;
    unsigned width = 0, height = 0;
    bool transposeForDisplay = false;
    std::filesystem::path parentDirectory;
    std::vector<Raw::Bracketing::Source> sources;
    Raw::Bracketing::BracketingRecipe recipe;
};
struct SelectionRequest {
    std::vector<std::filesystem::path> paths;
    std::function<bool()> shouldCancel;
    std::function<void(std::size_t completed, std::size_t total, const std::string&)> reportProgress;
    SelectionIntent intent = SelectionIntent::DiscoverBursts;
};
struct SelectionResult {
    bool canceled = false;
    std::vector<SelectedBurst> bursts;
    std::vector<SelectionDiagnostic> skipped;
    std::string error;
    std::vector<SelectionDiagnostic> warnings;
};

// Worker-thread operation. Reads only the explicit paths, orders them
// canonically, and either discovers groups or prepares the entire chosen set.
// An explicit request yields one complete set or none; warnings require review.
// No catalog, workspace scan, project, output directory or cache is created.
// A canceled/failed analysis publishes no partial burst plan.
SelectionResult AnalyzeSelection(const SelectionRequest& request);

} // namespace Stack::BurstEngine
