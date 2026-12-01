#include "OnlineDenoise/HostWire.h"
#include <onnxruntime_cxx_api.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>
#if STACK_DENOISE_DIRECTML
#include "DirectMlDevice.h"
#endif

namespace {
using namespace Stack::OnlineDenoise::Wire;
struct Model {
    Ort::Env environment{ORT_LOGGING_LEVEL_WARNING,"Stack RGB denoise"};
    Ort::Session session{nullptr};
    Ort::MemoryInfo memory=Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,OrtMemTypeDefault);
    std::string inputName,outputName,adapter;
    int tileSize,multiple,fixed;
    int inputChannels=3;
    float sigma=0;
#if STACK_DENOISE_DIRECTML
    Microsoft::WRL::ComPtr<IDMLDevice> hardware;
#endif

    Model(wchar_t** argv):inputName(std::filesystem::path(argv[2]).u8string()),
        outputName(std::filesystem::path(argv[3]).u8string()),tileSize(std::stoi(argv[4])),
        multiple(std::stoi(argv[5])),fixed(std::stoi(argv[6])){
        if(tileSize<8||tileSize>2048||multiple<1||multiple>256||fixed<0||fixed>2048||
            (fixed&&(fixed<tileSize||fixed%multiple)))throw std::runtime_error("Invalid model tile dimensions.");
        Ort::SessionOptions options;
#if STACK_DENOISE_DIRECTML
        auto device=Stack::DenoiseHost::OpenDirectMlDevice();
        options=std::move(device.options);
        adapter=std::move(device.adapter);
        hardware=std::move(device.device);
        const std::uint32_t sigmaBits=std::stoul(argv[10]);
        std::memcpy(&sigma,&sigmaBits,sizeof(sigma));
        if (!std::isfinite(sigma) || sigma<0 || sigma>1)
            throw std::runtime_error("Invalid photographic denoise noise level.");
        if (sigma>0) inputChannels=4;
        // Specialize dynamic dimensions once. Smaller edge tiles still use
        // the same GPU graph and obtain real or reflected image context.
        if (!fixed) fixed=tileSize;
        for(int i=0;i<3;++i) {
            const auto axis=std::filesystem::path(argv[7+i]).u8string();
            if (!axis.empty()) options.AddFreeDimensionOverrideByName(axis.c_str(),i==0?1:fixed);
        }
#else
        options.SetExecutionMode(ORT_SEQUENTIAL);
        options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        options.SetIntraOpNumThreads(static_cast<int>(std::max(1u,std::thread::hardware_concurrency()/2)));
        options.AddConfigEntry("session.intra_op.allow_spinning","0");
#endif
        try {
            session=Ort::Session(environment,argv[1],options);
        } catch (const Ort::Exception& error) {
#if STACK_DENOISE_DIRECTML
            if(Stack::DenoiseHost::OutOfGpuMemory(error.what(),hardware.Get()))
                throw std::runtime_error("DirectML out of memory while loading the model.");
#endif
            throw;
        }
        Ort::AllocatorWithDefaultOptions allocator;
        if(session.GetInputCount()!=1||session.GetOutputCount()!=1||
            inputName!=session.GetInputNameAllocated(0,allocator).get()||
            outputName!=session.GetOutputNameAllocated(0,allocator).get())
            throw std::runtime_error("The model's RGB input or output does not match its catalog entry.");
        auto inputType=session.GetInputTypeInfo(0),outputType=session.GetOutputTypeInfo(0);
        for(const auto* type:{&inputType,&outputType}){
            if(type->GetONNXType()!=ONNX_TYPE_TENSOR)throw std::runtime_error("Expected an RGB tensor.");
            const auto tensor=type->GetTensorTypeAndShapeInfo();
            const auto shape=tensor.GetShape();
            const int channels=type==&inputType?inputChannels:3;
            if(tensor.GetElementType()!=ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT||shape.size()!=4||
                (shape[0]>=0&&shape[0]!=1)||(shape[1]>=0&&shape[1]!=channels)||
                (shape[2]>=0&&shape[2]!=fixed)||(shape[3]>=0&&shape[3]!=fixed))
                throw std::runtime_error("The model must return a same-size float32 RGB image.");
        }
    }
    int Padded(int side)const{return fixed?fixed:((side+multiple-1)/multiple)*multiple;}
};

