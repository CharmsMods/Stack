#include "LookProjectInternal.h"
#include "WireData.h"
#include "Raw/Bracketing/LookCaptureArchive.h"
#include "Raw/Bracketing/OutputSource.h"
#include "Raw/Bracketing/ResultSerialization.h"
#include "Raw/Internal/DngTiffReader.h"
#include "Raw/RawLoader.h"
#include "Raw/RawTechnicalEvidence.h"
#include <cmath>
#include <fstream>

namespace Stack::BurstEngine {
namespace fs=std::filesystem;
using namespace LookProjectInternal;
namespace Bracket=Raw::Bracketing;
namespace {
void CheckCancel(const std::function<bool()>& cancel) {
    if(cancel && cancel())throw std::runtime_error("Burst project operation canceled.");
}
void RequireSpace(const fs::path& folder,std::uintmax_t bytes) {
    std::error_code ec;
    const auto space=fs::space(folder,ec);
    if(!ec && space.available<bytes){
        constexpr std::uint64_t MiB=1024*1024;
        throw std::runtime_error("Saving this Burst project requires at least "+std::to_string((bytes+MiB-1)/MiB)+
            " MiB. The destination has "+std::to_string(space.available/MiB)+" MiB free.");
    }
}
std::uintmax_t MasterPlaneBytes(const Bracket::BracketingResult& result) {
    const auto& raw=*result.raw;
    const auto bytes=[](const auto& plane)->std::uintmax_t {
        return plane ? std::uintmax_t(plane->size())*sizeof((*plane)[0]) : 0;
    };
    // Count only known native payloads. Capture tiles may be hard-linked on
    // this volume and are checked by each actual archive write.
    auto total=bytes(raw.normalizedMosaicBuffer)*2 + raw.linearFloatBuffer.size()*sizeof(float)+bytes(result.lookHaloFraction);
    if(const auto& m=raw.multiFrameMeasurementSidecars){
        total+=bytes(m->variance)+bytes(m->fusionUncertaintyVariance)+bytes(m->effectiveSupport)+
            bytes(m->validity)+bytes(m->clipping)+bytes(m->localRejection)+bytes(m->fallbackReason);
    }
    return total;
}
fs::path Publish(Staging& staging,const fs::path& folder,const fs::path& stem) {
    const auto base=stem.wstring()+L"_burst_project";
    for(unsigned i=0;i<10000;++i){
        const auto path=folder/(i?base+L" ("+std::to_wstring(i+1)+L")":base);
        if(MoveFileExW(staging.path.c_str(),path.c_str(),MOVEFILE_WRITE_THROUGH)){
            staging.Published();
            return path/L"project.burstproject";
        }
        const auto error=GetLastError();
        if(error!=ERROR_ALREADY_EXISTS && error!=ERROR_FILE_EXISTS && !fs::exists(path))
            throw std::runtime_error("Could not publish the saved Burst project.");
    }
    throw std::runtime_error("Too many projects with the same name.");
}
void RestoreCalibration(Raw::RawImageData& raw,const fs::path& path,const std::function<bool()>& cancel) {
    const auto& input=raw.normalizedMosaicBuffer;
    if(!input || fs::file_size(path)!=input->size()*sizeof(float))throw std::runtime_error("Incomplete Burst comparison gain plane.");
    auto mosaic=std::make_shared<std::vector<float>>(input->size());
    auto maps=raw.multiFrameMeasurementSidecars ?
        std::make_shared<Raw::RawImageData::MultiFrameMeasurementSidecars>(*raw.multiFrameMeasurementSidecars) : nullptr;
    using Plane=std::shared_ptr<std::vector<float>>;
    const auto clone=[&](const std::shared_ptr<const std::vector<float>>& src)->Plane {
        return src?std::make_shared<std::vector<float>>(*src):nullptr;
    };
    auto variance=maps?clone(maps->variance):nullptr;
    auto uncertainty=maps?clone(maps->fusionUncertaintyVariance):nullptr;
    if(maps){maps->variance=variance;maps->fusionUncertaintyVariance=uncertainty;}
    std::ifstream stream(path,std::ios::binary);std::array<float,16384> gains{};
    for(std::size_t start=0;start<input->size();){
        CheckCancel(cancel);
        const auto count=std::min(input->size()-start,gains.size());
        if(!stream.read(reinterpret_cast<char*>(gains.data()),count*sizeof(float)))throw std::runtime_error("Could not read Burst comparison gains.");
        for(std::size_t k=0;k<count;++k){
            const auto i=start+k;const auto gain=gains[k];
            const auto value=(*input)[i]*gain;
            if(!(gain>0) || !std::isfinite(gain) || !std::isfinite(value))throw std::runtime_error("Invalid saved Burst comparison gain.");
            (*mosaic)[i]=value;
            if(variance)(*variance)[i]*=gain*gain;
            if(uncertainty)(*uncertainty)[i]*=gain*gain;
        }
        start+=count;
    }
    raw.normalizedMosaicBuffer=std::move(mosaic);
    raw.multiFrameMeasurementSidecars=std::move(maps);
    // The reconstructed display/export owner consumes calibrated native CFA
    // explicitly. Avoid advertising it as a pre-gain RAW graph input.
    raw.normalizedMosaicInputContract=Raw::NormalizedMosaicInputContract::None;
}
bool MatchesOriginal(const fs::path& path,const Json& source,const std::function<bool()>& cancel) {
    const auto identity=RawEvidence::ComputeSourceIdentity(path,cancel);
    CheckCancel(cancel);
    return identity.valid && identity.sha256==source.at("sha256").get<std::string>() &&
        identity.byteSize==source.at("bytes").get<std::uint64_t>();
}
Json Optics(const Raw::RawMetadata& m) {
    return {{"lens",m.lensModel},{"focalMm",m.focalLengthMm},{"measuredFocal",m.hasFocalLength}};
}
// Earlier project files kept the camera geometry but omitted two descriptive
// EXIF fields. Read the small IFD of the project's own neutral export when it
// is available. Neither its pixels nor the original captures are required.
bool LegacyExportOptics(const fs::path& path,Raw::RawMetadata& m) {
    if(_wcsicmp(path.extension().c_str(),L".dng")!=0)return false;
    Raw::Internal::DngTiffReader reader(path);
    if(!reader.Valid())return false;
    std::uint32_t exif=0;bool neutral=false;
    for(const auto& e:reader.ReadEntries(reader.FirstIfd())){
        if(e.tag==270 && e.count<=1024)neutral=reader.StringValue(e).rfind("Stack burst ",0)==0;
        if(e.tag==34665){
            const auto n=reader.NumberValues(e,1);
            if(n.size()==1 && n[0]>0 && n[0]<=UINT32_MAX)exif=static_cast<std::uint32_t>(n[0]);
        }
    }
    if(!neutral||!exif)return false;
    for(const auto& e:reader.ReadEntries(exif)){
        if(e.tag==42036 && e.count<=4096)m.lensModel=reader.StringValue(e);
        if(e.tag==37386){
            const auto n=reader.NumberValues(e,1);
            if(n.size()==1 && n[0]>0 && n[0]<100000){
                m.focalLengthMm=static_cast<float>(n[0]);m.hasFocalLength=true;
            }
        }
    }
    return !m.lensModel.empty()||m.hasFocalLength;
}
void RestoreOptics(const LookProject& p,Bracket::BracketingResult& result,const std::function<bool()>& cancel) {
    auto& m=result.raw->metadata;
    auto j=ReadManifest(p.manifest);
    if(j.contains("optics")){
        const auto& optics=j.at("optics");
        m.lensModel=optics.at("lens");m.focalLengthMm=optics.at("focalMm");m.hasFocalLength=optics.at("measuredFocal");
        return;
    }
    for(const auto& path:p.outputs){
        CheckCancel(cancel);
        if(LegacyExportOptics(path,m))return;
    }
    // If the export was moved, a still-present referenced or collected
    // original can supply the header. Missing media simply leaves EXIF absent.
    const auto& entries=j.at("sources");
    for(std::size_t i=0;i<p.sources.size();++i){
        CheckCancel(cancel);
        const auto& entry=entries.at(i);
        if(entry.at("path")!=result.preview.metadata.sourcePath)continue;
        std::error_code ec;
        if(fs::file_size(p.sources[i],ec)!=entry.at("bytes").get<std::uintmax_t>()||ec)continue;
        Raw::RawMetadata source;
        if(Raw::RawLoader::LoadMetadata(PathText(p.sources[i]),source) && source.cameraModel==m.cameraModel &&
           (!m.hasCaptureTimestamp || source.captureTimestamp==m.captureTimestamp)){
            m.lensModel=source.lensModel;m.focalLengthMm=source.focalLengthMm;m.hasFocalLength=source.hasFocalLength;
        }
        return;
    }
}
}
LookProject CreateLookProject(const fs::path& directory,const SelectedBurst& set,
    const Bracket::ProcessingRequest& request,const Bracket::BracketingResult& result) {
    if(set.sources.empty() || !result.raw || result.status!=Bracket::BracketingResult::Status::Completed)
        throw std::runtime_error("A completed Burst merge is required to save a project.");
    const auto folder=fs::absolute(directory).lexically_normal();
    Staging staging(folder);
    CheckCancel(request.shouldCancel);
    RequireSpace(folder,MasterPlaneBytes(result));
    if(!Bracket::Serialization::WriteResultFile(staging.path/L"master.bracket",result))
        throw std::runtime_error("Cannot retain the full Burst master. Check disk space.");
    CheckCancel(request.shouldCancel);
    std::array<LookSettings,2> initial{DefaultLook(LookKind::Natural),DefaultLook(LookKind::ProtectHighlights)};
    {
        std::vector<float> gains;
        if(!result.raw->reconstructedCameraRgb){
            gains=Bracket::ReadOutputComparisonGains(result,request.shouldCancel);
            std::ofstream out(staging.path/L"comparison-gains.f32",std::ios::binary);
            out.write(reinterpret_cast<const char*>(gains.data()),gains.size()*sizeof(float));out.close();
            if(!out)throw std::runtime_error("Cannot save Burst reference calibration. Check disk space.");
        }
        const auto& meta=result.raw->metadata;
        const bool hasCameraColor=meta.hasCameraMatrix || (meta.isDng &&
            (meta.hasDngColorMatrix1||meta.hasDngColorMatrix2||meta.hasDngForwardMatrix1||meta.hasDngForwardMatrix2));
        if(hasCameraColor && !result.panorama){
            Output::Request operation;operation.shouldCancel=request.shouldCancel;operation.memoryBudgetBytes=request.memoryBudgetBytes;
            const auto scene=Output::PrepareLookScene(result,PreviewDimension,operation,false,gains.empty()?nullptr:&gains);
            WriteLookPreview(staging.path/L"preview.scene",result.identity,scene);
            for(auto& settings:initial)settings=SceneDefaultLook(settings.kind,scene);
            WriteLookCover(staging.path/L"cover.jpg",scene,initial[0],operation);
        }
    }
    WriteDocument(staging.path/L"analysis.cbor",Wire::ResultSummary(result));
    auto input=Wire::Request(request);
    input["cacheDirectory"]="";
    WriteDocument(staging.path/L"capture-recipe.cbor",input);
    Bracket::ArchiveLookCaptures(result,staging.path/L"captures",request.shouldCancel);
    const auto& raw=result.raw->metadata;
    unsigned w=raw.rawWidth,h=raw.rawHeight;
    if(raw.orientation>=5&&raw.orientation<=8)std::swap(w,h);
    const auto stem=set.sources.front().path.stem();
    Json j={{"format","stack-burst-look-project"},{"version",LookProjectVersion},{"lookRevision",0},{"identity",result.identity},
        {"name",set.name.empty()?PathText(stem):set.name},{"width",w},{"height",h},{"groups",request.recipe.groups.size()},
        {"optics",Optics(raw)},{"collected",false},{"active","natural"},{"natural",SerializeLookSettings(initial[0])},
        {"protect",SerializeLookSettings(initial[1])},{"sources",Json::array()}};
    for(const auto& source:request.sources)
        j["sources"].push_back({{"path",PathText(fs::absolute(source.path).lexically_normal())},
            {"sha256",source.sha256},{"bytes",source.bytes}});
    WriteAtomic(staging.path/L"project.burstproject",j);
    CheckCancel(request.shouldCancel);
    return OpenLookProject(Publish(staging,folder,stem));
}
Bracket::BracketingResult LoadLookMaster(const LookProject& p,const std::function<bool()>& cancel,bool restoreAlignmentAnalysis) {
    CheckCancel(cancel);
    if(p.groups==0 || p.groups>64)throw std::runtime_error("Invalid Burst project group count.");
    const auto folder=p.manifest.parent_path();
    const auto path=folder/L"master.bracket";
    std::ifstream input(path,std::ios::binary);
    if(!input)throw std::runtime_error("The saved Burst master is missing.");
    Bracket::BracketingResult result;
    Bracket::Serialization::ReadResult(input,fs::file_size(path),p.groups,result,
        fs::temp_directory_path()/L"StackBurst"/L"Inspection");
    CheckCancel(cancel);
    if(result.identity!=p.identity)throw std::runtime_error("The Burst master belongs to another project.");
    if(restoreAlignmentAnalysis){
        Wire::ApplyResultSummary(ReadDocument(folder/L"analysis.cbor"),result);
        if(result.identity!=p.identity || result.status!=Bracket::BracketingResult::Status::Completed)
            throw std::runtime_error("The saved Burst analysis belongs to another result.");
    }
    if(!result.raw->reconstructedCameraRgb)RestoreCalibration(*result.raw,folder/L"comparison-gains.f32",cancel);
    RestoreOptics(p,result,cancel);
    return result;
}
void CollectLookOriginals(LookProject& p,const std::function<bool()>& cancel) {
    const auto folder=p.manifest.parent_path();
    auto j=ReadManifest(p.manifest);
    if(j.at("identity")!=p.identity)throw std::runtime_error("The Burst project changed.");
    if(j.at("collected").get<bool>()){auto saved=OpenLookProject(p.manifest);p.sources=std::move(saved.sources);p.collected=true;return;}
    const auto originals=folder/L"Originals";
    const bool recover=fs::is_directory(originals);
    Staging copies(folder);
    auto captured=j.at("sources");
    if(!recover){
        std::uintmax_t needed=0;
        for(const auto& source:captured){
            const auto bytes=source.at("bytes").get<std::uintmax_t>();
            if(bytes>UINTMAX_MAX-needed)throw std::runtime_error("Invalid Burst capture sizes.");
            needed+=bytes;
        }
        RequireSpace(folder,needed);
    }
    for(std::size_t i=0;i<captured.size();++i){
        CheckCancel(cancel);
        const auto source=TextPath(captured[i].at("path").get<std::string>());
        if(!source.is_absolute()||source.filename().empty())throw std::runtime_error("Invalid original capture path.");
        const auto leaf=std::to_wstring(i+1)+L"-"+source.filename().wstring();
        const auto dest=(recover?originals:copies.path)/leaf;
        if(!recover)fs::copy_file(source,dest,fs::copy_options::none);
        if(!MatchesOriginal(dest,captured[i],cancel))throw std::runtime_error("Original capture content has changed: "+PathText(source.filename()));
        captured[i]["copy"]=PathText(leaf);
    }
    ProjectLock lock(p.manifest);
    j=ReadManifest(p.manifest);
    if(j.at("identity")!=p.identity)throw std::runtime_error("The Burst project changed.");
    if(!j.at("collected").get<bool>()){
        CheckCancel(cancel);
        if(!recover && MoveFileExW(copies.path.c_str(),originals.c_str(),MOVEFILE_WRITE_THROUGH))copies.Published();
        else if(!recover){
            // A previous copy may have committed just before a failed manifest
            // write. Reuse it only when every file matches the original hash.
            for(const auto& source:captured)
                if(!MatchesOriginal(originals/TextPath(source.at("copy").get<std::string>()),source,cancel))
                    throw std::runtime_error("Cannot publish collected originals without replacing an existing file.");
        }
        j["sources"]=std::move(captured);j["collected"]=true;WriteAtomic(p.manifest,j);
    }
    auto saved=OpenLookProject(p.manifest);
    p.sources=std::move(saved.sources);p.collected=true;
}
}
