#pragma once
#include "Raw/MultiFrameDenoise/Preparation.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace Raw::Bracketing::Highlight {
using Color=std::array<double,4>;
using Moments=std::array<double,9>;
inline constexpr int kBoundaryRadius=32; // Bayer cells

inline double HighlightFade(double x) {
    x=std::clamp(x,0.,1.);
    return x*x*x*(10+x*(-15+6*x));
}
inline bool RejectBoundarySample(std::uint8_t flags) {
    return Mfd::HasSampleFlag(flags,Mfd::PreparedSampleFlag::Saturated)||
        Mfd::HasSampleFlag(flags,Mfd::PreparedSampleFlag::ExplicitDecoderClip)||
        Mfd::HasSampleFlag(flags,Mfd::PreparedSampleFlag::Defective)||
        Mfd::HasSampleFlag(flags,Mfd::PreparedSampleFlag::DecoderRepaired);
}

// Summed-area moments keep the cost bounded even for a large blown sky. Use
// only complete, bright, unclipped reference cells. The transition over the
// last stop of the sensor range suppresses unrelated dark background colors.
class BoundaryColors {
public:
    explicit BoundaryColors(const Mfd::PreparedRawTile& tile):
        width(static_cast<int>(tile.extent.width/2)),height(static_cast<int>(tile.extent.height/2)),
        stride(width+1),table(std::size_t(height+1)*stride) {
        for(int y=0;y<height;++y) {
            Moments row{};
            for(int x=0;x<width;++x) {
                Color color{};double peak=0;bool usable=true;
                const auto first=2*(std::size_t(y)*tile.extent.width+x);
                for(unsigned s=0;s<4;++s) {
                    const auto i=first+(s/2)*tile.extent.width+s%2;
                    const auto v=tile.normalizedMosaic[i],gain=tile.comparisonGain[i];
                    if(RejectBoundarySample(tile.sampleFlags[i])||
                       !(v>0&&gain>0&&std::isfinite(v)&&std::isfinite(gain))){usable=false;break;}
                    peak=std::max(peak,double(v));color[s]=double(v)*gain;
                }
                if(usable&&peak>.5) {
                    const double maxColor=*std::max_element(color.begin(),color.end());
                    // Weight normalized colors by their original energy. The
                    // mean direction is then the ratio of pooled linear
                    // channel measurements, including when windows overlap.
                    const double w=(2*peak-1)*(2*peak-1)*maxColor;
                    row[0]+=w;
                    for(unsigned s=0;s<4;++s) {
                        const double v=color[s]/maxColor;
                        row[1+s]+=w*v;row[5+s]+=w*v*v;
                    }
                }
                const auto i=std::size_t(y+1)*stride+x+1;
                for(unsigned k=0;k<row.size();++k)table[i][k]=table[i-stride][k]+row[k];
            }
        }
    }
    bool HasSamples() const {return table.back()[0]>0;}
    bool Estimate(int x,int y,Color& mean,Color& deviation,double& confidence,int radius=kBoundaryRadius) const {
        Moments total{};
        // Nested normalized windows give nearby boundary samples more weight
        // without changing discontinuously when the nearest ring gains a sample.
        for(int r=1;r<=radius;r*=2) {
            const int l=std::max(0,x-r),t=std::max(0,y-r);
            const int b=std::min(height,y+r+1),e=std::min(width,x+r+1);
            const double w=1./(double(r)*r*r);
            for(unsigned k=0;k<total.size();++k)
                total[k]+=w*(table[std::size_t(b)*stride+e][k]-table[std::size_t(t)*stride+e][k]
                    -table[std::size_t(b)*stride+l][k]+table[std::size_t(t)*stride+l][k]);
        }
        if(total[0]<=1e-9)return false;
        for(unsigned s=0;s<4;++s) {
            mean[s]=total[1+s]/total[0];
            if(!(mean[s]>0))return false;
            deviation[s]=std::sqrt(std::max(0.,total[5+s]/total[0]-mean[s]*mean[s]));
        }
        // A finite search radius must fade into unresolved-color completion,
        // not draw a square where its last boundary sample leaves the window.
        // The same summed-area table locates the nearest usable boundary in
        // logarithmic time, independent of the clipped area's size.
        const auto weight=[&](int r) {
            const int l=std::max(0,x-r),t=std::max(0,y-r);
            const int b=std::min(height,y+r+1),e=std::min(width,x+r+1);
            return table[std::size_t(b)*stride+e][0]-table[std::size_t(t)*stride+e][0]
                -table[std::size_t(b)*stride+l][0]+table[std::size_t(t)*stride+l][0];
        };
        int lo=0,hi=radius;
        while(lo<hi) {
            const int middle=(lo+hi)/2;
            if(weight(middle)>1e-9)hi=middle;else lo=middle+1;
        }
        confidence=HighlightFade((radius-lo)/(.75*radius));
        return true;
    }
private:
    int width,height,stride;
    std::vector<Moments> table;
};
} // namespace Raw::Bracketing::Highlight
