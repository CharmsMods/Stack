#pragma once
#include "Processor.h"
namespace Raw::Bracketing {
// Persist the exact normalized capture grids and their mappings to the reference.
void ArchiveLookCaptures(const BracketingResult&,const std::filesystem::path& directory,
    const std::function<bool()>& cancel);
}
