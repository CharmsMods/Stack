#include "FolderGalleryCatalog.h"
#include "App/AppPaths.h"
#include "Protocol.h"
#include "Persistence/BracketDngMaster.h"
#include "Persistence/ManagedAssetPaths.h"
#include "Raw/RawGalleryInputPolicy.h"
#include "Raw/RawLoader.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <map>
#include <mutex>
#include <new>
#include <stdexcept>
#include <thread>

namespace Stack::BurstEngine {
namespace fs=std::filesystem;
namespace {
struct Location {
    fs::path root, scope;
    bool filmstrip = false;
};

fs::path LocationFile() {
    return AppPaths::GetRuntimeLayout().localDataDirectory / L"Burst" / L"gallery-location.json";
}

Location ReadLocation() {
    const auto file = LocationFile();
    if (!fs::exists(file) || fs::file_size(file) > 256 * 1024) return {};
    std::ifstream input(file, std::ios::binary);
    const auto saved = Json::parse(input, nullptr, false);
    if (!saved.is_object()) return {};
    if (saved.value("version", 0) != 1) return {};
    auto path = TextPath(saved.value("root", std::string{}));
    if (!path.is_absolute()) path.clear();
    return {std::move(path), TextPath(saved.value("scope", std::string{})), saved.value("filmstrip", false)};
}

void SaveLocation(const Location& location) {
    const auto file = LocationFile();
    fs::create_directories(file.parent_path());
    const auto temp = file.parent_path() / (UniqueId() + ".tmp");
    try {
        std::ofstream out(temp, std::ios::binary);
        out << Json{{"version",1}, {"root",PathText(location.root)}, {"scope",PathText(location.scope)},
            {"filmstrip",location.filmstrip}}.dump();
        out.close();
        if (!out || !MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error(WindowsError("Save gallery location"));
    } catch (...) {
        std::error_code ignored;
        fs::remove(temp, ignored);
        throw;
    }
}

void CountFolders(FolderGalleryResult& result) {
    std::map<fs::path,std::size_t> counts;
    counts[{}]=0;
    for(const auto& item:result.entries)++counts[item.relativePath.parent_path()];
    std::map<fs::path,FolderGalleryFolder> folders;
    for(const auto& item:counts){
        auto parent=item.first;
        folders[parent].directCount=item.second;
        for(;;){
            auto& folder=folders[parent];
            folder.relativePath=parent;
            folder.subtreeCount+=item.second;
            if(parent.empty())break;
            parent=parent.parent_path();
        }
    }
    result.folders.reserve(folders.size());
    for(auto& item:folders)result.folders.push_back(std::move(item.second));
}

void ListFolder(FolderGalleryResult& result,const std::function<bool()>& canceled) {
    std::error_code error;
    fs::recursive_directory_iterator entry(result.root,fs::directory_options::skip_permission_denied,error),end;
    if(error){result.error=error.message();return;}
    const auto fileAnchor=fs::file_time_type::clock::now();
    const auto systemAnchor=std::chrono::system_clock::now();
    for(;entry!=end&&!canceled();entry.increment(error)){
        if(error){error.clear();continue;}
        const auto& path=entry->path();
        if(entry->is_directory(error)){
            const auto name=RawWorkspace::RawGalleryPathOrderKey(path.filename().u8string());
            if((name=="closet"||name.rfind(".stack-merged-",0)==0)&&Project::IsPhotoCloset(path))
                entry.disable_recursion_pending();
            continue;
        }
        if(_wcsicmp(path.extension().c_str(),L".burstproject")==0 && entry->is_regular_file(error))
            result.lookManifests.push_back(path);
        if(!RawWorkspace::IsGalleryRawPath(path)||!entry->is_regular_file(error))continue;
        if(RawWorkspace::RawGalleryPathOrderKey(path.extension().u8string())==".dng"){
            const auto marker=Project::DngMaster::ReadMetadata(path);
            if(marker.is_object()&&marker.contains("resultId")&&marker["resultId"].is_string())continue;
        }
        FolderGalleryEntry item;
        item.path=path;
        item.relativePath=path.lexically_relative(result.root);
        item.relativeKey=RawWorkspace::RawGalleryPathOrderKey(item.relativePath.generic_u8string());
        const auto modified=entry->last_write_time(error);
        if(!error){
            item.modifiedTicks=modified.time_since_epoch().count();
            const auto time=systemAnchor+std::chrono::duration_cast<std::chrono::system_clock::duration>(modified-fileAnchor);
            item.modified=std::chrono::duration_cast<std::chrono::seconds>(time.time_since_epoch()).count();
        }
        result.entries.push_back(std::move(item));
    }
    if(canceled())return;
    std::sort(result.entries.begin(),result.entries.end(),[](const auto& a,const auto& b){
        return a.relativeKey!=b.relativeKey?a.relativeKey<b.relativeKey:a.relativePath<b.relativePath;
    });
    CountFolders(result);
}

void ReadHeader(FolderGalleryEntry& item){
    Raw::RawMetadata metadata;
    if(!Raw::RawLoader::LoadMetadata(item.path.u8string(),metadata))return;
    if(metadata.hasCaptureTimestamp)item.captured=metadata.captureTimestamp;
    item.width=static_cast<unsigned>(std::max(0,metadata.visibleWidth));
    item.height=static_cast<unsigned>(std::max(0,metadata.visibleHeight));
    if(metadata.orientation>=5&&metadata.orientation<=8)std::swap(item.width,item.height);
}
}

class FolderGalleryCatalog::Impl {
public:
    Impl():worker_([this]{Run();}) {}
    ~Impl(){
        {
            std::lock_guard lock(mutex_);
            stopping_=true;
            ++generation_;
        }
        changed_.notify_one();
        worker_.join();
    }
    void SetWake(std::function<void()> wake){
        std::lock_guard lock(mutex_);
        wake_=std::move(wake);
    }
    std::uint64_t Request(std::optional<fs::path> root, bool restore=false){
        std::lock_guard lock(mutex_);
        const auto id=++generation_;
        request_=std::move(root);
        restore_=restore;
        ready_.reset();
        hasReady_=false;
        changed_.notify_one();
        return id;
    }
    void Remember(fs::path path, fs::path scope, bool filmstrip) {
        std::lock_guard lock(mutex_);
        save_ = Location{std::move(path),std::move(scope),filmstrip};
        changed_.notify_one();
    }
    std::optional<FolderGalleryResult> Take(){
        if(!hasReady_.load(std::memory_order_acquire))return {};
        std::lock_guard lock(mutex_);
        std::optional<FolderGalleryResult> result;
        result.swap(ready_);
        hasReady_=false;
        return result;
    }
private:
    void Publish(FolderGalleryResult result){
        std::function<void()> wake;
        {
            std::lock_guard lock(mutex_);
            if(result.generation!=generation_)return;
            ready_=std::move(result);
            hasReady_=true;
            wake=wake_;
        }
        if(wake)wake();
    }
    void Run(){
        for(;;){
            FolderGalleryResult result;
            std::optional<Location> save;
            bool restore=false;
            {
                std::unique_lock lock(mutex_);
                changed_.wait(lock,[&]{return stopping_||request_||save_;});
                save.swap(save_);
                if (!stopping_ && request_) {
                    result.root=std::move(*request_);
                    request_.reset();
                    result.generation=generation_;
                    restore=restore_;
                } else if (stopping_ && !save) return;
            }
            if (save) {
                // This is a convenience preference. A failed write must not prevent browsing.
                try { SaveLocation(*save); } catch (const std::exception&) {}
            }
            if (!result.generation) continue;
            const auto canceled=[&]{return generation_.load(std::memory_order_relaxed)!=result.generation;};
            try{
                if (restore) {
                    auto previous = ReadLocation();
                    result.root = std::move(previous.root);
                    result.restoredScope = std::move(previous.scope);
                    result.restoredFilmstrip = previous.filmstrip;
                }
                if(result.root.empty())throw std::invalid_argument("Choose a folder or file.");
                std::error_code error;
                auto absolute=fs::absolute(result.root,error);
                if(!error)result.root=absolute.lexically_normal();
                const auto status=fs::status(result.root,error);
                if(error)result.error=error.message();
                else if(fs::is_regular_file(status))result.regularFile=true;
                else if(!fs::is_directory(status))result.error="The selected item is not a folder or file.";
                else {
                    ListFolder(result,canceled);
                    if(canceled())continue;
                    if(!result.entries.empty()){
                        Publish(result);
                        for(auto& item:result.entries){
                            if(canceled())break;
                            try{ReadHeader(item);}
                            catch(const std::bad_alloc&){throw;}
                            catch(const std::exception&){
                                // An unreadable camera header leaves this
                                // photo in the listing with unknown metadata.
                            }
                        }
                    }
                }
            }catch(const std::exception& error){result.error=error.what();}
            if (restore && (result.regularFile || !result.error.empty())) {
                result.root.clear();
                result.regularFile=false;
                result.error.clear();
            }
            result.complete=true;
            if(!canceled())Publish(std::move(result));
        }
    }
    std::atomic<std::uint64_t> generation_{0};
    std::atomic_bool hasReady_{false};
    std::mutex mutex_;
    std::condition_variable changed_;
    std::optional<fs::path> request_;
    std::optional<Location> save_;
    std::optional<FolderGalleryResult> ready_;
    std::function<void()> wake_;
    bool stopping_=false, restore_=false;
    std::thread worker_;
};

FolderGalleryCatalog::FolderGalleryCatalog():impl_(std::make_unique<Impl>()) {}
FolderGalleryCatalog::~FolderGalleryCatalog()=default;
void FolderGalleryCatalog::SetWake(std::function<void()> wake){impl_->SetWake(std::move(wake));}
std::uint64_t FolderGalleryCatalog::Open(fs::path root){return impl_->Request(std::move(root));}
std::uint64_t FolderGalleryCatalog::RestoreLastLocation(){return impl_->Request(fs::path{},true);}
void FolderGalleryCatalog::RememberLocation(fs::path root,fs::path scope,bool filmstrip){
    impl_->Remember(std::move(root),std::move(scope),filmstrip);
}
void FolderGalleryCatalog::Cancel(){impl_->Request(std::nullopt);}
std::optional<FolderGalleryResult> FolderGalleryCatalog::Take(){return impl_->Take();}

} // namespace Stack::BurstEngine
