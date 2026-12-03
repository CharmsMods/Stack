#include "Editor/EditorModule.h"
#include "Editor/Bracketing/BracketingSession.h"
#include <algorithm>
#include "Hdr/Presentation.h"

void EditorModule::PresentGalleryOpeningImage(ImVec2& minimum,ImVec2& maximum,unsigned int texture) {
    if(!m_GalleryNavigationMotion || !m_GalleryNavigationMotion->Owns(m_GalleryNavigationWorkspace))return;
    if(!texture && m_GalleryNavigationMotion->ImageMoving(m_GalleryNavigationWorkspace)) {
        int width=0,height=0;
        if(!TryGetViewportPreviewOverview(texture,width,height)) {
            Stack::Renderer::ViewportPreviewGeometry geometry;
            if(!TryGetViewportPreviewGeometry(geometry) || !geometry.resident.Partial())
                TryGetActiveRawWorkspacePresentationTexture(texture,width,height);
        }
    }
    const auto rect=m_GalleryNavigationMotion->PresentImage(m_GalleryNavigationWorkspace,{minimum,maximum},texture);
    minimum=rect.Min;maximum=rect.Max;
}

Stack::Renderer::GalleryTransitionOrigin EditorModule::CaptureGalleryTransitionOrigin(
    const std::filesystem::path& subject,const std::string& explicitKey,const ImRect& explicitBounds) {
    auto& transfer=m_RawWorkspaceGalleryGridStacks.transfer;
    if(transfer.dispatching && explicitKey.empty() && !transfer.paths.empty() && subject==transfer.paths.front()) {
        auto origin=transfer.photos.front();
        origin.minimum=transfer.minimum;origin.maximum=transfer.maximum;
        for(size_t i=0;i<origin.trailing.size();++i)origin.trailing[i]=transfer.photos[i+1].thumbnail;
        return origin;
    }
    Stack::Renderer::GalleryTransitionOrigin origin;
    const auto normalized=subject.lexically_normal();
    origin.subject=normalized.generic_u8string();
    std::string key=explicitKey;
    if(key.empty()) {
        // Resolve only on an actual navigation request, never per rendered tile.
        if(const auto source=std::find_if(m_RawWorkspace.sources.begin(),m_RawWorkspace.sources.end(),
            [&](const auto& item){return item.absolutePath==subject || item.absolutePath.lexically_normal()==normalized;});
            source!=m_RawWorkspace.sources.end())key=source->relativePathKey;
        else {
            const auto& projects=GetRawWorkspaceGalleryPresentation().projects;
            const auto project=std::find_if(projects.begin(),projects.end(),
                [&](const auto& item){return item.projectPath==subject;});
            if(project!=projects.end()) {
                key=project->projectCoverKey;
            }
        }
        if(key.empty() && ImGui::GetCurrentContext())key=m_RawWorkspaceGalleryLayoutAnimation.ImageAt(ImGui::GetIO().MousePos);
    }
    origin.thumbnailKey=key;
    ImRect bounds=explicitBounds;
    if(bounds.GetArea()<=0)m_RawWorkspaceGalleryLayoutAnimation.PresentedBounds(key,bounds);
    origin.minimum=bounds.Min;origin.maximum=bounds.Max;
    const auto found=m_RawWorkspaceThumbnailTextures.find(key);
    if(found==m_RawWorkspaceThumbnailTextures.end())return origin;
    const auto& cached=found->second;
    origin.sourceIdentity=cached.sourceIdentity;
    const bool hdr=cached.hdrTexture && Stack::Hdr::PreviewActiveForCurrentWindow();
    const auto texture=hdr ? cached.hdrTexture : cached.texture;
    const int width=hdr ? cached.hdrWidth : cached.width;
    const int height=hdr ? cached.hdrHeight : cached.height;
    if(!texture || !width || !height)return origin;
    auto lease=m_GalleryThumbnailLeases[texture].lock();
    if(!lease) {
        auto allocated=std::make_shared<Stack::Renderer::GalleryThumbnailLease>();
        allocated->texture=texture;allocated->width=width;allocated->height=height;
        const std::size_t base=std::size_t(width)*height*(hdr ? 8 : 4);
        allocated->bytes=base+base/3;
        lease=std::move(allocated);m_GalleryThumbnailLeases[texture]=lease;
    }
    origin.thumbnail=std::move(lease);
    return origin;
}

bool EditorModule::GalleryOpeningPreviewReady() {
    // Saving the first result can outlast its render. Reveal only the adopted
    // bracket's own preview, never an intermediate inspection or old texture.
    if (IsGalleryBracketProcessing() &&
        (!m_Bracketing->galleryResultSaves || !m_HdrAdoptedRawResult ||
         !HasCurrentRawWorkspacePresentation())) return false;
    if(IsRawWorkspaceProjectLoadBusy() || Async::IsBusy(GetProjectLoadTaskState()))return false;
    if(m_OpenEditorTabRequested && !GetNodeGraph().IsOutputConnected())
        return HasDeferredLoadedProjectFirstRenderReady();
    unsigned texture=0;
    int width=0,height=0;
    if(TryGetViewportPreviewOverview(texture,width,height))return true;
    Stack::Renderer::ViewportPreviewGeometry geometry;
    if(TryGetViewportPreviewGeometry(geometry) && geometry.resident.Partial())return false;
    return TryGetActiveRawWorkspacePresentationTexture(texture,width,height) ||
        (GetViewportOutputRenderGeneration() && GetPipeline().GetOutputTexture() &&
         (!IsBracketingToolActive() || HasCurrentRawWorkspacePresentation()));
}

bool EditorModule::GalleryLoadFailed() const {
    const bool stoppedMerge = m_Bracketing && m_Bracketing->galleryBackground &&
        !IsGalleryBracketProcessing() && (m_Bracketing->failed || !m_Bracketing->result);
    using Phase = Stack::EditorRendering::FullQualityRenderRequestState::Phase;
    const bool stoppedDenoise = m_GalleryDenoiseRendering &&
        (m_FullQualityRenderRequest.phase == Phase::Failed || m_FullQualityRenderRequest.phase == Phase::Canceled);
    return stoppedMerge || stoppedDenoise ||
        m_RenderPresentation.failed || m_GraphRenderBackendFailureReported ||
        m_Project->files->load.state==Async::TaskState::Failed ||
        m_RawWorkspaceProjectLoadTaskState==Async::TaskState::Failed ||
        m_SourceLoadTaskState==Async::TaskState::Failed ||
        m_DeferredLoadedProjectApply.failed;
}
