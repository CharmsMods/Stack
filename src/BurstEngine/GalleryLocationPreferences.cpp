#include "GalleryLocationPreferences.h"
#include "App/AppPaths.h"
#include "Protocol.h"
#include <fstream>

namespace Stack::BurstEngine {
namespace fs=std::filesystem;
namespace {
fs::path LocationFile() {
    return AppPaths::GetRuntimeLayout().localDataDirectory/L"Burst"/L"gallery-location.json";
}

GalleryLocation ReadFile(const fs::path& file) {
    if (!fs::exists(file) || fs::file_size(file)>256*1024) return {};
    std::ifstream input(file,std::ios::binary);
    const auto saved=Json::parse(input,nullptr,false);
    if (!saved.is_object() || saved.value("version",0)!=1) return {};
    auto folder=TextPath(saved.value("root",std::string{}));
    if (!folder.is_absolute()) folder.clear();
    // Older versions stored the browsed subfolder relative to a catalog root.
    const auto scope=TextPath(saved.value("scope",std::string{})).lexically_normal();
    if (!folder.empty() && !scope.empty() && !scope.has_root_path() && *scope.begin()!=L"..")
        folder=(folder/scope).lexically_normal();
    return {std::move(folder),saved.value("filmstrip",false),saved.value("properties",true)};
}

void UpdateFile(const std::optional<fs::path>& folder,std::optional<bool> mode, std::optional<bool> properties) {
    Handle mutex(CreateMutexW(nullptr,FALSE,L"Local\\Stack.Burst.GalleryLocation"));
    const auto acquired=mutex ? WaitForSingleObject(mutex.Get(),2000) : WAIT_FAILED;
    if (acquired!=WAIT_OBJECT_0 && acquired!=WAIT_ABANDONED) return;
    struct Release { HANDLE handle; ~Release(){ ReleaseMutex(handle); } } release{mutex.Get()};
    const auto file=LocationFile();
    auto saved=ReadFile(file);
    // Another Burst window may have changed the other field since launch.
    if ((!folder || *folder==saved.folder) && (!mode || *mode==saved.filmstrip) && (!properties || *properties==saved.properties)) return;
    if (folder) saved.folder=*folder;
    if (mode) saved.filmstrip=*mode;
    if (properties) saved.properties=*properties;
    fs::create_directories(file.parent_path());
    const auto temp=file.parent_path()/(UniqueId()+".tmp");
    try {
        std::ofstream out(temp,std::ios::binary);
        out<<Json{{"version",1},{"root",PathText(saved.folder)},{"filmstrip",saved.filmstrip},{"properties",saved.properties}}.dump();
        out.close();
        if (!out || !MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Could not save Burst gallery preferences.");
    } catch (...) {
        std::error_code ignored;
        fs::remove(temp,ignored);
        throw;
    }
}
}

GalleryLocation GalleryLocationPreferences::Read() {
    try { return ReadFile(LocationFile()); } catch (const std::exception&) { return {}; }
}
GalleryLocationPreferences::~GalleryLocationPreferences() {
    if (!worker_.joinable()) return;
    { std::lock_guard lock(mutex_); stop_=true; }
    changed_.notify_one();
    worker_.join();
}
void GalleryLocationPreferences::RememberFolder(fs::path folder) {
    if (folder.is_absolute()) Queue(std::move(folder),{});
}
void GalleryLocationPreferences::RememberMode(bool filmstrip) {
    Queue({},filmstrip);
}
void GalleryLocationPreferences::RememberProperties(bool visible) { Queue({},{},visible); }
void GalleryLocationPreferences::Queue(std::optional<fs::path> folder,std::optional<bool> mode, std::optional<bool> properties) {
    std::lock_guard lock(mutex_);
    if (folder) folder_=std::move(folder);
    if (mode) mode_=mode;
    if (properties) properties_=properties;
    if (!worker_.joinable()) worker_=std::thread([this]{Write();});
    changed_.notify_one();
}
void GalleryLocationPreferences::Write() {
    for (;;) {
        std::optional<fs::path> folder;
        std::optional<bool> mode, properties;
        {
            std::unique_lock lock(mutex_);
            changed_.wait(lock,[&]{return stop_||folder_||mode_||properties_;});
            if (!folder_ && !mode_ && !properties_) return;
            folder.swap(folder_);
            mode.swap(mode_);
            properties.swap(properties_);
        }
        try { UpdateFile(folder,mode,properties); } catch (const std::exception&) {
            // Browsing and selection remain available in a read-only user profile.
        }
    }
}
}
