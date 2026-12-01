#include "OnlineDenoise/Inference.h"
#include "OnlineDenoise/OnlineDenoiseModels.h"
#if defined(_WIN32) && STACK_PUBLIC_DENOISE_HOST
#include "App/AppPaths.h"
#include "OnlineDenoise/HostWire.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#endif

namespace Stack::OnlineDenoise {
#if defined(_WIN32) && STACK_PUBLIC_DENOISE_HOST
namespace {
using namespace Wire;
using Cancel=std::function<bool()>;
bool Canceled(const Cancel& stop){return stop&&stop();}

struct Attributes {
    std::vector<unsigned char> bytes;
    LPPROC_THREAD_ATTRIBUTE_LIST list=nullptr;
    ~Attributes(){if(list)DeleteProcThreadAttributeList(list);}
    bool Inherit(HANDLE* handles,std::size_t size){
        SIZE_T needed=0;
        InitializeProcThreadAttributeList(nullptr,1,0,&needed);
        bytes.resize(needed);
        auto* value=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(bytes.data());
        if(!InitializeProcThreadAttributeList(value,1,0,&needed))return false;
        list=value;
        return UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles,size,nullptr,nullptr)!=FALSE;
    }
};

struct Access {
    std::vector<Handle> leases;
    bool Acquire(const OnlineModel& model,std::string& error){
        for(const auto& file:InstalledArtifactPaths(model)){
            Handle lease(CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL,nullptr));
            if (!lease) {
                error = "The selected denoise model files are unavailable. Open the denoise model "
                    "picker to check or download them.";
                return false;
            }
            leases.push_back(std::move(lease));
        }
        return !leases.empty()&&VerifyInstalledModel(model,error);
    }
};

class Host {
    Handle process_,write_,read_;
    std::string running_,adapter_;
    std::timed_mutex mutex_;
    using Clock = std::chrono::steady_clock;
    static constexpr auto warmInterval = std::chrono::seconds(30);
    Clock::time_point idleDeadline_{};
    PTP_TIMER idleTimer_ = nullptr;

