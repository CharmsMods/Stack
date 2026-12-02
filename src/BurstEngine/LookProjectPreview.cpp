#include "LookProjectInternal.h"
#include "Raw/RawMetadataSerialization.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <type_traits>

namespace Stack::BurstEngine {
namespace fs=std::filesystem;
namespace {
constexpr char Signature[]="STACKBURST-PREVIEW-2";
constexpr char FirstSignature[]="STACKBURST-PREVIEW-1";
constexpr std::size_t BytesPerPixel=8*sizeof(float);
bool FirstPreview(std::istream& in) {
    char magic[sizeof(Signature)];in.read(magic,sizeof(magic));
    if(std::equal(std::begin(magic),std::end(magic),std::begin(FirstSignature)))return true;
    if(!std::equal(std::begin(magic),std::end(magic),std::begin(Signature)))
        throw std::runtime_error("Unsupported saved Burst preview.");
    return false;
}
Json ReadPreviewInfo(std::istream& in,std::uint32_t& bytes) {
    in.read(reinterpret_cast<char*>(&bytes),sizeof(bytes));
    if(!bytes||bytes>16u*1024*1024)throw std::runtime_error("Invalid Burst preview header.");
    std::vector<std::uint8_t> header(bytes);in.read(reinterpret_cast<char*>(header.data()),bytes);
    return Json::from_cbor(header);
}
static_assert(sizeof(std::array<float,3>)==3*sizeof(float));
static_assert(sizeof(LookScene::Evidence)==3*sizeof(float)&&std::is_trivially_copyable_v<LookScene::Evidence>);
template<typename T> void Write(std::ostream& out,const std::vector<T>& v,std::size_t n) {
    if(v.size()!=n)throw std::runtime_error("Incomplete Burst preview plane.");
    out.write(reinterpret_cast<const char*>(v.data()),n*sizeof(T));
}
template<typename T> void Read(std::istream& in,std::vector<T>& v,std::size_t n) {
    v.resize(n);in.read(reinterpret_cast<char*>(v.data()),n*sizeof(T));
}
void FillMissingCover(const LookProject& project,const LookScene& scene,const Output::Request& operation) {
    const auto cover=project.manifest.parent_path()/L"cover.jpg";
    try{
        if(fs::exists(cover))return;
        LookProjectInternal::Staging staging(cover.parent_path());
        const auto staged=staging.path/L"cover.jpg";
        LookProjectInternal::WriteLookCover(staged,scene,project.looks[0],operation);
        MoveFileExW(staged.c_str(),cover.c_str(),MOVEFILE_WRITE_THROUGH);
    }catch(const std::exception&){ /* Optional cover on read-only or unavailable media. */ }
}
LookScene RebuildPreview(const LookProject& project,const fs::path& path,const Output::Request& operation) {
    auto scene=Output::PrepareLookScene(LoadLookMaster(project,operation.shouldCancel),
        LookProjectInternal::PreviewDimension,operation,true);
    // A read-only project still opens. On writable media publish the cache
    // atomically so another reader sees either complete generation.
    try{
        LookProjectInternal::Staging staging(path.parent_path());
        const auto staged=staging.path/L"preview.scene";
        LookProjectInternal::WriteLookPreview(staged,project.identity,scene);
        MoveFileExW(staged.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
    }catch(const std::exception&){ /* A derived preview can be rebuilt from the master. */ }
    FillMissingCover(project,scene,operation);
    return scene;
}
}
std::optional<std::array<LookSettings,2>> LookProjectInternal::LegacyDefaultLooks(const LookProject& p) {
    try {
        std::ifstream in(p.manifest.parent_path()/L"preview.scene",std::ios::binary);
        in.exceptions(std::ios::badbit|std::ios::failbit);
        FirstPreview(in);
        std::uint32_t bytes{};const auto info=ReadPreviewInfo(in,bytes);
        if(info.at("identity")!=p.identity)return {};
        LookScene stored;
        const auto& levels=info.at("levels");
        stored.darkEv=levels.at(0);stored.lowerToneEv=levels.at(1);stored.brightEv=levels.at(2);
        auto natural=SceneDefaultLook(LookKind::Natural,stored);
        auto protect=SceneDefaultLook(LookKind::ProtectHighlights,stored);
        natural.sceneTone=protect.sceneTone=false;
        natural.autoBlack=protect.autoBlack=false;
        natural.smartShadowLift=protect.smartShadowLift=false;
        return std::array<LookSettings,2>{std::move(natural),std::move(protect)};
    } catch(const std::exception&) {return {};} // Missing optional proxy on an older project.
}
void LookProjectInternal::WriteLookCover(const fs::path& destination,const LookScene& scene,
    const LookSettings& settings,Output::Request operation) {
    operation.destination=destination;operation.format=Output::Format::Jpeg;operation.jpegQuality=71;
    operation.reportProgress={};
    // The rail can still display a camera thumbnail if this optional encoder
    // is unavailable. Project storage and full-quality rendering stay usable.
    (void)Output::WriteLook(scene,settings,operation);
}
void LookProjectInternal::WriteLookPreview(const fs::path& path,const std::string& identity,const LookScene& s) {
    const auto n=std::size_t(s.width)*s.height;
    Json info={{"identity",identity},{"width",s.width},{"height",s.height},{"peak",s.peak},
        {"levels",{s.darkEv,s.lowerToneEv,s.brightEv}},{"metadata",Raw::Serialization::SerializeMetadata(s.metadata)}};
    const auto header=Json::to_cbor(info);
    const auto bytes=static_cast<std::uint32_t>(header.size());
    std::ofstream out(path,std::ios::binary);out.exceptions(std::ios::failbit|std::ios::badbit);
    out.write(Signature,sizeof(Signature));
    out.write(reinterpret_cast<const char*>(&bytes),sizeof(bytes));
    out.write(reinterpret_cast<const char*>(header.data()),header.size());
    Write(out,s.rgb,n);Write(out,s.evidence,n);Write(out,s.nearLuma,n);Write(out,s.broadLuma,n);
    out.close();
}
LookScene LoadLookPreview(const LookProject& project,const Output::Request& operation) {
    const auto path=project.manifest.parent_path()/L"preview.scene";
    if(!fs::exists(path))return RebuildPreview(project,path,operation);
    std::ifstream in(path,std::ios::binary);in.exceptions(std::ios::failbit|std::ios::badbit);
    if(FirstPreview(in)){
        in.close();return RebuildPreview(project,path,operation);
    }
    std::uint32_t bytes=0;const auto info=ReadPreviewInfo(in,bytes);
    LookScene s;s.width=info.at("width");s.height=info.at("height");s.peak=info.at("peak");
    const auto n=std::size_t(s.width)*s.height;
    if(info.at("identity")!=project.identity || !s.width || !s.height ||
        std::max(s.width,s.height)>LookProjectInternal::PreviewDimension ||
        fs::file_size(path)!=sizeof(Signature)+sizeof(bytes)+bytes+n*BytesPerPixel)
        throw std::runtime_error("Burst preview measurements do not match this project.");
    const auto& levels=info.at("levels");
    s.darkEv=levels.at(0);s.lowerToneEv=levels.at(1);s.brightEv=levels.at(2);
    s.metadata=Raw::Serialization::DeserializeMetadata(info.at("metadata"));
    Read(in,s.rgb,n);Read(in,s.evidence,n);Read(in,s.nearLuma,n);Read(in,s.broadLuma,n);
    if(!std::isfinite(s.peak) || s.peak<=0 || !std::isfinite(s.darkEv) ||
       !std::isfinite(s.lowerToneEv) || !std::isfinite(s.brightEv))
        throw std::runtime_error("Invalid saved Burst scene brightness.");
    for(std::size_t i=0;i<n;++i){
        if(i%16384==0 && operation.shouldCancel && operation.shouldCancel())throw std::runtime_error("Preview canceled.");
        const auto& c=s.rgb[i];const auto& e=s.evidence[i];
        if(!std::isfinite(c[0])||!std::isfinite(c[1])||!std::isfinite(c[2])||!std::isfinite(e.confidence)||
           !std::isfinite(e.halo)||!std::isfinite(e.featheredHalo)||!std::isfinite(s.nearLuma[i])||!std::isfinite(s.broadLuma[i]))
            throw std::runtime_error("Invalid saved Burst preview measurement.");
    }
    MeasureLookToneKey(s);
    PrepareLookHighlightRegions(s,operation.shouldCancel);
    FillMissingCover(project,s,operation);
    return s;
}
}
