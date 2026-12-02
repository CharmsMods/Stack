#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace Stack::BurstEngine {
// All the saved-project history needs to identify a merge or locate its exports.
struct LookProjectSummary {
    std::filesystem::path manifest;
    std::string name;
    std::vector<std::filesystem::path> sources,outputs;
    unsigned width=0,height=0;
};
LookProjectSummary ReadLookProjectSummary(const std::filesystem::path& manifest);
}
