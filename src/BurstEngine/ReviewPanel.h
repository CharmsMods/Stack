#pragma once
#include "Raw/Bracketing/BurstReview.h"
#include "imgui.h"
#include <functional>
#include <memory>

namespace Stack::BurstEngine {
struct ReviewPanel {
    using Upload=std::function<ImTextureID(unsigned,unsigned,const std::vector<unsigned char>&)>;
    bool Draw(const std::shared_ptr<const Raw::Bracketing::BurstReview>&,std::vector<Raw::Bracketing::ReviewMark>&,const Upload&);
private:
    std::weak_ptr<const Raw::Bracketing::BurstReview> source;
    ImTextureID texture{};
    unsigned cell=0,frame=0,atlasWidth=0,atlasHeight=0;
    int action=0;
    bool similar=false,remember=false,dirty=true;
};
}
