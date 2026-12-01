#include "OverviewRegistration.h"
#include "AlignmentProxy.h"
#include "Processor.h"
#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>

namespace Raw::Bracketing {
namespace {
bool Spread(const std::vector<cv::Point2f>& points,double imageArea) {
    if(points.size()<3)return false;
    std::vector<cv::Point2f> hull;
    cv::convexHull(points,hull);
    return cv::contourArea(hull)>=.10*imageArea;
}
}

OverviewRegistration::Features OverviewRegistration::Detect(const CapturePreview& preview) const {
    Features result;
    std::vector<float> positive;
    positive.reserve(std::size_t(preview.width)*preview.height);
    for(std::size_t i=1;i<preview.rgb.size();i+=3)
        if(std::isfinite(preview.rgb[i]))positive.push_back(std::max(0.f,preview.rgb[i]));
    if(positive.empty())return result;
    auto percentile=positive.begin()+(positive.size()-1)*95/100;
    std::nth_element(positive.begin(),percentile,positive.end());
    if(*percentile<=0)return result;
    // Preserve shadow gradients across exposure ratios. This encoding is used
    // by descriptors only; the subsequent verification consumes linear CFA data.
    const double gain=20. / (*percentile);
    cv::Mat image(int(preview.height),int(preview.width),CV_8U);
    const double factor=255./std::log(21.);
    for(std::size_t i=0;i<image.total();++i) {
        const float green=preview.rgb[3*i+1];
        image.data[i]=std::isfinite(green)?std::uint8_t(std::clamp(factor*std::log1p(gain*std::max(0.f,green)),0.,255.)):0;
    }
    detector->detectAndCompute(image,cv::noArray(),result.points,result.descriptors);
    return result;
}

std::optional<Mfd::AffineModel> OverviewRegistration::Match(const CapturePreview& reference,const CapturePreview& alternate,
    unsigned stride,Mfd::RawCoordinate center,unsigned& heldInliers,unsigned& heldTotal,bool& heldSpread) {
    heldInliers=heldTotal=0;heldSpread=false;
    const auto pixels=std::size_t(reference.width)*reference.height;
    if(!stride||reference.width<24||reference.height<24||reference.width!=alternate.width||
       reference.height!=alternate.height||reference.rgb.size()!=pixels*3||alternate.rgb.size()!=pixels*3)return {};
    if(!detector) {
        detector=cv::SIFT::create(1500,3,.025);
        referenceFeatures=Detect(reference);
    }
    if(referenceFeatures.points.size()<24)return {};
    const auto other=Detect(alternate);
    if(other.points.size()<24)return {};
    cv::BFMatcher matcher(cv::NORM_L2);
    std::vector<std::vector<cv::DMatch>> forward,reverse;
    matcher.knnMatch(referenceFeatures.descriptors,other.descriptors,forward,2);
    matcher.knnMatch(other.descriptors,referenceFeatures.descriptors,reverse,2);
    std::array<std::vector<cv::Point2f>,2> from,to;
    for(const auto& pair:forward) {
        if(pair.size()!=2||pair[0].distance>=.72f*pair[1].distance)continue;
        const auto& match=pair.front();const auto& back=reverse[match.trainIdx];
        if(back.size()!=2||back[0].trainIdx!=match.queryIdx||back[0].distance>=.72f*back[1].distance)continue;
        const auto p=referenceFeatures.points[match.queryIdx].pt;
        // Hold out whole spatial bins. Multiple descriptors at one corner
        // cannot train and validate the same transform.
        const unsigned col=unsigned(8*p.x/reference.width),row=unsigned(6*p.y/reference.height);
        const unsigned fold=(col+2*row)%3==0?1:0;
        from[fold].push_back(p);to[fold].push_back(other.points[match.trainIdx].pt);
    }
    if(from[0].size()<16||from[1].size()<8)return {};
    cv::Mat fitMask;
    const auto matrix=cv::estimateAffinePartial2D(from[0],to[0],fitMask,cv::RANSAC,1.,1000,.995);
    if(matrix.empty()||!cv::checkRange(matrix))return {};
    const auto* a=matrix.ptr<double>(0);const auto* b=matrix.ptr<double>(1);
    const double scale=std::hypot(a[0],b[0]),rotation=std::abs(std::atan2(b[0],a[0]));
    if(scale<.97||scale>1.03||rotation>5.*CV_PI/180.)return {};
    for(unsigned fold=0;fold<2;++fold) {
        std::vector<cv::Point2f> goodFrom,goodTo;
        for(std::size_t i=0;i<from[fold].size();++i) {
            const auto p=from[fold][i],q=to[fold][i];
            const double dx=a[0]*p.x+a[1]*p.y+a[2]-q.x,dy=b[0]*p.x+b[1]*p.y+b[2]-q.y;
            if(dx*dx+dy*dy<=1.) {goodFrom.push_back(p);goodTo.push_back(q);}
        }
        if(goodFrom.size()<(fold?8u:12u)||goodFrom.size()*4<from[fold].size()*3)return {};
        const bool spread=Spread(goodFrom,double(pixels))&&Spread(goodTo,double(pixels));
        if(!fold&&!spread)return {};
        if(fold){heldInliers=unsigned(goodFrom.size());heldTotal=unsigned(from[fold].size());heldSpread=spread;}
    }
    const double origin=AlignmentProxyAccumulator::Center(stride);
    const double x=(center.x-origin)/stride,y=(center.y-origin)/stride;
    Mfd::AffineModel model;model.centerRaw=center;model.linear={a[0],a[1],b[0],b[1]};
    model.translationRaw={stride*(a[0]*x+a[1]*y+a[2]-x),stride*(b[0]*x+b[1]*y+b[2]-y)};
    if(std::abs(model.translationRaw.x)>.25*reference.width*stride||
       std::abs(model.translationRaw.y)>.25*reference.height*stride)return {};
    return model;
}
}
