#include "LookEditor.h"
#include "WindowExports.h"
#include "WindowSession.h"
#include "WindowStyle.h"
#include <algorithm>
#include <cmath>

namespace Stack::BurstEngine {
namespace {
bool Amount(const char* label,float& v,bool signedValue=false,bool autoMidpoint=false) {
    float percent=v*100;
    ImGui::TextUnformatted(label);
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(-1);
    const char* format=autoMidpoint && std::abs(percent-50.f)<.5f?"%.0f%% (Auto)":"%.0f%%";
    bool changed=ImGui::SliderFloat("##value",&percent,signedValue?-100.f:0.f,100.f,format,ImGuiSliderFlags_AlwaysClamp);
    if(changed) v=percent*.01f;
    ImGui::PopID();
    return changed;
}
bool Stops(const char* label,float& v,float lo,float hi) {
    ImGui::TextUnformatted(label);
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(-1);
    bool changed=ImGui::SliderFloat("##value",&v,lo,hi,"%+.2f EV",ImGuiSliderFlags_AlwaysClamp);
    ImGui::PopID();
    return changed;
}
}
bool LookEditor::DrawControls() {
    auto& s=Settings();
    bool changed=false;
    if(ImGui::CollapsingHeader("Light",ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(!frame_ || frame_->look!=s.kind);
        if(ImGui::Button("Reset look to automatic") && ResetLookToAutomatic(*document_,frame_->sceneDefaults)) {
            point_=-1;changed=true;
        }

        ImGui::EndDisabled();
        if(document_->beforeReset[static_cast<std::size_t>(s.kind)]) {
            if(ImGui::SmallButton("Restore look before reset") && RestoreLookBeforeReset(*document_)){
                point_=-1;changed=true;
            }
        }
        changed|=ImGui::Checkbox("Automatic black point",&s.autoBlack);

        if(!s.autoBlack) {
            changed|=Stops("Black point",s.blackPoint,LookMinEv,std::min(1.f,s.whitePoint-.25f));

        }
        changed|=Stops("White point",s.whitePoint,s.blackPoint+.25f,LookMaxEv);

        if(Stops("Shadow lift",s.shadowLift,-5,5)) {
            s.smartShadowLift=true;changed=true;
        }

        if(Amount("Shadow range",s.shadowRange)) {
            s.smartShadowLift=true;changed=true;
        }

    }
    if(ImGui::CollapsingHeader("Highlights",ImGuiTreeNodeFlags_DefaultOpen)) {
        changed|=Amount("Highlight compression",s.highlightCompression);

        changed|=Amount("Highlight roll-off",s.highlightRollOff);

        changed|=Amount("Highlight region size",s.highlightRegionSize);

        changed|=Amount("White core size",s.whiteCoreSize);

        changed|=Amount("Halo reduction",s.haloReduction,false,true);

    }
    if(ImGui::CollapsingHeader("Local contrast",ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::SetNextItemWidth(-1);
        ImGui::Combo("##tone-range",&range_,"All tones\0Shadows\0Midtones\0Highlights\0");
        auto& detail=s.detail[range_];
        changed|=Amount("Broad contrast",detail.broadContrast,true);

        changed|=Amount("Fine texture",detail.fineTexture,true);

    }
    return changed;
}
void LookEditor::DrawPreset() {
    if(ImGui::Button("Presets")) ImGui::OpenPopup("Look presets");
    if(!ImGui::BeginPopup("Look presets")) return;
    ImGui::Checkbox("Adapt black and white points to each set",&adaptivePreset_);
    try {
        const auto owner=static_cast<HWND>(ImGui::GetMainViewport()->PlatformHandleRaw);
        if(ImGui::MenuItem("Save current look…")) {
            auto path=PickBurstFile(owner,BurstFileDialog::SavePreset);
            if(!path.empty()) worker_.SavePreset(std::move(path),*document_,adaptivePreset_);
        }
        if(ImGui::MenuItem("Apply saved look…",nullptr,false,frame_ && frame_->look==document_->active)) {
            auto path=PickBurstFile(owner,BurstFileDialog::LoadPreset);
            if(!path.empty()) {
                worker_.LoadPreset(std::move(path),*document_,frame_->sceneDefaults,projectEdits_[manifest_]);
            }
        }
    } catch(const std::exception& e) {notices_[manifest_]=e.what();}
    ImGui::EndPopup();
}
void LookEditor::DrawExport(WindowSession& session) {
    ImGui::BeginDisabled(worker_.Busy());
    WindowStyle::PushPrimaryButton();
    if(ImGui::Button("Export…") || (exportRequest_==manifest_ && !worker_.Busy())) {
        exportRequest_.clear();
        both_=false;
        if(exportFolder_.empty()) exportFolder_=session.State().outputFolder.empty()?
            manifest_.parent_path().parent_path():session.State().outputFolder;
        ImGui::OpenPopup("Export set");
    }
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();
    if(!ImGui::BeginPopup("Export set")) return;
    ImGui::TextUnformatted(document_->name.c_str());
    ImGui::Checkbox("Export both looks",&both_);
    ImGui::Checkbox("Finished image",&finished_);
    if(finished_) {
        ImGui::Combo("Output",&exportTarget_,"SDR\0HDR\0SDR + HDR\0");
        if(exportTarget_==0) ImGui::Combo("Format",&sdrFormat_,"JPEG\0PNG (16-bit)\0TIFF (16-bit)\0");
        else ImGui::TextDisabled("%s",exportTarget_==2?"One adaptive JPEG per look":"HDR PNG");
    }
    ImGui::Checkbox("Scene-linear DNG",&neutralDng_);
    ImGui::Checkbox("Edited linear DNG",&editedDng_);

    ImGui::TextWrapped("%s",exportFolder_.u8string().c_str());
    if(ImGui::Button("Choose folder…")) {
        try {
            auto path=PickBurstFile(static_cast<HWND>(ImGui::GetMainViewport()->PlatformHandleRaw),BurstFileDialog::ExportFolder);
            if(!path.empty()) exportFolder_=std::move(path);
        } catch(const std::exception& e) {notices_[manifest_]=e.what();}
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!finished_ && !neutralDng_ && !editedDng_);
    if(ImGui::Button("Export files")) {
        using Format=Output::Format;
        const Format sdr[]{Format::Jpeg,Format::Png,Format::Tiff16};
        std::vector<Format> formats;
        if(finished_) formats.push_back(exportTarget_==2?Format::AdaptiveJpeg:exportTarget_==1?Format::HdrPng:sdr[sdrFormat_]);
        if(neutralDng_) formats.push_back(Format::Dng);
        if(editedDng_) formats.push_back(Format::EditedDng);
        worker_.Export(*document_,exportFolder_,std::move(formats),both_,projectId_);
        notices_[manifest_]="Exporting…";
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::EndPopup();
}
}
