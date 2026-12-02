#include "FolderWorkspace.h"
#include "LookEditor.h"
#include "ThumbnailCache.h"
#include "WindowExports.h"
#include "Raw/RawWorkspace.h"
#include "Raw/RawImageData.h"
#include <algorithm>

namespace Stack::BurstEngine {
namespace {
void DrawFitted(const ThumbnailView& photo,const ImVec2& size) {
    const float fit=std::min(size.x/std::max(1,photo.width),size.y/std::max(1,photo.height));
    const auto at=ImGui::GetCursorScreenPos();
    const ImVec2 lo{at.x+(size.x-photo.width*fit)*.5f,at.y+(size.y-photo.height*fit)*.5f};
    ImGui::GetWindowDrawList()->AddImage(photo.texture,lo,{lo.x+photo.width*fit,lo.y+photo.height*fit});
    ImGui::Dummy(size);
}
}
struct FolderWorkspace::InspectorSource {
    RawWorkspace::SourceRecord source;
    std::shared_ptr<const CaptureProperties> properties;
    std::shared_ptr<Raw::RawMetadata> metadata;
};

void FolderWorkspace::DrawProperties(ThumbnailCache& thumbnails,LookEditor& editor) {
    const auto& view=ShowingProjects() ? savedGallery_ : gallery_;
    const auto* item=view.InspectedItem();
    const FolderGalleryEntry* file=nullptr;
    if (ShowingProjects() && item) {
        const auto ref=savedReferences_.find(item->path);
        if(ref!=savedReferences_.end()) file=gallery_.SourceEntry(ref->second);
        if(!file && snapshot_) {
            const auto it=snapshot_->denoisePositions.find(item->path);
            if(it!=snapshot_->denoisePositions.end()) file=&snapshot_->denoisedFiles[it->second];
        }
    } else file=gallery_.InspectorEntry();
    if(!file) inspector_.reset();
    else if (!inspector_ || inspector_->source.absolutePath!=file->path ||
             inspector_->source.modifiedTimeTicks!=file->modifiedTicks ||
             inspector_->source.fileSizeBytes!=file->bytes || inspector_->properties!=file->properties) {
        auto current=std::make_shared<InspectorSource>();
        auto& source=current->source;
        source.absolutePath=file->path;
        source.fileName=file->path.filename().u8string();
        source.extension=file->path.extension().u8string();
        source.fileSizeBytes=file->bytes;
        source.modifiedTimeTicks=file->modifiedTicks;
        current->properties=file->properties;
        if(current->properties) {
            const auto& p=*current->properties;
            current->metadata=std::make_shared<Raw::RawMetadata>();
            auto& m=*current->metadata;
            m.visibleWidth=file->width; m.visibleHeight=file->height;
            m.cameraMake=p.make; m.cameraModel=p.model; m.lensModel=p.lens;
            m.isoSpeed=p.iso; m.hasIsoSpeed=p.iso>0;
            m.exposureTimeSeconds=p.shutter; m.hasExposureTime=p.shutter>0;
            m.apertureFNumber=p.aperture; m.hasApertureFNumber=p.aperture>0;
            m.focalLengthMm=p.focal; m.hasFocalLength=p.focal>0;
        }
        inspector_=std::move(current);
    }
    Editor::RawLabInternal::GalleryInspectorActions actions;
    actions.focusedPath=view.FocusedPath();
    actions.selectionCount=view.SelectedCount();
    const auto* location=view.Mode()==GalleryMode::Grid ? actions.focusedPath : item ? &item->path : nullptr;
    actions.locationVisible=gallery_.Mode()==GalleryMode::Filmstrip || actions.selectionCount>0;
    actions.locationEnabled=location!=nullptr;
    actions.pasteReason="Burst look presets apply to a merged project in Look tools.";
    if(ShowingProjects()) {
        actions.projectName=item ? item->label.c_str() : nullptr;
        actions.copyVisible=true;
        actions.copyEnabled=actions.focusedPath && _wcsicmp(actions.focusedPath->extension().c_str(),L".burstproject")==0 && actions.selectionCount==1 && !editor.GalleryEditBusy();
        actions.pasteEnabled=view.SelectionAcceptsLooks() && actions.selectionCount!=0 && editor.HasCopiedLook() && !editor.GalleryEditBusy();
        actions.copyReason="Select one saved Burst project to copy its active look.";
        actions.pasteReason="Copy a saved Burst project’s edits, then select the destination projects.";
    }
    std::function<void(const ImVec2&)> preview;
    const auto photo=item ? thumbnails.Request(item->path,ThumbnailTier::Tile) : ThumbnailView{};
    if(photo.texture && photo.width>0 && photo.height>0) {
        preview=[&photo](const ImVec2& size) { DrawFitted(photo,size); };
    }
    const auto original=ShowingProjects() && file ? thumbnails.Request(file->path,ThumbnailTier::Tile) : ThumbnailView{};
    if(ShowingProjects() && item && file && item->path!=file->path && photo.texture && original.texture) {
        actions.comparison=[&](const ImVec2& size) {
            const float height=std::max(1.f,size.y*.5f-ImGui::GetTextLineHeightWithSpacing());
            ImGui::TextDisabled(_wcsicmp(item->path.extension().c_str(),L".dng")==0 ? "Denoised" : "Merged");
            DrawFitted(photo,{size.x,height});
            ImGui::TextDisabled("Original");
            DrawFitted(original,{size.x,height});
        };
    }
    const std::filesystem::path empty;
    auto command=details_.Render(inspector_ ? &inspector_->source : nullptr,
        inspector_ ? inspector_->metadata : nullptr,ShowingProjects() && item ? item->path : empty,actions,ImGui::GetStyleColorVec4(ImGuiCol_WindowBg),preview);
    if(command==RawGalleryActions::Action::CopyEdits && actions.copyEnabled && actions.focusedPath)
        editor.CopyGalleryLook(*actions.focusedPath);
    if(command==RawGalleryActions::Action::PasteEdits && actions.pasteEnabled)
        editor.PasteGalleryLook(view.SelectedPaths());
    if(command==RawGalleryActions::Action::ShowInExplorer && location) message_=RevealExport(*location);
}
}
