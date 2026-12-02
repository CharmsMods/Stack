#include "FolderWorkspace.h"
#include "WindowSession.h"
#include <algorithm>

namespace Stack::BurstEngine {
void FolderWorkspace::RefreshSavedGallery(const WindowSession& session) {
    const auto catalog=gallery_.PresentationRevision();
    const auto history=session.AssetsRevision();
    if (savedCatalogRevision_==catalog && savedHistoryRevision_==history && lastProjectFilter_==projectFilter_) return;
    lastProjectFilter_=projectFilter_;
    savedCatalogRevision_=catalog;
    savedHistoryRevision_=history;
    savedReferences_.clear();
    std::vector<GalleryItem> items;
    std::array<std::size_t,2> counts{};
    const auto addItem=[&](const auto& path,const auto& name,const auto& reference,bool single) {
        if(!savedReferences_.emplace(path,reference).second) return;
        ++counts[single ? 1 : 0];
        const auto category=single ? ProjectFilter::Denoise : ProjectFilter::Brackets;
        if(projectFilter_==category || projectFilter_==ProjectFilter::Both)
            items.push_back({path,name,true,reference.filename().u8string()});
    };
    const auto add=[&](const auto& manifest,const auto& name,const auto& sources,bool inFolder=false) {
        if (manifest.empty()) return;
        for (const auto& path:sources) {
            const auto* source=gallery_.SourceEntry(path);
            if (!source && !(inFolder && gallery_.MatchesFileType(path))) continue;
            addItem(manifest,name,path,sources.size()==1);
            break;
        }
    };
    if(snapshot_) for(const auto& p:snapshot_->savedProjects) add(p.manifest,p.name,p.sources,true);
    for(const auto& entry:session.ClosedLooks()) add(entry.first,entry.second.name,entry.second.sources);
    for(const auto& open:session.Projects())
        if(!open.closing) add(open.lookManifest,open.name,open.sources);
    for(const auto& [output,source]:session.DenoiseSourcesByOutput())
        if(gallery_.SourceEntry(source)) addItem(output,output.filename().u8string(),source,true);
    if(snapshot_) for(const auto& output:snapshot_->denoisedFiles)
        if(gallery_.MatchesFileType(output.path)) addItem(output.path,output.path.filename().u8string(),output.path,true);
    projectCounts_={std::to_string(counts[0]),std::to_string(counts[1])};
    std::stable_sort(items.begin(),items.end(),[&](const auto& a,const auto& b) {
        const int first=gallery_.Position(savedReferences_.at(a.path));
        const int second=gallery_.Position(savedReferences_.at(b.path));
        return first!=second ? first<second : a.path<b.path;
    });
    savedCount_=std::to_string(items.size())+(items.size()==1 ? " saved project" : " saved projects");
    savedGallery_.SetItems(std::move(items),++savedRevision_);
}
}
