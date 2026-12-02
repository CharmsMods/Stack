#include "GalleryFilesystemBrowserState.h"
#include "GalleryBrowserScroll.h"
#include "Library/LibraryControls.h"
#include "App/AppHeaderStyle.h"
#include <imgui_internal.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace Stack::Editor::RawLabInternal {
namespace {
bool NavigationButton(const char* id,int direction,float unit) {
    const bool pressed=ImGui::Button(id,{28*unit,28*unit});
    const auto low=ImGui::GetItemRectMin(),high=ImGui::GetItemRectMax();
    const ImVec2 center{(low.x+high.x)*.5f,(low.y+high.y)*.5f};
    auto* draw=ImGui::GetWindowDrawList();const auto color=ImGui::GetColorU32(ImGuiCol_Text);
    if(direction==0) {
        draw->AddLine({center.x-4*unit,center.y+2*unit},{center.x,center.y-2*unit},color,1.5f*unit);
        draw->AddLine({center.x,center.y-2*unit},{center.x+4*unit,center.y+2*unit},color,1.5f*unit);
    } else {
        draw->AddLine({center.x-2*direction*unit,center.y-4*unit},{center.x+2*direction*unit,center.y},color,1.5f*unit);
        draw->AddLine({center.x+2*direction*unit,center.y},{center.x-2*direction*unit,center.y+4*unit},color,1.5f*unit);
    }
    return pressed;
}
// Semantic glyphs stay paired with text; branch tint is only a wayfinding aid.
template<class Kind>
void LocationIcon(Kind kind, bool open, ImVec2 pos, float size, ImU32 color) {
    auto* d=ImGui::GetWindowDrawList();const float u=size/16.f;
    const auto p=[&](float x,float y){return ImVec2(pos.x+x*u,pos.y+y*u);};
    if(kind==Kind::Folder) {
        LibraryUi::DrawIcon(open?LibraryUi::Icon::OpenFolder:LibraryUi::Icon::Folder,pos,size,color);return;
    }
    if(kind==Kind::Downloads) {
        d->AddLine(p(8,1),p(8,11),color,1.5f*u);
        d->AddPolyline(std::array<ImVec2,3>{p(4,7),p(8,11),p(12,7)}.data(),3,color,0,1.5f*u);
        d->AddLine(p(2,15),p(14,15),color,1.5f*u);
    } else if(kind==Kind::Optical) {
        d->AddCircle(p(8,8),6*u,color,20,1.25f*u);d->AddCircle(p(8,8),1.5f*u,color,12,1.25f*u);
    } else if(kind==Kind::Pictures) {
        d->AddRect(p(1,2),p(15,14),color,2*u,0,1.25f*u);
        d->AddCircleFilled(p(11,6),1.5f*u,color);
        d->AddPolyline(std::array<ImVec2,3>{p(2,12),p(6,7),p(11,13)}.data(),3,color,0,1.25f*u);
    } else if(kind==Kind::Desktop) {
        d->AddRect(p(1,1),p(15,11),color,u,0,1.25f*u);
        d->AddLine(p(8,11),p(8,15),color,1.25f*u);d->AddLine(p(4,15),p(12,15),color,1.25f*u);
    } else if(kind==Kind::Network) {
        d->AddRect(p(5,1),p(11,6),color,u,0,1.25f*u);
        d->AddLine(p(8,6),p(8,10),color,1.25f*u);d->AddLine(p(2,10),p(14,10),color,1.25f*u);
        for(float x:{2.f,8.f,14.f}){d->AddLine(p(x,10),p(x,13),color,u);d->AddCircleFilled(p(x,14),1.5f*u,color);}
    } else if(kind==Kind::Removable) {
        d->AddRect(p(4,4),p(12,15),color,2*u,0,1.25f*u);
        d->AddRect(p(5,0),p(11,4),color,0,0,1.25f*u);d->AddLine(p(7,1),p(7,3),color,u);
    } else {
        d->AddRect(p(1,3),p(15,13),color,2*u,0,1.25f*u);
        d->AddLine(p(2,9),p(14,9),color,u);d->AddCircleFilled(p(12,11),u,color);
    }
}
// Only rows intersecting a scroll edge receive additional ink samples. The
// blur is local to glyphs/guides, so the transparent tree never paints a band.
template<class Draw>
void DrawTreeInk(ImVec2 origin,float height,float unit,const Draw& draw) {
    const auto* w=ImGui::GetCurrentWindow();
    float distance=height;
    const float center=origin.y+height*.5f;
    const float reach=std::min(28.f*unit,w->InnerClipRect.GetHeight()*.18f);
    if(w->Scroll.y>0)distance=std::min(distance,center-w->InnerClipRect.Min.y);
    if(w->Scroll.y<w->ScrollMax.y)distance=std::min(distance,w->InnerClipRect.Max.y-center);
    if(distance>=reach || reach<=0) { draw(origin);return; }
    const float t=std::clamp((distance+height*.3f)/(reach+height*.3f),0.f,1.f);
    const float opacity=t*t*(3.f-2.f*t);
    if(opacity<=.001f)return;
    const float spread=(1.f-opacity)*2.8f*unit;
    const float alpha=ImGui::GetStyle().Alpha*opacity;
    if(spread>.35f*unit) {
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha,alpha*(1.f-opacity)*.25f);
        for(ImVec2 delta : {ImVec2{-spread,0},ImVec2{spread,0},ImVec2{0,-spread},ImVec2{0,spread}})
            draw({origin.x+delta.x,origin.y+delta.y});
        ImGui::PopStyleVar();
    }
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha,alpha*(spread>.35f*unit ? opacity : 1.f));
    draw(origin);
    ImGui::PopStyleVar();
}
ImVec4 BranchColor(unsigned index) {
    constexpr ImVec4 colors[]={{.64f,.73f,.91f,1},{.64f,.81f,.73f,1},{.84f,.73f,.57f,1},
        {.77f,.69f,.87f,1},{.58f,.79f,.84f,1},{.86f,.69f,.69f,1}};
    return colors[index%6];
}
}
GalleryFilesystemView::GalleryFilesystemView() : state_(std::make_shared<State>()) {}
GalleryFilesystemView::~GalleryFilesystemView(){state_->closed.store(true);state_->motion.Stop();if(state_->searchIndex){state_->searchIndex->SetWake({});state_->searchIndex->Suspend();}state_->ReleasePreviews();}
std::optional<std::filesystem::path> GalleryFilesystemView::Render(const std::filesystem::path& current) {
    auto& s=*state_;s.Start(state_);
    s.hit={};s.dropFolder.clear();s.treeAnimating=false;
    if(!s.motion.Active())s.navigationTile={};
    if(s.current!=current)s.Navigate(current);
    if(s.directory && !s.directory->pending && s.directory->error.empty() &&
        (!s.directory->loaded || s.directory->childSort!=s.sort || s.directory->childDescending!=s.descending))s.Request(state_,s.directory);
    std::optional<std::filesystem::path> selected;
    const float unit=ImGui::GetFontSize()/14.f;
    const bool reduced=LibraryUi::ReducedMotion();
    const bool compact=s.foldersOnly && ImGui::GetContentRegionAvail().x<650*unit;
    s.Pump(state_,(!compact || s.compactLocations) && (!s.foldersOnly || s.searchKey.empty()));
    s.PumpSearch(state_);
    // GLFW/ImGui button indices 3 and 4 are the standard mouse Back/Forward buttons.
    if(ImGui::IsWindowHovered(s.foldersOnly ? ImGuiHoveredFlags_ChildWindows : ImGuiHoveredFlags_RootAndChildWindows)) {
        if(ImGui::IsMouseClicked(3) && s.historyIndex>0) {s.requestedHistory=s.historyIndex-1;selected=s.history[*s.requestedHistory];}
        else if(ImGui::IsMouseClicked(4) && s.historyIndex+1<s.history.size()) {s.requestedHistory=s.historyIndex+1;selected=s.history[*s.requestedHistory];}
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{6*unit,6*unit});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{10*unit,8*unit});
    ImGui::BeginDisabled(s.history.empty() || s.historyIndex==0);
    if(NavigationButton("##Back",-1,unit)){s.requestedHistory=s.historyIndex-1;selected=s.history[*s.requestedHistory];}
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(s.history.empty() || s.historyIndex+1>=s.history.size());
    if(NavigationButton("##Forward",1,unit)){s.requestedHistory=s.historyIndex+1;selected=s.history[*s.requestedHistory];}
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(current.empty());
    if(NavigationButton("##Up",0,unit))selected=current==current.root_path()?std::filesystem::path{}:current.parent_path();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if(ImGui::Button("##FolderTools",{28*unit,28*unit}))ImGui::OpenPopup("FolderTools");
    const auto toolsMin=ImGui::GetItemRectMin();
    LibraryUi::DrawIcon(LibraryUi::Icon::MoreHorizontal,{toolsMin.x+6*unit,toolsMin.y+6*unit},16*unit,ImGui::GetColorU32(ImGuiCol_Text));
    if(ImGui::BeginPopup("FolderTools")) {
        if (ImGui::BeginMenu("Sort",s.searchKey.empty() && s.directory)) {
            const auto apply=[&](State::Sort order,bool descending) {
                if(compact)s.ShowCompactLocations(false);
                if(order==s.sort && descending==s.descending)return;
                s.motion.Stop();
                s.ApplyOrder(order,descending);
                s.Request(state_,s.directory);
            };
            const auto choice=[&](const char* label,State::Sort order) {
                if(ImGui::MenuItem(label,nullptr,s.sort==order))apply(order,order!=State::Sort::Name);
            };
            choice("Name",State::Sort::Name);
            choice("Date created",State::Sort::Created);
            choice("Date modified",State::Sort::Modified);
            ImGui::Separator();
            if(ImGui::MenuItem("Ascending",nullptr,!s.descending))apply(s.sort,false);
            if(ImGui::MenuItem("Descending",nullptr,s.descending))apply(s.sort,true);
            ImGui::EndMenu();
        }
        if(ImGui::BeginMenu("View",!s.foldersOnly || s.searchKey.empty())) {
            const auto view=[&](const char* name,bool list) {
                if(ImGui::MenuItem(name,nullptr,s.listView==list)) {
                    if(compact)s.ShowCompactLocations(false);
                    if(s.listView==list)return;
                    s.motion.Stop();s.listView=list;s.resetGridScroll=true;
                    if(s.directory)s.directory->gridScroll=0;
                }
            };
            view("List",true);
            view("Grid",false);
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (!s.foldersOnly && !s.capturePicker) { RenderFileHistory(); ImGui::Separator(); }
        if(ImGui::MenuItem("Show current folder",nullptr,false,!current.empty())) {
            if(compact)s.ShowCompactLocations(true);
            s.filter[0]=0;s.FilterChanged();s.revealRequested=true;s.scrollToCurrent=true;
        }
        if(ImGui::MenuItem("Collapse branches"))s.Collapse();
        if(ImGui::MenuItem("Filter loaded folders",nullptr,&s.showFilter)) {
            if(compact && s.showFilter)s.ShowCompactLocations(true);
            if(!s.showFilter){s.filter[0]=0;s.FilterChanged();}
        }
        ImGui::Separator();
        ImGui::MenuItem("Branch colors",nullptr,&s.colors);
        if(ImGui::MenuItem("Refresh current folder",nullptr,false,s.directory && !s.directory->pending)) {
            s.Request(state_,s.directory);if(s.searchIndex)s.searchIndex->Refresh();
            s.refreshRequested=s.foldersOnly;
        }
        if(ImGui::MenuItem("Refresh locations",nullptr,false,!s.rootsPending)){s.started=false;s.Start(state_);}
        ImGui::EndPopup();
    }
    auto searchField=[&](float width) {
        ImGui::SetNextItemWidth(width);
        if(s.focusSearch || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_F)) {
            ImGui::SetKeyboardFocusHere();
            s.focusSearch=false;
        }
        const char* hint=current.empty() ? "Search drives" : s.foldersOnly ? "Search folders" : "Search images and folders";
        if(ImGui::InputTextWithHint("##SearchFolders",hint,s.search,sizeof(s.search)))s.SearchChanged();

    };
    ImGui::SameLine();
    if(compact)searchField(-1);
    const float searchWidth=std::clamp(ImGui::GetContentRegionAvail().x*.28f,130*unit,250*unit);
    const float addressWidth=compact ? std::max(1.f,ImGui::GetContentRegionAvail().x-68*unit) :
        std::max(1.f,ImGui::GetContentRegionAvail().x-74*unit-searchWidth);
    ImGui::SetNextItemWidth(addressWidth);
    const bool submittedPath=ImGui::InputTextWithHint("##FolderPath","This PC",s.address,sizeof(s.address),ImGuiInputTextFlags_EnterReturnsTrue);
    if(submittedPath) {
        try {
            const auto path=std::filesystem::u8path(s.address);
            if(path.is_absolute())selected=path.lexically_normal();
            else s.addressError="Enter an absolute folder path.";
        } catch(const std::exception&) {s.addressError="This folder path is invalid.";}
    }
    if(ImGui::IsItemEdited() && !submittedPath)s.addressError.clear();
    ImGui::SameLine();
    if(ImGui::Button("##Ancestors",{28*unit,ImGui::GetFrameHeight()}))ImGui::OpenPopup("Ancestors");
    const auto low=ImGui::GetItemRectMin();
    LibraryUi::DrawIcon(LibraryUi::Icon::ChevronDown,{low.x+8*unit,low.y+(ImGui::GetFrameHeight()-12*unit)*.5f},12*unit,ImGui::GetColorU32(ImGuiCol_Text));
    const float ancestryWidth=std::min(420*unit,ImGui::GetWindowViewport()->WorkSize.x-32*unit);
    ImGui::SetNextWindowSizeConstraints({std::max(1.f,ancestryWidth),0},{std::max(1.f,ancestryWidth),ImGui::GetWindowViewport()->WorkSize.y*.7f});
    if(ImGui::BeginPopup("Ancestors")) {
        if(s.foldersOnly) {
            if(ImGui::MenuItem("This PC",nullptr,current.empty()))selected=std::filesystem::path{};
            for(const auto& shortcut:s.shortcuts)
                if(ImGui::MenuItem(shortcut->label.c_str(),nullptr,s.currentKey==shortcut->key))selected=shortcut->path;
            if(!s.ancestors.empty())ImGui::Separator();
        } else if(s.ancestors.empty())ImGui::TextDisabled("Open a folder to see its location");
        for(std::size_t index=0;index<s.ancestors.size();++index) {
            ImGui::PushID(static_cast<int>(index));
            const auto pos=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x;
            if(ImGui::Selectable("##Location",index+1==s.ancestors.size(),0,{width,28*unit}))selected=s.ancestors[index];
            const float inset=std::min(static_cast<float>(index)*10*unit,50*unit);
            LibraryUi::DrawIcon(LibraryUi::Icon::Folder,{pos.x+6*unit+inset,pos.y+6*unit},14*unit,ImGui::GetColorU32(ImGuiCol_TextDisabled));
            ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(),{pos.x+28*unit+inset,pos.y+6*unit},
                {pos.x+width-6*unit,pos.y+28*unit},pos.x+width-6*unit,s.ancestorLabels[index].c_str(),nullptr,nullptr);
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    if(!compact) {
        ImGui::SameLine();
        searchField(searchWidth);
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(FileOperationBusy());
    if(ImGui::Button("##CloseBrowser",{28*unit,28*unit}))s.closeRequested=true;
    ImGui::EndDisabled();
    const auto closeMin=ImGui::GetItemRectMin();
    auto* closeDraw=ImGui::GetWindowDrawList();
    const auto closeColor=ImGui::GetColorU32(ImGuiCol_Text);
    closeDraw->AddLine({closeMin.x+9*unit,closeMin.y+9*unit},{closeMin.x+19*unit,closeMin.y+19*unit},closeColor,1.5f*unit);
    closeDraw->AddLine({closeMin.x+19*unit,closeMin.y+9*unit},{closeMin.x+9*unit,closeMin.y+19*unit},closeColor,1.5f*unit);
    if(!s.addressError.empty())ImGui::TextWrapped("%s",s.addressError.c_str());
    if(s.showFilter && (!compact || s.compactLocations)) {
        ImGui::SetNextItemWidth(-1);
        if(ImGui::InputTextWithHint("##FilterFolders","Filter loaded folders",s.filter,sizeof(s.filter)))s.FilterChanged();
    }
    if(compact && s.compactLocations && s.directory && !s.directory->error.empty()) {
        ImGui::TextWrapped("%s",s.directory->error.c_str());
        if(ImGui::SmallButton("Retry listing")) {RefreshLocation();s.refreshRequested=true;}
    }
    if(s.foldersOnly && !s.searchKey.empty()) {
        if (s.motion.Active())s.motion.Stop();
        s.gridBounds={};
        if(auto match=RenderFolderMatches())selected=std::move(match);
        ImGui::PopStyleVar(2);
        return selected;
    }
    if(compact) {
        if(ImGui::RadioButton("Folder contents",!s.compactLocations))s.ShowCompactLocations(false);
        ImGui::SameLine();
        if(ImGui::RadioButton("Locations",s.compactLocations))s.ShowCompactLocations(true);
    }
    RenderFileStatus();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{0,0});
    const float rowHeight=32*unit;
    const float bodyHeight=std::max(1.f,ImGui::GetContentRegionAvail().y);
    if(compact && (s.compactOpacity<1.f || s.compactTransition.Active())) {
        s.compactTransition.Update(s.compactOpacity,1.f,.14f,ImGui::GetTime(),ImGui::GetFrameCount(),reduced);
        s.treeAnimating|=s.compactTransition.Active();
    }
    if(compact)ImGui::PushStyleVar(ImGuiStyleVar_Alpha,ImGui::GetStyle().Alpha*s.compactOpacity);
    if(!compact || s.compactLocations) {
        RenderLocationTree(compact,bodyHeight,unit,reduced,selected);
        if(compact) {
            s.gridBounds={};
            if(selected)s.ShowCompactLocations(false);
            ImGui::PopStyleVar(4);
            return selected;
        }
        ImGui::SameLine(0,10*unit);
    }
    if (selected) { s.motion.Stop(); s.navigationTile = {}; }
    if (FileOperationBusy()) selected.reset();
    if(s.resetGridScroll){s.gridScroll.active=false;ImGui::SetNextWindowScroll({0,s.directory?s.directory->gridScroll:0});s.resetGridScroll=false;}
    else PrepareBrowserScroll(s.gridScroll,reduced);
    if(ImGui::BeginChild("FolderTiles",{0,bodyHeight},false,ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        BrowserWheel(s.gridScroll,rowHeight,reduced);
        s.treeAnimating|=s.gridScroll.active;
        if(ImGui::IsWindowHovered() && ImGui::GetIO().KeyCtrl) {
            ImGui::SetKeyOwner(ImGuiKey_MouseWheelY,ImGui::GetCurrentWindow()->ID);
            const float wheel=ImGui::GetIO().MouseWheel;
            if(wheel!=0){s.motion.Stop();s.tileSize=std::clamp(s.tileSize*std::pow(1.12f,wheel),96.f,360.f); }
        }
        s.gridBounds=ImGui::GetCurrentWindow()->InnerClipRect;
        s.motion.Begin(s.gridBounds,!s.locateReturn && ((!s.directory && !s.rootsPending) || (s.directory && s.directory->loaded)),LibraryUi::ReducedMotion());
        if(s.directory && !s.directory->error.empty())s.motion.Stop();
        auto* gridDraw = ImGui::GetWindowDrawList();
        s.motion.DrawUnder(*gridDraw);
        ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha,1.f);
        ImGui::BeginDisabled(s.motion.Active() || FileOperationBusy());
        RenderTiles(selected);
        ImGui::EndDisabled();
        if (!s.foldersOnly) {
            if (!s.motion.Active() && !selected) FinishGridInput();
            else s.CancelGridInput(false);
        }
        ImGui::PopStyleVar();
        s.motion.DrawOver(*gridDraw);
        if(s.directory)s.directory->gridScroll=ImGui::GetScrollY();
        if(!s.motion.Active())RenderGalleryBrowserScroll(unit);
    }
    ImGui::EndChild();ImGui::PopStyleVar(compact?4:3);
    if(s.motion.Active())selected.reset();
    if(selected && s.requestedHistory && *selected!=s.history[*s.requestedHistory])s.requestedHistory.reset();
    return selected;
}
void GalleryFilesystemView::RenderLocationTree(bool compact,float bodyHeight,float unit,bool reduced,
    std::optional<std::filesystem::path>& selected) {
    auto& s=*state_;
    const float rowHeight=32*unit;
    const float treeWidth=compact ? 0.f : std::min(260*unit,ImGui::GetContentRegionAvail().x*.30f);
    if(ImGui::BeginChild("BrowserLocations",{treeWidth,bodyHeight},false,ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        // In compact windows the location menu still contains all shortcuts.
        if(!compact || bodyHeight>=9*rowHeight) {
        for(const auto& shortcut:s.shortcuts) {
            ImGui::PushID(shortcut.get());const auto pos=ImGui::GetCursorScreenPos();
            if(ImGui::Selectable("##Shortcut",s.currentKey==shortcut->key,0,{0,rowHeight}))selected=shortcut->path;
            if (FolderDropTarget(shortcut->path, ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)))
                ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetColorU32(ImGuiCol_HeaderActive));
            if (!s.foldersOnly && !s.capturePicker && !s.rightDrag.Active() && ImGui::BeginPopupContextItem("ShortcutOptions")) {
                RenderFolderCommands(shortcut->path);
                ImGui::EndPopup();
            }
            LocationIcon(shortcut->kind,false,{pos.x+8*unit,pos.y+8*unit},16*unit,ImGui::GetColorU32(ImGuiCol_TextDisabled));
            ImGui::GetWindowDrawList()->AddText({pos.x+34*unit,pos.y+8*unit},ImGui::GetColorU32(ImGuiCol_Text),shortcut->label.c_str());
            ImGui::PopID();
        }
        ImGui::Dummy({0,12*unit});
        const auto pcPos=ImGui::GetCursorScreenPos();
        if(ImGui::Selectable("##ThisPC",s.current.empty(),0,{0,rowHeight}))selected=std::filesystem::path{};
        LocationIcon(State::Kind::Desktop,false,{pcPos.x+8*unit,pcPos.y+8*unit},16*unit,ImGui::GetColorU32(ImGuiCol_TextDisabled));
        ImGui::GetWindowDrawList()->AddText({pcPos.x+34*unit,pcPos.y+8*unit},ImGui::GetColorU32(ImGuiCol_Text),"This PC");
        }
        if(s.restoreRow) {
            if(!s.treeScroll.active || s.revealRow) {
                const float target=*s.restoreRow*rowHeight;
                if(std::abs(target-s.treeScroll.value)>1.f) {
                    s.treeScroll.target=target;s.treeScroll.active=true;
                }
            }
            s.restoreRow.reset();
        }
        PrepareBrowserScroll(s.treeScroll,reduced);
    if(ImGui::BeginChild("ComputerFolders",{0,0},false,ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        if(!s.treeScroll.active)s.treeScroll.value=ImGui::GetScrollY();
        BrowserWheel(s.treeScroll,rowHeight,reduced);
        s.treeAnimating|=s.treeScroll.active;
        s.visibleFirst=static_cast<int>(std::max(0.f,ImGui::GetScrollY()/rowHeight));
        s.visibleLast=static_cast<int>((ImGui::GetScrollY()+ImGui::GetWindowHeight())/rowHeight);
        const auto anchorIndex=static_cast<std::size_t>(s.visibleFirst);
        if(anchorIndex<s.rows.size()) {
            s.scrollAnchor=s.rows[anchorIndex].node;s.anchorMessage=s.rows[anchorIndex].message;
            s.anchorOffset=ImGui::GetScrollY()/rowHeight-static_cast<float>(anchorIndex);
        }
        ImGuiListClipper clipper;clipper.Begin(static_cast<int>(s.rows.size()),rowHeight);
        while(clipper.Step())for(int i=clipper.DisplayStart;i<clipper.DisplayEnd;++i) {
            auto& row=s.rows[i];auto& node=*row.node;
            ImGui::PushID(&node);
            const auto origin=ImGui::GetCursorScreenPos();
            const float width=ImGui::GetContentRegionAvail().x;
            const float indent=std::min(row.depth*16*unit,std::max(0.f,width-130*unit));
            if(row.message) {
                const char* text=node.pending?"Loading folders...":node.error.empty()?"No subfolders":"Folder unavailable";
                ImGui::Dummy({width,rowHeight});
                DrawTreeInk(origin,rowHeight,unit,[&](ImVec2 at) {
                    ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(),{at.x+indent+8*unit,at.y+8*unit},
                        {at.x+width-6*unit,at.y+rowHeight},at.x+width-6*unit,text,nullptr,nullptr);
                    ImGui::PopStyleColor();
                });
                if(!s.rightDrag.Active() && ImGui::BeginPopupContextItem("Retry")) {
                    if(ImGui::MenuItem("Retry listing"))s.Request(state_,row.node);
                    ImGui::EndPopup();
                }
                ImGui::PopID();continue;
            }
            const bool active=s.currentKey==node.key;
            const bool expandable=!node.loaded || node.folderChildren!=0 || !node.error.empty();
            ImGui::PushStyleColor(ImGuiCol_Header,ImVec4(0,0,0,0));
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered,ImVec4(0,0,0,0));
            ImGui::PushStyleColor(ImGuiCol_HeaderActive,ImVec4(0,0,0,0));
            if(ImGui::Selectable("##Folder",active,ImGuiSelectableFlags_None,{width,rowHeight})) {
                const float mouse=ImGui::GetIO().MousePos.x-origin.x;
                if(expandable && s.filterKey.empty() && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && mouse>=indent && mouse<indent+22*unit) {
                    node.expanded=!node.expanded;s.dirty=true;s.revealRequested=false;s.scrollToCurrent=false;
                    if(node.expanded&&!node.loaded)s.Request(state_,row.node);
                } else selected=node.path;
            }
            ImGui::PopStyleColor(3);
            const bool hovered=ImGui::IsItemHovered();
            const bool focused=ImGui::IsItemFocused();
            if (FolderDropTarget(node.path, ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)))
                ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetColorU32(ImGuiCol_HeaderActive));
            if(focused && s.filterKey.empty()) {
                if(expandable && ImGui::IsKeyPressed(ImGuiKey_RightArrow)) {node.expanded=true;s.dirty=true;if(!node.loaded)s.Request(state_,row.node);}
                if(ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) {node.expanded=false;s.dirty=true;s.revealRequested=false;s.scrollToCurrent=false;}
            }
            if(!s.foldersOnly && !s.capturePicker && !s.rightDrag.Active() && ImGui::BeginPopupContextItem("FolderOptions")) {
                if(ImGui::MenuItem("Open folder"))selected=node.path;
                if(ImGui::MenuItem("Refresh folders",nullptr,false,!node.pending))s.Request(state_,row.node);
                ImGui::Separator();
                RenderFolderCommands(node.path);
                ImGui::EndPopup();
            }
            auto* draw=ImGui::GetWindowDrawList();
            const bool expanded=node.expanded || !s.filterKey.empty();
            const float target=expanded?1.f:0.f,hoverTarget=hovered?1.f:0.f;
            const float emphasis=active?1.f:0.f;
            if(node.motion || node.reveal!=target || node.hover!=hoverTarget || node.emphasis!=emphasis) {
                if(!node.motion)node.motion=std::make_unique<State::Node::InkMotion>();
                auto& m=*node.motion;
                const auto now=ImGui::GetTime();
                const auto frame=ImGui::GetFrameCount();
                m.disclosure.Update(node.reveal,target,.14f,now,frame,reduced);
                m.hover.Update(node.hover,hoverTarget,.12f,now,frame,reduced);
                m.emphasis.Update(node.emphasis,emphasis,.16f,now,frame,reduced);
                if(m.disclosure.Active() || m.hover.Active() || m.emphasis.Active())s.treeAnimating=true;
                else node.motion.reset();
            }
            const auto textColor=ImGui::GetStyleColorVec4(ImGuiCol_Text);
            ImVec4 backing=textColor;backing.w*=std::max(.12f*node.emphasis,.055f*node.hover);
            if(backing.w>0)draw->AddRectFilled({origin.x+1*unit,origin.y+1*unit},{origin.x+width-1*unit,origin.y+rowHeight-1*unit},ImGui::GetColorU32(backing),4*unit);
            const auto tint=s.colors?Header::Blend(textColor,BranchColor(node.branch),.5f):ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
            DrawTreeInk(origin,rowHeight,unit,[&](ImVec2 at) {
                if(node.emphasis>0)draw->AddRectFilled({at.x,at.y+9*unit},{at.x+2*unit,at.y+23*unit},ImGui::GetColorU32(ImGuiCol_Text,node.emphasis),unit);
                if(row.depth>0) {
                    ImVec4 guide=tint;guide.w*=.22f;
                    draw->AddLine({at.x+indent-7*unit,at.y},{at.x+indent-7*unit,at.y+rowHeight},ImGui::GetColorU32(guide),unit);
                }
                const ImVec2 arrow{at.x+indent+6*unit,at.y+12*unit};
                if(expandable)draw->AddTriangleFilled({arrow.x,arrow.y+2*node.reveal*unit},
                    {arrow.x+8*node.reveal*unit,arrow.y+(8-6*node.reveal)*unit},
                    {arrow.x+(5-node.reveal)*unit,arrow.y+(4+3*node.reveal)*unit},ImGui::GetColorU32(ImGuiCol_TextDisabled));
                LocationIcon(node.kind,expanded,{at.x+indent+24*unit,at.y+8*unit},16*unit,ImGui::GetColorU32(tint));
                const float textLeft=at.x+indent+48*unit;
                ImGui::RenderTextEllipsis(draw,{textLeft,at.y+(rowHeight-ImGui::GetFontSize())*.5f},
                    {at.x+width-6*unit,at.y+rowHeight},at.x+width-6*unit,node.label.c_str(),nullptr,nullptr);
            });
            ImGui::PopID();
        }
        RenderGalleryBrowserScroll(unit);
        if(s.rows.empty())ImGui::TextWrapped("%s",!s.filterKey.empty()?"No matching loaded folders.":s.locationsError.empty()?"Loading locations...":s.locationsError.c_str());
    }
    ImGui::EndChild();
    }
    ImGui::EndChild();
}
}
