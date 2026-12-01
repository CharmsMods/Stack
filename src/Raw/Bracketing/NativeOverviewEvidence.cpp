#include "NativeOverviewEvidence.h"
#include "NativeGlobalSupport.h"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>

namespace Raw::Bracketing {
namespace {
// Four RAW pixels per sample. A 76-pixel template can move up to 20 pixels.
constexpr int radius=5,side=19,window=side+2*radius,half=window/2;
struct Mean {double signal=0,variance=0;};
bool Block(const Mfd::CfaPyramidLevel& p,int x,int y,Mean& result) {
    const auto i=std::size_t(y*2)*p.extent.width+x*2;
    for(auto offset:{std::size_t(0),std::size_t(1),std::size_t(p.extent.width),std::size_t(p.extent.width+1)}) {
        if(!p.validMask[i+offset])return false;
        result.signal+=.25*p.signal[i+offset];result.variance+=.0625*p.variance[i+offset];
    }
    return true;
}
bool Inside(const Mfd::CfaPlanePyramid& p,int x,int y) {
    return x>=half&&y>=half&&x+half<int(p.rawExtent.width/4)&&y+half<int(p.rawExtent.height/4);
}
bool Excluded(const PreparedSource& source,int x,int y) {
    for(const auto& r:source.reviewExclusions) {
        const double dx=(std::clamp(double(r[0]),double(4*(x-half)),double(4*(x+half)+3))-r[0])*r[2];
        const double dy=(std::clamp(double(r[1]),double(4*(y-half)),double(4*(y+half)+3))-r[1])*r[3];
        if(dx*dx+dy*dy<=1)return true;
    }
    return false;
}
bool Green(const Mfd::CfaPlanePyramid& p,int cx,int cy,cv::Mat& image) {
    for(int y=0;y<window;++y)for(int x=0;x<window;++x) {
        Mean g;
        for(const auto site:{Mfd::CfaSite::Green0,Mfd::CfaSite::Green1})
            if(!Block(p.planes[std::size_t(site)].front(),cx+x-half,cy+y-half,g))return false;
        image.at<float>(y,x)=float(.5*g.signal);
    }
    return true;
}
bool MatchPatch(const cv::Mat& image,const cv::Mat& patch,cv::Mat& scores,cv::Point& peak,bool& distinctive) {
    cv::matchTemplate(image,patch,scores,cv::TM_CCOEFF_NORMED);
    double best=0;cv::minMaxLoc(scores,nullptr,&best,nullptr,&peak);
    if(!std::isfinite(best)||best<.90)return false;
    double rival=-1;
    for(int y=0;y<scores.rows;++y)for(int x=0;x<scores.cols;++x)
        if(std::abs(x-peak.x)>2||std::abs(y-peak.y)>2)rival=std::max(rival,double(scores.at<float>(y,x)));
    distinctive=best-rival>.02;
    return best-rival>.002;
}
bool Ratio(const Mfd::CfaPlanePyramid& a,const Mfd::CfaPlanePyramid& b,int x,int y,int bx,int by,double& ev) {
    std::array<double,3> values{};unsigned colors=0;
    for(auto site:{Mfd::CfaSite::Red,Mfd::CfaSite::Green0,Mfd::CfaSite::Blue}) {
        const auto& pa=a.planes[std::size_t(site)].front();const auto& pb=b.planes[std::size_t(site)].front();
        Mean va,vb;bool valid=true;
        for(int j=-side/2;j<=side/2&&valid;++j)for(int i=-side/2;i<=side/2;++i) {
            if(!Block(pa,x+i,y+j,va)||!Block(pb,bx+i,by+j,vb)){valid=false;break;}
        }
        if(!valid||std::min(va.signal,vb.signal)<side*side*.0005||va.signal<=3*std::sqrt(va.variance)||
           vb.signal<=3*std::sqrt(vb.variance))continue;
        values[colors++]=std::log2(va.signal/vb.signal);
    }
    if(colors<2)return false;
    std::sort(values.begin(),values.begin()+colors);
    if(!std::isfinite(values[0])||!std::isfinite(values[colors-1])||values[colors-1]-values[0]>.08)return false;
    ev=.5*(values[(colors-1)/2]+values[colors/2]);return true;
}
struct Bin {std::vector<double> gains;unsigned nearby=0,displaced=0;};
double Median(std::vector<double>& v) {
    std::sort(v.begin(),v.end());
    return .5*(v[(v.size()-1)/2]+v[v.size()/2]);
}
}

bool MeasureNativeOverviewExposure(const ProcessingRequest& request,const PreparedSource& origin,PreparedSource& source,
    const Mfd::CfaPlanePyramid& reference,const Mfd::CfaPlanePyramid& alternate,std::vector<std::string>& diagnostics) {
    if(!source.overviewPatchWarp||source.exposureCalibrated||!origin.exposureCalibrated||
       !(origin.scale>0)||reference.levelCount==0||alternate.levelCount==0)return true;
    const unsigned width=reference.rawExtent.width/4,height=reference.rawExtent.height/4;
    if(width<window||height<window)return true;
    const unsigned columns=std::min(28u,width/window),rows=std::min(18u,height/window);
    const cv::Rect core(radius,radius,side,side);
    cv::Mat ref(window,window,CV_32F),alt(window,window,CV_32F),scores;
    std::array<Bin,64> bins;unsigned matches=0;
    for(unsigned row=0;row<rows;++row) {
        if(request.shouldCancel&&request.shouldCancel())return false;
        for(unsigned col=0;col<columns;++col) {
            const int x=int((2*col+1)*std::uint64_t(width)/(2*columns)),y=int((2*row+1)*std::uint64_t(height)/(2*rows));
            const auto q=source.overviewPatchWarp->Map({4.*x+1.5,4.*y+1.5});
            const int bx=int(std::lround((q.x-1.5)/4.)),by=int(std::lround((q.y-1.5)/4.));
            if(!Inside(reference,x,y)||!Inside(alternate,bx,by)||Excluded(origin,x,y)||Excluded(source,x,y)||
               !Green(reference,x,y,ref))continue;
            cv::Scalar mean,sd;cv::meanStdDev(ref(core),mean,sd);
            if(sd[0]<.0015||!Green(alternate,bx,by,alt))continue;
            cv::Point forward,back;bool forwardDistinct=false,reverseDistinct=false;
            if(!MatchPatch(alt,ref(core),scores,forward,forwardDistinct))continue;
            if(!MatchPatch(ref,alt(cv::Rect(forward.x,forward.y,side,side)),scores,back,reverseDistinct)||
               std::hypot(double(back.x-radius),double(back.y-radius))>1.)continue;
            const int mx=bx+forward.x-radius,my=by+forward.y-radius;
            double ratio=0;
            if(!Ratio(reference,alternate,x,y,mx,my,ratio))continue;
            auto& bin=bins[unsigned(y)*8/height*8+unsigned(x)*8/width];
            bin.gains.push_back(ratio);++matches;
            const double displacement=std::hypot(4.*mx+1.5-q.x,4.*my+1.5-q.y);
            // Include coordinate quantization of the four-pixel lattice.
            if(displacement+std::sqrt(8.)>kGlobalCheckRadiusRaw)++bin.displaced;
            else if(forwardDistinct&&reverseDistinct)++bin.nearby;
        }
    }
    std::vector<double> gains;unsigned colMask=0,rowMask=0;
    for(unsigned i=0;i<bins.size();++i)if(!bins[i].gains.empty()) {
        gains.push_back(Median(bins[i].gains));colMask|=1u<<(i%8);rowMask|=1u<<(i/8);
    }
    if(matches<16||gains.size()<6||std::bitset<8>(colMask).count()<3||std::bitset<8>(rowMask).count()<3)return true;
    const double ratio=Median(gains),spread=gains[3*gains.size()/4]-gains[gains.size()/4];
    if(!std::isfinite(ratio)||std::abs(ratio)>16||spread>.12)return true;
    const double scaleRatio=std::exp2(ratio);
    const double sigma=std::max(.08,1.58*spread/std::sqrt(double(gains.size())));
    source.scale=origin.scale*scaleRatio;
    source.scaleVariance=scaleRatio*scaleRatio*origin.scaleVariance+std::pow(std::log(2.)*source.scale*sigma,2);
    source.overviewExposureMeasured=true;
    for(unsigned i=0;i<bins.size();++i) {
        const auto& bin=bins[i];
        if(bin.nearby>=2&&!bin.displaced&&std::abs(bin.gains[bin.gains.size()/2]-ratio)<=.12)
            source.nativeOverviewBins|=std::uint64_t(1)<<i;
    }
    diagnostics.push_back(source.id+": measured exposure "+std::to_string(-ratio)+" EV relative to fixed origin from "+
        std::to_string(matches)+" bidirectionally matched RAW patches in "+std::to_string(gains.size())+
        " bins; uncertainty "+std::to_string(sigma)+" EV; native geometry corroborated in "+
        std::to_string(std::bitset<64>(source.nativeOverviewBins).count())+" of 64 bins.");
    return true;
}
}
