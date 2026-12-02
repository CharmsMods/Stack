#include "FolderWorkspace.h"
#include "ThumbnailCache.h"
#include "WindowExports.h"
#include "Raw/RawWorkspace.h"
#include "Raw/RawImageData.h"
#include <algorithm>

namespace Stack::BurstEngine {
struct FolderWorkspace::InspectorSource {
    RawWorkspace::SourceRecord source;
    std::shared_ptr<const CaptureProperties> properties;
    std::shared_ptr<Raw::RawMetadata> metadata;
};

void FolderWorkspace::DrawProperties(ThumbnailCache& thumbnails) {
    const auto* file=gallery_.InspectorEntry();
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
    actions.focusedPath=gallery_.FocusedPath();
    actions.selectionCount=gallery_.SelectedCount();
    const auto* location=gallery_.Mode()==GalleryMode::Grid ? actions.focusedPath : file ? &file->path : nullptr;
    actions.locationVisible=gallery_.Mode()==GalleryMode::Filmstrip || actions.selectionCount>0;
    actions.locationEnabled=location!=nullptr;
    actions.pasteReason="Burst look presets apply to a merged project in Look tools.";
    std::function<void(const ImVec2&)> preview;
    const auto photo=file ? thumbnails.Request(file->path,ThumbnailTier::Tile) : ThumbnailView{};
    if(photo.texture && photo.width>0 && photo.height>0) {
        preview=[&photo](const ImVec2& size) {
            const float fit=std::min(size.x/photo.width,size.y/photo.height);
            const auto at=ImGui::GetCursorScreenPos();
            const ImVec2 lo{at.x+(size.x-photo.width*fit)*.5f,at.y+(size.y-photo.height*fit)*.5f};
            ImGui::GetWindowDrawList()->AddImage(photo.texture,lo,{lo.x+photo.width*fit,lo.y+photo.height*fit});
            ImGui::Dummy(size);
        };
    }
    auto command=details_.Render(inspector_ ? &inspector_->source : nullptr,
        inspector_ ? inspector_->metadata : nullptr,{},actions,ImGui::GetStyleColorVec4(ImGuiCol_WindowBg),preview);
    if(command==RawGalleryActions::Action::ShowInExplorer && location) message_=RevealExport(*location);
}
}
