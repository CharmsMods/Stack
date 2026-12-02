#include "LookCaptureArchive.h"
#include "ProcessingInternal.h"
#include "Raw/RawMetadataSerialization.h"
#include <fstream>

namespace Raw::Bracketing {
namespace {
namespace fs=std::filesystem;
using Json=nlohmann::json;
void CheckCancel(const std::function<bool()>& cancel) {
    if(cancel&&cancel())throw std::runtime_error("Canceled while saving Burst capture evidence.");
}
Json Coordinate(Mfd::RawCoordinate p){return {p.x,p.y};}
Json Extent(Mfd::PixelExtent p){return {p.width,p.height};}
Json Covariance(Mfd::SymmetricRawCovariance c){return {c.xxRawPixelsSquared,c.xyRawPixelsSquared,c.yyRawPixelsSquared};}
Json Affine(const Mfd::AffineModel& a) {
    return {{"center",Coordinate(a.centerRaw)},{"linear",a.linear},{"translation",Coordinate(a.translationRaw)}};
}
void Save(const fs::path& destination,const Json& value) {
    std::ofstream out(destination,std::ios::binary);
    out.exceptions(std::ios::badbit|std::ios::failbit);
    Json::to_cbor(value,out);out.close();
}
Json Geometry(const PreparedSource& s) {
    Json j={{"affine",Affine(s.alignment)},{"globalAccepted",s.globalAlignmentAccepted},
        {"localRegistered",s.localMotionHasRegisteredGeometry},{"motionRevision",s.motionRevision}};
    if(s.localMotion) {
        const auto& m=*s.localMotion;
        Json nodes=Json::array();
        for(const auto& n:m.nodes)nodes.push_back({n.gridX,n.gridY,Coordinate(n.centerRaw),Coordinate(n.residualRaw),
            Covariance(n.covarianceRaw),int(n.state),int(n.rejectReason),n.confidence});
        j["local"]={{"valid",m.valid},{"failure",int(m.failure)},{"referenceExtent",Extent(m.referenceRawExtent)},
            {"sourceExtent",Extent(m.sourceRawExtent)},{"warp",Affine(m.globalWarp)},{"width",m.width},{"height",m.height},
            {"origin",{m.originRawX,m.originRawY}},{"spacing",{m.spacingRawX,m.spacingRawY}},{"nodes",std::move(nodes)}};
    }
    if(s.refinedMotion) {
        const auto& f=*s.refinedMotion;Json cells=Json::array();
        for(const auto& c:f.cells)cells.push_back({Coordinate(c.delta),Covariance(c.covariance),c.confidence});
        j["refinement"]={{"width",f.width},{"height",f.height},{"spacing",f.spacing},{"cells",std::move(cells)}};
    }
    return j;
}
template<class T> void WriteValues(std::ostream& out,const std::vector<T>& data) {
    if(!data.empty())out.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()*sizeof(T)));
}
Json SaveReliability(const Mfd::ReliabilityStore& r,const fs::path& folder,const std::function<bool()>& cancel) {
    std::ofstream out(folder/L"reliability.bin",std::ios::binary);
    out.exceptions(std::ios::badbit|std::ios::failbit);
    Json index=Json::array();
    for(const auto& t:r.tiles) {
        CheckCancel(cancel);
        index.push_back({t.tileX,t.tileY,t.originCellX,t.originCellY,Extent(t.extent),std::int64_t(out.tellp()),
            t.uint16Values.size(),t.floatValues.size(),t.rejectionBits.size()});
        WriteValues(out,t.uint16Values);WriteValues(out,t.floatValues);WriteValues(out,t.rejectionBits);
    }
    out.close();
    return {{"contract",r.contractId},{"version",r.contractVersion},{"format",int(r.format)},
        {"rawExtent",Extent(r.rawExtent)},{"cellExtent",Extent(r.cellExtent)},{"strideBayerCells",r.cellStrideBayerCells},
        {"tileCells",r.tileCells},{"tilesX",r.tilesX},{"tilesY",r.tilesY},{"index",std::move(index)}};
}
void SaveTiles(const fs::path& source,const fs::path& dest,const Mfd::PreparedRawFrame& frame,
    const std::function<bool()>& cancel) {
    if(!frame.tileColumns||!frame.tileRows||frame.cacheKey.size()!=64||
       frame.cacheKey.find_first_not_of("0123456789abcdefABCDEF")!=std::string::npos)
        throw std::runtime_error("Invalid prepared capture tile index.");
    fs::create_directory(dest);
    for(unsigned y=0;y<frame.tileRows;++y)for(unsigned x=0;x<frame.tileColumns;++x) {
        CheckCancel(cancel);
        const auto name="tile-"+std::to_string(y)+"-"+std::to_string(x)+".mfdn";
        const auto from=source/frame.cacheKey/name,to=dest/name;
        // Cache publications replace files atomically, so an archived hard link stays immutable.
        std::error_code error;fs::create_hard_link(from,to,error);
        if(error)fs::copy_file(from,to);
    }
}
}
void ArchiveLookCaptures(const BracketingResult& result,const fs::path& directory,const std::function<bool()>& cancel) {
    if(!result.analysis||!result.analysis->prepared)throw std::runtime_error("Burst capture measurements are unavailable.");
    const auto& data=*result.analysis->prepared;
    fs::create_directory(directory);
    Json index={{"version",1},{"origin",data.origin},{"motionIdentity",data.motionIdentity},
        {"width",data.width},{"height",data.height},{"frames",Json::array()}};
    for(const auto& s:data.sources) {
        CheckCancel(cancel);
        const auto& f=s.frame;
        auto id=std::to_string(index["frames"].size()+1);
        const auto folder=directory/id;
        fs::create_directory(folder);
        SaveTiles(data.directory,folder/L"tiles",f,cancel);
        Json noise=Json::array();
        for(const auto& site:s.noise.sites)noise.push_back({site.shotScale,site.offsetVariance,site.quantizationVariance,
            site.residualModelTau0,site.residualModelTau1,site.quantizationIncluded});
        const auto& rect=f.sensorActiveArea;
        Json j={{"id",s.id},{"sha256",f.sourceContentSha256},{"bytes",f.sourceByteSize},{"key",f.cacheKey},
            {"tileContract",f.contractId},{"tileVersion",f.contractVersion},{"grid",{f.tileColumns,f.tileRows}},
            {"tileRawPixels",f.tileRawPixels},{"active",Extent(f.activeExtent)},{"sensorRect",{rect.top,rect.left,rect.bottom,rect.right}},
            {"activeCfa",int(f.activeCfaPattern)},{"camera",Raw::Serialization::SerializeMetadata(s.metadata)},
            {"group",s.group},{"enabled",s.enabled},{"exclusions",s.reviewExclusions},{"scale",s.scale},
            {"scaleVariance",s.scaleVariance},{"exposureCalibrated",s.exposureCalibrated},{"detailPreference",s.detailPreference},
            {"calibrationChannelMask",s.calibrationChannelMask},{"noiseIdentity",s.noise.identitySha256},
            {"noiseSites",std::move(noise)},{"geometry",Geometry(s)}};
        if(s.reliability)j["reliability"]=SaveReliability(*s.reliability,folder,cancel);
        Save(folder/L"frame.cbor",j);
        index["frames"].push_back({{"folder",id},{"frame",s.id}});
    }
    Save(directory/L"index.cbor",index);
}
}
