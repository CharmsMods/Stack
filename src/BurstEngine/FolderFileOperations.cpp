#include "FolderFileOperations.h"
#include "LookProjectSession.h"
#include "Persistence/ManagedAssetPaths.h"
#include "Platform/BrowserFileHistory.h"
#include "Raw/RawGalleryInputPolicy.h"

#include <algorithm>
#include <map>
#include <set>
#include <shlobj.h>
#include <tlhelp32.h>
#include <wrl/client.h>

namespace Stack::BurstEngine {
namespace fs=std::filesystem;
namespace {
struct PathLess {
    bool operator()(const fs::path& a,const fs::path& b) const {
        return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_LESS_THAN;
    }
};
using PathSet=std::set<fs::path,PathLess>;

bool Missing(DWORD error) {return error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND;}

// Open through links, so a known project reached through a junction, mapped
// drive, hard link or short filename still protects the selected disk object.
using FileId=std::pair<DWORD,std::uint64_t>;
std::optional<FileId> ExistingFileId(const fs::path& path) {
    Handle file(CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
    if(!file) {
        const auto error=GetLastError();
        if(Missing(error))return {};
        throw std::runtime_error("Could not check the referenced file "+PathText(path)+": "+
            std::error_code(error,std::system_category()).message());
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(file.Get(),&info) || !(info.nFileIndexHigh || info.nFileIndexLow))
        throw std::runtime_error("Could not verify the file identity of "+PathText(path));
    return FileId{info.dwVolumeSerialNumber,(std::uint64_t(info.nFileIndexHigh)<<32)|info.nFileIndexLow};
}

// A headless merge can publish after the folder snapshot without adding a
// recent-project entry. Probe both of Batch's local publication layouts.
void FindSiblingManifests(const fs::path& folder,PathSet& manifests,bool checkOutputFolders) {
    for(const auto& item:fs::directory_iterator(folder)) {
        const auto path=item.path();
        if(!item.is_directory())continue;
        const auto attrs=GetFileAttributesW(path.c_str());
        if(attrs==INVALID_FILE_ATTRIBUTES)throw std::runtime_error("Could not inspect "+PathText(path));
        if(attrs&FILE_ATTRIBUTE_REPARSE_POINT)continue;
        const auto name=path.filename().wstring();
        if(name.find(L"_burst_project")!=std::wstring::npos) {
            const auto manifest=path/L"project.burstproject";
            if(fs::exists(manifest))manifests.insert(manifest);
        } else if(checkOutputFolders && _wcsnicmp(name.c_str(),L"Stack Burst",11)==0) {
            FindSiblingManifests(path,manifests,false);
        }
    }
}

// Folder browsing lists only the requested captures. Check project references
// across the whole catalog root on the file-operation worker, at time of use.
void FindCatalogManifests(const fs::path& root,PathSet& manifests) {
    for(fs::recursive_directory_iterator it(root),end;it!=end;++it) {
        const auto& path=it->path();
        if(it->is_directory()) {
            const auto attrs=GetFileAttributesW(path.c_str());
            if(attrs==INVALID_FILE_ATTRIBUTES)throw std::runtime_error("Could not inspect "+PathText(path));
            if(attrs&FILE_ATTRIBUTE_REPARSE_POINT) {
                it.disable_recursion_pending();
                continue;
            }
            const auto name=RawWorkspace::RawGalleryPathOrderKey(path.filename().u8string());
            if((name=="closet"||name.rfind(".stack-merged-",0)==0)&&Project::IsPhotoCloset(path))
                it.disable_recursion_pending();
        } else if(!_wcsicmp(path.extension().c_str(),L".burstproject") && it->is_regular_file())
            manifests.insert(path);
    }
}

void CheckStackInstances() {
    // The standalone window cannot query another instance's pending imports,
    // linked sources or active jobs.
    Handle processes(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0));
    PROCESSENTRY32W item{};
    item.dwSize=sizeof(item);
    if(!processes || !Process32FirstW(processes.Get(),&item))
        throw std::runtime_error("Could not check which Stack instances are using files.");
    do {
        if(item.th32ProcessID!=GetCurrentProcessId() &&
            (!_wcsicmp(item.szExeFile,L"Stack.exe") || !_wcsicmp(item.szExeFile,L"StackBurst.exe")))
            throw std::runtime_error("Close the other Stack or Stack Burst instance before organizing originals. Its source references are unavailable here.");
    } while(Process32NextW(processes.Get(),&item));
    if(GetLastError()!=ERROR_NO_MORE_FILES)
        throw std::runtime_error("Could not finish checking active Stack instances.");
}

void CheckDirectory(const fs::path& path,PathSet& checked) {
    for(auto parent=path;!parent.empty() && checked.insert(parent).second;parent=parent.parent_path()) {
        const auto attrs=GetFileAttributesW(parent.c_str());
        if(attrs==INVALID_FILE_ATTRIBUTES || !(attrs&FILE_ATTRIBUTE_DIRECTORY) || (attrs&FILE_ATTRIBUTE_REPARSE_POINT))
            throw std::runtime_error("This folder is offline or redirected: "+PathText(parent));
        const auto name=parent.filename().wstring();
        if(!_wcsicmp(name.c_str(),L"Closet") || !_wcsicmp(parent.extension().c_str(),L".stack") ||
            (!_wcsnicmp(name.c_str(),L".stack-merged-",14) && fs::exists(parent/L"workspace.json")) ||
            fs::exists(parent/L"project.burstproject"))
            throw std::runtime_error("Files inside a saved project or managed store cannot be moved.");
        const auto projects=parent/L"Closet"/L"Projects";
        if(fs::exists(projects) && !fs::is_empty(projects))
            throw std::runtime_error("This folder has Stack projects whose source links must be checked in Stack Gallery.");
        if(parent==parent.root_path())break;
    }
}

void CheckSource(const fs::path& path,std::int64_t stamp) {
    const auto attrs=GetFileAttributesW(path.c_str());
    if(attrs==INVALID_FILE_ATTRIBUTES || (attrs&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) ||
       !stamp || fs::last_write_time(path).time_since_epoch().count()!=stamp)
        throw std::runtime_error("The capture changed or is unavailable. Refresh the gallery: "+PathText(path));
}

void CheckShell(HRESULT hr,const char* operation) {
    if(FAILED(hr))throw std::runtime_error(std::string(operation)+" ("+
        std::error_code(static_cast<int>(hr),std::system_category()).message()+")");
}

class ShellApartment {
public:
    ShellApartment() { CheckShell(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED),"Could not initialize Windows recycling"); }
    ~ShellApartment() { CoUninitialize(); }
};

FolderFileResult Recycle(const std::vector<fs::path>& paths,const std::map<fs::path,std::int64_t,PathLess>& stamps) {
    using Microsoft::WRL::ComPtr;
    ShellApartment apartment;
    ComPtr<IShellItem> bin;
    CheckShell(SHGetKnownFolderItem(FOLDERID_RecycleBinFolder,KF_FLAG_DEFAULT,nullptr,IID_PPV_ARGS(&bin)),
               "Could not open the Windows Recycle Bin");
    std::size_t moved=0;
    for(const auto& path:paths) {
        try {
            CheckSource(path,stamps.at(path));
            ComPtr<IShellItem> item,parent,recycled;
            ComPtr<ITransferSource> transfer;
            CheckShell(SHCreateItemFromParsingName(path.c_str(),nullptr,IID_PPV_ARGS(&item)),"Could not open the capture");
            CheckShell(item->GetParent(&parent),"Could not resolve its folder");
            CheckShell(parent->BindToHandler(nullptr,BHID_Transfer,IID_PPV_ARGS(&transfer)),
                       "This folder does not support recoverable recycling");
            // Call only the Shell's recycle verb. No permanent-delete verb or
            // downgrade to SHFileOperation is valid for this operation.
            const HRESULT hr=transfer->RecycleItem(item.Get(),bin.Get(),TSF_NORMAL,&recycled);
            CheckShell(hr,"Windows could not recycle the capture");
            if(!recycled)throw std::runtime_error("Windows did not report a recycled item.");
            ++moved;
        } catch(const std::exception& e) {
            return {moved!=0,std::to_string(moved)+" of "+std::to_string(paths.size())+
                " captures moved to the Recycle Bin. Stopped at "+PathText(path)+". "+e.what()};
        }
    }
    return {true,std::to_string(moved)+(moved==1?" capture":" captures")+
        " moved to the Windows Recycle Bin. Use Restore there to return each file to its original folder."};
}
}

