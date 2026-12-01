#pragma once
#include "Batch.h"
#include <exception>

namespace Stack::BurstEngine::BatchInternal {

BatchFailure Failure(std::string set, std::string message, std::uint64_t budget);
BatchFailure Failure(const std::string& set, const std::exception&, std::uint64_t budget);

struct FolderLease {
    std::shared_ptr<BatchOutputFolders> owner;
    std::filesystem::path parent;
    ~FolderLease() { if (owner) owner->Release(parent); }
};

} // namespace Stack::BurstEngine::BatchInternal
