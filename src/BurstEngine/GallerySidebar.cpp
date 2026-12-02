#include "GallerySidebar.h"
#include "GalleryViewState.h"

namespace Stack::BurstEngine {
GalleryCommand GallerySidebar::Draw(GalleryView& gallery,GalleryView& savedView,bool& saved,const char* savedCount,ImVec4 surface) {
    using namespace Editor::RawLabInternal;
    using Action=GalleryNavigatorFooterAction;
    auto& s=*gallery.state_;
    GalleryCommand command=GalleryCommand::None;
    const auto footer=[&] {
        const auto action=panel_.RenderFooter(s.mode==GalleryMode::Grid,s.propertiesOpen,
            bool(s.catalog),"Change sort order, folder scope and thumbnail size");
        if (action==Action::Grid || action==Action::Filmstrip) {
            gallery.SetMode(action==Action::Grid ? GalleryMode::Grid : GalleryMode::Filmstrip);
            command=GalleryCommand::Layout;
        }
        if (action==Action::Properties) s.propertiesOpen=!s.propertiesOpen;
        const float unit=ImGui::GetFontSize()/14.f;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{8*unit,6*unit});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{8*unit,10*unit});
        if(action==Action::Sort) ImGui::OpenPopup("##view-options");
        if(s.catalog) {
            s.ViewOptions(unit,saved ? savedView.state_.get() : nullptr);
            if(saved && savedView.state_->thumbnailScale!=s.thumbnailScale) {
                savedView.state_->thumbnailScale=s.thumbnailScale;
                savedView.state_->gridChanged=true;
            }
        }
        if(action==Action::More) ImGui::OpenPopup("Gallery actions");
        if(ImGui::BeginPopup("Gallery actions")) {
            if(ImGui::MenuItem("Open folder…")) command=GalleryCommand::Browse;
            if(ImGui::MenuItem("Rescan",nullptr,false,bool(s.catalog))) command=GalleryCommand::Refresh;
            if(ImGui::MenuItem("Merge settings")) command=GalleryCommand::Settings;
            ImGui::Separator();
            if(ImGui::MenuItem("Find bursts automatically",nullptr,false,!saved && gallery.SelectedCount()>1))
                command=GalleryCommand::FindBursts;
            if(ImGui::MenuItem("Denoise photos…",nullptr,false,!saved && gallery.SelectedCount()>0))
                command=GalleryCommand::Denoise;
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar(2);
    };
    const std::array<const char*,3> counts{s.display->originalCount.c_str(),savedCount,s.display->bracketCount.c_str()};
    const auto result=panel_.RenderPanel(saved ? 1 : s.bracketsOnly ? 2 : 0,7,counts,surface,s.fileTypes,footer);
    if(result.browse) command=GalleryCommand::Browse;
    if(result.category>=0) saved=result.category==1;
    const bool brackets=result.category<0 ? s.bracketsOnly : result.category==2;
    if (result.fileTypes || brackets!=s.bracketsOnly) {
        s.bracketsOnly=brackets;
        if(result.fileTypes) s.fileTypes=*result.fileTypes;
        s.ResetInput();
        s.ClearSelection();
        s.hideWhileSorting=true;
        if(s.catalog) s.RequestSort();
    }
    return command;
}
}
