#include "OnlineModelAssets.h"
#include "Async/TaskSystem.h"
#include "ThirdParty/json.hpp"
#include <windows.h>
#include <winhttp.h>
#include <array>
#include <atomic>
#include <fstream>
#include <mutex>

namespace Stack::OnlineDenoise {
namespace fs=std::filesystem;
namespace {
struct Slot {
    std::mutex mutex;
    OnlineModelDownloadStatus status;
    std::atomic<bool> canceled{false};
    std::atomic<std::uint64_t> revision{0};
};
std::shared_ptr<Slot> ModelSlot(std::string_view sha) {
    static const auto slots=[] {
        std::vector<std::shared_ptr<Slot>> result;
        for (const auto& model : Models()) {
            auto slot=std::make_shared<Slot>(); slot->status.total=model.bytes;
            result.push_back(std::move(slot));
        }
        return result;
    }();
    const auto& catalog=Models();
    for (std::size_t i=0;i<catalog.size();++i) if (catalog[i].sha256==sha) return slots[i];
    return {};
}
bool Active(DownloadState state) {
    return state==DownloadState::Checking || state==DownloadState::Downloading || state==DownloadState::Verifying;
}
void SetState(Slot& slot,DownloadState state,std::string detail={}) {
    std::lock_guard<std::mutex> lock(slot.mutex);
    slot.status.state=state; slot.status.detail=std::move(detail);
}

struct InternetHandle {
    HINTERNET value;
    explicit InternetHandle(HINTERNET handle):value(handle){}
    ~InternetHandle(){ if(value) WinHttpCloseHandle(value); }
    InternetHandle(const InternetHandle&)=delete;
    InternetHandle& operator=(const InternetHandle&)=delete;
};

bool Transfer(const ModelAsset& asset,const fs::path& target,Slot& slot,std::string& error) {
    URL_COMPONENTS parts{}; parts.dwStructSize=sizeof(parts);
    parts.dwHostNameLength=parts.dwUrlPathLength=parts.dwExtraInfoLength=DWORD(-1);
    if (!WinHttpCrackUrl(asset.url,0,0,&parts) || parts.nScheme!=INTERNET_SCHEME_HTTPS) {
        error="The model download address is invalid."; return false;
    }
    const std::wstring host(parts.lpszHostName,parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath,parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength) path.append(parts.lpszExtraInfo,parts.dwExtraInfoLength);
    InternetHandle session(WinHttpOpen(L"Stack Model Downloader",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0));
    if (!session.value) { error="Windows could not start a network connection."; return false; }
    WinHttpSetTimeouts(session.value,5000,10000,10000,15000);
    InternetHandle connection(WinHttpConnect(session.value,host.c_str(),parts.nPort,0));
    InternetHandle request(connection.value?WinHttpOpenRequest(connection.value,L"GET",path.c_str(),nullptr,
        WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE):nullptr);
    if (!request.value || !WinHttpSendRequest(request.value,WINHTTP_NO_ADDITIONAL_HEADERS,0,
        WINHTTP_NO_REQUEST_DATA,0,0,0) || !WinHttpReceiveResponse(request.value,nullptr)) {
        error="The model publisher could not be reached (Windows error "+std::to_string(GetLastError())+").";
        return false;
    }
    DWORD status=0, length=sizeof(status);
    if (!WinHttpQueryHeaders(request.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,&status,&length,WINHTTP_NO_HEADER_INDEX) || status!=200) {
        error="The model publisher returned HTTP "+std::to_string(status)+"."; return false;
    }
    std::ofstream out(target,std::ios::binary|std::ios::trunc);
    if (!out) { error="Could not write to the user model folder."; return false; }
    std::array<char,64*1024> buffer{};
    std::uint64_t received=0;
    while (!slot.canceled.load()) {
        DWORD count=0;
        if (!WinHttpReadData(request.value,buffer.data(),DWORD(buffer.size()),&count)) {
            error="The model download was interrupted."; return false;
        }
        if (!count) break;
        if (count>asset.transferBytes-received) { error="The download exceeded its published size."; return false; }
        if (!out.write(buffer.data(),count)) { error="The user model folder could not be written."; return false; }
        received+=count;
        std::lock_guard<std::mutex> lock(slot.mutex);
        slot.status.downloaded+=count;
    }
    out.close();
    if (slot.canceled.load()) return false;
    if (!out || received!=asset.transferBytes) { error="The model download was incomplete."; return false; }
    return true;
}

struct Staging {
    fs::path root;
    const std::vector<ModelAsset>& assets;
    ~Staging() {
        if (root.empty()) return;
        std::error_code ec;
        for (const auto& asset:assets) fs::remove(root/asset.file,ec);
        fs::remove(root/"archive.part",ec);
        fs::remove(root/"source.json",ec);
        fs::remove(root,ec);
    }
    bool Create(const fs::path& parent) {
        static std::atomic<unsigned> serial{0};
        std::error_code ec;
        fs::create_directories(parent,ec);
        if (ec) return false;
        for (int i=0;i<8;++i) {
            auto candidate=parent/(L".install-"+std::to_wstring(GetCurrentProcessId())+L"-"+
                std::to_wstring(GetTickCount64())+L"-"+std::to_wstring(++serial));
            if (fs::create_directory(candidate,ec)) { root=std::move(candidate); return true; }
            if (ec && ec!=std::errc::file_exists) break;
        }
        return false;
    }
};

bool Receipt(const OnlineModel& model,const Staging& stage) {
    nlohmann::json files=nlohmann::json::array();
    for (const auto& asset:stage.assets) files.push_back({
        {"name",asset.file},{"bytes",asset.bytes},{"sha256",asset.sha256},
        {"download",fs::path(asset.url).u8string()},{"downloadSha256",asset.transferSha256}});
    const nlohmann::json data={{"name",model.name},{"version",model.version},{"graphSha256",model.sha256},
        {"source",model.source},{"attribution",model.attribution},{"license",model.license},
        {"licenseSource",model.licenseUrl},{"files",std::move(files)}};
    std::ofstream out(stage.root/"source.json",std::ios::binary);
    out<<data.dump(2)<<'\n';out.close();return bool(out);
}

bool Publish(const Staging& stage,const fs::path& root,std::string& error) {
    // Readers see the complete verified directory in a single rename.
    if (MoveFileExW(stage.root.c_str(),root.c_str(),MOVEFILE_WRITE_THROUGH)) return true;
    std::error_code ec;
    if (fs::is_directory(root,ec)) {
        // Concurrent installs or repair: this directory is keyed by the graph
        // digest, so all valid files for it are identical. Publish graph last.
        const auto promote=[&](const char* name) {
            return MoveFileExW((stage.root/name).c_str(),(root/name).c_str(),
                               MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
        };
        bool ok=promote("source.json")!=FALSE;
        for (auto it=stage.assets.rbegin();ok && it!=stage.assets.rend();++it) {
            if (VerifyModelFile(root/it->file,it->bytes,it->sha256,{},error)) continue;
            ok=promote(it->file)!=FALSE;
        }
        if (ok) return true;
    }
    error="Could not install the model in the user model folder.";return false;
}

bool Install(const OnlineModel& model,Slot& slot,std::string& error) {
    const auto file=InstalledModelPath(model);
    if (file.empty()) { error="The user model folder is unavailable.";return false; }
    const auto root=file.parent_path();
    Staging stage{{},ModelAssets(model)};
    if (!stage.Create(root.parent_path())) { error="Could not create the user model folder.";return false; }
    const auto canceled=[&]{return slot.canceled.load();};
    for (const auto& asset:stage.assets) {
        if (canceled()) return false;
        const bool archived=*asset.archiveMember!='\0';
        const auto installed=stage.root/asset.file;
        const auto downloaded=archived?stage.root/"archive.part":installed;
        SetState(slot,DownloadState::Downloading);
        if (!Transfer(asset,downloaded,slot,error)) return false;
        SetState(slot,DownloadState::Verifying);
        if (!VerifyModelFile(downloaded,asset.transferBytes,asset.transferSha256,canceled,error)) return false;
        if (archived) {
            if (!ExtractModelMember(asset,downloaded,installed,canceled,error) ||
                !VerifyModelFile(installed,asset.bytes,asset.sha256,canceled,error)) return false;
            std::error_code ec;fs::remove(downloaded,ec);
            if (ec) {error="Could not finish unpacking the model.";return false;}
        }
    }
    if (canceled()) return false;
    if (!Receipt(model,stage)) {error="Could not save the model attribution and receipt.";return false;}
    return Publish(stage,root,error);
}

bool Start(const OnlineModel& candidate,bool install,bool force) {
    const auto* model=FindOnlineModel(candidate.sha256);
    auto slot=ModelSlot(candidate.sha256);
    if (!model || !slot) return false;
    {
        std::lock_guard<std::mutex> lock(slot->mutex);
        const auto state=slot->status.state;
        if (Active(state) || (install && state==DownloadState::Installed) ||
            (!install && !force && state!=DownloadState::Unchecked)) return false;
        slot->canceled.store(false);
        slot->status={install?DownloadState::Downloading:DownloadState::Checking,0,model->bytes,{}};
    }
    const bool queued=Async::TaskSystem::Get().Submit(install?"Download denoise model":"Check denoise model",
        [slot,model,install] {
            try {
                std::string error;
                if (!install) {
                    const auto file=InstalledModelPath(*model);
                    std::error_code ec;
                    if (!file.empty() && !fs::exists(file,ec) && !ec) {SetState(*slot,DownloadState::Missing);return;}
                }
                const bool ok=install?Install(*model,*slot,error):VerifyInstalledModel(*model,error);
                if (ok) {
                    if (install) slot->revision.fetch_add(1);
                    std::lock_guard<std::mutex> lock(slot->mutex);
                    slot->status={DownloadState::Installed,model->bytes,model->bytes,{}};
                } else if (slot->canceled.load()) SetState(*slot,DownloadState::Canceled);
                else SetState(*slot,DownloadState::Failed,std::move(error));
            } catch (const std::exception& e) {
                SetState(*slot,DownloadState::Failed,e.what());
            }
        });
    if (!queued) SetState(*slot,DownloadState::Failed,"The model worker is unavailable.");
    return queued;
}
} // namespace

OnlineModelDownloadStatus GetOnlineModelStatus(const OnlineModel& model) {
    const auto slot=ModelSlot(model.sha256);
    if (!slot) return {};
    std::lock_guard<std::mutex> lock(slot->mutex);return slot->status;
}
void InspectOnlineModel(const OnlineModel& model,bool force) { Start(model,false,force); }
bool DownloadOnlineModel(const OnlineModel& model) { return Start(model,true,false); }
void CancelOnlineModelDownload(const OnlineModel& model) {
    const auto slot=ModelSlot(model.sha256);
    if (slot) slot->canceled.store(true);
}
std::uint64_t InstallationRevision(std::string_view sha256) {
    const auto slot=ModelSlot(sha256);
    return slot?slot->revision.load():0;
}
} // namespace Stack::OnlineDenoise
