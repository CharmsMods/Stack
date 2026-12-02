#include "LookPreset.h"
#include "LookProjectInternal.h"
#include <fstream>

namespace Stack::BurstEngine {
void SaveLookPreset(const std::filesystem::path& path,const LookSettings& look,bool sceneAdaptive) {
    if(_wcsicmp(path.extension().c_str(),L".burstlook")!=0)
        throw std::runtime_error("Save the look with the .burstlook extension.");
    LookProjectInternal::WriteAtomic(path,{{"format","stack-burst-look"},{"version",2},
        {"sceneAdaptive",sceneAdaptive},{"settings",SerializeLookSettings(look)}});
}
LookSettings LoadLookPreset(const std::filesystem::path& path,const LookSettings& sceneDefaults) {
    if(std::filesystem::file_size(path)>1024*1024)throw std::runtime_error("The Burst look preset is too large.");
    std::ifstream input(path,std::ios::binary);
    const auto doc=Json::parse(input);
    if(doc.at("format")!="stack-burst-look"||(doc.at("version")!=1 && doc.at("version")!=2))
        throw std::runtime_error("Unsupported Burst look preset.");
    auto settings=DeserializeLookSettings(doc.at("settings"),sceneDefaults.kind);
    if(doc.at("sceneAdaptive").get<bool>()) {
        settings.blackPoint=sceneDefaults.blackPoint;
        if(doc.at("version")==2)settings.autoBlack=sceneDefaults.autoBlack;
        settings.whitePoint=sceneDefaults.whitePoint;
    }
    return settings;
}
}
