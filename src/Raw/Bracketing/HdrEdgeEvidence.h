#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <cstdint>
#include <type_traits>
#include <vector>

namespace Raw::Bracketing {
struct PreparedDataset;
struct Observation;
namespace HdrEdges {
// Radii are expressed in original sensor pixels, including for rescaled RGB.
inline constexpr int radius=6;
// The temporal detail estimate reads same-CFA taps two pixels beyond the
// measured endpoint. Eight also preserves the global four-pixel pilot lattice.
inline constexpr unsigned bayerMargin=radius+2;
struct Color {
    std::array<double,3> rgb{};
    double variance=0;
    bool measured=false,usableDonor=false;
    double Light() const {return (rgb[0]+2*rgb[1]+rgb[2])*.25;}
    double Peak() const {return std::max({rgb[0],rgb[1],rgb[2]});}
};
struct Pairing {
    unsigned longer=0;
    double minimumExposure=0;
    std::vector<unsigned> shorter;
};
using Plan=std::vector<Pairing>;
Plan MakePlan(const PreparedDataset&);
void AddRisk(Observation&,double);
double Excess(const Color& brighter,const Color& shorter);
inline std::uint8_t GlowFraction(double risk,double longer,double shorter) {
    if(longer<=0 || shorter>=longer)return 0;
    const double excess=std::min(std::sqrt(risk),longer-shorter);
    return static_cast<std::uint8_t>(std::lround(255*std::clamp(excess/longer,0.,1.)));
}
double DirectionRisk(const Color& donor,const Color& outside,const Color& donorOutside,
    const Color& donorInside,double minimumExposure,double excess);

// The supplied tile includes real neighboring samples. Ignore rays that extend
// outside the sensor. Each accepted risk belongs to a whole color measurement.
template<class Read,class Apply>
void Measure(const Plan& plan,int x,int y,int width,int height,int nearStep,int farStep,Read&& read,Apply&& apply) {
    unsigned previousDonor=std::numeric_limits<unsigned>::max();
    Color donor;
    for(const auto& pair:plan) {
        // Ordered exposure ladders normally reuse the preceding donor as the
        // next candidate. Each color read gathers three or four observations.
        const Color center=pair.longer==previousDonor?donor:read(pair.longer,x,y);
        if(!center.measured)continue;
        for(const auto g:pair.shorter) {
            if(g!=previousDonor){donor=read(g,x,y);previousDonor=g;}
            if(!donor.usableDonor)continue;
            const double excess=Excess(center,donor);
            if(excess>0) {
                double risk=0;
                // Check a narrow fringe and a broader shoulder in both directions.
                // Cells agreeing within noise never pay for these neighborhood reads.
                for(int step:{nearStep,farStep})for(const auto& dir:
                    std::array<std::array<int,2>,4>{{{1,0},{0,1},{1,1},{1,-1}}}) {
                    const int dx=dir[0]*step,dy=dir[1]*step;
                    if(x-std::abs(dx)<0||x+std::abs(dx)>=width||y-std::abs(dy)<0||y+std::abs(dy)>=height)continue;
                    const Color a=read(g,x-dx,y-dy),b=read(g,x+dx,y+dy);
                    if(!a.usableDonor||!b.usableDonor)continue;
                    const bool rising=b.Light()>a.Light();
                    const Color outside=read(pair.longer,rising?x-dx:x+dx,rising?y-dy:y+dy);
                    if(!outside.measured)continue;
                    risk=std::max(risk,DirectionRisk(donor,outside,rising?a:b,rising?b:a,pair.minimumExposure,excess));
                }
                if(risk>0) {
                    if constexpr(std::is_invocable_v<Apply,unsigned,double,double,double>)
                        apply(pair.longer,risk,center.Light(),donor.Light());
                    else apply(pair.longer,risk);
                }
            }
            // Use the nearest exposure with measured support. Progressing to a
            // noisier exposure until a discrepancy appears biases the decision.
            break;
        }
    }
}
bool MeasureBayer(const Plan&,const std::array<unsigned,4>& channels,
    const std::vector<std::vector<Observation>>& expanded,unsigned width,unsigned height,
    unsigned offsetX,unsigned offsetY,unsigned coreWidth,unsigned coreHeight,
    std::vector<std::vector<Observation>>& output,const std::function<bool()>& canceled,bool retainGlow=false);
}
}
