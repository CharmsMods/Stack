#include "LookProjectInternal.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <cmath>
#include <fstream>

namespace Stack::BurstEngine {
namespace fs=std::filesystem;
namespace LookProjectInternal {
Staging::Staging(const fs::path& parent) {
    path=parent/TextPath(".burst-staging-"+UniqueId());
    if(!fs::create_directory(path))throw std::runtime_error("Could not reserve project staging folder.");
}
Staging::~Staging() { if(!path.empty()){std::error_code ignored;fs::remove_all(path,ignored);} }
ProjectLock::ProjectLock(const fs::path& path) {
    auto full=fs::weakly_canonical(path).wstring();
    if(!full.empty())CharLowerBuffW(full.data(),static_cast<DWORD>(full.size()));
    const auto hash=StackHash::HashBytes(reinterpret_cast<const unsigned char*>(full.data()),full.size()*sizeof(wchar_t));
    const auto name=L"Local\\Stack.Burst.Project."+std::to_wstring(hash);
    handle_.Reset(CreateMutexW(nullptr,FALSE,name.c_str()));
    const DWORD result=handle_ ? WaitForSingleObject(handle_.Get(),10000) : WAIT_FAILED;
    if(result!=WAIT_OBJECT_0 && result!=WAIT_ABANDONED)throw std::runtime_error("The Burst project is busy or unavailable.");
}
ProjectLock::~ProjectLock(){ ReleaseMutex(handle_.Get()); }
Json ReadManifest(const fs::path& path) {
    if(fs::file_size(path)>16*1024*1024)throw std::runtime_error("The Burst project document is too large.");
    std::ifstream input(path,std::ios::binary);
    if(!input)throw std::runtime_error("Cannot open the Burst project document.");
    auto j=Json::parse(input);
    if(j.at("format")!="stack-burst-look-project" || (j.at("version")!=1 && j.at("version")!=LookProjectVersion))
        throw std::runtime_error("This Burst project format is unsupported.");
    return j;
}
void WriteAtomic(const fs::path& path,const Json& j) {
    Staging temporary(path.parent_path());
    const auto staged=temporary.path/L"document";
    std::ofstream out(staged,std::ios::binary|std::ios::trunc);
    out<<j.dump(1)<<'\n';out.close();
    if(!out || !MoveFileExW(staged.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Could not save the Burst project document.");
}
}
namespace {
Json EncodeCurve(const LookCurve& curve) {
    auto result=Json::array();
    for(const auto& p:curve){
        auto point=Json::array({p.x,p.y});
        if(std::isfinite(p.slope))point.push_back(p.slope);
        result.push_back(std::move(point));
    }
    return result;
}
LookCurve DecodeCurve(const Json& j) {
    if(!j.is_array() || j.size()>4096)throw std::runtime_error("Invalid Burst look curve.");
    LookCurve curve;curve.reserve(j.size());
    for(const auto& entry:j){
        if(!entry.is_array() || (entry.size()!=2 && entry.size()!=3))throw std::runtime_error("Invalid Burst curve point.");
        LookPoint point{entry.at(0).get<float>(),entry.at(1).get<float>()};
        if(!std::isfinite(point.x)||!std::isfinite(point.y))throw std::runtime_error("Invalid Burst curve coordinate.");
        if(entry.size()==3){
            point.slope=entry.at(2).get<float>();
            if(!std::isfinite(point.slope))throw std::runtime_error("Invalid Burst curve tangent.");
        }
        curve.push_back(point);
    }
    return curve;
}
void SetLookFields(Json& document,const LookProject& p) {
    document["version"]=LookProjectInternal::LookProjectVersion;
    document["active"]=p.active==LookKind::ProtectHighlights?"protect":"natural";
    document["natural"]=SerializeLookSettings(p.looks[0]);
    document["protect"]=SerializeLookSettings(p.looks[1]);
    Json previous=Json::object();
    if(p.beforeReset[0])previous["natural"]=SerializeLookSettings(*p.beforeReset[0]);
    if(p.beforeReset[1])previous["protect"]=SerializeLookSettings(*p.beforeReset[1]);
    if(previous.empty())document.erase("beforeReset");
    else document["beforeReset"]=std::move(previous);
}
}
Json SerializeLookSettings(const LookSettings& value) {
    auto p=value;NormalizeLook(p);
    auto detail=Json::array();
    for(const auto& band:p.detail)detail.push_back({band.broadContrast,band.fineTexture});
    return {{"sceneTone",p.sceneTone},{"autoBlack",p.autoBlack},{"smartShadowLift",p.smartShadowLift},{"toneIntent",EncodeCurve(p.toneIntent)},
        {"black",p.blackPoint},{"white",p.whitePoint},{"shadowLift",p.shadowLift},{"shadowRange",p.shadowRange},
        {"compression",p.highlightCompression},{"rollOff",p.highlightRollOff},{"regionSize",p.highlightRegionSize},
        {"coreSize",p.whiteCoreSize},{"halo",p.haloReduction},{"detail",std::move(detail)},
        {"tone",EncodeCurve(p.toneCurve)},{"sdr",EncodeCurve(p.sdrCurve)},{"hdr",EncodeCurve(p.hdrCurve)},
        {"color",EncodeCurve(p.colorCurve)}};
}
LookSettings DeserializeLookSettings(const Json& j,LookKind kind) {
    auto p=DefaultLook(kind);
    p.sceneTone=j.value("sceneTone",false);
    p.autoBlack=j.value("autoBlack",p.sceneTone);
    p.smartShadowLift=j.value("smartShadowLift",p.sceneTone);
    if(j.contains("toneIntent"))p.toneIntent=DecodeCurve(j.at("toneIntent"));
    j.at("black").get_to(p.blackPoint);j.at("white").get_to(p.whitePoint);
    j.at("shadowLift").get_to(p.shadowLift);j.at("shadowRange").get_to(p.shadowRange);
    j.at("compression").get_to(p.highlightCompression);j.at("rollOff").get_to(p.highlightRollOff);
    j.at("regionSize").get_to(p.highlightRegionSize);j.at("coreSize").get_to(p.whiteCoreSize);
    j.at("halo").get_to(p.haloReduction);
    const auto& bands=j.at("detail");
    if(!bands.is_array() || bands.size()!=p.detail.size())throw std::runtime_error("Invalid Burst detail ranges.");
    for(std::size_t n=0;n<p.detail.size();++n){
        const auto& band=bands.at(n);
        if(!band.is_array() || band.size()!=2)throw std::runtime_error("Invalid Burst detail adjustment.");
        p.detail[n]={band.at(0).get<float>(),band.at(1).get<float>()};
    }
    p.toneCurve=DecodeCurve(j.at("tone"));p.sdrCurve=DecodeCurve(j.at("sdr"));
    p.hdrCurve=DecodeCurve(j.at("hdr"));p.colorCurve=DecodeCurve(j.at("color"));
    NormalizeLook(p);return p;
}
namespace {
void ReadProjectPaths(LookProjectSummary& p,const Json& j,bool collected) {
    for(const auto& entry:j.at("sources")){
        fs::path source;
        if(collected){
            const auto leaf=TextPath(entry.at("copy").get<std::string>());
            if(leaf.empty()||leaf.has_root_name()||leaf!=leaf.filename()||leaf==L".."||leaf==L".")
                throw std::runtime_error("Invalid collected original filename.");
            source=p.manifest.parent_path()/L"Originals"/leaf;
        }else source=TextPath(entry.at("path").get<std::string>());
        if(!source.is_absolute())throw std::runtime_error("Invalid Burst capture reference.");
        p.sources.push_back(std::move(source));
    }
    if(p.sources.empty())throw std::runtime_error("Missing Burst capture list.");
    if(j.contains("outputs")){
        if(!j.at("outputs").is_array())throw std::runtime_error("Invalid Burst output list.");
        for(const auto& value:j.at("outputs"))p.outputs.push_back(TextPath(value.get<std::string>()));
    }
}
}
LookProjectSummary ReadLookProjectSummary(const fs::path& path) {
    LookProjectSummary p;
    p.manifest=fs::absolute(path).lexically_normal();
    const auto j=LookProjectInternal::ReadManifest(p.manifest);
    p.name=j.at("name");
    p.width=j.at("width");p.height=j.at("height");
    if(p.name.empty() || !p.width || !p.height) throw std::runtime_error("Incomplete Burst project.");
    ReadProjectPaths(p,j,j.value("collected",false));
    return p;
}
LookProject OpenLookProject(const fs::path& path) {
    LookProject p;p.manifest=fs::absolute(path).lexically_normal();
    auto j=LookProjectInternal::ReadManifest(p.manifest);
    p.name=j.at("name");p.identity=j.at("identity");p.width=j.at("width");p.height=j.at("height");p.groups=j.at("groups");
    if(p.name.empty()||p.identity.empty()||!p.groups||p.groups>64||!p.width||!p.height)
        throw std::runtime_error("Incomplete Burst project.");
    const auto active=j.at("active").get<std::string>();
    if(active!="natural" && active!="protect")throw std::runtime_error("Invalid active Burst look.");
    p.active=active=="natural"?LookKind::Natural:LookKind::ProtectHighlights;
    p.looks[0]=DeserializeLookSettings(j.at("natural"),LookKind::Natural);
    p.looks[1]=DeserializeLookSettings(j.at("protect"),LookKind::ProtectHighlights);
    p.revision=std::make_shared<std::atomic<std::uint64_t>>(j.value("lookRevision",std::uint64_t{}));
    if(j.at("version")==1) {
        // Project revisions include changing the active look. Match each look
        // independently so another look's edits never hide an untouched default.
        const auto defaults=LookProjectInternal::LegacyDefaultLooks(p);
        for(std::size_t i=0;i<p.looks.size();++i) {
            const auto& stored=j.at(i==0?"natural":"protect");
            if(stored.contains("sceneTone"))continue;
            if(defaults)p.looks[i].sceneTone=SerializeLookSettings(p.looks[i])==SerializeLookSettings((*defaults)[i]);
            else p.looks[i].sceneTone=(p.revision->load()==0);
            p.looks[i].autoBlack=p.looks[i].smartShadowLift=p.looks[i].sceneTone;
        }
    }
    if(j.contains("beforeReset")) {
        const auto& previous=j.at("beforeReset");
        if(!previous.is_object())throw std::runtime_error("Invalid saved Burst look before reset.");
        if(previous.contains("natural"))p.beforeReset[0]=DeserializeLookSettings(previous.at("natural"),LookKind::Natural);
        if(previous.contains("protect"))p.beforeReset[1]=DeserializeLookSettings(previous.at("protect"),LookKind::ProtectHighlights);
    }
    p.collected=j.value("collected",false);
    ReadProjectPaths(p,j,p.collected);
    return p;
}
bool ResetLookToAutomatic(LookProject& p,const LookSettings& sceneDefaults) {
    const auto index=static_cast<std::size_t>(p.active);
    if(sceneDefaults.kind!=p.active || SerializeLookSettings(p.looks[index])==SerializeLookSettings(sceneDefaults))
        return false;
    p.beforeReset[index]=p.looks[index];
    p.looks[index]=sceneDefaults;
    return true;
}
bool RestoreLookBeforeReset(LookProject& p) {
    const auto index=static_cast<std::size_t>(p.active);
    auto& previous=p.beforeReset[index];
    if(!previous)return false;
    p.looks[index]=std::move(*previous);
    previous.reset();
    return true;
}
void LookProjectInternal::RecordExport(const LookProject& p,const fs::path& file) {
    ProjectLock lock(p.manifest);
    auto j=ReadManifest(p.manifest);
    if(j.at("identity")!=p.identity)throw std::runtime_error("The Burst project changed during export.");
    auto& outputs=j["outputs"];if(outputs.is_null())outputs=Json::array();
    const auto saved=PathText(fs::absolute(file).lexically_normal());
    if(std::find(outputs.begin(),outputs.end(),saved)==outputs.end()){outputs.push_back(saved);WriteAtomic(p.manifest,j);}
}
void SaveLookProject(const LookProject& p) {
    if(!p.revision)throw std::runtime_error("Open the Burst project before updating it.");
    LookProjectInternal::ProjectLock lock(p.manifest);
    auto j=LookProjectInternal::ReadManifest(p.manifest);
    const auto revision=j.value("lookRevision",std::uint64_t{});
    if(j.at("identity")!=p.identity||revision!=p.revision->load())
        throw std::runtime_error("The saved Burst look changed in another session. Reopen it before saving.");
    SetLookFields(j,p);j["lookRevision"]=revision+1;
    LookProjectInternal::WriteAtomic(p.manifest,j);p.revision->store(revision+1);
}
}