int Reflect(int i,int length){
    if(length==1)return 0;
    const int period=2*length-2;
    const int k=std::abs(i%period);
    return k<length?k:period-k;
}
std::vector<int> Origins(int length,int side,int overlap){
    std::vector<int> stops{0};
    while(stops.back()+side<length)
        stops.push_back(stops.back()+side-overlap);
    return stops;
}
float Weight(int coordinate,int start,int extent,int length,int overlap){
    int distance=overlap;
    if(start>0)distance=std::min(distance,coordinate);
    if(start+extent<length)distance=std::min(distance,extent-1-coordinate);
    return distance>=overlap?1.f:.5f-.5f*std::cos(3.14159265f*(distance+.5f)/overlap);
}
void Process(Model& model,float* rgb,int width,int height,Reply& reply,TileCounts* progress){
    // The fixed 768px network needs at least 64 reflected context pixels on
    // every side. Scale the margin for smaller tensors while retaining a
    // narrow blend between *valid* outputs. The corresponding strides are
    // 608 and 192, preserving pooling/window phase between adjacent tiles.
    const int border=std::min(80,model.tileSize/8);
    const int halfBlend=std::min(16,border/4);
    const int guard=border-halfBlend;
    const int overlap=2*halfBlend;
    const int core=model.tileSize-2*guard;
    const auto xs=Origins(width,core,overlap),ys=Origins(height,core,overlap);
    if(progress) InterlockedExchange(&progress->total,static_cast<LONG>(xs.size()*ys.size()));
    const std::size_t pixels=static_cast<std::size_t>(width)*height;
    std::vector<float> input(rgb,rgb+pixels*3),weights(pixels),tile;
    std::fill_n(rgb,pixels*3,0.f);
    const char* inputNames[]={model.inputName.c_str()};
    const char* outputNames[]={model.outputName.c_str()};
    for(int top:ys)for(int left:xs){
        const int w=std::min(core,width-left),h=std::min(core,height-top);
        const int pw=model.Padded(w+2*guard),ph=model.Padded(h+2*guard);
        // Center a short final tile in unused tensor space. Whole strides
        // retain registration with the first window on each axis.
        const int phase=std::max(16,model.multiple);
        const int xGuard=guard+(pw-w-2*guard)/(2*phase)*phase;
        const int yGuard=guard+(ph-h-2*guard)/(2*phase)*phase;
        const auto plane=static_cast<std::size_t>(pw)*ph;
        tile.resize(plane*model.inputChannels);
        if(model.inputChannels==4)std::fill(tile.begin()+3*plane,tile.end(),model.sigma);
        std::vector<int> xSource(pw);
        std::vector<float> xWeight(w);
        for(int x=0;x<pw;++x)xSource[x]=Reflect(left+x-xGuard,width);
        for(int x=0;x<w;++x)xWeight[x]=Weight(x,left,w,width,overlap);
        for(int y=0;y<ph;++y){
            const auto row=static_cast<std::size_t>(Reflect(top+y-yGuard,height))*width;
            for(int x=0;x<pw;++x)for(unsigned c=0;c<3;++c)
                tile[c*plane+static_cast<std::size_t>(y)*pw+x]=input[3*(row+xSource[x])+c];
        }
        const std::array<std::int64_t,4> shape{1,model.inputChannels,ph,pw};
        const std::array<std::int64_t,4> outputShape{1,3,ph,pw};
        auto tensor=Ort::Value::CreateTensor<float>(model.memory,tile.data(),tile.size(),shape.data(),shape.size());
        auto out=model.session.Run(Ort::RunOptions{nullptr},inputNames,&tensor,1,outputNames,1);
        auto info=out.at(0).GetTensorTypeAndShapeInfo();
        const auto actual=info.GetShape();
        if(info.GetElementType()!=ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT||actual.size()!=shape.size()||
            !std::equal(actual.begin(),actual.end(),outputShape.begin()))
            throw std::runtime_error("The model returned unexpected RGB dimensions.");
        const auto* data=out[0].GetTensorData<float>();
        for(int y=0;y<h;++y){
            const auto dest=static_cast<std::size_t>(top+y)*width+left;
            const auto src=static_cast<std::size_t>(y+yGuard)*pw+xGuard;
            const float wy=Weight(y,top,h,height,overlap);
            for(int x=0;x<w;++x){
                const float gain=wy*xWeight[x];
                for(unsigned c=0;c<3;++c){
                    const float value=data[c*plane+src+x];
                    if(!std::isfinite(value))throw std::runtime_error("The model returned nonfinite RGB values.");
                    rgb[(dest+x)*3+c]+=gain*value;
                }
                weights[dest+x]+=gain;
            }
        }
        ++reply.tiles;
        if(progress) InterlockedExchange(&progress->completed,static_cast<LONG>(reply.tiles));
    }
    for(std::size_t i=0;i<pixels;++i)for(unsigned c=0;c<3;++c)rgb[3*i+c]/=weights[i];
}
}

