#include "Standalone.h"
#include "ModelCommands.h"
#include "LaunchInput.h"
#include "LookProject.h"
#include "LookPreset.h"
#include "Window.h"
#include "Batch.h"
#include "Protocol.h"
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <mutex>

namespace Stack::BurstEngine {
namespace {
std::atomic<bool> interrupted{false};
BOOL WINAPI Interrupt(DWORD event){if(event==CTRL_C_EVENT||event==CTRL_BREAK_EVENT){interrupted=true;return TRUE;}return FALSE;}
struct ComScope {
    HRESULT result=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    ~ComScope(){if(SUCCEEDED(result))CoUninitialize();}
};
bool Headless(int argc,wchar_t** argv){
    if(argc<2) return false;
    const std::wstring_view command=argv[1];
    return command==L"--analyze" || command==L"--batch" || command==L"--models" ||
        command==L"--denoise" || command==L"--export-project";
}
BatchOptions ReadOptions(const Json& json){
    BatchOptions result;
    if(json.contains("outputFormats")){
        if(!json.at("outputFormats").is_array())throw std::runtime_error("outputFormats must be an array of format names.");
        result.formats.clear();for(const auto& format:json.at("outputFormats")){
            if(format=="dng")result.formats.push_back(Output::Format::Dng);
            else if(format=="tiff")result.formats.push_back(Output::Format::Tiff16);
            else if(format=="jpeg")result.formats.push_back(Output::Format::Jpeg);
            else if(format=="png")result.formats.push_back(Output::Format::Png);
            else if(format=="adaptive-jpeg")result.formats.push_back(Output::Format::AdaptiveJpeg);
            else if(format=="hdr-png")result.formats.push_back(Output::Format::HdrPng);
            else if(format=="edited-dng")result.formats.push_back(Output::Format::EditedDng);
            else throw std::runtime_error("Supported formats: dng, edited-dng, tiff, jpeg, png, hdr-png, adaptive-jpeg.");
        }
    }
    const auto destination=json.value("destination",std::string("folder"));
    const auto combining=json.value("captureCombining",std::string("auto"));
    if(combining!="auto"&&combining!="gpu")
        throw std::runtime_error("captureCombining must be auto or gpu. GPU processing is required; CPU mode is not supported.");
    result.preferGpuCombining=true;
    result.aiAlignment=json.value("aiAlignment",false);
    result.autoResolution=json.value("autoResolution",false);
    if(json.contains("clippedHighlights") && !Raw::Bracketing::ParseClippedHighlightMode(
            json.at("clippedHighlights").get<std::string>(),result.clippedHighlights))
        throw std::runtime_error("clippedHighlights must be smooth-white or estimate-color.");
    if(json.contains("directionalDenoise"))result.smoothing=json.at("directionalDenoise").get<bool>()?
        Raw::Bracketing::BurstSmoothing::All:Raw::Bracketing::BurstSmoothing::Off;
    result.reviewOnly=json.value("reviewOnly",false);
    if(json.contains("smoothing")){
        static const std::map<std::string,Raw::Bracketing::BurstSmoothing> modes{
            {"off",Raw::Bracketing::BurstSmoothing::Off},{"sr-only",Raw::Bracketing::BurstSmoothing::SuperResolutionOnly},
            {"all",Raw::Bracketing::BurstSmoothing::All},{"adaptive",Raw::Bracketing::BurstSmoothing::NoiseAdaptive}};
        const auto mode=modes.find(json.at("smoothing").get<std::string>());
        if(mode==modes.end())throw std::runtime_error("Unknown burst smoothing option.");
        result.smoothing=mode->second;
    }
    if(destination=="beside")result.location=OutputLocation::BesideOriginals;
    else if(destination!="folder")throw std::runtime_error("Destination must be beside or folder.");
    if(result.formats.empty())throw std::runtime_error("Choose at least one output format.");return result;
}
Json Summary(const SelectionResult& plan){
    Json value={{"type","selection"},{"canceled",plan.canceled},{"error",plan.error},{"sets",Json::array()},{"skipped",Json::array()}};
    for(const auto& set:plan.bursts){Json files=Json::array();for(const auto& source:set.sources)files.push_back(PathText(source.path));
        value["sets"].push_back({{"name",set.name},{"identity",set.identity},{"parent",PathText(set.parentDirectory)},{"files",files}});}
    for(const auto& skip:plan.skipped)value["skipped"].push_back({{"path",PathText(skip.path)},{"message",skip.message}});
    return value;
}
std::filesystem::path ManifestPath(const std::filesystem::path& manifest,const std::string& value) {
    if(value.empty() || value.find('\0')!=std::string::npos)throw std::runtime_error("An export path is missing or invalid.");
    auto path=TextPath(value);
    return std::filesystem::absolute(path.is_absolute()?path:manifest.parent_path()/path).lexically_normal();
}
int ExportProjectCommand(const std::filesystem::path& manifestPath,const Json& manifest) {
    const auto formats=manifest.contains("outputFormats")?ReadOptions(manifest).formats:
        std::vector<Output::Format>{Output::Format::AdaptiveJpeg};
    auto project=OpenLookProject(ManifestPath(manifestPath,manifest.at("project").get<std::string>()));
    const auto folder=manifest.contains("outputFolder") ? ManifestPath(manifestPath,manifest.at("outputFolder").get<std::string>()) :
        project.manifest.parent_path().parent_path();
    std::filesystem::create_directories(folder);
    auto operation=DefaultLookOperation();operation.shouldCancel=[]{return interrupted.load();};
    if(manifest.contains("preset")){
        const auto path=ManifestPath(manifestPath,manifest.at("preset").get<std::string>());
        const auto preview=LoadLookPreview(project,operation);
        project.looks[static_cast<std::size_t>(project.active)]=LoadLookPreset(path,SceneDefaultLook(project.active,preview));
    }
    auto last=std::chrono::steady_clock::time_point{};
    operation.reportProgress=[&](double fraction,const std::string& detail){
        const auto now=std::chrono::steady_clock::now();
        if(fraction<1 && now-last<std::chrono::milliseconds(100))return;
        last=now;std::cout<<Json({{"type","progress"},{"fraction",fraction},{"detail",detail}}).dump()<<std::endl;
    };
    auto paths=ExportLookProject(project,folder,formats,manifest.value("bothLooks",false),operation);
    auto outputs=Json::array();for(const auto& path:paths)outputs.push_back(PathText(path));
    std::cout<<Json({{"type","finished"},{"project",PathText(project.manifest)},{"outputs",outputs},
        {"canceled",false},{"failures",Json::array()}}).dump()<<std::endl;
    return 0;
}
}
bool IsStandaloneCommand(int argc,wchar_t** argv){
    if(argc==1)return true;const std::wstring command=argv[1];
    return command==L"--selection"||command==L"--files"||Headless(argc,argv)||
        (argc==2 && CompareStringOrdinal(std::filesystem::path(command).extension().c_str(),-1,L".burstproject",-1,TRUE)==CSTR_EQUAL);
}
int StandaloneMain(int argc,wchar_t** argv){
    const bool headless=Headless(argc,argv);
    try{
        ComScope com;std::vector<std::filesystem::path> paths;
        if(headless){
            interrupted=false;SetConsoleCtrlHandler(Interrupt,TRUE);
            struct Handler{~Handler(){SetConsoleCtrlHandler(Interrupt,FALSE);}}handler;
            if(std::wstring_view(argv[1])==L"--models")return RunModelCommand(argc,argv,[]{return interrupted.load();});
            if(argc!=3)throw std::runtime_error("Usage: StackBurst --analyze|--batch|--export-project <manifest.json>");
            // Options are consumed before ReadSelectionManifest retires a
            // shell-owned manifest. User-authored manifests remain untouched.
            Json manifest;
            if(std::filesystem::file_size(argv[2])>16ull*1024*1024)throw std::runtime_error("The input manifest is too large.");
            {std::ifstream stream(std::filesystem::path(argv[2]),std::ios::binary);manifest=Json::parse(stream);}
            if(std::wstring_view(argv[1])==L"--export-project")return ExportProjectCommand(argv[2],manifest);
            auto options=ReadOptions(manifest);paths=ReadSelectionManifest(argv[2]);
            if(std::wstring_view(argv[1])==L"--denoise")return RunDenoiseCommand(manifest,paths,options,[]{return interrupted.load();});
            SelectionRequest request;request.paths=std::move(paths);request.shouldCancel=[]{return interrupted.load();};
            request.reportProgress=[](std::size_t done,std::size_t total,const std::string& detail){
                std::cout<<Json({{"type","selection-progress"},{"completed",done},{"total",total},{"detail",detail}}).dump()<<std::endl;};
            const auto plan=AnalyzeSelection(request);std::cout<<Summary(plan).dump()<<std::endl;
            if(plan.canceled)return 3;if(!plan.error.empty()||plan.bursts.empty())return 1;
            if(std::wstring(argv[1])==L"--analyze")return 0;
            if(manifest.contains("reviews")){
                const auto& reviews=manifest.at("reviews");
                if(!reviews.is_object())throw std::runtime_error("Burst reviews must be keyed by set identity.");
                for(const auto& entry:reviews.items()){
                    const auto set=std::find_if(plan.bursts.begin(),plan.bursts.end(),[&](const auto& b){return b.identity==entry.key();});
                    if(set==plan.bursts.end())throw std::runtime_error("Burst review refers to a different selection.");
                    auto j=Raw::Bracketing::Serialize(set->recipe);
                    j["smoothingPolicy"]=int(options.smoothing);j["reviewMarks"]=entry.value();
                    Raw::Bracketing::BracketingRecipe validated;std::string error;
                    if(!Raw::Bracketing::Deserialize(j,validated,error))throw std::runtime_error(error);
                    options.reviews[set->identity]=std::move(validated.reviewMarks);
                }
            }
            std::mutex progressMutex;std::chrono::steady_clock::time_point lastNotice{};
            BatchExecutionResources resources;
            if(manifest.contains("outputFolder")){
                resources.outputFolder=ManifestPath(argv[2],manifest.at("outputFolder").get<std::string>());
                std::filesystem::create_directories(resources.outputFolder);
            }
            const auto batch=RunBatch(plan,options,[]{return interrupted.load();},[&](const BatchProgress& p){
                std::lock_guard<std::mutex> lock(progressMutex);const auto now=std::chrono::steady_clock::now();
                if(now-lastNotice<std::chrono::milliseconds(50)&&p.fraction<1)return;lastNotice=now;
                std::cout<<Json({{"type","progress"},{"set",p.set},{"sets",p.total},{"fraction",p.fraction},{"detail",p.detail}}).dump()<<std::endl;},resources);
            for(const auto& m:batch.measurements){
                Json sources=Json::array();for(const auto& source:m.sources)sources.push_back({{"frameId",source.frameId},{"sha256",source.sha256},{"bytes",source.bytes},{"path",PathText(source.path)}});
                if(m.review){
                    const auto& r=*m.review;Json cells=Json::array();
                    for(const auto& c:r.cells)cells.push_back({{"signature",c.signature},{"confidence",c.confidence},{"suggestedAction",c.suggested}});
                    std::cout<<Json({{"type","review"},{"set",m.setIdentity},{"width",r.width},{"height",r.height},
                        {"candidate",r.candidate},{"cells",std::move(cells)},{"effectiveSupport",m.reviewSupport}}).dump()<<std::endl;
                }
                std::cout<<Json({{"type","measurement"} ,{"set",m.set},{"recipe",Raw::Bracketing::Serialize(m.recipe)},
                    {"sources",sources},{"resultIdentity",m.resultIdentity},{"analysisIdentity",m.analysisIdentity},
                    {"width",m.width},{"height",m.height},{"memoryBudgetBytes",m.memoryBudgetBytes},{"requestedWorkers",m.requestedWorkers},
                    {"processingSeconds",m.processingSeconds},{"outputSeconds",m.outputSeconds},{"stageSeconds",m.stageSeconds},{"diagnostics",m.diagnostics}}).dump()<<std::endl;
            }
            Json outputs=Json::array(),failures=Json::array();for(const auto& path:batch.outputs)outputs.push_back(PathText(path));
            for(const auto& error:batch.failures)failures.push_back({{"set",error.set},{"message",error.message}});
            auto projects=Json::array();for(const auto& path:batch.lookProjects)projects.push_back(PathText(path));
            std::cout<<Json({{"type","finished"},{"canceled",batch.canceled},{"completedSets",batch.completedSets},{"outputs",outputs},{"projects",projects},{"failures",failures}}).dump()<<std::endl;
            return batch.canceled?3:batch.failures.empty()?0:1;
        }
        if(argc>1&&std::wstring(argv[1])==L"--selection"){
            if(argc!=3)throw std::runtime_error("Expected one Explorer selection manifest.");paths=ReadSelectionManifest(argv[2]);
        }else if(argc==2 && std::wstring_view(argv[1])!=L"--files"){
            paths.push_back(std::filesystem::absolute(argv[1]));
        }else if(argc>1){
            if(argc==2)return 0;
            for(int i=2;i<argc;++i)paths.push_back(std::filesystem::absolute(argv[i]));
        }
        struct WindowModelLifetime{~WindowModelLifetime(){CancelModelInstalls();}} modelLifetime;
        return RunWindow(std::move(paths));
    }catch(const std::exception& error){
        if(headless)std::cerr<<Json({{"error",error.what()}}).dump()<<std::endl;
        else MessageBoxW(nullptr,TextPath(error.what()).c_str(),L"Stack Burst",MB_OK|MB_ICONERROR);
        return headless && interrupted.load()?3:1;
    }
}
}
