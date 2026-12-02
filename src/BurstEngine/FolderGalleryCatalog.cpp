#include "FolderGalleryCatalog.h"
#include "GalleryLocationPreferences.h"
#include "FolderGalleryGrouping.h"
#include "ThumbnailDng.h"
#include <set>
#include "Persistence/BracketDngMaster.h"
#include "Persistence/ManagedAssetPaths.h"
#include "Raw/RawGalleryInputPolicy.h"
#include "Raw/RawLoader.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <new>
#include <stdexcept>
#include <thread>

namespace Stack::BurstEngine {
namespace fs=std::filesystem;
namespace {

void AddDenoiseOutput(FolderGalleryResult& result,const fs::directory_entry& entry) {
    FolderGalleryEntry item;
    item.path=entry.path();
    item.relativePath=item.path.lexically_relative(result.root);
    std::error_code ec;
    item.bytes=entry.file_size(ec);
    if(ec) item.bytes=0;
    if(result.denoisePositions.emplace(item.path,result.denoisedFiles.size()).second)
        result.denoisedFiles.push_back(std::move(item));
}

bool ListDirectory(FolderGalleryResult& result,const fs::path& folder,std::vector<fs::path>* children,
                   const std::function<bool()>& canceled,std::set<fs::path>& projectPaths) {
    const auto fileAnchor=fs::file_time_type::clock::now();
    const auto systemAnchor=std::chrono::system_clock::now();
    std::error_code enumerationError;
    bool inspected=true;
    for(fs::directory_iterator it(folder,enumerationError),end;it!=end&&!enumerationError;it.increment(enumerationError)){
        if(canceled())return false;
        const auto& entry=*it;
        const auto& path=entry.path();
        std::error_code error;
        if(entry.is_directory(error)){
            const auto attributes=GetFileAttributesW(path.c_str());
            if(attributes==INVALID_FILE_ATTRIBUTES){inspected=false;continue;}
            if(attributes&FILE_ATTRIBUTE_REPARSE_POINT)continue;
            const auto name=RawWorkspace::RawGalleryPathOrderKey(path.filename().u8string());
            if(name.find("_burst_project")!=std::string::npos)
                projectPaths.insert(path/L"project.burstproject");
            else if(name.rfind("stack burst",0)==0 && !children) {
                // The default merge location has one directory per saved set.
                std::error_code ec;
                for(fs::directory_iterator sub(path,ec),end;sub!=end && !ec;sub.increment(ec)) {
                    if(canceled()) return false;
                    if(RawWorkspace::RawGalleryPathOrderKey(sub->path().filename().u8string()).find("_burst_project")!=std::string::npos)
                        projectPaths.insert(sub->path()/L"project.burstproject");
                    else if(_wcsicmp(sub->path().extension().c_str(),L".dng")==0 && IsSinglePhotoDenoiseDng(sub->path()))
                        AddDenoiseOutput(result,*sub);
                }
            }
            if(!children) continue;
            if((name=="closet"||name.rfind(".stack-merged-",0)==0)&&Project::IsPhotoCloset(path))continue;
            children->push_back(path);
            continue;
        }
        if(error){inspected=false;continue;}
        if(_wcsicmp(path.extension().c_str(),L".burstproject")==0) projectPaths.insert(path);
        if(!RawWorkspace::IsGalleryRawPath(path)||!entry.is_regular_file(error))continue;
        if(_wcsicmp(path.extension().c_str(),L".dng")==0){
            if(IsSinglePhotoDenoiseDng(path)) {
                AddDenoiseOutput(result,entry);
                continue;
            }
            const auto marker=Project::DngMaster::ReadMetadata(path);
            if(marker.is_object()&&marker.contains("resultId")&&marker["resultId"].is_string())continue;
        }
        FolderGalleryEntry item;
        item.path=path;
        item.relativePath=path.lexically_relative(result.root);
        item.relativeKey=RawWorkspace::RawGalleryPathOrderKey(item.relativePath.generic_u8string());
        item.bytes=entry.file_size(error);
        if(error) item.bytes=0;
        const auto modified=entry.last_write_time(error);
        if(!error){
            item.modifiedTicks=modified.time_since_epoch().count();
            const auto time=systemAnchor+std::chrono::duration_cast<std::chrono::system_clock::duration>(modified-fileAnchor);
            item.modified=std::chrono::duration_cast<std::chrono::seconds>(time.time_since_epoch()).count();
        }
        result.entries.push_back(std::move(item));
    }
    if(enumerationError && folder==result.root)
        throw fs::filesystem_error("Could not list folder",folder,enumerationError);
    return inspected && !enumerationError;
}

void SortListing(FolderGalleryResult& result){
    std::sort(result.entries.begin(),result.entries.end(),[](const auto& a,const auto& b){
        return a.relativeKey!=b.relativeKey?a.relativeKey<b.relativeKey:a.relativePath<b.relativePath;
    });
}
void ReadHeader(FolderGalleryEntry& item){
    Raw::RawMetadata metadata;
    if(!Raw::RawLoader::LoadMetadata(item.path.u8string(),metadata))return;
    if(metadata.hasCaptureTimestamp)item.captured=metadata.captureTimestamp;
    item.width=static_cast<unsigned>(std::max(0,metadata.visibleWidth));
    item.height=static_cast<unsigned>(std::max(0,metadata.visibleHeight));
    auto info=std::make_shared<CaptureProperties>();
    info->make=std::move(metadata.cameraMake);
    info->model=std::move(metadata.cameraModel);
    info->lens=std::move(metadata.lensModel);
    if(metadata.hasIsoSpeed) info->iso=metadata.isoSpeed;
    if(metadata.hasExposureTime) info->shutter=metadata.exposureTimeSeconds;
    if(metadata.hasApertureFNumber) info->aperture=metadata.apertureFNumber;
    if(metadata.hasFocalLength) info->focal=metadata.focalLengthMm;
    item.properties=std::move(info);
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
    std::uint64_t Request(std::optional<fs::path> root, bool include=false,bool restore=false){
        std::lock_guard lock(mutex_);
        const auto id=++generation_;
        request_=std::move(root);
        restore_=restore;
        include_=include;
        ready_.reset();
        hasReady_=false;
        changed_.notify_one();
        return id;
    }
    GalleryLocationPreferences preferences;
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
    void ReadFolder(FolderGalleryResult& result,bool include,const std::function<bool()>& canceled){
        std::vector<fs::path> children;
        std::set<fs::path> projectPaths;
        bool inspected=ListDirectory(result,result.root,include ? &children : nullptr,canceled,projectPaths);
        if(canceled())return;
        SortListing(result);
        if(!children.empty()){
            Publish(result);
            while(!children.empty()){
                auto next=std::move(children.back());
                children.pop_back();
                if(!ListDirectory(result,next,&children,canceled,projectPaths))inspected=false;
                if(canceled())return;
            }
            SortListing(result);
        }
        result.allDescendantsListed=include && inspected;
        if(!result.entries.empty() || !projectPaths.empty() || !result.denoisedFiles.empty()){
            Publish(result);
            for(const auto& path:projectPaths) {
                if(canceled()) return;
                try { result.savedProjects.emplace_back(ReadLookProjectSummary(path)); }
                catch(const std::bad_alloc&) { throw; }
                catch(const std::exception&) { continue; }
            }
            for(auto& output:result.denoisedFiles) {
                if(canceled()) return;
                ReadHeader(output);
            }
            for(auto& item:result.entries){
                if(canceled())return;
                try{ReadHeader(item);}
                catch(const std::bad_alloc&){throw;}
                catch(const std::exception&){
                    // An unreadable camera header leaves this photo in the listing.
                }
            }
            if(result.entries.size()>=2 && !canceled()) {
                Publish(result); // Headers and saved projects are usable during similarity indexing.
                result.automaticGroups=BuildFolderGalleryGroups(result,canceled);
            }
        }
    }
    void Run(){
        std::optional<GalleryLocation> startup;
        for(;;){
            FolderGalleryResult result;
            bool restore=false,include=false;
            {
                std::unique_lock lock(mutex_);
                changed_.wait(lock,[&]{return stopping_||request_;});
                if(stopping_)return;
                result.root=std::move(*request_);
                request_.reset();
                result.generation=generation_;
                restore=restore_;
                include=include_;
            }
            const auto canceled=[&]{return generation_.load(std::memory_order_relaxed)!=result.generation;};
            try{
                if(!startup)startup=GalleryLocationPreferences::Read();
                result.restoredFilmstrip=startup->filmstrip;
                result.restoredProperties=startup->properties;
                if(restore && !startup->folder.empty()){
                    result.root=startup->folder;
                    result.locationOnly=true;
                    Publish(result);
                    result.locationOnly=false;
                    if(canceled())continue;
                }
                if(result.root.empty())throw std::invalid_argument("Choose a folder or file.");
                std::error_code error;
                auto absolute=fs::absolute(result.root,error);
                if(!error)result.root=absolute.lexically_normal();
                const auto status=fs::status(result.root,error);
                if(error)result.error=error.message();
                else if(fs::is_regular_file(status))result.regularFile=true;
                else if(!fs::is_directory(status))result.error="The selected item is not a folder or file.";
                else ReadFolder(result,include,canceled);
            }catch(const std::exception& error){result.error=error.what();}
            if(restore && (result.regularFile || !result.error.empty())){
                result.root.clear();
                result.entries.clear();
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
    std::optional<FolderGalleryResult> ready_;
    std::function<void()> wake_;
    bool stopping_=false, restore_=false, include_=false;
    std::thread worker_;
};

FolderGalleryCatalog::FolderGalleryCatalog():impl_(std::make_unique<Impl>()) {}
FolderGalleryCatalog::~FolderGalleryCatalog()=default;
void FolderGalleryCatalog::SetWake(std::function<void()> wake){impl_->SetWake(std::move(wake));}
std::uint64_t FolderGalleryCatalog::Open(fs::path root,bool include){return impl_->Request(std::move(root),include);}
std::uint64_t FolderGalleryCatalog::RestoreLastLocation(){return impl_->Request(fs::path{},false,true);}
void FolderGalleryCatalog::RememberFolder(fs::path root){impl_->preferences.RememberFolder(std::move(root));}
void FolderGalleryCatalog::RememberProperties(bool visible){impl_->preferences.RememberProperties(visible);}
void FolderGalleryCatalog::RememberMode(bool filmstrip){impl_->preferences.RememberMode(filmstrip);}
void FolderGalleryCatalog::Cancel(){impl_->Request(std::nullopt);}
std::optional<FolderGalleryResult> FolderGalleryCatalog::Take(){return impl_->Take();}

} // namespace Stack::BurstEngine
