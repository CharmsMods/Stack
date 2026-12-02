#pragma once
#include "FolderGalleryCatalog.h"

namespace Stack::BurstEngine {
// Catalog worker only. Reuses Stack's camera-JPEG similarity checks.
std::vector<std::vector<std::string>> BuildFolderGalleryGroups(
    const FolderGalleryResult&,const std::function<bool()>& canceled);
}
