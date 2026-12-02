#include "WindowView.h"
#include "WindowProjectRail.h"
#include "WindowOptions.h"
#include "WindowSession.h"
#include "WindowStyle.h"
#include "App/AppHeaderStyle.h"
#include "Raw/RawGalleryInputPolicy.h"
#include <imgui_internal.h>
#include <algorithm>
#include <utility>

namespace Stack::BurstEngine {
namespace {
WindowAction Caption(const ImGuiViewport* viewport, float scale, bool maximized) {
    auto action=WindowAction::None;
    auto* draw=ImGui::GetWindowDrawList();
    const auto base=ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    const auto palette=Header::ResolvePalette(base);
    const auto pos=viewport->WorkPos;
    draw->AddRectFilled(pos,{pos.x+viewport->WorkSize.x,pos.y+CaptionHeight*scale},ImGui::GetColorU32(palette.caption));
    const float buttonWidth = CaptionButtonWidth * scale;
    ImGui::SetCursorPos({viewport->WorkSize.x - 3 * buttonWidth, 0});
    const char* labels[]{"Minimize", maximized ? "Restore" : "Maximize", "Close to tray##caption"};
    constexpr WindowAction actions[]{WindowAction::Minimize, WindowAction::ToggleMaximize, WindowAction::HideToTray};
    for (int i = 0; i < 3; ++i) {
        if (i)
            ImGui::SameLine(0, 0);
        if (ImGui::InvisibleButton(labels[i], {buttonWidth, CaptionHeight * scale}, ImGuiButtonFlags_EnableNav))
            action = actions[i];
        const auto start = ImGui::GetItemRectMin();
        const auto end = ImGui::GetItemRectMax();
        auto* draw = ImGui::GetWindowDrawList();
        if (ImGui::IsItemHovered())
            draw->AddRectFilled(start, end, ImGui::GetColorU32(ImGuiCol_ButtonHovered));
        const float x = (start.x + end.x) * 0.5f;
        const float y = (start.y + end.y) * 0.5f;
        const float r = 4.5f * scale;
        const auto ink = ImGui::GetColorU32(ImGuiCol_Text);
        if (i == 0)
            draw->AddLine({x-r,y}, {x+r,y}, ink, scale);
        else if (i == 1) {
            if (maximized) {
                draw->AddLine({x-r+2*scale,y-r-2*scale}, {x+r+2*scale,y-r-2*scale}, ink, scale);
                draw->AddLine({x+r+2*scale,y-r-2*scale}, {x+r+2*scale,y+r-2*scale}, ink, scale);
            }
            draw->AddRect({x-r,y-r}, {x+r,y+r}, ink);
        } else {
            draw->AddLine({x-r,y-r}, {x+r,y+r}, ink, scale);
            draw->AddLine({x+r,y-r}, {x-r,y+r}, ink, scale);
        }
    }
    return action;
}

bool IsWorking(WindowPhase phase) {
    return phase==WindowPhase::Queued || phase==WindowPhase::Analyzing ||
           phase==WindowPhase::Processing || phase==WindowPhase::WaitingForMemory;
}
} // namespace
void WindowView::DrawReview(WindowSession& session, ID3D11Device* device) {
    const auto& state=session.State();
    if (!state.hasReview || state.reviews.empty()) {
        if (ImGui::Button("Review uncertain areas")) {
            auto options=state.options;
            options.reviewOnly=true;
            session.Start(std::move(options));
        }
        return;
    }
    review_.Draw(state.reviews.front().review,session.ReviewMarks(0),
        [&](unsigned width,unsigned height,const std::vector<unsigned char>& pixels) -> ImTextureID {
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width=width; desc.Height=height; desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
            desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.Usage=D3D11_USAGE_IMMUTABLE; desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA data{pixels.data(),width*4,0};
            Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
            if (FAILED(device->CreateTexture2D(&desc,&data,&tex))) return {};
            if (FAILED(device->CreateShaderResourceView(tex.Get(),nullptr,reviewTexture_.ReleaseAndGetAddressOf()))) return {};
            return reinterpret_cast<ImTextureID>(reviewTexture_.Get());
        });
}

WindowAction WindowView::DrawExports(WindowSession& session) {
    const auto& outputs=session.AllOutputs();
    auto& gallery=exportGallery_;
    ImGui::TextUnformatted("All exports");
    if (outputs.empty()) {ImGui::TextDisabled("Completed exports will appear here.");return WindowAction::None;}
    if (gallery.revision!=outputs.size()+1) {
        std::vector<GalleryItem> items;
        items.reserve(outputs.size());
        gallery.dngCount=0;
        for (const auto& path:outputs) {
            items.push_back({path,path.filename().u8string(),true});
            if (_wcsicmp(path.extension().c_str(),L".dng")==0) ++gallery.dngCount;
        }
        gallery.revision=outputs.size()+1;
        gallery.view.SetItems(std::move(items),gallery.revision);
    }
    auto action=WindowAction::None;
    if (ImGui::BeginChild("##export-list",{0,-ImGui::GetFrameHeightWithSpacing()},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar)) {
        if (auto opened=gallery.view.DrawOutputs(thumbnails_)) {
            actionPaths_={std::move(*opened)};
            action=WindowAction::RevealFile;
        }
    }
    ImGui::EndChild();
    animating_|=gallery.view.Animating();
    const bool selected=gallery.view.SelectedCount()!=0;
    const bool onlyDngs=gallery.dngCount==outputs.size();
    if (ImGui::Button(selected ? "Open selected with…" : onlyDngs ? "Open all DNGs with…" : "Open all with…")) {
        actionPaths_=selected ? gallery.view.SelectedPaths() : outputs;
        action=WindowAction::OpenWith;
    }
    if (gallery.dngCount && (selected || !onlyDngs)) {
        ImGui::SameLine();
        if (ImGui::Button("Open all DNGs with…")) {
            actionPaths_.clear();
            for (const auto& path:outputs)
                if (_wcsicmp(path.extension().c_str(),L".dng")==0) actionPaths_.push_back(path);
            action=WindowAction::OpenWith;
        }
    }
    return action;
}

WindowAction WindowView::DrawWorkspace(WindowSession& session,const std::string& notice,WindowRenderer& renderer) {
    if (page_==BurstPage::Folder) {
        editor_.Hide();
        const auto result=folder_.Draw(session,thumbnails_,models_,notice,
            editor_.Busy() || editor_.Saving() || editor_.HasPendingOpen(),renderer.MonitorWorkSize());
        if (result!=FolderAction::None) {
            if (result==FolderAction::ExportProject) editor_.RequestExport(session.State().lookManifest);
            page_=BurstPage::Project;
            folder_.Hide();
        } else animating_|=folder_.Animating();
        return WindowAction::None;
    }
    if (!notice.empty()) ImGui::TextWrapped("%s",notice.c_str());
    if (page_==BurstPage::Exports) { editor_.Hide();return DrawExports(session); }
    if (!session.SelectedId()) {
        if(session.OpeningSavedProject()) ImGui::TextDisabled("Opening saved project…");
        else page_=BurstPage::Folder;
        return WindowAction::None;
    }

    const auto& state=session.State();
    ImGui::TextWrapped("%s",state.name.c_str());
    if (!state.summary.empty()) ImGui::TextDisabled("%s",state.summary.c_str());
    const bool working=IsWorking(state.phase);
    ImGui::TextWrapped("%s",session.Canceling()?"Canceling and cleaning up…":state.status.c_str());
    if (!state.retryDetail.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s",state.retryDetail.c_str());
    if (session.Busy()) ImGui::TextDisabled("%zu active   %zu queued",session.ActiveCount(),session.QueuedCount());
    if (!working && !state.lookManifest.empty()) {
        if (editor_.Draw(session,renderer)) {
            projectPanelOpen_=true;editorTab_=EditorTab::Adjustments;animating_=true;
        }
        return WindowAction::None;
    }
    editor_.Hide();
    if (working) {
        if (state.phase==WindowPhase::Processing || state.phase==WindowPhase::Analyzing)
            ImGui::ProgressBar(static_cast<float>(state.fraction),{-1,ImGui::GetTextLineHeight()},"");
        ImGui::BeginDisabled(session.Canceling());
        if (ImGui::Button(state.denoiseModelSha256.empty() ? "Cancel burst" : "Cancel denoise")) session.Cancel();
        ImGui::EndDisabled();
    } else if (!state.denoiseModelSha256.empty()) {
        if (ImGui::Button(state.phase==WindowPhase::Finished ? "Denoise again…" : "Retry denoise…")) models_.OpenRetry(state);
    } else if (session.CanStart()) {
        ImGui::BeginDisabled(state.options.formats.empty());
        const bool start=ImGui::Button("Merge burst");
        bool all=false;
        if (session.ReadyCount()>1) {ImGui::SameLine();all=ImGui::Button("Merge all ready");}
        ImGui::EndDisabled();
        if (start || all) {
            if (all) session.QueueAllReady(state.options); else session.Start(state.options);
            return WindowAction::None;
        }
    }
    if (!state.outputFolder.empty() && ImGui::Button("Show output folder")) return WindowAction::ShowOutputFolder;
    if (!working && state.denoiseModelSha256.empty() && !state.sources.empty() && ImGui::Button("Denoise photos…"))
        models_.OpenDenoise(state.sources);
    if (models_.DrawDenoise(session)) return WindowAction::None;
    const auto& covers=state.outputs.empty() ? state.sources : state.outputs;
    if (!covers.empty()) {
        const auto cover=thumbnails_.Request(covers[covers.size()/2],ThumbnailTier::Tile);
        if (cover.texture && cover.width>0 && cover.height>0) {
            const auto space=ImGui::GetContentRegionAvail();
            const float fit=std::min(space.x/cover.width,space.y/cover.height);
            if (fit>0) {
                const ImVec2 size={cover.width*fit,cover.height*fit};
                const auto pos=ImGui::GetCursorScreenPos();
                ImGui::SetCursorScreenPos({pos.x+(space.x-size.x)*.5f,pos.y+(space.y-size.y)*.5f});
                ImGui::Image(cover.texture,size);
            }
        }
    }
    return WindowAction::None;
}

void WindowView::OpenPaths(WindowSession& session,std::vector<std::filesystem::path> paths)
{
    if (paths.empty()) { folder_.Restore(); return; }
    if (paths.size()==1) {
        if(_wcsicmp(paths.front().extension().c_str(),L".burstproject")==0) {
            editor_.Open(paths.front()); return;
        }
        page_=BurstPage::Folder;
        folder_.Open(std::move(paths.front()));
    } else {
        folder_.Hide();
        page_=BurstPage::Project;
        session.Select(std::move(paths));
    }
}

void WindowView::OpenDroppedPaths(WindowSession& session,std::vector<std::filesystem::path> paths) {
    if (paths.size()>1 && std::all_of(paths.begin(),paths.end(),[](const auto& path) {
        return RawWorkspace::IsGalleryRawPath(path);
    })) {
        page_=BurstPage::Folder;
        folder_.OpenContainingFolder(paths);
    } else if (!paths.empty()) OpenPaths(session,std::move(paths));
}

void WindowView::ReceiveEditorWork(WindowSession& session) {
    if(editor_.Receive(session) && !(page_==BurstPage::Folder && folder_.HasFileDialog())) {
        folder_.Hide(); page_=BurstPage::Project;
    }
}
WindowAction WindowView::Draw(WindowSession& session,const std::string& notice,bool maximized,WindowRenderer& renderer) {
    const auto initialPage=page_;
    models_.BeginFrame();
    if (auto file=folder_.Update()) {
        auto previous=session.SelectedId();
        session.Select({std::move(*file)});
        if (page_==BurstPage::Folder) {folder_.Hide();page_=BurstPage::Project;}
        else if (previous) session.SelectProject(previous);
    }
    thumbnails_.BeginFrame(renderer.Device());
    animating_=false;
    auto* viewport=ImGui::GetMainViewport();
    const auto scale=ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,0);
    const bool visible=ImGui::Begin("##stack-burst",nullptr,ImGuiWindowFlags_NoDecoration |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar(2);
    auto action=WindowAction::None;
    if (visible) {
        action=Caption(viewport,scale,maximized);
        ImGui::SetCursorPos({0,0});
        ImGui::BeginDisabled(page_==BurstPage::Folder && folder_.HasFileDialog());
        const auto nav=rail_.Draw(session,thumbnails_,page_,page_==BurstPage::Folder ? galleryPanelOpen_ : projectPanelOpen_);
        ImGui::EndDisabled();
        if (page_==BurstPage::Folder && (nav==RailAction::ShowExports || nav==RailAction::ShowProject))
            folder_.Hide();
        if (nav==RailAction::ShowFolder) {
            page_=BurstPage::Folder;
        } else if (nav==RailAction::ShowExports) page_=BurstPage::Exports;
        else if (nav==RailAction::ShowProject) {page_=BurstPage::Project;}
        else if (nav==RailAction::OpenSavedSet) editor_.PickProject();
        else if (nav==RailAction::TogglePanel) {
            auto& open=page_==BurstPage::Folder ? galleryPanelOpen_ : projectPanelOpen_;
            open=!open;
        } else if (nav==RailAction::CloseProject || nav==RailAction::ForceCloseProject) {
            closeTarget_=rail_.CloseTarget();
            forceClose_=nav==RailAction::ForceCloseProject;
        }
        HandleProjectClose(session);
        if (!session.SelectedId() && page_==BurstPage::Project && !session.OpeningSavedProject())
            page_=BurstPage::Folder;
        LayoutPanel(session,viewport,scale);
        const auto layoutPage=page_;
        const auto layoutId=session.SelectedId();
        ImGui::SetCursorPos({CaptionLeftWidth(),CaptionHeight*scale});
        ImGui::PushStyleColor(ImGuiCol_ChildBg,ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
        if (ImGui::BeginChild("BurstWorkspace",{0,0},ImGuiChildFlags_AlwaysUseWindowPadding)) {
            if(!editor_.OpenError().empty()) ImGui::TextWrapped("%s",editor_.OpenError().c_str());
            if(!session.HistoryError().empty()) ImGui::TextWrapped("%s",session.HistoryError().c_str());
            const auto result=DrawWorkspace(session,notice,renderer);
            if (result!=WindowAction::None) action=result;
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
        if (page_==layoutPage && (page_!=BurstPage::Project || layoutId==session.SelectedId()))
            DrawPanel(session,renderer.Device());
        if (page_!=BurstPage::Folder || !folder_.SettlingDrop()) mergeReview_.Draw(session,thumbnails_);
    }
    ImGui::End();
    animating_ |= initialPage!=page_;
    return action;
}
} // namespace Stack::BurstEngine
