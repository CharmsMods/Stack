#include "LookEditor.h"

namespace Stack::BurstEngine {
void LookEditor::CopyGalleryLook(const std::filesystem::path& path) {
    if(!galleryPending_.empty()) return;
    copiedLook_.reset();
    RequestGalleryEdit(path,{});
}
void LookEditor::PasteGalleryLook(const std::vector<std::filesystem::path>& paths) {
    if(!copiedLook_ || !galleryPending_.empty()) return;
    for(const auto& path:paths) RequestGalleryEdit(path,copiedLook_);
}
void LookEditor::RequestGalleryEdit(const std::filesystem::path& path,std::optional<LookSettings> paste) {
    GalleryEdit action{path,std::move(paste)};
    if(auto doc=docs_.find(path);doc!=docs_.end()) {
        ApplyGalleryEdit(action,*doc->second);
        return;
    }
    const auto id=++loadToken_;
    galleryRequests_.emplace(id,std::move(action));
    galleryPending_.insert(path);
    worker_.Load(path,id);
}
void LookEditor::ApplyGalleryEdit(const GalleryEdit& action,LookProject& doc) {
    if(!action.paste) {
        copiedLook_=doc.looks[static_cast<unsigned>(doc.active)];
        galleryEditStatus_="Copied edits from "+doc.name;
        return;
    }
    // Copy the authored look only. The target keeps its sources, merge and export history.
    doc.active=action.paste->kind;
    doc.looks[static_cast<unsigned>(doc.active)]=*action.paste;
    ++editRevision_;
    ++projectEdits_[doc.manifest];
    worker_.Save(doc);
    if(document_ && manifest_==doc.manifest) { point_=-1;Render(); }
    galleryEditStatus_="Applied copied edits to "+doc.name;
}
}
