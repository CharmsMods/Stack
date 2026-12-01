#include "NativeGlobalSupport.h"
#include "ParallelProcessing.h"
#include <algorithm>
#include <cmath>

namespace Raw::Bracketing {
namespace {
constexpr auto invalidAlignment=Mfd::ReliabilityRejectMask(Mfd::ReliabilityRejectBit::AlignmentInvalid);

// Four-by-four Bayer cells per decision. The overlapping test footprint
// includes a displacement margin around the entire output block.
constexpr int blockPixels=8;
struct OverviewBoundary {
    std::array<std::uint8_t,64> missing{};
    double xScale=0,yScale=0;
    static constexpr std::array<int,8> dx={-1,0,1,-1,1,-1,0,1},dy={-1,-1,-1,0,0,1,1,1};
    OverviewBoundary(std::uint64_t bins,Mfd::PixelExtent extent) {
        if(!bins)return;
        xScale=8./extent.width;yScale=8./extent.height;
        for(int bin=0;bin<64;++bin)if(bins&(std::uint64_t(1)<<bin))for(unsigned d=0;d<8;++d) {
            const int x=bin%8+dx[d],y=bin/8+dy[d];
            if(x>=0&&x<8&&y>=0&&y<8&&!(bins&(std::uint64_t(1)<<(8*y+x))))missing[bin]|=1u<<d;
        }
    }
    double Confidence(double rawX,double rawY) const {
        const double x=std::clamp(rawX*xScale,0.,std::nextafter(8.,0.));
        const double y=std::clamp(rawY*yScale,0.,std::nextafter(8.,0.));
        const int ix=int(x),iy=int(y);const auto neighbors=missing[8*iy+ix];
        if(!neighbors)return 1;
        // Fall off entirely inside corroborated bins. Distance to a diagonal
        // missing bin matters near a corner shared by three supported bins.
        constexpr double band=.20;
        double nearest=band*band;
        for(unsigned d=0;d<8;++d)if(neighbors&(1u<<d)) {
            const double u=dx[d]<0?x-ix:dx[d]>0?ix+1-x:0;
            const double v=dy[d]<0?y-iy:dy[d]>0?iy+1-y:0;
            nearest=std::min(nearest,u*u+v*v);
        }
        if(nearest>=band*band)return 1;
        const double t=std::sqrt(nearest)/band;
        return t*t*(3-2*t);
    }
};
struct Moments {
    double sum=0,squares=0,variance=0;
    void Add(double signal,double noise) {
        sum+=signal;squares+=signal*signal;variance+=noise;
    }
    double Structure(int n)const {
        return std::max(0.,(squares-sum*sum/n)/(n-1)-variance/n);
    }
};

bool GlobalCandidate(const PreparedSource& source,const Mfd::AffineModel& warp,Mfd::RawCoordinate center) {
    const auto& grid=*source.localMotion;
    const auto ix=std::llround((center.x-grid.originRawX)/grid.spacingRawX);
    const auto iy=std::llround((center.y-grid.originRawY)/grid.spacingRawY);
    if(ix<0||iy<0||ix>=grid.width||iy>=grid.height)return false;
    const auto& node=grid.nodes[std::size_t(iy)*grid.width+ix];
    if(node.state==Mfd::MotionNodeState::Rejected) {
        using R=Mfd::MotionNodeRejectReason;
        return node.rejectReason==R::AmbiguousMatch||node.rejectReason==R::NoDiscreteCandidate||
            node.rejectReason==R::UnobservableUnsafe||node.rejectReason==R::ForwardBackwardUnavailable||
            node.rejectReason==R::SubpixelFailure;
    }
    const auto global=warp.Map(node.centerRaw);
    const auto local=grid.globalWarp.Map(node.centerRaw);
    return std::hypot(local.x+node.residualRaw.x-global.x,local.y+node.residualRaw.y-global.y)
        +node.positionalSigmaRaw<=kGlobalCheckRadiusRaw;
}

double PatchConfidence(const PreparedSource& source,const Mfd::AffineModel& warp,const Mfd::CfaPlanePyramid& reference,
    const Mfd::CfaPlanePyramid& alternate,int left,int top) {
    if(!GlobalCandidate(source,warp,{double(left+blockPixels/2),double(top+blockPixels/2)}))return 0;
    double worst=0;
    for(unsigned c=0;c<4;++c) {
        const auto site=static_cast<Mfd::CfaSite>(c);
        const auto offset=reference.layout.OffsetFor(site);
        const auto& ref=reference.planes[c].front();const auto& alt=alternate.planes[c].front();
        Moments a,b;double squaredError=0;
        int n=0;
        for(int dy=-int(kGlobalCheckRadiusRaw);dy<blockPixels+kGlobalCheckRadiusRaw;dy+=4)
            for(int dx=-int(kGlobalCheckRadiusRaw);dx<blockPixels+kGlobalCheckRadiusRaw;dx+=4) {
                const int x=left+dx,y=top+dy;
                if(x<0||y<0||unsigned(x/2)>=ref.extent.width||unsigned(y/2)>=ref.extent.height)return 0;
                const auto ri=std::size_t(y/2)*ref.extent.width+x/2;
                if(!ref.validMask[ri])return 0;
                const auto mapped=warp.Map({double(x)+offset.x,double(y)+offset.y});
                const auto plane=alternate.layout.RawToPlane(mapped,site);
                if(!(plane.x>=0&&plane.y>=0&&plane.x+1<alt.extent.width&&plane.y+1<alt.extent.height))return 0;
                const int ax=int(plane.x),ay=int(plane.y);
                const double u=plane.x-ax,v=plane.y-ay;
                double signal=0,noise=0;
                for(unsigned tap=0;tap<4;++tap) {
                    const double w=(tap%2?u:1-u)*(tap/2?v:1-v);
                    if(!w)continue;
                    const auto ai=(std::size_t(ay)+tap/2)*alt.extent.width+ax+tap%2;
                    if(!alt.validMask[ai])return 0;
                    signal+=w*alt.signal[ai];noise+=w*w*alt.variance[ai];
                }
                signal*=source.scale;noise*=source.scale*source.scale;
                a.Add(ref.signal[ri],ref.variance[ri]);b.Add(signal,noise);
                const double diff=ref.signal[ri]-signal;
                squaredError+=diff*diff;++n;
            }
        const double noise=std::max(1e-12,(a.variance+b.variance)/n);
        // Calibration uncertainty is common to the patch, never divided by n.
        const double calibration=std::min(.03,std::sqrt(source.scaleVariance)/source.scale)*std::abs(b.sum/n);
        const double bias=std::max(0.,std::abs(a.sum-b.sum)/n-calibration);
        // Test agreement and displacement risk independently. Even a perfect
        // mean match cannot authorize the transfer of a contrasting edge.
        const double mismatch=std::max(bias*bias/(noise*2/n),
            squaredError/(n*(noise+calibration*calibration)));
        worst=std::max({worst,mismatch,a.Structure(n)/noise,b.Structure(n)/noise});
        if(!std::isfinite(squaredError)||!std::isfinite(noise)||!std::isfinite(bias)||worst>=16)return 0;
    }
    return Mfd::FlatTopQuinticGate(std::sqrt(worst),1.5,4.);
}
}

bool VerifyNativeGlobalSupport(const ProcessingRequest& request,const PreparedSource& source,
    const Mfd::CfaPlanePyramid& reference,const Mfd::CfaPlanePyramid& alternate,Mfd::ReliabilityMap& map) {
    const bool overview=!source.globalAlignmentAccepted&&source.nativeOverviewBins&&source.overviewPatchWarp;
    if((!source.globalAlignmentAccepted&&!overview)||!source.localMotion||!source.localMotion->valid||
        !(source.localMotion->spacingRawX>0&&source.localMotion->spacingRawY>0)||
        !(source.scale>0&&std::isfinite(source.scale)&&source.scaleVariance>=0&&std::isfinite(source.scaleVariance)))return true;
    const auto& warp=overview?*source.overviewPatchWarp:source.alignment;
    const OverviewBoundary boundary(overview?source.nativeOverviewBins:0,reference.rawExtent);
    const unsigned step=2*map.cellStrideBayerCells;
    if(!step||blockPixels%step)return true;
    const unsigned block=blockPixels/step,w=static_cast<unsigned>(map.cellExtent.width),h=static_cast<unsigned>(map.cellExtent.height);
    return ProcessParallelIndices((h+block-1)/block,request.workerCount,request.shouldCancel,[&](std::size_t row) {
        for(unsigned x=0;x<w;x+=block) {
            const unsigned y=unsigned(row)*block;
            if(overview) {
                const unsigned x0=x*step,y0=y*step;
                const unsigned width=unsigned(reference.rawExtent.width),height=unsigned(reference.rawExtent.height);
                bool corroborated=true;
                for(auto py:{y0,std::min(y0+blockPixels-1,height-1)})for(auto px:{x0,std::min(x0+blockPixels-1,width-1)}) {
                    const unsigned bin=unsigned(std::uint64_t(py)*8/height)*8+unsigned(std::uint64_t(px)*8/width);
                    corroborated&=(source.nativeOverviewBins&(std::uint64_t(1)<<bin))!=0;
                }
                if(!corroborated)continue;
            }
            const unsigned endY=std::min(y+block,h),endX=std::min(x+block,w);
            bool needed=false;
            for(unsigned yy=y;yy<endY&&!needed;++yy)for(unsigned xx=x;xx<endX;++xx)
                needed|=map.cells[std::size_t(yy)*w+xx].rejectionBits==invalidAlignment;
            if(!needed)continue;
            const double q=PatchConfidence(source,warp,reference,alternate,x*step,y*step);
            if(q<=0)continue;
            for(unsigned yy=y;yy<endY;++yy)for(unsigned xx=x;xx<endX;++xx) {
                auto& cell=map.cells[std::size_t(yy)*w+xx];
                if(cell.rejectionBits!=invalidAlignment)continue;
                const double weight=overview?boundary.Confidence((xx+.5)*step,(yy+.5)*step):1.;
                if(weight>0){cell.rejectionBits|=kNativeGlobalVerified;cell.reliability=q*weight;}
            }
        }
        return true;
    });
}
}
