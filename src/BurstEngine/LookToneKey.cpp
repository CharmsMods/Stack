#include "Look.h"
#include <algorithm>
#include <cmath>

namespace Stack::BurstEngine {
namespace {
float Ramp(float lo,float hi,float v) {
    const float t=std::clamp((v-lo)/(hi-lo),0.f,1.f);
    return t*t*(3.f-2.f*t);
}
constexpr unsigned Bins=512;

// Work in stops so the same difference between surfaces has the same weight
// in shade and sunlight. A five-cell radius is about 2% of the long dimension.
void BuildShadowGuide(LookToneKey& key,const std::vector<float>& light,const std::vector<float>& support) {
    constexpr int radius=5;
    std::array<float,2*radius*radius+1> spatial{};
    for(unsigned d=0;d<spatial.size();++d)spatial[d]=std::exp(-float(d)/24.f);
    std::vector<float> stops(light.size());
    for(std::size_t i=0;i<light.size();++i)stops[i]=std::log2(std::max(light[i],1.e-12f));
    key.shadowGuide.resize(light.size());
    const int w=int(key.width),h=int(key.height);
    const float ceiling=.18f*std::exp2(std::max(1.65f,key.lightEv+(key.exposure>0?std::max(2.5f,2.f*key.exposure):0.f)));
    for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
        const int i=y*w+x;
        if(light[i]<=0 || light[i]>2*ceiling || support[i]<.08f)continue;
        float weight=0,sum=0;
        for(int yy=std::max(0,y-radius);yy<=std::min(h-1,y+radius);++yy)
            for(int xx=std::max(0,x-radius);xx<=std::min(w-1,x+radius);++xx) {
                const int j=yy*w+xx,dx=xx-x,dy=yy-y;
                const float delta=stops[j]-stops[i];
                const float range=1-Ramp(.85f,1.85f,std::abs(delta));
                const float contribution=spatial[dx*dx+dy*dy]*range*support[j];
                weight+=contribution;sum+=contribution*delta;
            }
        if(weight>0)key.shadowGuide[i]=light[i]*std::exp2(sum/weight);
    }
}
}

void MeasureLookToneKey(LookScene& scene) {
    scene.toneKey={};
    if(!scene.width||!scene.height||scene.rgb.size()!=std::size_t(scene.width)*scene.height||
       scene.rgb.size()!=scene.evidence.size())return;
    std::array<unsigned,Bins> histogram{};
    std::array<double,Bins> confidence{};
    unsigned count=0;
    // Sample a fixed normalized grid once per prepared scene. The meter has the
    // same image-area weighting on a saved preview and its full-resolution master.
    const float scale=std::min(1.f,256.f/std::max(scene.width,scene.height));
    const unsigned nx=std::max(1u,unsigned(std::lround(scene.width*scale)));
    const unsigned ny=std::max(1u,unsigned(std::lround(scene.height*scale)));
    std::vector<float> light(nx*ny),support(nx*ny);
    bool hasWeakDarks=false,hasMeasuredShadows=false;
    for(unsigned y=0;y<ny;++y) {
        for(unsigned x=0;x<nx;++x) {
            float luminance=0,reliability=0;
            for(unsigned sy=0;sy<3;++sy) {
                const auto row=std::size_t((std::uint64_t(6*y+2*sy+1)*scene.height)/(6*ny))*scene.width;
                for(unsigned sx=0;sx<3;++sx) {
                    const auto i=row+(std::uint64_t(6*x+2*sx+1)*scene.width)/(6*nx);
                    const auto& rgb=scene.rgb[i];
                    luminance+=std::max(0.f,.2627f*rgb[0]+.6780f*rgb[1]+.0593f*rgb[2]);
                    reliability+=std::clamp(scene.evidence[i].confidence,0.f,1.f);
                }
            }
            const auto cell=y*nx+x;
            luminance/=9.f;reliability/=9.f;
            light[cell]=luminance;support[cell]=reliability;
            hasWeakDarks|=luminance<.05f && reliability<.36f;
            hasMeasuredShadows|=luminance>0 && luminance<.57f && reliability>.20f;
            if(!(luminance>0))continue;
            const unsigned b=std::min(Bins-1,unsigned(LookSceneX(luminance)*Bins));
            ++histogram[b];
            confidence[b]+=reliability;
            ++count;
        }
    }
    if(!count)return;
    const auto binAt=[&](float fraction) {
        const auto rank=std::max(1u,unsigned(std::ceil(fraction*count)));
        unsigned cumulative=0;
        for(unsigned b=0;b<Bins;++b)if((cumulative+=histogram[b])>=rank)return b;
        return Bins-1;
    };
    const auto evAt=[](unsigned bin){return LookMinEv+(bin+.5f)*(LookMaxEv-LookMinEv)/Bins;};
    auto& key=scene.toneKey;
    const auto shade=binAt(.25f),floor=binAt(.002f);
    key.shadeEv=evAt(shade);key.lightEv=evAt(binAt(.85f));
    double agreement=0;unsigned samples=0;
    for(unsigned b=floor;b<=shade;++b){agreement+=confidence[b];samples+=histogram[b];}
    const float span=key.lightEv-key.shadeEv;
    // A few small lamps in an otherwise dark scene do not set the illumination
    // of its surroundings. Broad recovered sky has support well below the peak.
    const float broadLights=std::max(Ramp(-1.8f,-.1f,key.lightEv),
        1.f-Ramp(2.8f,5.f,evAt(binAt(.998f))-key.lightEv));
    const float strength=Ramp(2.45f,4.1f,span)*broadLights*
        Ramp(.15f,.60f,float(agreement/std::max(1u,samples)));
    key.exposure=std::clamp(-.35f-key.lightEv,0.f,2.5f)*strength;
    // The positive slope budget through the transition preserves ordering and
    // separation between intermediate tones even on a very wide bracket.
    key.shadeLift=std::clamp(-.55f-key.shadeEv-key.exposure,0.f,std::min(3.5f,.54f*span))*strength;
    key.width=nx;key.height=ny;key.scaleX=float(nx)/scene.width;key.scaleY=float(ny)/scene.height;
    // Prepare it once for both the automatic look and later manual shadow edits.
    // Dark, flat fields and scenes entirely above the lift range need no guide.
    if(hasMeasuredShadows && evAt(binAt(.998f))-evAt(floor)>.15f)
        BuildShadowGuide(key,light,support);
    if(!hasWeakDarks)return;
    key.weakSignal.resize(nx*ny);
    for(unsigned y=0;y<ny;++y)for(unsigned x=0;x<nx;++x) {
        const auto i=y*nx+x;
        if(light[i]>=.05f||support[i]>=.36f)continue;
        float corroboration=0,neighborSupport=0;
        unsigned neighbors=0;
        for(unsigned v=y?y-1:0;v<=std::min(y+1,ny-1);++v)
            for(unsigned u=x?x-1:0;u<=std::min(x+1,nx-1);++u) {
                const auto j=v*nx+u;
                if(i==j)continue;
                ++neighbors;
                const float difference=std::abs(light[i]-light[j])/std::max({light[i],light[j],1.e-7f});
                const float match=1.f-Ramp(.20f,.75f,difference);
                corroboration+=match;neighborSupport+=match*support[j];
            }
        // Repeated weak measurements of a continuous surface can establish a
        // real floor. A dark invalid island never borrows the brighter surface
        // across its boundary. Use only neighbors actually inside the image.
        const float consensus=corroboration/std::max(1u,neighbors)*
            Ramp(.025f,.17f,neighborSupport/std::max(corroboration,1.e-6f));
        key.weakSignal[i]=(1.f-Ramp(.055f,.36f,support[i]))*(1.f-consensus);
    }
}

