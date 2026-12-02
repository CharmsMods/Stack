#include "ThumbnailDng.h"
#include "Raw/DngMetadataSupplement.h"
#include "Raw/Internal/DngTiffReader.h"
#include "Raw/RawColorTransform.h"
#include "Raw/RawGalleryThumbnailPixels.h"
#include "Raw/ViewTransform.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <limits>

namespace Stack::BurstEngine {
namespace {
using Reader=Raw::Internal::DngTiffReader;
using Rgb=std::array<float,3>;
struct Raster {
    unsigned width=0,height=0,channels=0,rowsPerStrip=0;
    std::vector<double> offsets;
    std::array<unsigned,4> pattern{};
};
struct Weight {int bin; float first,second;};

// Each color plane covers the sensor around its own sample centers. Fractional
// footprint overlaps preserve aligned edges when the reduction isn't integral.
Weight Footprint(int source, int sourceSize, int destSize, float radius) {
    const double scale=double(destSize)/sourceSize;
    const double lo=std::max(0.,(source+.5-radius)*scale);
    const double hi=std::min(double(destSize),(source+.5+radius)*scale);
    const int bin=std::min(int(lo),destSize-1);
    const double split=std::min(hi,double(bin+1));
    return {bin,float(split-lo),float(hi-split)};
}
struct Totals {Rgb sums{}, weights{};};

bool ReadRows(std::ifstream& input, bool littleEndian, const Raster& raster, int edge,
    Raw::RawMetadata& metadata, std::vector<unsigned char>& rgba, int& width, int& height,
    const std::function<bool()>& canceled) {
    const bool mosaic=raster.channels==1;
    const double scale=std::min(mosaic?.5:1.,double(edge)/std::max(raster.width,raster.height));
    width=std::max(1,int(std::lround(raster.width*scale)));
    height=std::max(1,int(std::lround(raster.height*scale)));
    const float radius=mosaic ? 1.f : .5f;
    std::vector<Weight> xMap;
    xMap.reserve(raster.width);
    for(unsigned x=0;x<raster.width;++x)xMap.push_back(Footprint(x,raster.width,width,radius));
    Raw::RawDevelopSettings settings;
    settings.workingSpace=Raw::RawWorkingSpace::LinearRec2020D65;
    settings.whiteBalanceMode=Raw::WhiteBalanceMode::AsShot;
    const auto wb=Raw::ResolveRawWhiteBalance(metadata,settings);
    auto matrix=Raw::BuildRawCameraToWorkingTransform(metadata,settings,true);
    const float exposure=std::exp2(metadata.hasDngBaselineExposure ? metadata.dngBaselineExposure : 0.f);
    const auto& whites=metadata.dngWhiteLevelValues;
    const auto& blacks=metadata.dngBlackLevelValues;
    if (!std::isfinite(exposure)) return false;
    Rgb black{};
    for(unsigned c=0;c<3;++c) {
        black[c]=blacks[blacks.size()==1 ? 0 : c];
        const auto white=whites[whites.size()==1 ? 0 : c];
        if(!std::isfinite(black[c]) || !std::isfinite(white) || white<=black[c])return false;
        for(unsigned row=0;row<3;++row) {
            auto& coefficient=matrix[row*3+c];
            coefficient*=wb[c]*exposure/(white-black[c]);
            if(!std::isfinite(coefficient))return false;
        }
    }
    const Raw::ViewTransform::PreparedTransform display;
    rgba.assign(std::size_t(width)*height*4,255);
    std::vector<float> source(std::size_t(raster.width)*raster.channels);
    std::vector<Totals> horizontal(width);
    // An output row can receive coverage from this footprint and its neighbor.
    std::array<std::vector<Totals>,2> rows{std::vector<Totals>(width),std::vector<Totals>(width)};
    const auto finish=[&](int y) {
        auto& row=rows[y%2];
        for(int x=0;x<width;++x) {
            const auto& totals=row[x];
            Rgb camera{},working{};
            for(unsigned c=0;c<3;++c)
                camera[c]=totals.weights[c]>0 ? totals.sums[c]/totals.weights[c]-black[c] : 0;
            for(unsigned c=0;c<3;++c) for(unsigned k=0;k<3;++k)working[c]+=matrix[c*3+k]*camera[k];
            const auto rgb=display.Rgb(working);
            auto* pixel=rgba.data()+(std::size_t(y)*width+x)*4;
            for(unsigned c=0;c<3;++c)pixel[c]=static_cast<unsigned char>(std::lround(std::clamp(rgb[c],0.f,1.f)*255));
        }
        std::fill(row.begin(),row.end(),Totals{});
    };
    int firstRow=0;
    for(unsigned y=0;y<raster.height;++y) {
        if(canceled && canceled())return false;
        if(y%raster.rowsPerStrip==0) input.seekg(static_cast<std::streamoff>(raster.offsets[y/raster.rowsPerStrip]));
        if(!input.read(reinterpret_cast<char*>(source.data()),std::streamsize(source.size()*sizeof(float))))return false;
        if(!littleEndian)for(auto& value:source) {
            auto* bytes=reinterpret_cast<unsigned char*>(&value);
            std::reverse(bytes,bytes+sizeof(float));
        }
        const auto vertical=Footprint(y,raster.height,height,radius);
        while(firstRow<vertical.bin)finish(firstRow++);
        std::fill(horizontal.begin(),horizontal.end(),Totals{});
        for(unsigned x=0;x<raster.width;++x) {
            const auto& horizontalWeight=xMap[x];
            auto* bins=horizontal.data()+horizontalWeight.bin;
            const auto* sample=source.data()+std::size_t(x)*raster.channels;
            const unsigned first=mosaic?raster.pattern[(y%2)*2+x%2]:0;
            for(unsigned k=0;k<raster.channels;++k) {
                const float v=sample[k];
                if(!std::isfinite(v))return false;
                bins[0].sums[first+k]+=horizontalWeight.first*v;
                bins[0].weights[first+k]+=horizontalWeight.first;
                if(horizontalWeight.second>0) {
                    bins[1].sums[first+k]+=horizontalWeight.second*v;
                    bins[1].weights[first+k]+=horizontalWeight.second;
                }
            }
        }
        const auto accumulate=[&](int bin,float weight) {
            auto& row=rows[bin%2];
            for(int x=0;x<width;++x) for(unsigned c=0;c<3;++c) {
                row[x].sums[c]+=weight*horizontal[x].sums[c];
                row[x].weights[c]+=weight*horizontal[x].weights[c];
            }
        };
        accumulate(vertical.bin,vertical.first);
        if(vertical.second>0)accumulate(vertical.bin+1,vertical.second);
    }
    while(firstRow<height)finish(firstRow++);
    return RawWorkspace::OrientThumbnailPixels(rgba,width,height,metadata.orientation,canceled);
}
}

bool IsSinglePhotoDenoiseDng(const std::filesystem::path& path) {
    Reader reader(path);
    if(!reader.Valid()) return false;
    for(const auto& entry:reader.ReadEntries(reader.FirstIfd()))
        if(entry.tag==270 && entry.type==2 && entry.count<=2048)
            return reader.StringValue(entry).rfind("Stack Burst single-photo denoise.",0)==0;
    return false;
}

ThumbnailDngResult ReadExportedDngThumbnail(const std::filesystem::path& path, int edge,
    std::vector<unsigned char>& rgba, int& width, int& height, const std::function<bool()>& canceled) {
    using Result=ThumbnailDngResult;
    Reader reader(path,canceled);
    if(!reader.Valid())return Result::NotApplicable;
    const auto entries=reader.ReadEntries(reader.FirstIfd());
    const auto find=[&](unsigned tag)->const Reader::Entry* {
        for(const auto& entry:entries) if(entry.tag==tag)return &entry;
        return nullptr;
    };
    const auto* software=find(305);
    const auto* description=find(270);
    if(!software || software->count>160 || reader.StringValue(*software).rfind("StackBurst ",0)!=0 ||
        !description || description->count>2048)
        return Result::NotApplicable;
    const auto text=reader.StringValue(*description);
    if(text.rfind("Stack burst ",0)!=0 && text.rfind("Stack Burst single-photo denoise.",0)!=0)
        return Result::NotApplicable;
    const auto values=[&](unsigned tag, std::size_t maximum) {
        const auto* entry=find(tag);
        return entry && entry->count<=maximum ? reader.NumberValues(*entry,maximum) : std::vector<double>{};
    };
    const auto unsignedTag=[&](unsigned tag) {
        const auto* entry=find(tag);
        return entry && (entry->type==3 || entry->type==4); // TIFF SHORT/LONG, exact in double.
    };
    const auto scalar=[&](unsigned tag) {
        if (!unsignedTag(tag)) return 0u;
        const auto value=values(tag,1);
        return value.empty() ? 0u : static_cast<unsigned>(value[0]);
    };
    Raster raster;
    raster.width=scalar(256);raster.height=scalar(257);raster.channels=scalar(277);
    raster.rowsPerStrip=scalar(278);
    const auto bits=values(258,3),format=values(339,3);
    const bool mosaic=raster.channels==1 && scalar(262)==32803;
    const bool linear=raster.channels==3 && scalar(262)==34892;
    if ((!mosaic && !linear) || scalar(259)!=1 || scalar(284)!=1 || !raster.rowsPerStrip ||
        bits.size()!=raster.channels || format.size()!=raster.channels || !find(50706) ||
        find(50712) || find(50715) || find(50716) || find(51008) || find(51009) || find(51022) ||
        !std::all_of(bits.begin(),bits.end(),[](double v){return v==32;}) ||
        !std::all_of(format.begin(),format.end(),[](double v){return v==3;}))return Result::NotApplicable;
    // Bounds the source scanline even for malformed or extreme TIFF dimensions.
    if(edge<1 || edge>4096 || raster.width<2 || raster.height<2 ||
        raster.width>1048576 || raster.height>INT_MAX)return Result::Unavailable;
    if(mosaic) {
        const auto cfa=values(33422,4);
        if(values(33421,2)!=std::vector<double>{2,2} || cfa.size()!=4 ||
            std::count(cfa.begin(),cfa.end(),0.)!=1 || std::count(cfa.begin(),cfa.end(),1.)!=2 ||
            std::count(cfa.begin(),cfa.end(),2.)!=1)return Result::Unavailable;
        for(unsigned i=0;i<4;++i)raster.pattern[i]=unsigned(cfa[i]);
    }
    if (!unsignedTag(273) || !unsignedTag(279))return Result::Unavailable;
    const auto strips=1u+(raster.height-1u)/raster.rowsPerStrip;
    raster.offsets=values(273,strips); const auto byteCounts=values(279,strips);
    if(raster.offsets.size()!=strips || byteCounts.size()!=strips)return Result::Unavailable;
    std::ifstream input(path,std::ios::binary|std::ios::ate);
    const auto length=input.tellg(); if(length<0)return Result::Unavailable;
    for(unsigned i=0;i<strips;++i) {
        const auto rows=std::min(raster.rowsPerStrip,raster.height-i*raster.rowsPerStrip);
        const auto bytes=std::uint64_t(rows)*raster.width*raster.channels*sizeof(float);
        if(raster.offsets[i]<0 || byteCounts[i]<double(bytes) || raster.offsets[i]+byteCounts[i]>double(length))
            return Result::Unavailable;
    }
    input.seekg(0); char order[2]{};
    if (!input.read(order,2))return Result::Unavailable;
    Raw::RawMetadata metadata;metadata.isDng=true;metadata.rawWidth=raster.width;metadata.rawHeight=raster.height;
    if (!Raw::ApplyDngSupplement(path,metadata,canceled))return Result::Unavailable;
    // An unusual calibration belongs with the ordinary RAW loader. This
    // shortcut only renders the scalar/per-channel calibration written above.
    const auto supportedLevels=[](const auto& levels){return levels.size()==1 || levels.size()==3;};
    if (!metadata.hasDngColorMatrix1 || !metadata.hasDngAsShotNeutral || !metadata.dngGainMaps.empty() ||
        !supportedLevels(metadata.dngBlackLevelValues) || !supportedLevels(metadata.dngWhiteLevelValues))
        return Result::NotApplicable;
    return ReadRows(input,order[0]=='I',raster,edge,metadata,rgba,width,height,canceled) ? Result::Ready : Result::Unavailable;
}
}
