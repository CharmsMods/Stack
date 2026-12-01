#include "BurstSpatialGuide.h"
#include "CaptureCorrespondence.h"
#include "PreparedTileSampler.h"
#include "ParallelProcessing.h"
#include "ProcessingInternal.h"
#include <algorithm>
#include <cmath>
#include <mutex>
#include <numeric>

namespace Raw::Bracketing {
namespace {
constexpr int dx[]={2,0,2,-2},dy[]={0,2,2,2};
struct Direction {
    std::array<double,4> signedContrast{};
    double energy=0,weight=0,squared=0;
    void Add(const std::array<double,4>& contrast,double w) {
        weight+=w;squared+=w*w;
        for(unsigned c=0;c<4;++c) {
            signedContrast[c]+=w*contrast[c];
            energy+=w*contrast[c]*contrast[c]*.25;
        }
    }
    std::uint8_t Agreement() const {
        if(weight*weight<1.8*squared||weight<=0)return 0;
        double repeated=0;
        for(double v:signedContrast)repeated=std::max(repeated,v*v/squared);
        // A noise-sized difference can change sign from frame to frame.
        // Large contradictory differences also veto borrowing (e.g. motion).
        const double excess=std::max(0.,repeated-2.)+std::max(0.,energy/weight-1.5);
        return static_cast<std::uint8_t>(std::lround(255./(1.+excess*excess)));
    }
};
struct Cell {std::array<double,4> value{},variance{};};
bool ReadCell(const PreparedSource& s,const Mfd::CfaLayout& layout,PreparedTileSampler& sampler,
    Mfd::RawCoordinate point,Cell& cell,std::string& error) {
    if(!std::isfinite(point.x)||!std::isfinite(point.y)||point.x<0||point.y<0||
       point.x>s.frame.activeExtent.width-2||point.y>s.frame.activeExtent.height-2)return false;
    const int left=2*int(std::round(point.x*.5)),top=2*int(std::round(point.y*.5));
    for(unsigned c=0;c<4;++c) {
        const int x=left+(c&1),y=top+(c>>1);
        Mfd::SameCfaTapInput tap;
        if(!sampler.ReadSample(s.frame,x,y,tap,&error))return false;
        if(tap.sampleFlags||!std::isfinite(tap.normalizedSample)||tap.normalizedSample>=.95||
           !std::isfinite(tap.comparisonGain)||tap.comparisonGain<=0)return false;
        const auto& noise=s.noise.sites[unsigned(layout.SiteAt(x,y))];
        const double gain=tap.comparisonGain*s.scale;
        cell.value[c]=tap.normalizedSample*gain;
        cell.variance[c]=gain*gain*(noise.shotScale*std::max(0.,double(tap.normalizedSample))+
            noise.offsetVariance+(noise.quantizationIncluded?0.:noise.quantizationVariance));
        if(!std::isfinite(cell.value[c])||!std::isfinite(cell.variance[c])||cell.variance[c]<=0)return false;
    }
    return true;
}
bool MeasureGuideTile(const ProcessingRequest& request,const PreparedDataset& data,BurstSpatialGuide& guide,
    unsigned left,unsigned top,unsigned columns,unsigned rows,std::size_t& supported,std::string& error) {
    PreparedTileSampler sampler(data.OpenTileCache(),8);
    std::vector<std::array<Direction,4>> stats(std::size_t(rows)*columns);
    for(const auto& source:data.sources) {
        if(!source.enabled)continue;
        Mfd::CfaLayout layout;Mfd::CfaLayout::TryCreate(source.frame.activeCfaPattern,layout);
        const bool reference=&source==&data.sources[data.origin];
        for(unsigned y=0;y<rows;++y) {
            if(request.shouldCancel&&request.shouldCancel()){error="Canceled";return false;}
            for(unsigned x=0;x<columns;++x) {
                const double px=(left+x)*8.+4,py=(top+y)*8.+4;
                if(!source.reviewExclusions.empty()&&source.Excluded(px,py))continue;
                const auto m=EvaluateCaptureCorrespondence(source,{px,py},reference);
                if(m.confidence<=0)continue;
                Cell center;
                if(!ReadCell(source,layout,sampler,m.sourceRaw,center,error)){if(!error.empty())return false;continue;}
                auto& directions=stats[std::size_t(y)*columns+x];
                for(unsigned d=0;d<4;++d) {
                    const auto n=EvaluateCaptureCorrespondence(source,{px+dx[d],py+dy[d]},reference);
                    if(n.confidence<=0)continue;
                    // Reject folds or a CFA rounding change across a motion boundary.
                    if(std::abs((n.sourceRaw.x-m.sourceRaw.x)-dx[d])>.35||
                       std::abs((n.sourceRaw.y-m.sourceRaw.y)-dy[d])>.35)continue;
                    Cell neighbor;
                    if(!ReadCell(source,layout,sampler,{m.sourceRaw.x+dx[d],m.sourceRaw.y+dy[d]},neighbor,error)){
                        if(!error.empty())return false;continue;
                    }
                    std::array<double,4> contrast{};
                    for(unsigned c=0;c<4;++c)contrast[c]=(neighbor.value[c]-center.value[c])/
                        std::sqrt(center.variance[c]+neighbor.variance[c]);
                    directions[d].Add(contrast,std::min(m.confidence,n.confidence)*source.detailPreference);
                }
            }
        }
    }
    for(unsigned y=0;y<rows;++y)for(unsigned x=0;x<columns;++x) {
        auto& cell=guide.cells[std::size_t(top+y)*guide.width+left+x];
        const auto& directions=stats[std::size_t(y)*columns+x];
        for(unsigned d=0;d<4;++d)cell[d]=directions[d].Agreement();
        supported+=*std::max_element(cell.begin(),cell.end())>0;
    }
    return true;
}

}
std::array<float,4> BurstSpatialGuide::At(float x,float y) const {
    std::array<float,4> result{};
    if(cells.empty())return result;
    const float u=std::clamp((x-4.f)/stride,0.f,float(width-1));
    const float v=std::clamp((y-4.f)/stride,0.f,float(height-1));
    const unsigned ix=unsigned(u),iy=unsigned(v);
    for(unsigned j=0;j<2;++j)for(unsigned i=0;i<2;++i) {
        const auto& cell=cells[std::size_t(std::min(iy+j,height-1))*width+std::min(ix+i,width-1)];
        const float w=(i?u-ix:1-(u-ix))*(j?v-iy:1-(v-iy))/255.f;
        for(unsigned d=0;d<4;++d)result[d]+=w*cell[d];
    }
    return result;
}
bool MeasureSpatialGuide(const ProcessingRequest& request,PreparedDataset& data,
    std::vector<std::string>& diagnostics,std::string& error) {
    if(!NeedsBurstSpatialGuide(request.recipe)||std::count_if(data.sources.begin(),data.sources.end(),
        [](const auto& s){return s.enabled;})<2)return true;
    ProcessingTimer timer(data.stageSeconds,"directional_evidence");
    if(request.reportProgress)request.reportProgress(.52,"Measuring directional agreement across captures");
    auto& guide=data.spatialGuide;guide.width=(data.width+7)/8;guide.height=(data.height+7)/8;
    const auto count=std::size_t(guide.width)*guide.height;
    const auto tile=data.sources[data.origin].frame.tileRawPixels;
    // Each cell sees every source in the original order. Working in RAW-tile-sized
    // regions lets each reader reuse its taps and lets independent regions run together.
    const auto budget=request.memoryBudgetBytes/4;
    const auto outputBytes=count*sizeof(guide.cells.front());
    const auto readerBytes=10ull*tile*tile*9+16ull*1024;
    if(outputBytes>=budget||readerBytes>=budget-outputBytes) {
        error="Burst direction evidence exceeds the preparation memory budget.";return false;
    }
    unsigned side=std::max(1u,tile/BurstSpatialGuide::stride);
    const auto workerBytes=[&] {
        return readerBytes+std::uint64_t(std::min(side,guide.width))*std::min(side,guide.height)*sizeof(std::array<Direction,4>);
    };
    while(side>1 && workerBytes()>budget-outputBytes)side/=2;
    const unsigned across=(guide.width+side-1)/side,down=(guide.height+side-1)/side;
    const auto tiles=std::size_t(across)*down;
    const auto workers=std::min<std::size_t>({tiles,ResolveBracketingWorkerCount(request.memoryBudgetBytes,request.workerCount),
        static_cast<std::size_t>((budget-outputBytes)/workerBytes())});
    if(!workers){error="Burst direction evidence exceeds the preparation memory budget.";return false;}
    guide.cells.resize(count);
    std::vector<std::size_t> counts(tiles);
    std::mutex errorMutex;
    if(!ProcessParallelIndices(tiles,workers,request.shouldCancel,[&](std::size_t index) {
        const auto x=unsigned(index%across)*side,y=unsigned(index/across)*side;
        std::string tileError;
        if(MeasureGuideTile(request,data,guide,x,y,std::min(side,guide.width-x),std::min(side,guide.height-y),
            counts[index],tileError))return true;
        std::lock_guard<std::mutex> lock(errorMutex);
        if(error.empty())error=std::move(tileError);
        return false;
    })) {
        if(error.empty())error="Canceled";
        return false;
    }
    const auto supported=std::accumulate(counts.begin(),counts.end(),std::size_t{0});
    diagnostics.push_back("Burst direction agreement: "+std::to_string(supported)+" of "+std::to_string(count)+" spatial cells.");
    if(!supported)guide={};
    return true;
}
void SmoothVerifiedFlatPatch(Observation& output,const Observation* center,unsigned pitch,float confidence) {
    if(confidence<.05f)return;
    const auto usable=[](const Observation& o){
        return o.finite && !o.clipped && o.headroom>0 && o.support>0 && o.measurementVariance>0 &&
            (!o.localRejected || o.fixedReference || o.support>=1.8);
    };
    if(!usable(*center))return;
    double sum=0,squares=0,minDelta=0,maxDelta=0,noise=0,sensorSd=0,modelSd=0,support=center->support;
    unsigned count=0;
    // This small same-colour neighbourhood is rechecked at every output site.
    // A broad flat region in the review map cannot override a fine local edge.
    for(int dy=-2;dy<=2;dy+=2)for(int dx=-2;dx<=2;dx+=2){
        const auto& n=center[std::ptrdiff_t(dy)*pitch+dx];
        if(!usable(n))continue;
        const double delta=n.value-center->value;
        sum+=delta;squares+=delta*delta;minDelta=std::min(minDelta,delta);maxDelta=std::max(maxDelta,delta);
        noise+=n.measurementVariance;sensorSd+=std::sqrt(n.measurementVariance);
        modelSd+=std::sqrt(n.uncertaintyVariance);support=std::min(support,n.support);++count;
    }
    if(count<7)return;
    const double mean=sum/count, variance=std::max(0.,(squares-sum*mean)/(count-1)), expected=noise/count;
    const double peak=std::max(maxDelta-mean,mean-minDelta);
    const double flat=std::clamp((3.-variance/expected)/1.6,0.,1.);
    const double isolated=std::clamp((16.-peak*peak/expected)/6.,0.,1.);
    const double amount=.88*confidence*flat*isolated;
    if(amount<.001)return;
    output.value+=amount*(center->value+mean-output.value);
    // Averages across adjacent sites may share resampled taps. Carry the fully
    // correlated uncertainty bound and never credit additional captures.
    output.measurementVariance=std::pow((1-amount)*std::sqrt(output.measurementVariance)+amount*sensorSd/count,2);
    output.uncertaintyVariance=std::pow((1-amount)*std::sqrt(output.uncertaintyVariance)+amount*modelSd/count,2);
    output.variance=output.measurementVariance+output.uncertaintyVariance;
    output.support=std::min(output.support,support);
}
Observation SmoothBurstSample(const Observation* center,unsigned pitch,const std::array<float,4>& agreement,bool adaptive,float strength,int phaseX,int phaseY,float chroma) {
    Observation out=*center;
    const auto eligible=[adaptive](const Observation& o){return o.finite&&!o.clipped&&(!o.localRejected||(adaptive&&(o.support>=1.8||o.fixedReference)))&&
        o.headroom>0&&o.support>0&&o.measurementVariance>0&&o.uncertaintyVariance<=o.measurementVariance;};
    if(!eligible(out))return out;
    double total=1,value=out.value,sensorSd=std::sqrt(out.measurementVariance),modelSd=std::sqrt(out.uncertaintyVariance);
    for(unsigned d=0;d<4;++d)for(int sign:{-1,1}) {
        // Where matching failed, a weak single-frame bilateral filter can still
        // use neighbours within the measured noise floor. It adds no frame support.
        const double direction=std::max(double(agreement[d]),adaptive?.32:0.);
        if(direction<=0)continue;
        const auto& n=center[sign*(dx[d]+std::ptrdiff_t(dy[d])*pitch)];
        if(!eligible(n))continue;
        double candidate=n.value,candidateNoise=std::sqrt(n.measurementVariance);
        double candidateModel=std::sqrt(n.uncertaintyVariance),candidateSupport=n.support;
        if(chroma>0){
            // Transfer only the colour residual across adjacent Bayer cells. A
            // repeated luminance gradient should survive a request to reduce speckles.
            const auto* a=center-phaseX-std::ptrdiff_t(phaseY)*pitch;
            const auto* b=&n-phaseX-std::ptrdiff_t(phaseY)*pitch;
            double difference=0;bool measured=true;
            for(int j=0;j<2;++j)for(int i=0;i<2;++i){
                const auto q=std::ptrdiff_t(j)*pitch+i;
                measured&=eligible(a[q])&&eligible(b[q]);difference+=b[q].value-a[q].value;
            }
            if(measured){
                const double fraction=.25*chroma;
                candidate-=fraction*difference;
                // Overlapping sites can be correlated. Bound this colour residual
                // by the absolute coefficients of its eight measured samples.
                candidateNoise=0;candidateModel=0;
                for(int j=0;j<2;++j)for(int i=0;i<2;++i){
                    const auto q=std::ptrdiff_t(j)*pitch+i;
                    const double peerWeight=i==phaseX&&j==phaseY?1.-fraction:fraction;
                    candidateNoise+=fraction*std::sqrt(a[q].measurementVariance)+peerWeight*std::sqrt(b[q].measurementVariance);
                    candidateModel+=fraction*std::sqrt(a[q].uncertaintyVariance)+peerWeight*std::sqrt(b[q].uncertaintyVariance);
                    candidateSupport=std::min({candidateSupport,a[q].support,b[q].support});
                }
            }
        }
        const double diff=candidate-center->value;
        const double z2=diff*diff/(n.measurementVariance+center->measurementVariance);
        const double w=strength*(d<2?.20:.12)*direction*std::exp(-z2)*std::min(1.,center->measurementVariance/n.measurementVariance);
        if(w<.001)continue;
        total+=w;value+=w*candidate;sensorSd+=w*candidateNoise;
        modelSd+=w*candidateModel;out.support=std::min(out.support,candidateSupport);
    }
    if(total==1)return out;
    out.value=value/total;
    // Overlapping aligned footprints share taps. Use the correlated bound;
    // neighbouring pixels never add independent capture support.
    out.measurementVariance=std::pow(sensorSd/total,2);
    out.uncertaintyVariance=std::pow(modelSd/total,2);
    out.variance=out.measurementVariance+out.uncertaintyVariance;
    return out;
}
}
