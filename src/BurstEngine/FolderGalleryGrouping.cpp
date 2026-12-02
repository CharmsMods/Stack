#include "FolderGalleryGrouping.h"
#include "Raw/RawCameraThumbnail.h"
#include "Raw/RawGallerySimilarity.h"
#include <algorithm>
#include <tuple>

namespace Stack::BurstEngine {
std::vector<std::vector<std::string>> BuildFolderGalleryGroups(
    const FolderGalleryResult& catalog,const std::function<bool()>& canceled) {
    namespace RW=RawWorkspace;
    std::vector<std::vector<std::string>> groups;
    // Previously saved merges carry explicit membership, including dark frames
    // and formats without a camera JPEG. Manual edits take precedence in the projection.
    for(const auto& project:catalog.savedProjects) {
        if(project.sources.size()<2) continue;
        std::vector<std::string> keys;
        for(const auto& path:project.sources) keys.push_back(path.lexically_relative(catalog.root).generic_u8string());
        groups.push_back(std::move(keys));
    }
    struct Candidate { const FolderGalleryEntry* file; std::string folder; };
    std::vector<Candidate> neighbors;
    for(const auto& entry:catalog.entries) {
        if(entry.properties && entry.captured && entry.width && entry.height && !entry.properties->model.empty())
            neighbors.push_back({&entry,entry.relativePath.parent_path().generic_u8string()});
    }
    const auto partition=[](const Candidate& input) {
        const auto& file=*input.file;
        return std::tie(input.folder,file.properties->model,file.properties->make,file.width,file.height);
    };
    std::sort(neighbors.begin(),neighbors.end(),[&](const auto& a,const auto& b) {
        return partition(a)==partition(b) ? a.file->captured<b.file->captured : partition(a)<partition(b);
    });
    // Only read embedded previews of captures that could possibly share a stack.
    for(std::size_t first=0,last; first<neighbors.size(); first=last) {
        if(canceled()) return {};
        last=first+1;
        while(last<neighbors.size() && partition(neighbors[first])==partition(neighbors[last]) &&
            neighbors[last].file->captured-neighbors[last-1].file->captured<=65) ++last;
        if(last==first+1) continue;
        std::vector<RW::RawGallerySimilarityInput> inputs;
        for(auto i=first;i<last;++i) {
            if(canceled()) return {};
            const auto& entry=*neighbors[i].file;
            const auto jpeg=RW::FindCameraThumbnail(entry.path,entry.bytes,128,canceled);
            std::vector<unsigned char> pixels;
            int width=0,height=0;
            if(jpeg.bytes && RW::DecodeCameraThumbnail(entry.path,jpeg,128,pixels,width,height,canceled)) {
                const auto& p=*entry.properties;
                inputs.push_back({entry.relativePath.generic_u8string(),neighbors[i].folder,
                    std::size_t(&entry-catalog.entries.data()),RW::BuildRawGallerySimilarityDescriptor(pixels.data(),width,height),
                    entry.captured,{true,p.make,p.model,p.lens,int(entry.width),int(entry.height),p.shutter,p.aperture,p.iso,p.focal}});
            }
        }
        for(auto& stack:RW::BuildRawGallerySimilarityStacks(inputs,canceled))
            if(stack.sourceKeys.size()>1) groups.push_back(std::move(stack.sourceKeys));
    }
    return groups;
}
}