FolderFileResult OrganizeFolderCaptures(const FolderMoveRequest& request) {
    const auto& catalog=*request.catalog;
    if(request.paths.empty() || catalog.root.empty() || !catalog.error.empty())
        throw std::runtime_error("Refresh the gallery before organizing captures.");
    CheckStackInstances();
    if(GetDriveTypeW(catalog.root.root_path().c_str())!=DRIVE_FIXED)
        throw std::runtime_error("Organizing originals here requires a local fixed drive.");
    const auto relative=request.parent.lexically_relative(catalog.root);
    if(relative.empty() || *relative.begin()==L"..")throw std::runtime_error("Choose a folder in the source gallery.");
    const PathSet selected(request.paths.begin(),request.paths.end());
    std::map<fs::path,std::int64_t,PathLess> stamps;
    for(const auto& entry:catalog.entries)
        if(selected.count(entry.path))stamps.emplace(entry.path,entry.modifiedTicks);
    if(stamps.size()!=request.paths.size())
        throw std::runtime_error("The selected items no longer match this gallery. Refresh and select them again.");
    PathSet checked;
    CheckDirectory(request.parent,checked);
    PathSet sourceFolders;
    for(const auto& path:request.paths) {
        if(!RawWorkspace::IsGalleryRawPath(path) || !path.is_absolute() || path!=path.lexically_normal())
            throw std::runtime_error("Only original captures in this gallery can be organized.");
        CheckDirectory(path.parent_path(),checked);
        sourceFolders.insert(path.parent_path());
        CheckSource(path,stamps.at(path));
    }
    PathSet refs;
    const auto protect=[&](const std::vector<fs::path>& paths) {
        for(const auto& path:paths)refs.insert(path.lexically_normal());
    };
    protect(request.protectedPaths);
    const auto saved=ReadSavedLookReferences();
    protect(saved.paths);
    PathSet manifests(saved.manifests.begin(),saved.manifests.end());
    FindCatalogManifests(catalog.root,manifests);
    for(const auto& folder:sourceFolders)FindSiblingManifests(folder,manifests,true);
    for(const auto& manifest:manifests) {
        if(!fs::exists(manifest))continue;
        try {
            const auto project=OpenLookProject(manifest);
            protect(project.sources);
            protect(project.outputs);
        } catch(const std::exception& e) {
            throw std::runtime_error("Could not check saved project "+PathText(manifest)+": "+e.what());
        }
    }
    for(const auto& path:request.paths)
        if(refs.count(path))throw std::runtime_error("A project or job references "+PathText(path)+". Its location is protected.");
    if(!refs.empty()) {
        std::set<FileId> protectedIds;
        for(const auto& ref:refs)
            if(const auto id=ExistingFileId(ref))protectedIds.insert(*id);
        for(const auto& path:request.paths) {
            const auto id=ExistingFileId(path);
            if(!id)throw std::runtime_error("The capture is no longer available: "+PathText(path));
            if(protectedIds.count(*id))throw std::runtime_error("A project or job references "+PathText(path)+" through another file path.");
        }
    }
    // Recheck after inspecting potentially slow project storage.
    CheckStackInstances();
    if(!request.newFolder)return Recycle(request.paths,stamps);

    BrowserFiles::History history;
    const BrowserFiles::Request move{BrowserFiles::Action::MoveImagesToNewFolder,
                                     request.parent,request.paths,*request.newFolder};
    const auto result=history.Run(move,[&](const fs::path& path,bool) {
        const auto captured=stamps.find(path);
        if(captured!=stamps.end())CheckSource(path,captured->second);
        return refs.count(path)!=0;
    });
    if(!result.message.empty()) {
        std::string detail=result.message;
        for(const auto& change:result.changes) {
            if(change.kind==BrowserFiles::Change::Kind::Move)
                detail+="\nMoved "+PathText(change.from)+" to "+PathText(change.to);
        }
        return {!result.changes.empty(),std::move(detail)};
    }
    return {!result.changes.empty(),std::to_string(request.paths.size())+(request.paths.size()==1?" capture":" captures")+" moved to "+
        PathText(request.parent/TextPath(*request.newFolder))+"."};
}
}
