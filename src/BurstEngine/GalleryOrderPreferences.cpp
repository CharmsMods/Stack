#include "GalleryOrderPreferences.h"
#include "App/AppPaths.h"
#include "Protocol.h"
#include "Utils/HashUtils.h"
#include <fstream>
#include <stdexcept>

namespace Stack::BurstEngine {
namespace {
namespace fs=std::filesystem;
constexpr std::uintmax_t MaxPreferenceBytes=32ull*1024*1024;

struct Location {
    fs::path file;
    std::string rootKey;
    std::wstring lockName;
    explicit Location(const fs::path& root){
        const auto name=root.lexically_normal().wstring();
        const int count=LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_LOWERCASE,name.data(),
            static_cast<int>(name.size()),nullptr,0,nullptr,nullptr,0);
        std::wstring folded(count,L'\0');
        if(!count||!LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_LOWERCASE,name.data(),
            static_cast<int>(name.size()),folded.data(),count,nullptr,nullptr,0))folded=name;
        rootKey=fs::path(folded).generic_u8string();
        const auto id=std::to_wstring(StackHash::HashBytes(
            reinterpret_cast<const unsigned char*>(rootKey.data()),rootKey.size()));
        file=AppPaths::GetRuntimeLayout().localDataDirectory/L"Burst"/L"GalleryOrder"/(id+L".json");
        lockName=L"Local\\Stack.Burst.GalleryOrder."+id;
    }
};

class RootLock {
    Handle mutex_;
public:
    explicit RootLock(const Location& location):mutex_(CreateMutexW(nullptr,FALSE,location.lockName.c_str())){
        const auto acquired=mutex_?WaitForSingleObject(mutex_.Get(),2000):WAIT_FAILED;
        if(acquired!=WAIT_OBJECT_0&&acquired!=WAIT_ABANDONED)
            throw std::runtime_error("Folder order is in use or unavailable.");
    }
    ~RootLock(){ReleaseMutex(mutex_.Get());}
};

SavedGalleryOrder Read(const Location& location){
    if(!fs::exists(location.file))return {};
    if(fs::file_size(location.file)>MaxPreferenceBytes)throw std::runtime_error("Saved folder order exceeds the size limit.");
    std::ifstream stream(location.file,std::ios::binary);
    if(!stream)throw std::runtime_error("Could not read saved folder order.");
    auto document=Json::parse(stream,nullptr,false);
    if(!document.is_object()||document.value("version",0)!=1||
        document.value("root",std::string{})!=location.rootKey||!document.contains("organization"))
        throw std::runtime_error("Saved folder order has an unrecognized identity or format.");
    RawWorkspace::RawGalleryManualGrouping grouping;
    if(!RawWorkspace::DeserializeRawGalleryManualGrouping(document.at("organization"),grouping))
        throw std::runtime_error("Saved folder order could not be read.");
    SavedGalleryOrder result;
    result.mode=grouping.sortMode;
    if(!grouping.detachedSourceKeys.empty()) result.detached=std::make_shared<const std::unordered_set<std::string>>(
        grouping.detachedSourceKeys.begin(),grouping.detachedSourceKeys.end());
    if(!grouping.stacks.empty())result.groups=std::make_shared<const std::vector<GalleryKeys>>(std::move(grouping.stacks));
    if(!grouping.manualSourceOrder.empty())
        result.custom=std::make_shared<const GalleryKeys>(std::move(grouping.manualSourceOrder));
    return result;
}
}

SavedGalleryOrder ReadGalleryOrder(const fs::path& root){
    const Location location(root);
    const RootLock lock(location);
    return Read(location);
}

void ApplyGalleryGroupEdit(SavedGalleryOrder& saved, const GalleryOrderEdit& edit) {
    // One bulk membership edit, including Ctrl+A on large folders. Unselected
    // members of a previously expanded group keep their relative order.
    std::unordered_set<std::string> affected;
    GalleryKeys combined;
    for (const auto* keys : {&edit.target, &edit.moving})
        for (const auto& key : *keys)
            if (affected.insert(key).second) combined.push_back(key);
    if (affected.empty() || (edit.kind == GalleryOrderEdit::Kind::Group && combined.size() < 2)) return;
    auto groups = std::make_shared<std::vector<GalleryKeys>>();
    if (saved.groups) {
        for (const auto& previous : *saved.groups) {
            GalleryKeys kept;
            for (const auto& member : previous)
                if (!affected.count(member)) kept.push_back(member);
            if (kept.size() > 1) groups->push_back(std::move(kept));
        }
    }
    auto detached=saved.detached ? std::make_shared<std::unordered_set<std::string>>(*saved.detached)
                                 : std::make_shared<std::unordered_set<std::string>>();
    // An authored group or ungroup overrides the automatic suggestion across reloads.
    detached->insert(affected.begin(),affected.end());
    saved.detached=std::move(detached);
    if (edit.kind == GalleryOrderEdit::Kind::Group) groups->push_back(std::move(combined));
    saved.groups = std::move(groups);
}

SavedGalleryOrder WriteGalleryOrder(const fs::path& root,GalleryOrder mode,const GalleryOrderChange& change,
                                    const GalleryOrderEdit* groupingEdit){
    const Location location(root);
    const RootLock lock(location);
    auto saved=Read(location);
    if(groupingEdit)mode=saved.mode; // A group edit does not change the folder sort setting.
    const auto custom=change?change(saved.custom):saved.custom;
    if(!groupingEdit&&saved.mode==mode&&(custom==saved.custom||(custom&&saved.custom&&*custom==*saved.custom)))return saved;
    RawWorkspace::RawGalleryManualGrouping grouping;
    if(groupingEdit)ApplyGalleryGroupEdit(saved,*groupingEdit);
    if(saved.groups)grouping.stacks=*saved.groups;
    if(saved.detached) grouping.detachedSourceKeys.assign(saved.detached->begin(),saved.detached->end());
    grouping.sortMode=mode;
    if(custom)grouping.manualSourceOrder=*custom;
    const auto bytes=Json{{"version",1},{"root",location.rootKey},
        {"organization",RawWorkspace::SerializeRawGalleryManualGrouping(grouping)}}.dump();
    if(bytes.size()>MaxPreferenceBytes)throw std::runtime_error("Folder order exceeds the size limit.");
    fs::create_directories(location.file.parent_path());
    const auto temporary=location.file.parent_path()/(UniqueId()+".tmp");
    try{
        std::ofstream stream(temporary,std::ios::binary|std::ios::trunc);
        stream.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));
        stream.close();
        if(!stream)throw std::runtime_error("Could not write folder order.");
        if(!MoveFileExW(temporary.c_str(),location.file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error(WindowsError("Publish folder order"));
    }catch(...){
        std::error_code ignored;fs::remove(temporary,ignored);
        throw;
    }
    saved.custom=custom;
    saved.mode=mode;
    return saved;
}
}
