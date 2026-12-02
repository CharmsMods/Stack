#include "FolderWorkspace.h"
#include "WindowSession.h"
#include <algorithm>

namespace Stack::BurstEngine {
void FolderWorkspace::RefreshSavedGallery(const WindowSession& session) {
    const auto catalog=gallery_.PresentationRevision();
    const auto history=session.AssetsRevision();
    if (savedCatalogRevision_==catalog && savedHistoryRevision_==history) return;
    savedCatalogRevision_=catalog;
    savedHistoryRevision_=history;
    savedReferences_.clear();
    std::vector<GalleryItem> items;
    const auto add=[&](const auto& manifest,const auto& name,const auto& sources,bool inFolder=false) {
        if (manifest.empty()) return;
        for (const auto& path:sources) {
            const auto* source=gallery_.SourceEntry(path);
            if (!source && !(inFolder && gallery_.MatchesFileType(path))) continue;
            if(savedReferences_.emplace(manifest,path).second)
                items.push_back({manifest,name,true,path.filename().u8string()});
            break;
        }
    };
    if(snapshot_) for(const auto& p:snapshot_->savedProjects) add(p.manifest,p.name,p.sources,true);
    for(const auto& entry:session.ClosedLooks()) add(entry.first,entry.second.name,entry.second.sources);
    for(const auto& open:session.Projects()) if(!open.closing) add(open.lookManifest,open.name,open.sources);
    std::stable_sort(items.begin(),items.end(),[&](const auto& a,const auto& b) {
        const int first=gallery_.Position(savedReferences_.at(a.path));
        const int second=gallery_.Position(savedReferences_.at(b.path));
        return first!=second ? first<second : a.path<b.path;
    });
    savedCount_=std::to_string(items.size());
    savedGallery_.SetItems(std::move(items),++savedRevision_);
}
}
