#include "LookEditor.h"
#include "WindowExports.h"
#include "WindowSession.h"
#include "WindowStyle.h"
#include <algorithm>

namespace Stack::BurstEngine {
namespace {
HWND Owner() { return static_cast<HWND>(ImGui::GetMainViewport()->PlatformHandleRaw); }
}
void LookEditor::Open(const std::filesystem::path& path) {
    if(path.empty()) return;
    opening_=path;
    externalToken_=++loadToken_;
    externalEdit_=editRevision_;
    openError_.clear();
    worker_.Load(path,externalToken_);
}
void LookEditor::PickProject() {
    try {Open(PickBurstFile(Owner(),BurstFileDialog::OpenProject));}
    catch(const std::exception& e) {openError_=e.what();}
}
void LookEditor::Hide() {
    exportRequest_.clear();
    if(manifest_.empty()) return;
    worker_.ClearPreview();
    manifest_.clear(); document_.reset(); frame_.reset(); image_.Reset();
    dirtyTexture_=false; projectId_=0;accepted_=0;refineOnRelease_=false;previewError_.clear();
}
void LookEditor::Select(const std::filesystem::path& path,std::uint64_t id) {
    if(manifest_==path && projectId_==id) return;
    const bool openExport=exportRequest_==path;
    Hide();
    if(openExport) exportRequest_=path;
    manifest_=path; projectId_=id;
    point_=-1; curve_=EditorCurve::Tone;
    graph_.edit=~std::uint64_t{};
    exportFolder_.clear();
    auto it=docs_.find(path);
    if(it==docs_.end()) worker_.Load(path,0);
    else {document_=it->second; Render();}
}
void LookEditor::Render(bool interactive) {
    if(document_) {
        previewError_.clear();
        revision_=worker_.Render(*document_,target_,hardware_,interactive);
        refineOnRelease_=interactive;
    }
}
void LookEditor::Commit(bool pixelsChanged) {
    ++editRevision_;
    ++projectEdits_[document_->manifest];
    worker_.Save(*document_);
    if(pixelsChanged)Render(ImGui::IsMouseDown(ImGuiMouseButton_Left));
}
bool LookEditor::Receive(WindowSession& session) {
    bool selected=false;
    for(auto& event:worker_.Receive()) {
        if(event.action==LookEvent::Action::Loaded) {
            auto edit=galleryRequests_.find(event.id);
            if(edit!=galleryRequests_.end()) {
                galleryPending_.erase(edit->second.path);
                if(event.failed) galleryEditStatus_=event.message;
                else {
                    auto doc=docs_.find(event.document->manifest);
                    ApplyGalleryEdit(edit->second,doc==docs_.end() ? *event.document : *doc->second);
                }
                galleryRequests_.erase(edit);
                continue;
            }
            const bool external=event.id && event.id==externalToken_;
            if((event.id && !external) || (!external && event.path!=manifest_)) continue;
            if(event.failed) {
                notices_[event.path]=event.message;
                if(external) {opening_.clear(); openError_=event.message;}
                continue;
            }
            auto [it,inserted]=docs_.try_emplace(event.document->manifest,event.document);
            if(!inserted && external && externalEdit_==editRevision_) {
                it->second=event.document;
                ++projectEdits_[event.document->manifest];
                graph_.edit=~std::uint64_t{};
                saveErrors_.erase(event.document->manifest);
            }
            if(external) {
                selected=session.OpenLookProject(*it->second);
                opening_.clear();
                if(manifest_==event.document->manifest) { document_=it->second; Render(); }
            }
            if(event.path==manifest_ && !document_) {document_=it->second; Render();}
            continue;
        }
        if(event.action==LookEvent::Action::Preview) {
            if(event.path!=manifest_ || event.revision<=accepted_) continue;
            if(event.revision!=revision_ && (!event.frame || !event.frame->interactive || !document_ ||
                event.frame->look!=document_->active || event.frame->target!=target_ ||
                event.frame->hardwareHdr!=(target_==LookTarget::Hdr && hardware_))) continue;
            if(event.failed) {previewError_=event.message; continue;}
            frame_=std::move(event.frame); dirtyTexture_=true;accepted_=event.revision;
            continue;
        }
        if(event.action==LookEvent::Action::Save) {
            if(event.failed) { galleryEditStatus_=event.message;saveErrors_[event.path]=std::move(event.message); }
            else saveErrors_.erase(event.path);
            continue;
        }
        if(event.action==LookEvent::Action::SavedPreset) {
            if(event.failed) {presetErrors_[event.path]=std::move(event.message); continue;}
            presetErrors_.erase(event.path);
        }
        if(!event.failed && event.action==LookEvent::Action::Collect && event.document) {
            auto doc=docs_.find(event.path);
            if(doc!=docs_.end()) {
                doc->second->sources=event.document->sources;
                doc->second->collected=event.document->collected;
            }
            session.RefreshLookSources(event.id,event.document->sources);
        }
        if(event.action==LookEvent::Action::Export && !event.outputs.empty())
            session.RecordLookOutputs(event.id,event.outputs);
        if(!event.failed && event.action==LookEvent::Action::Preset) {
            auto it=docs_.find(event.path);
            if(it==docs_.end() || event.revision!=projectEdits_[event.path]) continue;
            const auto look=static_cast<unsigned>(it->second->active);
            it->second->looks[look]=std::move(event.document->looks[look]);
            if(event.path==manifest_ && document_) {point_=-1;Commit();}
            else {++projectEdits_[event.path];worker_.Save(*it->second);}
        }
        if(!event.message.empty()) notices_[event.path]=std::move(event.message);
    }
    return selected;
}
void LookEditor::Upload(WindowRenderer& renderer) {
    if(!dirtyTexture_ || !frame_) return;
    dirtyTexture_=false;
    const bool linear=frame_->hardwareHdr;
    D3D11_TEXTURE2D_DESC description{};
    description.Width=frame_->width; description.Height=frame_->height;
    description.MipLevels=description.ArraySize=description.SampleDesc.Count=1;
    description.Format=linear?DXGI_FORMAT_R32G32B32A32_FLOAT:DXGI_FORMAT_R8G8B8A8_UNORM;
    description.Usage=D3D11_USAGE_IMMUTABLE; description.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{};
    data.pSysMem=linear?static_cast<const void*>(frame_->hdr.data()):frame_->sdr.data();
    data.SysMemPitch=frame_->width*(linear?16:4);
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    if(FAILED(renderer.Device()->CreateTexture2D(&description,&data,&texture)) ||
       FAILED(renderer.Device()->CreateShaderResourceView(texture.Get(),nullptr,&view))) {
        image_.Reset();
        notices_[manifest_]="Could not upload the set preview to this display.";
    } else image_=std::move(view);
    std::vector<std::uint32_t>().swap(frame_->sdr);
    std::vector<std::array<float,4>>().swap(frame_->hdr);
}
std::optional<LookPoint> LookEditor::DrawImage(WindowRenderer& renderer,ImVec2 available) {
    if(!frame_ || !image_ || frame_->look!=document_->active || frame_->target!=target_ ||
        frame_->hardwareHdr!=(hardware_ && target_==LookTarget::Hdr)) {
        ImGui::TextDisabled("Preparing preview…");
        return {};
    }
    const float scale=std::min(available.x/frame_->width,available.y/frame_->height);
    if(scale<=0) return {};
    const ImVec2 size{frame_->width*scale,frame_->height*scale};
    auto pos=ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos({pos.x+(available.x-size.x)*.5f,pos.y+(available.y-size.y)*.5f});
    if(frame_->hardwareHdr) renderer.BeginHdrImage(ImGui::GetWindowDrawList());
    ImGui::Image(reinterpret_cast<ImTextureID>(image_.Get()),size);
    if(frame_->hardwareHdr) renderer.EndHdrImage(ImGui::GetWindowDrawList());
    if(!ImGui::IsItemHovered()) return {};
    const auto lo=ImGui::GetItemRectMin(),mouse=ImGui::GetMousePos();
    const auto x=std::min(frame_->width-1,unsigned(std::max(0.f,(mouse.x-lo.x)/scale)));
    const auto y=std::min(frame_->height-1,unsigned(std::max(0.f,(mouse.y-lo.y)/scale)));
    return frame_->samples[size_t(y)*frame_->width+x];
}
bool LookEditor::Draw(WindowSession& session,WindowRenderer& renderer) {
    const auto& project=session.State();
    const bool changedDisplay=hardware_!=renderer.HasHdr();
    hardware_=renderer.HasHdr();
    Select(project.lookManifest,session.SelectedId());
    if(changedDisplay && document_) Render();
    hovered_.reset();
    if(!document_) {
        const auto error=notices_.find(manifest_);
        if(error!=notices_.end()) {
            ImGui::TextWrapped("%s",error->second.c_str());
            if(ImGui::Button("Retry opening set")) {notices_.erase(error); worker_.Load(manifest_,0);}
        } else ImGui::TextDisabled("Opening saved set…");
        return false;
    }
    Upload(renderer);
    if(refineOnRelease_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) Render();
    DrawExport(session);
    if(worker_.OperatingOn(manifest_)) {ImGui::SameLine(); if(ImGui::SmallButton("Cancel operation")) worker_.CancelOperation();}
    auto note=notices_.find(manifest_);
    if(note!=notices_.end()) ImGui::TextWrapped("%s",note->second.c_str());
    if(auto error=saveErrors_.find(manifest_);error!=saveErrors_.end()) {
        ImGui::TextWrapped("Look edits have not been saved. %s",error->second.c_str());
        if(ImGui::SmallButton("Retry saving edits")) worker_.Save(*document_);
    }
    if(auto error=presetErrors_.find(manifest_);error!=presetErrors_.end()) {
        ImGui::TextWrapped("Preset save failed. %s",error->second.c_str());
        if(ImGui::SmallButton("Dismiss preset error")) presetErrors_.erase(error);
    }
    if(!previewError_.empty()) {
        ImGui::TextWrapped("%s",previewError_.c_str());
        if(ImGui::SmallButton("Retry preview")) Render();
    } else {
        const char* display=target_==LookTarget::Sdr?"SDR preview":hardware_?"HDR preview":"HDR simulation on this SDR display";
        ImGui::TextDisabled("%s%s",display,revision_>accepted_?" · Updating…":"");
    }
    const auto available=ImGui::GetContentRegionAvail();
    hovered_=DrawImage(renderer,available);
    if(hovered_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        curve_=EditorCurve::Tone;
        if(SelectTone(hovered_->x)) Commit(false);
        return true;
    }
    return false;
}

void LookEditor::DrawAdjustments() {
    if(!document_) {ImGui::TextDisabled("Opening saved set…");return;}
    const auto graph=DrawGraph(hovered_);
    const bool changed=DrawControls();
    if (changed || graph!=CurveChange::None) Commit(changed || graph==CurveChange::Shape);
}
void LookEditor::DrawLookTools() {
    if(!document_) {ImGui::TextDisabled("Opening saved set…");return;}
    int look=static_cast<int>(document_->active);
    ImGui::TextUnformatted("Look");
    ImGui::SetNextItemWidth(-1);
    if(ImGui::Combo("##look",&look,"Natural\0Protect Highlights\0")) {
        document_->active=static_cast<LookKind>(look); point_=-1;
        if(look && curve_==EditorCurve::HighlightColor) curve_=EditorCurve::Tone;
        Commit();
    }
    ImGui::Spacing();
    ImGui::TextUnformatted("Display");
    int target=static_cast<int>(target_);
    ImGui::SetNextItemWidth(-1);
    if(ImGui::Combo("##view",&target,"SDR view\0HDR view\0")) {
        target_=static_cast<LookTarget>(target); point_=-1; Render();
    }
    ImGui::Spacing();
    DrawPreset();
    if(!document_->collected) {
        ImGui::BeginDisabled(worker_.Busy());
        if(ImGui::SmallButton("Collect originals")) {
            notices_[manifest_]="Collecting originals…";
            worker_.Collect(*document_,projectId_);
        }
        ImGui::EndDisabled();
    }
}

bool LookEditor::SaveFailedFor(const std::filesystem::path& path) const {
    return saveErrors_.count(path) || presetErrors_.count(path);
}
void LookEditor::Release(const std::filesystem::path& path) {
    if(path.empty()) return;
    if(manifest_==path) Hide();
    if(opening_==path) {opening_.clear(); externalToken_=++loadToken_;}
    docs_.erase(path);projectEdits_.erase(path);notices_.erase(path);
    saveErrors_.erase(path);presetErrors_.erase(path);
}
}