float LookToneKey::Gain(float ev,LookKind kind) const {
    if(shadeLift+exposure<=0)return 1.f;
    const float lift=shadeLift*(kind==LookKind::ProtectHighlights?.78f:1.f);
    const float lower=lift*(1.f-Ramp(shadeEv,lightEv,ev));
    const float upper=exposure*(1.f-Ramp(lightEv,lightEv+std::max(2.5f,2.f*exposure),ev));
    return std::exp2(lower+upper);
}

float LookToneKey::ShadowGuide(unsigned x,unsigned y,float luminance) const {
    if(shadowGuide.empty()||luminance<=0)return luminance;
    const float px=std::clamp((float(x)+.5f)*scaleX-.5f,0.f,float(width-1));
    const float py=std::clamp((float(y)+.5f)*scaleY-.5f,0.f,float(height-1));
    const unsigned ix=unsigned(px),iy=unsigned(py),jx=std::min(ix+1,width-1),jy=std::min(iy+1,height-1);
    const float tx=px-ix,ty=py-iy;
    float total=0,offset=0;
    const auto tap=[&](unsigned row,unsigned column,float weight) {
        const float guide=shadowGuide[row*width+column];
        const float delta=guide-luminance;
        const float distance=std::abs(delta)/std::max(guide,luminance);
        weight*=1.f-Ramp(.50f,.74f,distance);
        total+=weight;offset+=weight*delta;
    };
    tap(iy,ix,(1-tx)*(1-ty));tap(iy,jx,tx*(1-ty));
    tap(jy,ix,(1-tx)*ty);tap(jy,jx,tx*ty);
    // If every coarse tap crosses an edge, keep this pixel's measurement.
    // Fade through partial support so a dark branch never borrows its sky.
    return luminance+offset/std::max(.25f,total);
}

float LookToneKey::RetainedLight(unsigned x,unsigned y,float luminance,float confidence) const {
    if(weakSignal.empty()||luminance>=.05f||confidence>=.40f)return 1.f;
    const float px=std::clamp((float(x)+.5f)*scaleX-.5f,0.f,float(width-1));
    const float py=std::clamp((float(y)+.5f)*scaleY-.5f,0.f,float(height-1));
    const unsigned ix=unsigned(px),iy=unsigned(py),jx=std::min(ix+1,width-1),jy=std::min(iy+1,height-1);
    const auto row=[&](unsigned r){
        const float a=weakSignal[r*width+ix],b=weakSignal[r*width+jx];return a+(px-ix)*(b-a);
    };
    const float top=row(iy);
    const float weight=top+(py-iy)*(row(jy)-top);
    const float weak=weight*(1.f-Ramp(.10f,.40f,confidence))*(1.f-Ramp(.008f,.05f,luminance));
    return std::clamp(1.f-weak,0.f,1.f);
}
}
