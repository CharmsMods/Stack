#pragma once
#include <windows.h>
#include <cstddef>
#include <cstdint>

namespace Stack::OnlineDenoise::Wire {
constexpr std::uint32_t Signature=0x314E4453; // SDN1
constexpr std::uint32_t ReportTileProgress=1;
constexpr std::uint32_t HardwareDirectML=1;
// Optional tail in the image mapping. Both fields are naturally aligned
// LONGs so Windows interlocked accesses are atomic across process boundaries.
struct TileCounts { LONG completed, total; };
struct Request {
    std::uint32_t signature=Signature,width=0,height=0,flags=0;
    std::uint64_t mapping=0;
};
struct Reply {
    std::uint32_t signature=Signature,ok=0,tiles=0,provider=0;
    double elapsedMs=0;
    // A failure diagnostic, or the physical adapter name on a successful GPU hello.
    char detail[512]{};
};
template<class T> bool Read(HANDLE pipe,T& frame){
    auto* bytes=reinterpret_cast<char*>(&frame);
    DWORD done=0;
    while(done<sizeof(T)){
        DWORD count=0;
        if(!ReadFile(pipe,bytes+done,static_cast<DWORD>(sizeof(T))-done,&count,nullptr)||!count)return false;
        done+=count;
    }
    return frame.signature==Signature;
}
template<class T> bool Write(HANDLE pipe,const T& frame){
    DWORD count=0;
    return WriteFile(pipe,&frame,sizeof(T),&count,nullptr)&&count==sizeof(T);
}
class Handle {
    HANDLE value_=nullptr;
public:
    Handle()=default;
    explicit Handle(HANDLE value):value_(value){}
    ~Handle(){Reset();}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    Handle(Handle&& other)noexcept:value_(other.value_){other.value_=nullptr;}
    Handle& operator=(Handle&& other)noexcept{if(this!=&other){Reset();value_=other.value_;other.value_=nullptr;}return *this;}
    void Reset(){if(value_&&value_!=INVALID_HANDLE_VALUE)CloseHandle(value_);value_=nullptr;}
    HANDLE Get() const{return value_;}
    HANDLE* Put(){Reset();return &value_;}
    explicit operator bool()const{return value_&&value_!=INVALID_HANDLE_VALUE;}
};
struct ImageView {
    float* data=nullptr;
    explicit ImageView(HANDLE mapping,std::size_t bytes):
        data(static_cast<float*>(MapViewOfFile(mapping,FILE_MAP_READ|FILE_MAP_WRITE,0,0,bytes))){}
    ~ImageView(){if(data)UnmapViewOfFile(data);}
    ImageView(const ImageView&)=delete;
    ImageView& operator=(const ImageView&)=delete;
};
} // namespace Stack::OnlineDenoise::Wire
