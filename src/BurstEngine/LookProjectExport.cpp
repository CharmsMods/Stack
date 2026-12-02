#include "LookProjectInternal.h"
#include "Raw/MultiFrameDenoise/MemoryPolicy.h"
#include <algorithm>
#include <set>

namespace Stack::BurstEngine {
namespace fs=std::filesystem;
Output::Request DefaultLookOperation() {
    const auto budget=Raw::Mfd::ResolveMfdProcessingMemoryBudget(0,Raw::Mfd::QueryPhysicalMemorySnapshot());
    if(!budget.valid)throw std::runtime_error(budget.message);
    Output::Request operation;operation.memoryBudgetBytes=budget.budgetBytes;return operation;
}
namespace LookProjectInternal {
void ExportMerged(const LookProject& p,const Raw::Bracketing::BracketingResult& result,
    const fs::path& folder,const std::vector<Output::Format>& formats,bool both,const Output::Request& operation,
    const std::function<void(const fs::path&,Output::Format)>& published) {
    if(formats.empty() || p.sources.empty())throw std::runtime_error("Choose at least one output format.");
    if(!fs::is_directory(folder))throw std::runtime_error("Choose an existing export folder.");
    // Always use the original filename even when a copy gained an index prefix.
    const auto original=p.collected ? TextPath(ReadManifest(p.manifest).at("sources").at(0).at("path").get<std::string>()) : p.sources.front();
    const auto stem=original.stem().wstring()+L"_burst";
    struct Target { Output::Format format;LookKind kind;fs::path path; };
    std::vector<Target> targets;
    std::set<Output::Format> seen;
    for(const auto format:formats){
        if(!seen.insert(format).second)continue;
        if(format==Output::Format::Dng){targets.push_back({format,p.active,folder/(stem+L".dng")});continue;}
        for(auto kind:{LookKind::Natural,LookKind::ProtectHighlights}){
            if(!both && kind!=p.active)continue;
            auto suffix=std::wstring(kind==LookKind::Natural?L"_Natural":L"_Protect_Highlights");
            if(format==Output::Format::AdaptiveJpeg)suffix+=L"_Adaptive";
            if(format==Output::Format::HdrPng)suffix+=L"_HDR";
            if(format==Output::Format::EditedDng)suffix+=L"_Edited";
            targets.push_back({format,kind,folder/(stem+suffix+TextPath(Output::Extension(format)).wstring())});
        }
    }
    Output::Request request=operation;
    if(!request.memoryBudgetBytes)request.memoryBudgetBytes=DefaultLookOperation().memoryBudgetBytes;
    const bool needsScene=std::any_of(targets.begin(),targets.end(),[](const auto& t){return t.format!=Output::Format::Dng;});
    const double prepareShare=needsScene?.42:0.;
    const auto report=[&](double fraction,const std::string& detail){
        if(operation.reportProgress)operation.reportProgress(fraction,detail);
    };
    std::unique_ptr<LookScene> scene;
    std::size_t finished=0;
    for(const auto& target:targets){
        if(request.shouldCancel && request.shouldCancel())throw std::runtime_error("Burst export canceled.");
        request.format=target.format;request.destination=target.path;
        if(target.format!=Output::Format::Dng && !scene){
            request.reportProgress=[&](double f,const std::string& text){report(double(finished)/targets.size()*(1-prepareShare)+prepareShare*std::clamp(f,0.,1.),text);};
            scene=std::make_unique<LookScene>(Output::PrepareLookScene(result,0,request,operation.calibratedMosaic));
        }
        request.reportProgress=[&](double f,const std::string& text){
            report((scene?prepareShare:0.)+(1-prepareShare)*(finished+std::clamp(f,0.,1.))/targets.size(),text);
        };
        const auto saved=target.format==Output::Format::Dng ? Output::Write(result,request) :
            Output::WriteLook(*scene,p.looks[static_cast<std::size_t>(target.kind)],request);
        if(saved.status!=Output::Result::Status::Completed)
            throw std::runtime_error(saved.message.empty()?"Could not export Burst image.":saved.message);
        ++finished;published(saved.path,target.format);
        RecordExport(p,saved.path);
    }
    report(1,"Export complete");
}
}
std::vector<fs::path> ExportLookProject(const LookProject& p,const fs::path& folder,
    const std::vector<Output::Format>& formats,bool both,const Output::Request& operation) {
    if(formats.empty())throw std::runtime_error("Choose at least one output format.");
    if(!fs::is_directory(folder))throw std::runtime_error("Choose an existing export folder.");
    // Probe a file, not a directory: an export destination can allow one
    // without the other. Delete-on-close also handles process termination.
    {
        const auto probe=folder/TextPath(".stack-burst-"+UniqueId()+".tmp");
        Handle writable(CreateFileW(probe.c_str(),GENERIC_WRITE|DELETE,0,nullptr,CREATE_NEW,
            FILE_ATTRIBUTE_TEMPORARY|FILE_FLAG_DELETE_ON_CLOSE,nullptr));
        if(!writable)throw std::runtime_error(WindowsError("Cannot create a file in the selected export folder"));
    }
    if(operation.shouldCancel && operation.shouldCancel())throw std::runtime_error("Burst export canceled.");
    if(operation.reportProgress)operation.reportProgress(0,"Opening the saved Burst master");
    auto result=LoadLookMaster(p,operation.shouldCancel);
    Output::Request request=operation;request.calibratedMosaic=true;
    std::vector<fs::path> paths;
    try {
        LookProjectInternal::ExportMerged(p,result,folder,formats,both,request,[&](const auto& file,auto){paths.push_back(file);});
    }catch(const std::exception& e){
        if(paths.empty())throw;
        std::string message=e.what();
        message+=". Finished files:";
        for(const auto& path:paths)message+=" "+PathText(path);
        throw std::runtime_error(message);
    }
    return paths;
}
}
