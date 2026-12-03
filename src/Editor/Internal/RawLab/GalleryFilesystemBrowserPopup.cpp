#include "GalleryFilesystemBrowserState.h"
#include "Library/LibraryControls.h"

#include <imgui_internal.h>
#include <algorithm>

namespace Stack::Editor::RawLabInternal {
#ifdef STACK_BURST_PRODUCT
namespace {
// Keep layout and scroll extents at their final size. Only the submitted geometry
// moves during the short transition, including the clip rectangles of children.
void TransformPicker(ImGuiWindow* window,ImVec2 anchor,float amount) {
    const float scale=.015f+.985f*amount;
    const auto position=[&](ImVec2 p) { return ImVec2(anchor.x+(p.x-anchor.x)*scale,anchor.y+(p.y-anchor.y)*scale); };
    for(auto& v:window->DrawList->VtxBuffer) {
        v.pos=position(v.pos);
        v.col=(v.col & ~IM_COL32_A_MASK) | (ImU32((v.col>>IM_COL32_A_SHIFT)*amount)<<IM_COL32_A_SHIFT);
    }
    for(auto& cmd:window->DrawList->CmdBuffer) {
        auto& clip=cmd.ClipRect;
        const auto lo=position({clip.x,clip.y}),hi=position({clip.z,clip.w});
        clip={lo.x,lo.y,hi.x,hi.y};
    }
    for(auto* child:window->DC.ChildWindows)
        if(child->Active && !child->Hidden)TransformPicker(child,anchor,amount);
}
}
#endif
void GalleryFilesystemView::OpenView(const std::filesystem::path& current, const std::filesystem::path& indexCache, bool focusSearch) {
    // A fresh session isolates late worker results from a closed picker.
    state_->closed.store(true);
    state_->motion.Stop();state_->ReleasePreviews();
    auto index=std::move(state_->searchIndex);
    if(!index)index=std::make_shared<Search::FolderIndex>(indexCache);
    const float tileSize=state_->tileSize;
    const auto order=state_->sort;const bool descending=state_->descending,list=state_->listView;
    state_=std::make_shared<State>();state_->tileSize=tileSize;
    state_->sort=order;state_->descending=descending;state_->listView=list;
    state_->capturePicker = bool(capturePreview_);
    state_->focusSearch=focusSearch;
    state_->searchIndex=std::move(index);
    if(searchWake_)state_->searchIndex->SetWake(searchWake_);
    state_->Navigate(current);
    popupAmount_=0.f;
    popupMotion_.Reset(0.f);
    openRequested_=true;
}

void GalleryFilesystemView::SetSearchWake(std::function<void()> wake) {
    searchWake_=std::move(wake);
    const auto callback=state_->foldersOnly && !navigatorVisible_ ? std::function<void()>{} : searchWake_;
    {
        std::lock_guard lock(state_->mutex);
        state_->listingWake=callback;
    }
    if(state_->searchIndex)state_->searchIndex->SetWake(callback);
}
bool GalleryFilesystemView::NeedsFrame() const {
    const auto& s=*state_;
    if (s.foldersOnly && !navigatorVisible_) return false;
    const bool waitingForListing=s.motion.Waiting() && searchWake_ && s.foldersOnly &&
        (s.directory ? (s.directory->pending && !s.directory->loaded) : s.rootsPending);
    return openRequested_ || (navigatorVisible_ && (popupMotion_.Active() || s.closeRequested)) || (s.started && !s.closed.load() &&
        (s.ready.load() || ((!s.foldersOnly || !searchWake_) && (s.rootsPending || s.pendingListings)) ||
         s.treeAnimating || (s.motion.Active() && !waitingForListing) || s.searchScheduled || (!searchWake_ && (s.searchPending || s.searchRefreshing))));
}
const std::filesystem::path& GalleryFilesystemView::Location() const { return state_->current; }

GalleryFilesystemView::Action GalleryFilesystemView::RenderPopup(ImVec2 monitorWorkSize, ImVec2 browseAnchor) {
    constexpr auto title="##GalleryFolderPicker";
    if(openRequested_) {
        if(navigatorVisible_) navigatorPopupId_=ImGui::GetID(title);
        ImGui::OpenPopup(title);
        openRequested_=false;
    }
    Action changed;
    PumpFiles(changed);
    if(!ImGui::IsPopupOpen(title)) {
        if(state_->foldersOnly) { HideNavigator(); return changed; }
        if (!state_->closed.load()) {
            state_->closed.store(true);
            if (state_->searchIndex) state_->searchIndex->Suspend();
        }
        if (state_->motion.Active()) state_->motion.Stop();
        if (!state_->previewNodes.empty()) state_->ReleasePreviews();
        return changed;
    }
    auto* viewport=ImGui::GetMainViewport();
    // Both clients can use their actual Browse icon. Other pickers retain their existing presentation.
    const bool animateFromBrowse=state_->foldersOnly || browseAnchor.x!=0.f || browseAnchor.y!=0.f;
    const float unit=ImGui::GetFontSize()/14.f;
    ImVec2 available=viewport->WorkSize, center=viewport->GetWorkCenter();
    float share=.75f;
    if(animateFromBrowse) {
        if (monitorWorkSize.x<=0.f || monitorWorkSize.y<=0.f)
            monitorWorkSize=ImGui::GetViewportPlatformMonitor(viewport)->WorkSize;
        // Leave the host's native caption available at every size.
        const float top=std::clamp(ImGui::GetWindowPos().y-viewport->WorkPos.y,0.f,available.y);
        available.y-=top;
        center.y+=top*.5f;
        const float coverage=monitorWorkSize.x>0 && monitorWorkSize.y>0 ?
            std::min(viewport->WorkSize.x/monitorWorkSize.x,viewport->WorkSize.y/monitorWorkSize.y) : .5f;
        share=.82f+.14f*std::clamp((1.f-coverage)*2.f,0.f,1.f);
    }
    ImGui::SetNextWindowSize({available.x*share,available.y*share},ImGuiCond_Always);
    ImGui::SetNextWindowPos(center,ImGuiCond_Always,{.5f,.5f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{16*unit,16*unit});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,16*unit);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize,0);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding,0);
    if(ImGui::BeginPopupModal(title,nullptr,ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar |
            ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar)) {
        auto& s=*state_;
#ifndef STACK_BURST_PRODUCT
        const unsigned shellIndices = ImGui::GetWindowDrawList()->IdxBuffer.Size;
#endif
        if(animateFromBrowse) {
            const float target=s.closeRequested ? 0.f : 1.f;
#ifdef STACK_BURST_PRODUCT
            const float duration = s.closeRequested ? .18f : .24f;
#else
            const float duration = s.closeRequested ? .36f : .40f;
#endif
            if(popupAmount_!=target || popupMotion_.Active())
                popupMotion_.Update(popupAmount_,target,duration,
                    ImGui::GetTime(),ImGui::GetFrameCount(),LibraryUi::ReducedMotion());
        }
        const bool transitioning=animateFromBrowse && (popupAmount_<1.f || s.closeRequested);
        ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha,1.f);
        ImGui::BeginDisabled(transitioning);
        s.escapeConsumed = false;
        if(!s.foldersOnly)s.PumpPreviews();
        if (s.capturePicker) {
            const auto& tiles=s.directory && s.searchKey.empty() ? s.directory->children : s.searchResults;
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Browse captures");
            ImGui::SameLine();
            ImGui::TextDisabled("%zu selected", s.pickedIndices.size());
            ImGui::SameLine();
            ImGui::BeginDisabled(s.pickedIndices.empty());
            if (ImGui::Button("Add selection")) {
                for (auto i : s.pickedIndices) if (i<tiles.size()) changed.picked.push_back(tiles[i]->path);
                s.closeRequested = !changed.picked.empty();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            const auto index=s.pickedIndices.size()==1 ? *s.pickedIndices.begin() : tiles.size();
            const auto* hit=!s.searchKey.empty() && index<tiles.size() ? tiles[index].get() : nullptr;
            const bool imageHit=hit && hit->kind==State::Kind::Image;
            ImGui::BeginDisabled(!hit && (!s.directory || !s.directory->loaded || !s.directory->error.empty()));
            if (ImGui::Button(imageHit ? "Open containing folder" : "Open folder")) {
                changed.openFolder=hit ? (imageHit ? hit->path.parent_path() : hit->path) : s.current;
                s.closeRequested=true;
            }
            ImGui::EndDisabled();
            ImGui::Separator();
        }
        const bool focusAfterOpen=transitioning && !s.closeRequested && s.focusSearch;
        if(focusAfterOpen)s.focusSearch=false;
        const auto navigate=Render(s.current);
        if(focusAfterOpen)s.focusSearch=true;
        if (!transitioning) RenderFileDialogs();
        if(navigate && State::Key(*navigate)!=s.currentKey) {
            const bool outward=!s.current.empty() && *navigate==s.current.parent_path();
            s.returnFolder=outward?s.currentKey:std::wstring{};s.locateReturn=outward;
            if(!s.foldersOnly || s.gridBounds.GetWidth()>0) s.motion.Start(outward, outward ? ImRect{} : s.navigationTile);
            s.Navigate(*navigate);
            if(s.foldersOnly)changed.folder=navigate;
            else s.publishNavigation=true;
        } else if(s.foldersOnly && navigate && navigate->empty()) {
            changed.folder=navigate; // This PC supersedes a pending request to reveal a physical folder.
        }
        if(s.refreshRequested) {
            s.refreshRequested=false;
            if(!changed.folder && !s.current.empty())changed.folder=s.current;
        }
        // Publish only the latest requested location once its listing is usable.
        if(s.publishNavigation && s.directory && s.directory->loaded && !s.directory->pending && s.directory->error.empty()) {
            changed.folder=s.directory->path;s.publishNavigation=false;s.publishedKey=s.currentKey;
        }
        if(!FileOperationBusy() && !s.escapeConsumed && ImGui::IsKeyPressed(ImGuiKey_Escape) &&
            GImGui->OpenPopupStack.Size==GImGui->BeginPopupStack.Size) {
            ImGui::SetKeyOwner(ImGuiKey_Escape,ImGui::GetID("PickerEscape"),ImGuiInputFlags_LockUntilRelease);
            if (s.leftOrigin || s.rightDrag.Active()) s.CancelGridInput(false);
            else s.closeRequested=true;
        }
        const auto* popup=ImGui::GetCurrentWindow();
        const bool outside=!popup->Rect().Contains(ImGui::GetIO().MousePos);
        if(!FileOperationBusy() && outside && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
            GImGui->OpenPopupStack.Size==GImGui->BeginPopupStack.Size)s.closeRequested=true;
        if(s.openImage){
            if(s.capturePicker)changed.picked={*s.openImage};else changed.image=std::move(s.openImage);
            changed.folder.reset();s.closeRequested=true;
        }
        ImGui::EndDisabled();
        ImGui::PopStyleVar();
        if(transitioning) {
            if(ImGui::GetTopMostPopupModal()==ImGui::GetCurrentWindow())
                GImGui->DimBgRatio=std::min(GImGui->DimBgRatio,popupAmount_);
            if(browseAnchor.x==0.f && browseAnchor.y==0.f) browseAnchor=viewport->WorkPos;
#ifdef STACK_BURST_PRODUCT
            TransformPicker(ImGui::GetCurrentWindow(),browseAnchor,popupAmount_);
#else
            s.browseWarp.Draw(*ImGui::GetCurrentWindow(), browseAnchor, popupAmount_, shellIndices);
#endif
        }
        if(s.closeRequested && !FileOperationBusy() && (!animateFromBrowse || popupAmount_==0.f)) {
            ImGui::CloseCurrentPopup();
            if(s.foldersOnly)HideNavigator();
            else {
                s.motion.Stop();
                s.closed.store(true);
                if(s.searchIndex)s.searchIndex->Suspend();
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(5);
    return changed;
}

void GalleryFilesystemView::RenderTiles(std::optional<std::filesystem::path>& navigate) {
    auto& s=*state_;
    if(s.directory && !s.directory->error.empty()) {
        ImGui::TextWrapped("%s",s.directory->error.c_str());
        if(ImGui::Button("Retry folder") && !s.directory->pending) {
            s.Request(state_,s.directory);
            s.refreshRequested=s.foldersOnly;
        }
        return;
    }
    if(s.directory && !s.directory->loaded) {
        if (!s.motion.HideLiveGrid()) ImGui::TextDisabled("Loading folders...");
        return;
    }
    const bool searching=!s.searchKey.empty();
    if(searching && (s.searchScheduled || s.searchPending)){ImGui::TextDisabled("Searching...");return;}
    if(searching && s.searchRefreshing)ImGui::TextDisabled("Updating search index...");
    if(searching && !s.searchStatus.empty())ImGui::TextWrapped("%s",s.searchStatus.c_str());
    else if(searching && s.searchLimited)ImGui::TextDisabled("Partial results - narrow your search to see more.");
    const auto& tiles=searching?s.searchResults:s.directory?s.directory->children:s.drives;
    if(!s.directory && !s.foldersOnly) {
        s.locateReturn=false;
        const float unit=ImGui::GetFontSize()/14.f;
        for(int group=0;group<2;++group) {
            bool heading=false;
            for(const auto& node:tiles) {
                if((node->kind==State::Kind::Network)!=(group==1))continue;
                if(!heading) {ImGui::TextDisabled(group?"Network locations":"Devices and drives");ImGui::Dummy({0,10*unit});heading=true;}
                ImGui::PushID(node.get());
                const auto pos=ImGui::GetCursorScreenPos();
                const float width=ImGui::GetContentRegionAvail().x;
                if(ImGui::Selectable("##Drive",s.selection==node,ImGuiSelectableFlags_AllowDoubleClick,{width,82*unit})) {
                    s.selection=node;
                    if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)){if(node->kind==State::Kind::Image)s.openImage=node->path;else {navigate=node->path;s.navigationTile={pos,{pos.x+width,pos.y+82*unit}};}}
                }
                if(!s.motion.Active() && ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter)){if(node->kind==State::Kind::Image)s.openImage=node->path;else {navigate=node->path;s.navigationTile={pos,{pos.x+width,pos.y+82*unit}};}}
                if (!s.foldersOnly && !s.capturePicker && !s.motion.Active() && ImGui::BeginPopupContextItem("DriveOptions")) {
                    RenderFolderCommands(node->path);
                    ImGui::EndPopup();
                }
                auto* draw=ImGui::GetWindowDrawList();
                const auto ink=ImGui::GetColorU32(ImGuiCol_TextDisabled);
                if(node->kind==State::Kind::Optical) {
                    draw->AddCircle({pos.x+24*unit,pos.y+30*unit},17*unit,ink,24,2*unit);
                    draw->AddCircle({pos.x+24*unit,pos.y+30*unit},4*unit,ink,12,2*unit);
                } else {
                    draw->AddRect({pos.x+5*unit,pos.y+16*unit},{pos.x+43*unit,pos.y+45*unit},ink,4*unit,0,2*unit);
                    draw->AddLine({pos.x+7*unit,pos.y+35*unit},{pos.x+41*unit,pos.y+35*unit},ink,unit);
                    draw->AddCircleFilled({pos.x+36*unit,pos.y+40*unit},2*unit,ink);
                    if(node->systemDrive)for(int y=0;y<2;++y)for(int x=0;x<2;++x)
                        draw->AddRectFilled({pos.x+(12+8*x)*unit,pos.y+(19+7*y)*unit},{pos.x+(18+8*x)*unit,pos.y+(24+7*y)*unit},ink);
                }
                const float left=pos.x+58*unit,right=pos.x+width-14*unit;
                ImGui::RenderTextEllipsis(draw,{left,pos.y+6*unit},{right,pos.y+28*unit},right,node->label.c_str(),nullptr,nullptr);
                if(node->capacityKnown) {
                    draw->AddRectFilled({left,pos.y+34*unit},{right,pos.y+42*unit},ImGui::GetColorU32(ImGuiCol_FrameBg),3*unit);
                    const auto fill=node->usedFraction>=.9f?IM_COL32(205,73,73,255):IM_COL32(93,159,196,255);
                    draw->AddRectFilled({left,pos.y+34*unit},{left+(right-left)*node->usedFraction,pos.y+42*unit},fill,3*unit);
                }
                ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::RenderTextEllipsis(draw,{left,pos.y+50*unit},{right,pos.y+75*unit},right,node->capacityLabel.c_str(),nullptr,nullptr);
                ImGui::PopStyleColor();ImGui::PopID();
            }
        }
        if(tiles.empty())ImGui::TextDisabled(searching?"No matching drives":s.rootsPending?"Loading drives...":"No drives available");
        return;
    }
    if(tiles.empty()) {
        s.locateReturn=false;
        if (navigate)
            s.motion.Capture(s.gridBounds);
        if (s.motion.HideLiveGrid()) return;
        ImGui::TextWrapped("%s",searching?(s.searchRefreshing?"Indexing images and folders...":"No matching images or folders"):s.directory?(s.foldersOnly?"No subfolders":"No images or subfolders"):
            s.rootsPending?"Loading locations...":s.locationsError.empty()?"No locations available.":s.locationsError.c_str());
        return;
    }
    const float unit=ImGui::GetFontSize()/14.f;
    const float width=ImGui::GetContentRegionAvail().x;
    const int columns=s.listView ? 1 : std::max(1,static_cast<int>(width/(s.tileSize*unit)));
    const float tileWidth=width/columns, tileHeight=s.listView ? 34*unit : tileWidth*.78f+30*unit;
    if(s.locateReturn) {
        s.locateReturn=false;
        for(std::size_t i=0;i<tiles.size();++i)if(tiles[i]->key==s.returnFolder) {
            const float top=float(i/columns)*tileHeight;
            const float scroll=ImGui::GetScrollY(),height=s.gridBounds.GetHeight();
            if(top<scroll || top+tileHeight>scroll+height)ImGui::SetScrollY(std::max(0.f,top-height*.4f));
            break;
        }
    }
    const auto gridOrigin = ImGui::GetCursorScreenPos();
    const bool hideLiveGrid = s.motion.HideLiveGrid();
    if (hideLiveGrid) {
        ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0, 0, 0, 0));
    }
    const auto tileFor = [&](const State::Node& node, ImRect bounds) {
        auto preview=s.listView ? Thumbnail{} : capturePreview_ ? capturePreview_(node.path, node.kind!=State::Kind::Image)
            : Thumbnail{static_cast<ImTextureID>(node.texture), node.previewWidth, node.previewHeight};
        return GalleryBrowserMotion::Tile{bounds, node.label.c_str(), preview.texture,
            preview.width, preview.height, node.kind == State::Kind::Image, unit,
            node.drive ? +[](bool, ImVec2 pos,float size,ImU32 color) {
                auto* draw=ImGui::GetWindowDrawList();
                const float u=size/16.f;
                draw->AddRect({pos.x+u,pos.y+3*u},{pos.x+15*u,pos.y+13*u},color,2*u,0,1.25f*u);
                draw->AddLine({pos.x+2*u,pos.y+9*u},{pos.x+14*u,pos.y+9*u},color,u);
                draw->AddCircleFilled({pos.x+12*u,pos.y+11*u},u,color);
            } : +[](bool image, ImVec2 pos, float size, ImU32 color) {
                LibraryUi::DrawIcon(image ? LibraryUi::Icon::Gallery : LibraryUi::Icon::Folder, pos, size, color);
            }, std::move(preview.lease), s.listView};
    };
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>((tiles.size()+columns-1)/columns),tileHeight);
    while(clipper.Step())for(int row=clipper.DisplayStart;row<clipper.DisplayEnd;++row) {
        const auto start=ImGui::GetCursorScreenPos();
        for(int column=0;column<columns;++column) {
            const auto index=static_cast<std::size_t>(row)*columns+column;
            if(index>=tiles.size())break;
            const auto& node=tiles[index];
            const ImVec2 pos{start.x+column*tileWidth,start.y};
            ImGui::SetCursorScreenPos(pos);
            const ImRect tileBounds{pos,{pos.x+tileWidth-6*unit,pos.y+tileHeight-6*unit}};
            if(s.motion.Active() && s.motion.Outward() && node->key==s.returnFolder)s.motion.Anchor(tileBounds);
            if(navigate && *navigate==node->path)s.navigationTile=tileBounds;
            ImGui::PushID(node.get());
            const bool pressed = ImGui::Selectable("##Tile",s.GridSelected(index) || (!s.capturePicker && !s.selectedRange && s.selection==node),
                ImGuiSelectableFlags_AllowDoubleClick,{tileWidth-6*unit,tileHeight-6*unit});
            const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
            if (hovered) s.hit = {node, tileBounds, index};
            if(pressed && !s.movingImages && !s.rightDrag.Active() &&
                !(s.leftOrigin && ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left))) {
                if (s.capturePicker) {
                    const auto& io=ImGui::GetIO();
                    s.Pick(index, io.KeyCtrl, io.KeyShift);
                }
                s.selectedRange.reset();
                s.selection=node;
                if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)){if(node->kind==State::Kind::Image)s.openImage=node->path;else {navigate=node->path;s.navigationTile={pos,{pos.x+tileWidth-6*unit,pos.y+tileHeight-6*unit}};}}
            }
            if(!s.motion.Active() && ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter)){if(node->kind==State::Kind::Image)s.openImage=node->path;else {navigate=node->path;s.navigationTile={pos,{pos.x+tileWidth-6*unit,pos.y+tileHeight-6*unit}};}}
            const bool drop = node->kind == State::Kind::Image
                ? hovered && s.movingImages && s.draggedImages.size() == 1 && s.draggedImages.front() != node->path
                : FolderDropTarget(node->path, hovered);
            if (drop) ImGui::GetWindowDrawList()->AddRect(tileBounds.Min, tileBounds.Max,
                ImGui::GetColorU32(ImGuiCol_HeaderActive), 6*unit, 0, 2*unit);

            if (!s.listView && !s.foldersOnly && !s.capturePicker) {
                node->previewFrame=ImGui::GetFrameCount();
                s.RequestPreview(state_,node);
            }
            s.motion.DrawLiveTile(*ImGui::GetWindowDrawList(), tileFor(*node, tileBounds));
            ImGui::PopID();
        }
        ImGui::SetCursorScreenPos(start);
        ImGui::Dummy({width,tileHeight});
    }
    if (hideLiveGrid) ImGui::PopStyleColor(3);
    if (navigate && !s.motion.Active() && !LibraryUi::ReducedMotion()) {
        s.motion.Capture(s.gridBounds);
        const int rows = static_cast<int>((tiles.size() + columns - 1) / columns);
        const int first = std::max(0, static_cast<int>((s.gridBounds.Min.y - gridOrigin.y) / tileHeight));
        const int end = std::min(rows, 1 + static_cast<int>((s.gridBounds.Max.y - gridOrigin.y) / tileHeight));
        for (int row = first; row < end; ++row) {
            for (int column = 0; column < columns; ++column) {
                const auto index = static_cast<std::size_t>(row) * columns + column;
                if (index >= tiles.size()) break;
                const ImVec2 pos{gridOrigin.x + column*tileWidth, gridOrigin.y + row*tileHeight};
                s.motion.CaptureTile(tileFor(*tiles[index],
                    {pos, {pos.x + tileWidth - 6*unit, pos.y + tileHeight - 6*unit}}));
            }
        }
    }
}
}
