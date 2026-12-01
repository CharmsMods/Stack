#pragma once
#include "Project/RawLayerStack.h"
#include "Raw/ReconstructionDepth.h"
#include "Raw/Bracketing/BurstReview.h"

namespace Stack::Project {
// Called on result adoption or single-master open. Coverage belongs to the
// result. The layer document owns only node identities, names and graph edits.
inline bool OfferBracketMasks(RawLayerStackState& state,const Raw::RawImageData& raw) {
    auto& layer=state.background;
    const auto depth=raw.reconstructionDepth;
    bool changed=false;std::string shadowNode;
    for(auto& node:layer.graph.EditNodes()) {
        const auto key=node.rawCoverage.find("bracketDepthMask");
        if(key==node.rawCoverage.end())continue;
        const bool missing=!depth || std::none_of(depth->masks.begin(),depth->masks.end(),
            [&](const auto& m){return m.id==key->get_ref<const std::string&>();});
        if(missing!=node.rawCoverage.value("depthUnavailable",false)){
            node.rawCoverage["depthUnavailable"]=missing;changed=true;
        }
    }
    if(depth)for(const auto& m:depth->masks) {
        if(std::find(state.offeredDepthMasks.begin(),state.offeredDepthMasks.end(),m.id)!=state.offeredDepthMasks.end())continue;
        EditorNodeGraph::CustomMaskPayload payload;
        payload.width=m.width;payload.height=m.height;
        if(raw.metadata.orientation>=5 && raw.metadata.orientation<=8)std::swap(payload.width,payload.height);
        const auto n=state.offeredDepthMasks.size();
        auto* node=layer.graph.AddCustomMaskNode(std::move(payload),{-220.f+220.f*float(n/4),200.f+150.f*float(n%4)});
        if(!node)continue;
        node->title=m.name;node->rawCoverage={{"canvas","project"},{"bracketDepthMask",m.id}};
        if(m.id==Raw::Bracketing::ReviewBlackMaskId)shadowNode=node->instanceUuid;
        state.offeredDepthMasks.push_back(m.id);changed=true;
    }
    if(changed)RegisterRawMaskOutputs(state,layer.id);
    if(!shadowNode.empty()){
        const auto mask=std::find_if(layer.maskOutputs.begin(),layer.maskOutputs.end(),[&](const auto& output){return output.nodeUuid==shadowNode;});
        if(mask!=layer.maskOutputs.end()){
            const RawMaskReference coverage{layer.id,mask->id};
            const auto id=AddRawAdjustmentLayer(state,Raw::Bracketing::ReviewBlackMaskName);
            auto* adjustment=FindRawAdjustmentLayer(state,id);
            const int current=FindRawRole(*adjustment,GraphModel::NodeRole::CurrentImage)->id;
            const int output=FindRawRole(*adjustment,GraphModel::NodeRole::LayerResult)->id;
            auto* ev=adjustment->graph.AddTechnicalImageNode(NodeMath::TechnicalImageOperation::Exposure,{240,0});
            ev->technicalImageSettings.exposureValue=Raw::Bracketing::ReviewBlackExposure;
            const int evId=ev->id;adjustment->layerMask=coverage;
            adjustment->graph.TryConnectSockets(current,"imageOut",evId,"imageIn");
            adjustment->graph.TryConnectSockets(evId,"imageOut",output,"imageIn");
        }
    }
    return changed;
}
}
