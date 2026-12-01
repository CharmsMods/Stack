#pragma once
#include "HighlightBoundaryColors.h"

namespace Raw::Bracketing::Highlight {
// Carry scalar brightness from a highlight shoulder into the same connected
// censored region. A dark or defective cell stops the propagation. The input
// apron covers both the colour query at a shoulder and the bounded walk.
class ShoulderBrightness {
public:
    static constexpr int reach=32, smoothing=3; // Bayer cells
    ShoulderBrightness(const Mfd::PreparedRawTile& tile,const BoundaryColors& colors,
        const Color& neutral,const Color& luma,double sourceScale):
        width(int(tile.extent.width/2)),height(int(tile.extent.height/2)) {
        const int count=width*height;
        std::vector<int> distance(count,-2),frontier,next;
        for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
            const auto i=y*width+x;
            const auto first=2*(std::size_t(y)*tile.extent.width+x);
            bool all=true;
            for(unsigned s=0;s<4;++s) {
                const auto j=first+(s/2)*tile.extent.width+s%2;
                const auto f=tile.sampleFlags[j];
                if((f&clipMask)==0||(f&badMask)!=0){all=false;break;}
            }
            if(all)distance[i]=-1;
        }
        // Only partially censored cells touching a fully clipped cell can
        // seed the field. Rank no individual tap as an emitter peak.
        std::vector<float> field(count);
        for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
            const int i=y*width+x;
            if(distance[i]!=-2)continue;
            bool adjacent=false;
            Neighbors(i,[&](int n){adjacent|=distance[n]==-1;});
            if(!adjacent)continue;
            const auto first=2*(std::size_t(y)*tile.extent.width+x);
            Color raw{},hue{},spread{};std::array<bool,4> clipped{};
            double bright=0,base=0,coverage=0;unsigned clippedCount=0;bool good=true;
            for(unsigned s=0;s<4;++s) {
                const auto j=first+(s/2)*tile.extent.width+s%2;
                const auto f=tile.sampleFlags[j];
                raw[s]=double(tile.normalizedMosaic[j])*tile.comparisonGain[j]*sourceScale;
                if((f&badMask)!=0||!(raw[s]>0&&std::isfinite(raw[s]))){good=false;break;}
                clipped[s]=(f&clipMask)!=0;
                if(clipped[s])++clippedCount;
                else bright=std::max(bright,double(tile.normalizedMosaic[j]));
                base=std::max(base,raw[s]/neutral[s]);
            }
            if(!good||!clippedCount||bright<.5||!colors.Estimate(x,y,hue,spread,coverage))continue;
            double cross=0,norm=0,relativeSpread=0;
            for(unsigned s=0;s<4;++s) {
                if(!clipped[s]){cross+=raw[s]*hue[s];norm+=hue[s]*hue[s];}
                relativeSpread=std::max(relativeSpread,spread[s]/hue[s]);
            }
            if(!(norm>0))continue;
            const double factor=cross/norm;
            double residual=0;
            for(unsigned s=0;s<4;++s) {
                const double predicted=factor*hue[s];
                const double error=clipped[s]?std::max(0.,raw[s]-predicted):std::abs(raw[s]-predicted);
                residual=std::max(residual,error/std::max(raw[s],predicted));
            }
            coverage*=(1-HighlightFade((relativeSpread-.04)/.16))*(1-HighlightFade((residual-.04)/.16));
            if(coverage<=0)continue;
            double level=0;
            for(unsigned s=0;s<4;++s) {
                const double start=base*neutral[s];
                const double channel=clipped[s]?std::max(raw[s],start+coverage*(factor*hue[s]-start)):raw[s];
                level+=luma[s]*channel;
            }
            // Project the surviving channel only to the nearby onset of
            // saturation. Limit that projection to 4/3 of the shoulder
            // luminance and two stops over the measured neutral floor.
            level=std::min(4*base,level/std::clamp(bright,.75,1.));
            if(!(level>0&&std::isfinite(level)))continue;
            field[i]=float(level);distance[i]=0;frontier.push_back(i);
        }
        if(frontier.empty())return;
        // Adjacent shoulder readings corroborate a seed. A lone high tap
        // cannot raise the interior of an entire saturated component.
        auto temp=field;
        for(int i:frontier) {
            float nearby=0;
            const int y=i/width,x=i%width;
            for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx)
                if((dx||dy)&&x+dx>=0&&x+dx<width&&y+dy>=0&&y+dy<height)
                    nearby=std::max(nearby,field[(y+dy)*width+x+dx]);
            temp[i]=std::min(field[i],nearby);
        }
        temp.swap(field);
        auto local=field;
        std::vector<int> interior;
        for(int d=1;d<=reach&&!frontier.empty();++d) {
            next.clear();
            for(int i:frontier)Neighbors(i,[&](int n){
                if(distance[n]==-1){distance[n]=d;next.push_back(n);}
            });
            for(int i:next) {
                double sum=0;unsigned n=0;
                Neighbors(i,[&](int j){if(distance[j]==d-1&&local[j]>0){sum+=local[j];++n;}});
                if(n)local[i]=float(sum/n);
            }
            interior.insert(interior.end(),next.begin(),next.end());
            next.swap(frontier);
        }
        if(interior.empty())return;
        temp=field;
        std::vector<float> envelope(count);
        // Take a local upper shoulder level: equally clipped positions deeper
        // inside the same emitter should not become darker as hue fades. Mix
        // nested geodesic radii so a distant bright shoulder enters smoothly.
        constexpr int inner=reach/2;
        for(int d=1;d<=reach;++d) {
            const double weight=d<=inner?0:HighlightFade(double(d-inner)/(reach-inner))
                -HighlightFade(double(d-1-inner)/(reach-inner));
            for(int i:interior)if(distance[i]<=d) {
                float peak=field[i];
                Neighbors(i,[&](int j){peak=std::max(peak,field[j]);});
                temp[i]=peak;
                envelope[i]+=float(weight*peak);
            }
            temp.swap(field);
        }
        field.swap(envelope);
        for(int i:interior) {
            const double intoCore=HighlightFade(distance[i]/6.);
            const double nearby=std::min(double(local[i]),double(field[i]));
            field[i]=float(nearby+intoCore*(field[i]-nearby));
        }
        temp=field;
        for(int pass=0;pass<smoothing;++pass) {
            for(int i:interior) {
                double sum=field[i]*2.;unsigned n=2;
                Neighbors(i,[&](int j){if(distance[j]>0){sum+=field[j];++n;}});
                temp[i]=float(sum/n);
            }
            temp.swap(field);
        }
        // The final wave is exactly zero. This also removes the small tail
        // smoothing could otherwise carry to the edge of the bounded search.
        for(int i:interior)if(distance[i]>reach-smoothing)
            field[i]*=float(HighlightFade(double(reach-distance[i])/smoothing));
        levels.swap(field);
    }
    double At(int x,int y) const {return levels.empty()?0.:levels[std::size_t(y)*width+x];}
private:
    static constexpr unsigned clipMask=unsigned(Mfd::PreparedSampleFlag::Saturated)|
        unsigned(Mfd::PreparedSampleFlag::ExplicitDecoderClip);
    static constexpr unsigned badMask=unsigned(Mfd::PreparedSampleFlag::Defective)|
        unsigned(Mfd::PreparedSampleFlag::DecoderRepaired);
    int width,height;
    std::vector<float> levels;
    template<class F> void Neighbors(int i,F f) const {
        if(i%width)f(i-1);
        if(i%width+1<width)f(i+1);
        if(i>=width)f(i-width);
        if(i+width<width*height)f(i+width);
    }
};
} // namespace Raw::Bracketing::Highlight