    static void CALLBACK OnIdle(PTP_CALLBACK_INSTANCE, void* context, PTP_TIMER) {
        auto& host = *static_cast<Host*>(context);
        // A request owns this lock throughout initialization and inference. Its
        // completion arms a fresh timer if an earlier callback overlapped it.
        std::unique_lock lock(host.mutex_, std::try_to_lock);
        if (lock && host.process_ && Clock::now() >= host.idleDeadline_) host.Stop();
    }
    void ReleaseAfterIdle() {
        if (!process_) return;
        if (!idleTimer_) { Stop(); return; }
        idleDeadline_ = Clock::now() + warmInterval;
        LARGE_INTEGER due{};
        due.QuadPart = -std::chrono::duration_cast<std::chrono::nanoseconds>(warmInterval).count() / 100;
        FILETIME relative{due.LowPart, static_cast<DWORD>(due.HighPart)};
        SetThreadpoolTimer(idleTimer_, &relative, 0, 0);
    }
    void Stop(){
        write_.Reset();
        if(process_&&WaitForSingleObject(process_.Get(),0)==WAIT_TIMEOUT)
            TerminateProcess(process_.Get(),1);
        read_.Reset();process_.Reset();running_.clear();adapter_.clear();
    }
    bool Receive(Reply& reply,const Cancel& stop,Restormer::DenoiseResult& result,
        TileCounts* counts=nullptr,const TileProgress& progress={}){
        auto nextUpdate=(Clock::time_point::min)();
        LONG lastCompleted=-1;
        for(;;){
            if(Canceled(stop)){
                result.cancelled=true;result.error="RGB denoising canceled.";Stop();return false;
            }
            if(counts && Clock::now()>=nextUpdate) {
                nextUpdate=Clock::now()+std::chrono::milliseconds(200);
                const auto total=InterlockedCompareExchange(&counts->total,0,0);
                const auto completed=InterlockedCompareExchange(&counts->completed,0,0);
                if(total>0 && completed!=lastCompleted && completed<=total) {
                    lastCompleted=completed;
                    progress(completed,total);
                }
            }
            DWORD available=0;
            if(!PeekNamedPipe(read_.Get(),nullptr,0,nullptr,&available,nullptr))break;
            if(available>=sizeof(Reply)){
                if(!Read(read_.Get(),reply))break;
                if(!reply.ok){result.error=std::string(reply.detail,strnlen(reply.detail,sizeof(reply.detail)));return false;}
                return true;
            }
            if(WaitForSingleObject(process_.Get(),20)!=WAIT_TIMEOUT){
                // A model-load failure sends its reason just before exit.
                if(PeekNamedPipe(read_.Get(),nullptr,0,nullptr,&available,nullptr)&&available>=sizeof(Reply))continue;
                break;
            }
        }
        result.error="The RGB denoise helper stopped before completing the request.";Stop();return false;
    }
    bool Launch(bool gpu,const std::wstring& arguments,const Cancel& stop,Restormer::DenoiseResult& result){
        if(Canceled(stop)){result.cancelled=true;result.error="RGB denoising canceled.";return false;}
        const auto exe=AppPaths::GetToolsDirectory()/(gpu?L"GpuModelService":L"ModelService")/
            (gpu?L"StackGpuDenoiseHost.exe":L"StackDenoiseHost.exe");
        auto command=L"\""+exe.wstring()+L"\" "+arguments;
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};
        Handle childRead,childWrite;
        if(!CreatePipe(childRead.Put(),write_.Put(),&security,0)||!CreatePipe(read_.Put(),childWrite.Put(),&security,0)||
            !SetHandleInformation(write_.Get(),HANDLE_FLAG_INHERIT,0)||!SetHandleInformation(read_.Get(),HANDLE_FLAG_INHERIT,0)){
            result.error="Could not open the RGB helper pipes.";Stop();return false;
        }
        Handle diagnostics(CreateFileW(L"NUL",GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,&security,OPEN_EXISTING,0,nullptr));
        HANDLE inherited[]{childRead.Get(),childWrite.Get(),diagnostics.Get()};
        Attributes attributes;
        if(!diagnostics||!attributes.Inherit(inherited,sizeof(inherited))){
            result.error="Could not configure the RGB helper pipes.";Stop();return false;
        }
        STARTUPINFOEXW startup{};startup.StartupInfo.cb=sizeof(startup);
        startup.StartupInfo.dwFlags=STARTF_USESTDHANDLES;startup.lpAttributeList=attributes.list;
        startup.StartupInfo.hStdInput=childRead.Get();startup.StartupInfo.hStdOutput=childWrite.Get();
        startup.StartupInfo.hStdError=diagnostics.Get();
        PROCESS_INFORMATION process{};
        if(!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,TRUE,
            EXTENDED_STARTUPINFO_PRESENT|CREATE_NO_WINDOW|BELOW_NORMAL_PRIORITY_CLASS,nullptr,
            exe.parent_path().c_str(),&startup.StartupInfo,&process)){
            result.error="Could not start the installed Stack RGB denoise helper (Windows error "+
                std::to_string(GetLastError())+").";Stop();return false;
        }
        process_=Handle(process.hProcess);CloseHandle(process.hThread);
        childRead.Reset();childWrite.Reset();
        Reply reply;
        if(!Receive(reply,stop,result)){Stop();return false;}
        if(gpu) {
            adapter_.assign(reply.detail,strnlen(reply.detail,sizeof(reply.detail)));
            if(reply.provider!=HardwareDirectML || adapter_.empty()){
                result.error="The model helper did not confirm hardware DirectML execution.";Stop();return false;
            }
        }
        return true;
    }
    bool Start(const OnlineModel& model,const Cancel& stop,Restormer::DenoiseResult& result){
        if(process_&&running_==model.sha256&&WaitForSingleObject(process_.Get(),0)==WAIT_TIMEOUT){
            // The warm session contains the already verified model. Honor a
            // subsequent uninstall without hashing hundreds of MB per render.
            const auto files=InstalledArtifactPaths(model);
            if(!files.empty()&&std::all_of(files.begin(),files.end(),[](const auto& p){std::error_code ec;return std::filesystem::is_regular_file(p,ec);}))
                return true;
        }
        Stop();
        Access verified;
        if(!verified.Acquire(model,result.error))return false;
        auto quoted=[](const std::wstring& s){
            if(s.find(L'"')!=std::wstring::npos)
                throw std::runtime_error("Unsupported quote in denoise model path or catalog.");
            return L"\""+s+L"\"";
        };
        auto arguments=quoted(InstalledModelPath(model).wstring())+L" "+
            quoted(std::filesystem::u8path(model.inputName).wstring())+L" "+
            quoted(std::filesystem::u8path(model.outputName).wstring())+L" "+
            std::to_wstring(model.tileSize)+L" "+std::to_wstring(model.tileMultiple)+L" "+
            std::to_wstring(model.fixedExtent);
        const bool gpu=model.provider==ModelProvider::DirectML;
        if(gpu) {
            for(const char* axis:model.gpuShapeAxes)
                arguments+=L" "+quoted(std::filesystem::u8path(axis?axis:"").wstring());
            // Preserve the catalog's exact float across process/locale boundaries.
            std::uint32_t sigmaBits=0;
            std::memcpy(&sigmaBits,&model.noiseSigma,sizeof(sigmaBits));
            arguments+=L" "+std::to_wstring(sigmaBits);
        }
        if(!Launch(gpu,arguments,stop,result))return false;
        running_=model.sha256;
        return true;
    }