int wmain(int argc,wchar_t** argv){
    const auto input=GetStdHandle(STD_INPUT_HANDLE),output=GetStdHandle(STD_OUTPUT_HANDLE);
    Reply hello;
#if STACK_DENOISE_DIRECTML
    if(argc==2 && std::wstring_view(argv[1])==L"--probe") {
        try {
            Ort::Env environment{ORT_LOGGING_LEVEL_WARNING,"Stack DirectML probe"};
            const auto device=Stack::DenoiseHost::OpenDirectMlDevice();
            hello.ok=1; hello.provider=HardwareDirectML;
            std::snprintf(hello.detail,sizeof(hello.detail),"%s",device.adapter.c_str());
        } catch (const std::exception& error) {
            std::snprintf(hello.detail,sizeof(hello.detail),"%s",error.what());
        }
        return Write(output,hello) && hello.ok ? 0 : 3;
    }
    if(argc!=11)return 2;
#else
    if(argc!=7)return 2;
#endif
    std::unique_ptr<Model> model;
    try {
        model=std::make_unique<Model>(argv);
        hello.ok=1;
#if STACK_DENOISE_DIRECTML
        hello.provider=HardwareDirectML;
        std::snprintf(hello.detail,sizeof(hello.detail),"%s",model->adapter.c_str());
#endif
    } catch(const std::exception& error) {
#if STACK_DENOISE_DIRECTML
        if(Stack::DenoiseHost::OutOfGpuMemory(error.what()))
            std::snprintf(hello.detail,sizeof(hello.detail),"DirectML out of memory while loading the model.");
        else
#endif
        std::snprintf(hello.detail,sizeof(hello.detail),"%s",error.what());
    }
    if(!Write(output,hello)||!hello.ok)return 3;
    Request request;
    while(Read(input,request)){
        Reply reply;
        const auto start=std::chrono::steady_clock::now();
        try{
            Handle mapping(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(request.mapping)));
            if(!mapping||!request.width||!request.height||request.width>65535||request.height>65535)
                throw std::runtime_error("Invalid shared RGB image.");
            const auto samples=static_cast<std::size_t>(request.width)*request.height*3;
            const bool reporting=(request.flags&ReportTileProgress)!=0;
            ImageView image(mapping.Get(),samples*sizeof(float)+(reporting?sizeof(TileCounts):0));
            if(!image.data)throw std::runtime_error("Could not map the RGB image.");
            auto* progress=reporting?reinterpret_cast<TileCounts*>(image.data+samples):nullptr;
            Process(*model,image.data,request.width,request.height,reply,progress);
            reply.ok=1;
        }catch(const std::exception& error){
#if STACK_DENOISE_DIRECTML
            if(Stack::DenoiseHost::OutOfGpuMemory(error.what(),model->hardware.Get()))
                std::snprintf(reply.detail,sizeof(reply.detail),"DirectML out of memory during photographic denoising.");
            else
#endif
            std::snprintf(reply.detail,sizeof(reply.detail),"%s",error.what());
        }
        reply.elapsedMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        if(!Write(output,reply))break;
    }
    return 0;
}
