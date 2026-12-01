#pragma once
#include "ProcessingInternal.h"

namespace Raw::Bracketing::TemporalInput {
struct Tap { float value,gain,flags,padding=0; };
struct Mapping {
    double x,y,xx,xy,yy,confidence;
    double guideXX=-1,guideXY=0,guideYY=0,modelVarianceFactor=0;
};
struct SourceTile {
    int x=0,y=0,width=0,height=0;
    std::vector<Mapping> mapping;
    std::vector<Tap> taps;
    std::size_t Bytes() const {
        return sizeof(*this)+mapping.capacity()*sizeof(Mapping)+taps.capacity()*sizeof(Tap);
    }
};
bool Region(const PreparedSource&,const PreparedDataset&,int,int,int,int,const ProcessingRequest&,
    std::vector<Tap>&,std::string&,const Mfd::PreparedRawTile*);
bool Prepare(const ProcessingRequest&,const PreparedDataset&,const PreparedSource&,
    const Mfd::PreparedRawTile&,bool aligned,std::size_t maxSource,SourceTile&,std::string&);
std::uint64_t ReuseAllowance(const ProcessingRequest&,const PreparedDataset&);
}