public:
    Host() : idleTimer_(CreateThreadpoolTimer(OnIdle, this, nullptr)) {}
    ~Host() {
        if (idleTimer_) {
            SetThreadpoolTimer(idleTimer_, nullptr, 0, 0);
            WaitForThreadpoolTimerCallbacks(idleTimer_, TRUE);
            CloseThreadpoolTimer(idleTimer_);
        }
        Stop();
    }
    GpuAdapterStatus Probe(const Cancel& stop) {
        Restormer::DenoiseResult result;
        if(!Launch(true,L"--probe",stop,result))return {false,{},result.error};
        return {true,adapter_,{}};
    }
    Restormer::DenoiseResult Run(const OnlineModel& model,const std::vector<float>& input,
        int width,int height,const Cancel& stop,const TileProgress& progress){
        Restormer::DenoiseResult result;result.modelSha256=model.sha256;result.packageVersion=model.version;
        std::unique_lock<std::timed_mutex> lock(mutex_,std::defer_lock);
        while(!lock.try_lock_for(std::chrono::milliseconds(25))){
            if(Canceled(stop)){result.cancelled=true;result.error="RGB denoising canceled.";return result;}
        }
        struct CompletedRequest {
            Host& host;
            ~CompletedRequest() { host.ReleaseAfterIdle(); }
        } completed{*this};
        if(!Start(model,stop,result))return result;
        const auto bytes=static_cast<std::uint64_t>(input.size())*sizeof(float);
        const auto mappedBytes=bytes+(progress?sizeof(TileCounts):0);
        Handle mapping(CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,
            static_cast<DWORD>(mappedBytes>>32),static_cast<DWORD>(mappedBytes),nullptr));
        ImageView shared(mapping.Get(),static_cast<std::size_t>(mappedBytes));
        if(!shared.data){result.error="Insufficient shared memory for RGB denoising.";return result;}
        std::memcpy(shared.data,input.data(),static_cast<std::size_t>(bytes));
        auto* counts=progress?reinterpret_cast<TileCounts*>(shared.data+input.size()):nullptr;
        if(counts) *counts={0,0};
        HANDLE remote=nullptr;
        if(!DuplicateHandle(GetCurrentProcess(),mapping.Get(),process_.Get(),&remote,0,FALSE,DUPLICATE_SAME_ACCESS)){
            result.error="Could not share the RGB buffer with the model helper.";Stop();return result;
        }
        Request request;request.width=width;request.height=height;request.mapping=reinterpret_cast<std::uintptr_t>(remote);
        if(counts)request.flags=ReportTileProgress;
        if(!Write(write_.Get(),request)){result.error="Could not submit RGB denoising.";Stop();return result;}
        Reply reply;
        try {
            if(!Receive(reply,stop,result,counts,progress)){
                if(model.provider==ModelProvider::DirectML)Stop(); // Release a failed device and its arena.
                return result;
            }
        } catch (...) {
            Stop(); // Retire the pending reply when a caller stops via exception.
            throw;
        }
        result.outputSrgbProxy.assign(shared.data,shared.data+input.size());result.ok=true;
        result.provider=adapter_.empty()?"CPU":"DirectML on "+adapter_;
        result.inferenceMilliseconds=reply.elapsedMs;result.completedTiles=result.totalTiles=reply.tiles;
        return result;
    }
};
}
#endif

GpuAdapterStatus ProbeGpuAdapter(const std::function<bool()>& stop) {
#if defined(_WIN32) && STACK_PUBLIC_DENOISE_HOST
    try { Host probe; return probe.Probe(stop); }
    catch(const std::exception& error) { return {false,{},error.what()}; }
#else
    return {false,{},"The DirectML denoise helper is unavailable in this build."};
#endif
}

Restormer::DenoiseResult Denoise(const RawRecipe::RawRgbDenoiseRecipe& settings,
    const std::vector<float>& input,int width,int height,Restormer::Quality,std::uint64_t,
    const std::function<bool()>& stop,const TileProgress& progress){
    Restormer::DenoiseResult result;
#if defined(_WIN32) && STACK_PUBLIC_DENOISE_HOST
    try{
        const auto* model=FindOnlineModel(settings.modelSha256);
        if(settings.method!=RawRecipe::RawRgbDenoiseMethod::DownloadedRgbV1||
            settings.packageId!=RawRecipe::kDownloadedDenoisePackageId||
            settings.adapterVersion!=RawRecipe::kDownloadedRgbAdapterVersion||
            !model||settings.packageVersion!=model->version){
            result.error="The saved RGB denoiser does not match an available model and version.";return result;
        }
        if(width<1||height<1||width>65535||height>65535||std::uint64_t(width)*height*3!=input.size()){
            result.error="Invalid RGB denoiser image dimensions.";return result;
        }
        if(Canceled(stop)){result.cancelled=true;result.error="RGB denoising canceled.";return result;}
        static Host host;
        return host.Run(*model,input,width,height,stop,progress);
    }catch(const std::exception& error){result.error=error.what();}
#else
    result.error="The RGB denoise helper is unavailable in this build.";
#endif
    return result;
}
} // namespace Stack::OnlineDenoise
