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
    draw->AddText({pos.x+14.f*scale,pos.y+(CaptionHeight*scale-ImGui::GetFontSize())*.5f},
                  ImGui::GetColorU32(palette.text),"Stack Burst");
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
void Details(const WindowState& state, float scale) {
    if (!ImGui::BeginPopup("Burst project details")) return;
    ImGui::TextUnformatted(state.name.c_str());
    if (!state.retryDetail.empty()) {
        ImGui::TextDisabled("Previous attempt");
        ImGui::TextWrapped("%s",state.retryDetail.c_str());
    }
    ImGui::Separator();
    if (ImGui::BeginChild("##messages",{340.f*scale,170.f*scale},ImGuiChildFlags_None,ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGuiListClipper clip;
        clip.Begin(static_cast<int>(state.rows.size()));
        while (clip.Step()) for (int i=clip.DisplayStart;i<clip.DisplayEnd;++i) {
            const auto& row=state.rows[i];
            if (row.warning) ImGui::PushStyleColor(ImGuiCol_Text,WindowStyle::WarningColor());
            ImGui::TextUnformatted(row.text.c_str());
            if (row.warning) ImGui::PopStyleColor();
        }
    }
    ImGui::EndChild();
    ImGui::EndPopup();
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

void WindowView::DrawSettings(WindowSession& session, ID3D11Device* device) {
    const auto s=ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowSizeConstraints({260.f*s,0},{360.f*s,ImGui::GetMainViewport()->WorkSize.y*.85f});
    if (!ImGui::BeginPopup("Burst merge settings")) return;
    const auto& state=session.State();
    const bool busy=IsWorking(state.phase);
    ImGui::BeginDisabled(busy);
    if (auto draft=DrawMergeOptions(state.options)) session.SetOptions(std::move(*draft));
    ImGui::EndDisabled();
    models_.DrawAlignment();
    if (session.CanStart()) DrawReview(session,device);
    ImGui::EndPopup();
}

WindowAction WindowView::DrawWorkspace(WindowSession& session,const std::string& notice, WindowRenderer& renderer) {
    auto action=WindowAction::None;
    if (page_==BurstPage::Folder) {
        editor_.Hide();
        const auto result=folder_.Draw(session,thumbnails_,models_,notice,
            editor_.Busy() || editor_.Saving() || editor_.HasPendingOpen());
        if (result==FolderAction::Browse) browser_.Open(folder_.SearchRoot());
        else if (result==FolderAction::Search) browser_.OpenSearch(folder_.SearchRoot());
        else if (result==FolderAction::ShowProject) page_=BurstPage::Project;
        else if (result==FolderAction::ExportProject) {
            editor_.RequestExport(session.State().lookManifest);
            showProjectFiles_=false;
            page_=BurstPage::Project;
        }
        if (page_!=BurstPage::Folder) folder_.Hide();
        animating_=folder_.Animating();
        return action;
    }
    const bool showingExports=page_==BurstPage::Exports;
    const auto& state=session.State();
    const auto scale=ImGui::GetStyle().FontScaleDpi;
    const auto selectedId=session.SelectedId();
    const bool empty=!showingExports && !selectedId;
    const bool savedSet=!showingExports && !state.lookManifest.empty() && !IsWorking(state.phase);
    if(!savedSet || showProjectFiles_) editor_.Hide();
    if (empty) {
        ImGui::TextUnformatted("Burst projects");
        ImGui::Spacing();
        if (ImGui::Button("Browse captures")) browser_.Open();
        ImGui::TextDisabled("Or drop RAW files or folders here.");
        if (!notice.empty()) ImGui::TextWrapped("%s",notice.c_str());
        return action;
    }

    if (showingExports) {
        ImGui::TextUnformatted("All exports");
        if (!session.AllOutputs().empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("%zu files",session.AllOutputs().size());
        }
    } else {
        ImGui::TextWrapped("%s",state.name.c_str());
        if (!state.summary.empty()) ImGui::TextDisabled("%s",state.summary.c_str());
        if (state.denoiseModelSha256.empty()) {
            if (ImGui::Button("Merge settings")) ImGui::OpenPopup("Burst merge settings");
            ImGui::SameLine();
        }
        if (ImGui::Button("Details")) ImGui::OpenPopup("Burst project details");
        if (savedSet) {
            const char* label=showProjectFiles_?"Edit look":"Project files";
            if (ImGui::GetContentRegionAvail().x>ImGui::CalcTextSize(label).x+2*ImGui::GetStyle().FramePadding.x)
                ImGui::SameLine();
            if (ImGui::Button(label)) showProjectFiles_=!showProjectFiles_;
        }
        if (state.denoiseModelSha256.empty()) DrawSettings(session,renderer.Device());
        Details(state,scale);
    }

    if (savedSet && !showProjectFiles_) {
        // A committed merge can survive a later export failure or cancellation.
        // The look workspace bypasses the gallery footer, so retain the job status here.
        if (!notice.empty()) ImGui::TextWrapped("%s",notice.c_str());
        if (!state.status.empty()) {
            const bool warning=state.phase==WindowPhase::Failed || state.phase==WindowPhase::Canceled;
            if (warning) ImGui::PushStyleColor(ImGuiCol_Text,WindowStyle::WarningColor());
            ImGui::TextWrapped("%s",state.status.c_str());
            if (warning) ImGui::PopStyleColor();
        }
        if (session.Busy())
            ImGui::TextDisabled("%zu active   %zu queued",session.ActiveCount(),session.QueuedCount());
        editor_.Draw(session,renderer);
        return action;
    }

    auto& gallery=showingExports ? exportGallery_ : galleries_[selectedId];
    const auto revision=showingExports ? session.AllOutputs().size()+1 : state.assetsRevision;
    if (gallery.revision!=revision) {
        std::vector<GalleryItem> items;
        const auto& exports=showingExports ? session.AllOutputs() : state.outputs;
        items.reserve(exports.size()+(showingExports?0:state.sources.size()));
        if (!showingExports) for (const auto& path:state.sources)
            items.push_back({path,path.filename().u8string(),false});
        gallery.dngCount=0;
        for (const auto& path:exports) {
            items.push_back({path,path.filename().u8string(),true});
            if (path.extension()==L".dng") ++gallery.dngCount;
        }
        gallery.view.SetItems(std::move(items),revision);
        gallery.revision=revision;
    }

    const bool showDenoise=!showingExports && state.denoiseModelSha256.empty() && !state.sources.empty();
    const bool wrapDenoise=showDenoise && ImGui::GetContentRegionAvail().x<ImGui::GetFontSize()*36.f;
    const float footer=(wrapDenoise?2.f:1.f)*ImGui::GetFrameHeightWithSpacing()+2*ImGui::GetTextLineHeightWithSpacing()+12*scale;
    if (ImGui::BeginChild("##gallery-area",{0,-footer},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar)) {
        if (showingExports && session.AllOutputs().empty()) ImGui::TextDisabled("Completed exports will appear here.");
        else if (const auto opened=gallery.view.Draw(thumbnails_)) {
            actionPaths_={*opened};
            action=WindowAction::RevealFile;
        }
    }
    ImGui::EndChild();
    animating_=gallery.view.Animating();
    ImGui::Separator();

    if (!notice.empty()) ImGui::TextUnformatted(notice.c_str());
    else if (!showingExports) {
        const auto& status=state.status;
        ImGui::TextUnformatted(session.Canceling()?"Canceling and cleaning up…":status.c_str());
        if (ImGui::IsItemHovered()) {
            if (state.retryDetail.empty()) ImGui::SetTooltip("%s",status.c_str());
            else ImGui::SetTooltip("%s\nPrevious attempt\n%s",status.c_str(),state.retryDetail.c_str());
        }
    }
    if (session.Busy()) {
        ImGui::TextDisabled("%zu active   %zu queued",session.ActiveCount(),session.QueuedCount());
        if (!showingExports && (state.phase==WindowPhase::Processing || state.phase==WindowPhase::Analyzing)) {
            ImGui::SameLine();
            ImGui::ProgressBar(static_cast<float>(state.fraction),{-1,ImGui::GetTextLineHeight()},"");
        }
    }
    if (showingExports) {
        if (!session.AllOutputs().empty()) {
            const bool selected=gallery.view.SelectedCount()!=0;
            const bool onlyDngs=gallery.dngCount==session.AllOutputs().size();
            if (ImGui::Button(selected ? "Open selected with…" : onlyDngs ? "Open all DNGs with…" : "Open all with…")) {
                actionPaths_=selected ? gallery.view.SelectedPaths() : session.AllOutputs();
                action=WindowAction::OpenWith;
            }
            if (gallery.dngCount && (selected || !onlyDngs)) {
                ImGui::SameLine();
                if (ImGui::Button("Open all DNGs with…")) {
                    actionPaths_.clear();
                    for (const auto& path:session.AllOutputs())
                        if (path.extension()==L".dng") actionPaths_.push_back(path);
                    action=WindowAction::OpenWith;
                }
            }
        }
    } else {
        if (IsWorking(state.phase)) {
            ImGui::BeginDisabled(session.Canceling());
            if (ImGui::Button(state.denoiseModelSha256.empty() ? "Cancel burst" : "Cancel denoise")) session.Cancel();
            ImGui::EndDisabled();
        } else if (!state.denoiseModelSha256.empty()) {
            if (ImGui::Button(state.phase==WindowPhase::Finished ? "Denoise again…" : "Retry denoise…"))
                models_.OpenRetry(state);
        } else if (session.CanStart()) {
            ImGui::BeginDisabled(state.options.formats.empty());
            WindowStyle::PushPrimaryButton();
            if (ImGui::Button(state.phase==WindowPhase::Finished ? "Merge again" : state.phase==WindowPhase::Failed ||
                    state.phase==WindowPhase::Canceled ? "Retry merge" : "Merge burst"))
                session.Start(state.options);
            ImGui::PopStyleColor(4);
            if (session.ReadyCount()>1) {
                ImGui::SameLine();
                if (ImGui::Button("Merge all ready")) session.QueueAllReady(state.options);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Use these settings for every ready burst.");
            }
            ImGui::EndDisabled();
        }
        if (!state.outputFolder.empty()) {
            ImGui::SameLine();
            if (ImGui::Button("Show output folder")) action=WindowAction::ShowOutputFolder;
        }
        if (state.phase==WindowPhase::Ready && state.outputs.empty() && gallery.view.SelectedCount()>=2
                && gallery.view.SelectedCount()<state.sources.size()) {
            ImGui::SameLine();
            ImGui::BeginDisabled(state.options.formats.empty());
            if (ImGui::Button("Merge selected captures"))
                session.MergeSelection(gallery.view.SelectedPaths(true),state.options);
            ImGui::EndDisabled();
        }
        if (showDenoise) {
            if (!wrapDenoise && (IsWorking(state.phase) || session.CanStart() || !state.outputFolder.empty())) ImGui::SameLine();
            if (ImGui::Button("Denoise photos…"))
                models_.OpenDenoise(gallery.view.SelectedCount() ? gallery.view.SelectedPaths(true) : state.sources);
        }
        models_.DrawDenoise(session);
    }
    return action;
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
        page_=BurstPage::Project;
        session.Select(std::move(paths));
    }
}

void WindowView::OpenPickedPaths(WindowSession& session,std::vector<std::filesystem::path> paths) {
    if (paths.size()>1 && std::all_of(paths.begin(),paths.end(),[](const auto& path) {
        return RawWorkspace::IsGalleryRawPath(path);
    })) {
        page_=BurstPage::Folder;
        folder_.OpenCaptures(std::move(paths));
    } else if (!paths.empty()) OpenPaths(session,std::move(paths));
}

void WindowView::ReceiveEditorWork(WindowSession& session) {
    if(editor_.Receive(session) && !(page_==BurstPage::Folder && folder_.HasFileDialog())) {
        folder_.Hide(); page_=BurstPage::Project; showProjectFiles_=false;
    }
}
WindowAction WindowView::Draw(WindowSession& session,const std::string& notice,bool maximized,WindowRenderer& renderer) {
    const auto initialPage=page_;
    models_.BeginFrame();
    if (auto file=folder_.Update()) {
        auto previous=session.SelectedId();
        session.Select({std::move(*file)});
        if (page_==BurstPage::Folder) page_=BurstPage::Project;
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
        ImGui::SetCursorPos({0,CaptionHeight*scale});
        ImGui::BeginDisabled(page_==BurstPage::Folder && folder_.HasFileDialog());
        const auto nav=rail_.Draw(session,thumbnails_,page_);
        ImGui::EndDisabled();
        if (page_==BurstPage::Folder && nav!=RailAction::None) folder_.Hide();
        if (nav==RailAction::ShowFolder) {
            page_=BurstPage::Folder;
        } else if (nav==RailAction::ShowExports) page_=BurstPage::Exports;
        else if (nav==RailAction::ShowProject) {page_=BurstPage::Project; showProjectFiles_=false;}
        else if (nav==RailAction::OpenSavedSet) editor_.PickProject();
        ImGui::SameLine(0,0);
        ImGui::PushStyleColor(ImGuiCol_ChildBg,ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
        if (ImGui::BeginChild("BurstWorkspace",{0,0},ImGuiChildFlags_AlwaysUseWindowPadding)) {
            if(!editor_.OpenError().empty()) ImGui::TextWrapped("%s",editor_.OpenError().c_str());
            const auto result=DrawWorkspace(session,notice,renderer);
            if (result!=WindowAction::None) action=result;
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
        auto selection=browser_.Draw(thumbnails_);
        if (selection.openFolder) OpenPaths(session,{std::move(*selection.openFolder)});
        else if (!selection.selectedPaths.empty()) OpenPickedPaths(session,std::move(selection.selectedPaths));
        if (page_!=BurstPage::Folder || !folder_.SettlingDrop()) mergeReview_.Draw(session,thumbnails_);
    }
    ImGui::End();
    animating_ |= initialPage!=page_;
    return action;
}
} // namespace Stack::BurstEngine
