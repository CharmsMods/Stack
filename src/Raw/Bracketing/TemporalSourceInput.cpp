#include "TemporalSourceInput.h"
#include "CaptureCorrespondence.h"
#include "GuideCovariance.h"
#include "GroupMemory.h"
#include "SceneColorContract.h"
#include <algorithm>
#include <cmath>

namespace Raw::Bracketing::TemporalInput {
namespace {
bool Canceled(const ProcessingRequest& request) { return request.shouldCancel && request.shouldCancel(); }
}

bool Region(const PreparedSource& source,const PreparedDataset& data,int left,int top,int width,int height,
    const ProcessingRequest& request,std::vector<Tap>& out,std::string& error,
    const Mfd::PreparedRawTile* resident){
    out.assign(std::size_t(width)*height,{0,1,2,0});
    const auto side=source.frame.tileRawPixels;
    if(!side){error="A prepared RAW source has no tile extent.";return false;}
    const int x0=std::max(0,left),y0=std::max(0,top),x1=std::min(int(data.width),left+width),y1=std::min(int(data.height),top+height);
    if(x0>=x1||y0>=y1)return true;
    // Whole-region borrowing leaves the ordinary source-tile copy kernel
    // unchanged. Partial guide halos still require their backing tiles.
    if(resident&&resident->originX<=unsigned(x0)&&resident->originY<=unsigned(y0)&&
        unsigned(x1)-resident->originX<=resident->extent.width&&unsigned(y1)-resident->originY<=resident->extent.height) {
        if(Canceled(request)){error="Canceled";return false;}
        const auto& t=*resident;
        for(int y=y0;y<y1;++y)for(int x=x0;x<x1;++x) {
            const auto q=std::size_t(y-t.originY)*t.extent.width+x-t.originX;
            out[std::size_t(y-top)*width+x-left]={t.normalizedMosaic[q],t.comparisonGain[q],float(t.sampleFlags[q]),0};
        }
        return true;
    }
    auto cache=data.OpenTileCache();
    for(unsigned ty=unsigned(y0)/side;ty<=unsigned(y1-1)/side;++ty)for(unsigned tx=unsigned(x0)/side;tx<=unsigned(x1-1)/side;++tx){
        if(Canceled(request)){error="Canceled";return false;}
        std::shared_ptr<const Mfd::PreparedRawTile> lease;
        if(Mfd::ReadPreparedTile(source.frame,*cache,tx,ty,lease,&error)!=Mfd::TileCacheReadStatus::Hit)return false;
        const auto& t=*lease;
        for(int y=std::max(y0,int(t.originY));y<std::min(y1,int(t.originY+t.extent.height));++y)
            for(int x=std::max(x0,int(t.originX));x<std::min(x1,int(t.originX+t.extent.width));++x){
                const auto q=std::size_t(y-t.originY)*t.extent.width+x-t.originX;
                out[std::size_t(y-top)*width+x-left]={t.normalizedMosaic[q],t.comparisonGain[q],float(t.sampleFlags[q]),0};
            }
    }
    return true;
}

bool Prepare(const ProcessingRequest& request,const PreparedDataset& data,const PreparedSource& source,
    const Mfd::PreparedRawTile& origin,bool aligned,std::size_t maxSource,SourceTile& input,std::string& error) {
    const int left=int(origin.originX),top=int(origin.originY),width=int(origin.extent.width),height=int(origin.extent.height);
    const auto count=std::size_t(width)*height;
    const bool guideEnabled=request.recipe.alignmentMode==AlignmentMode::AutomaticLocal;
    auto& mapping=input.mapping;
    auto& sx=input.x;auto& sy=input.y;auto& sw=input.width;auto& sh=input.height;
    sx=left;sy=top;sw=width;sh=height;
    if(aligned){
        mapping.resize(count);
        double minX=double(data.width),minY=double(data.height),maxX=0,maxY=0;
        for(int y=0;y<height;++y){if(Canceled(request)){error="Canceled";return false;}
            for(int x=0;x<width;++x){
                Mfd::RawMappingJacobian jacobian;
                const Mfd::RawCoordinate point{double(left+x),double(top+y)};
                auto* derivative=guideEnabled?&jacobian:nullptr;
                const auto c=IsNativeBayerMode(request.recipe.reconstruction)?
                    EvaluateNativeCorrespondence(source,point,derivative):
                    EvaluateCaptureCorrespondence(source,point,false,nullptr,derivative);
                mapping[std::size_t(y)*width+x]={c.sourceRaw.x,c.sourceRaw.y,c.covarianceRaw.xxRawPixelsSquared,
                    c.covarianceRaw.xyRawPixelsSquared,c.covarianceRaw.yyRawPixelsSquared,c.confidence};
                mapping[std::size_t(y)*width+x].modelVarianceFactor=c.modelVarianceFactor;
                Mfd::SymmetricRawCovariance guideCovariance;
                if(guideEnabled&&c.confidence>0&&TryGuideCovariance(c.covarianceRaw,jacobian,guideCovariance)) {
                    auto& m=mapping[std::size_t(y)*width+x];
                    m.guideXX=guideCovariance.xxRawPixelsSquared;
                    m.guideXY=guideCovariance.xyRawPixelsSquared;
                    m.guideYY=guideCovariance.yyRawPixelsSquared;
                }
                if(std::isfinite(c.sourceRaw.x)&&std::isfinite(c.sourceRaw.y)&&
                    c.sourceRaw.x>=-4&&c.sourceRaw.y>=-4&&c.sourceRaw.x<data.width+4.&&c.sourceRaw.y<data.height+4.){
                    minX=std::min(minX,c.sourceRaw.x);minY=std::min(minY,c.sourceRaw.y);
                    maxX=std::max(maxX,c.sourceRaw.x);maxY=std::max(maxY,c.sourceRaw.y);}
            }}
        sx=std::max(0,int(std::floor(minX))-6);sy=std::max(0,int(std::floor(minY))-6);
        const auto right=std::min(int(data.width),int(std::ceil(maxX))+7),bottom=std::min(int(data.height),int(std::ceil(maxY))+7);
        sw=std::max(1,right-sx);sh=std::max(1,bottom-sy);
    }
    if(std::size_t(sw)*sh>maxSource){error="GPU capture combining warp exceeds the source-region workspace allowance.";return false;}
    const auto* resident=(&source==&data.sources[data.origin])?&origin:nullptr;
    if(!Region(source,data,sx,sy,sw,sh,request,input.taps,error,resident))return false;
    const bool exclusions=!source.reviewExclusions.empty();
    if(exclusions){
        mapping.resize(count);
        for(int y=0;y<height;++y)for(int x=0;x<width;++x){auto& m=mapping[std::size_t(y)*width+x];
            if(!aligned)m.modelVarianceFactor=0;
            if(source.Excluded(left+x,top+y))m.modelVarianceFactor=-1;}
    }
    return true;
}

std::uint64_t ReuseAllowance(const ProcessingRequest& request,const PreparedDataset& data) {
    const auto& frame=data.sources[data.origin].frame;
    const auto side=frame.tileRawPixels;
    const auto workerBytes=GroupWorkerBytes(request.recipe.groups.size(),side,data.sources.size(),
        request.memoryBudgetBytes,request.recipe.reconstruction!=ReconstructionMode::NativeDenoise);
    const auto reserve=GroupOutputReserveBytes(std::uint64_t(data.width)*data.height)+
        SceneColorEvidence::WorkingBytes(data.width,data.height,side);
    const auto workers=GroupWorkerCount(request,std::size_t(frame.tileColumns)*frame.tileRows,reserve,workerBytes);
    if(!workers)return 0;
    // GroupWorkerBytes charges a detail accumulator per group. GPU combining
    // streams the groups through one accumulator. Lend the unused reservations
    // to this tile only; all retained inputs die before CPU detail processing.
    const std::uint64_t expandedSide=std::uint64_t(side)+8;
    const auto groups=request.recipe.groups.size();
    const auto unusedAccumulators=(groups?groups-1:0)*expandedSide*expandedSide*sizeof(DetailFusionAccumulator);
    const auto slack=(request.memoryBudgetBytes-reserve)/workers-workerBytes;
    return unusedAccumulators+std::min<std::uint64_t>(64ull*1024*1024,slack);
}
}
