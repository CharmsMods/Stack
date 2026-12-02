#pragma once
#include "FolderGalleryCatalog.h"
#include <utility>

namespace Stack::BurstEngine {
struct FolderFileResult {
    bool changed=false;
    std::string message;
};
struct FolderMoveRequest {
    std::shared_ptr<const FolderGalleryResult> catalog;
    std::vector<std::filesystem::path> paths, protectedPaths;
    std::filesystem::path parent;
    // Empty only for the recycle-only operation.
    std::optional<std::string> newFolder;
};

// Blocking worker operation. Never takes a live gallery or session.
FolderFileResult OrganizeFolderCaptures(const FolderMoveRequest&);
}
