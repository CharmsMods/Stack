#include "GalleryThrow.h"
#include "App/NavigationRail.h"
#include "App/AppHeaderStyle.h"
#include "Library/LibraryControls.h"
#include <imgui_internal.h>
#include <algorithm>
#include <cmath>

namespace Stack::Editor::RawLabInternal {
void GalleryThrow::Clear() { *this={}; }
void GalleryThrow::Start(ImVec2 pointer) {
    if(paths.empty()) return;
    active=true;
    pressed = ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left];
    previous = pointer;
    began=lastSample=ImGui::GetTime();
    lastFrame=ImGui::GetFrameCount();
}

void GalleryThrow::Finish(bool returnPhoto) {
    active = false;
    dispatching = false;
    returning = returnPhoto && photos.front().Valid();
    if (LibraryUi::ReducedMotion()) Clear();
    else fadeStarted = ImGui::GetTime();
}

PhotoDrop GalleryThrow::Draw() {
    if (!Animating()) return PhotoDrop::None;
    const int frame=ImGui::GetFrameCount();
    auto& io=ImGui::GetIO();
    if (frame > lastFrame + 1 || io.AppFocusLost || ImGui::GetTopMostPopupModal() || !ImGui::IsMousePosValid()) {
        Clear();
        return PhotoDrop::None;
    }
    if (frame == lastFrame) return PhotoDrop::None;
    lastFrame = frame;
    if (active && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ImGui::ClearDragDrop();
        ImGui::ClearActiveID();
        Finish(true);
        return PhotoDrop::None;
    }
    const double now = ImGui::GetTime();
    const bool leaving = fadeStarted >= 0.;
    const float remaining = leaving ? 1.f - float((now - fadeStarted) / .12) : 1.f;
    if (remaining <= 0.f) {
        Clear();
        return PhotoDrop::None;
    }
    const auto mouse = leaving ? previous : io.MousePos;
    const float dt=float(now-lastSample);
    if(dt>0.f) {
        const float weight=1.f-std::exp(-dt/.047f);
        const ImVec2 instant{(mouse.x-previous.x)/dt,(mouse.y-previous.y)/dt};
        velocity=dt>.15f ? ImVec2{} : ImLerp(velocity,instant,weight);
        previous=mouse;lastSample=now;
    }
    auto* viewport=ImGui::GetMainViewport();
    auto* rail=ImGui::FindWindowByName("StackNavigationRail");
    const float scale = rail && rail->WasActive ? rail->Size.x / Navigation::BarExtent :
        std::max(.75f, ImGui::GetFontSize() / 16.f);
    const float left=viewport->Pos.x,top=viewport->Pos.y;
    const float railRight=rail && rail->WasActive ? rail->Pos.x+rail->Size.x : left;
    const float hitRight = rail ? std::max(railRight, left + rail->Size.x) + 23.f * scale : left;
    const bool railVisible = rail && rail->WasActive && rail->Size.x > 2.f;
    const bool onRail=railVisible && mouse.x>=left && mouse.x<=hitRight &&
        mouse.y>=top && mouse.y<top+viewport->Size.y;
    const float flight=velocity.x<0 ? (hitRight-mouse.x)/velocity.x : -1.f;
    const float landingY=mouse.y+velocity.y*flight;
    const bool toss=railVisible && mouse.x>hitRight && pressed.x-mouse.x>26.f*scale &&
        velocity.x < -210.f*scale && -velocity.x>std::abs(velocity.y)*1.25f &&
        flight>0.f && flight<.36f && landingY>=top && landingY<top+viewport->Size.y;
    using I=LibraryUi::Icon;
    struct Target {PhotoDrop action;I icon;const char* label;};
    constexpr Target targets[]={{PhotoDrop::Group,I::Projects,"Group"},{PhotoDrop::Merge,I::Bracket,"Merge"},
        {PhotoDrop::Denoise,I::Denoise,"Denoise"},{PhotoDrop::Export,I::Export,"Export"},
        {PhotoDrop::NewFolder,I::Folder,"New folder"},{PhotoDrop::Trash,I::Trash,"Trash"}};
    const float button=std::min(66.f*scale,std::max(1.f,(viewport->Size.x-200.f*scale)/6.f));
    const float start=left+(viewport->Size.x-6*button)*.5f;
    const float bottom=top+(Header::CaptionHeight+6)*scale;
    const bool reduced=LibraryUi::ReducedMotion();
    const float appear = leaving ? remaining : reduced ? 1.f : std::clamp(float((now-began)/.10),0.f,1.f);
    auto* draw=ImGui::GetForegroundDrawList(viewport);
    PhotoDrop action=PhotoDrop::None;
    bool overRow=false;
    const float response = reduced ? 1.f : 1.f - std::exp(-std::max(dt, 0.f) / .055f);
    for(int i=0;i<6;++i) {
        const float x=start+i*button;
        const bool hot=!leaving && ImRect({x,top},{x+button,bottom}).Contains(mouse);
        overRow|=hot;
        const auto& target=targets[i];
        const bool enabled = target.action == PhotoDrop::Denoise ? cameraCapturesOnly && paths.size() == 1 :
            target.action == PhotoDrop::Merge ? cameraCapturesOnly && paths.size() > 1 :
            target.action != PhotoDrop::Group || paths.size() > 1;
        if(hot && enabled)action=target.action;
        hover[i] = ImLerp(hover[i], hot && enabled ? 1.f : 0.f, response);
        const float y = top + (5.f + 4.f * (1.f - appear) - 2.f * hover[i]) * scale;
        const auto color = ImGui::GetColorU32(ImGuiCol_Text, appear * (enabled ? .84f + .16f * hover[i] : .35f));
        const float iconSize = (16.f + 2.f * hover[i]) * scale;
        LibraryUi::DrawIcon(target.icon, {x + (button - iconSize) * .5f, y}, iconSize, color, draw);
        const float font=std::min(12.f*scale,button*.28f);
        const float w=ImGui::GetFont()->CalcTextSizeA(font,FLT_MAX,0,target.label).x;
        draw->AddText(ImGui::GetFont(),font,{x+(button-w)*.5f,y+18*scale},color,target.label);
    }
    if (leaving && !returning) return PhotoDrop::None;
    if (!leaving && cameraCapturesOnly && !overRow && (onRail || toss)) {
        action=paths.size()==1 ? PhotoDrop::Denoise : PhotoDrop::Merge;
        draw->AddRectFilled({left,top},{railRight,top+viewport->Size.y},ImGui::GetColorU32(ImGuiCol_Text,onRail?.11f:.055f));
    }
    compression = ImLerp(compression, action == PhotoDrop::None ? 0.f : 1.f, response);
    const auto& cover=photos.front().thumbnail;
    const float ar=cover && cover->height ? float(cover->width)/cover->height : 1.5f;
    const float w=std::min(98.f,72.f*ar)*scale,h=w/ar;
    minimum = {mouse.x + 9.f * scale, overRow ? bottom + 2.f * scale : mouse.y + 7.f * scale};
    if (returning) {
        const auto& origin = photos.front();
        const ImVec2 destination{(origin.minimum.x + origin.maximum.x - w) * .5f,
                                 (origin.minimum.y + origin.maximum.y - h) * .5f};
        minimum = ImLerp(destination, minimum, remaining * remaining);
    }
    maximum={minimum.x+w,minimum.y+h};
    const auto opacity = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, remaining));
    for(int i=int(std::min<size_t>(paths.size(),photos.size()));i-->0;) {
        const float shift = i * (4.f + 6.f * (1.f - appear) - 2.f * compression) * scale;
        const ImVec2 lo{minimum.x+shift,minimum.y-shift},hi{maximum.x+shift,maximum.y-shift};
        draw->AddRectFilled(lo,hi,ImGui::GetColorU32(ImGuiCol_FrameBg, remaining),3*scale);
        if(auto& tex=photos[i].thumbnail)
            draw->AddImageRounded((ImTextureID)(intptr_t)tex->texture,lo,hi,photos[i].uvMinimum,photos[i].uvMaximum,opacity,3*scale);
    }
    if (leaving) return PhotoDrop::None;
    if(paths.size()>1) {
        char count[32];ImFormatString(count,sizeof(count),"%zu",paths.size());
        const auto size=ImGui::CalcTextSize(count);
        const ImVec2 lo{maximum.x-size.x-8*scale,minimum.y};
        draw->AddRectFilled(lo,{maximum.x,lo.y+size.y+3*scale},IM_COL32(16,16,16,235),3*scale);
        draw->AddText({lo.x+4*scale,lo.y+scale},IM_COL32_WHITE,count);
    }
    if(!ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        if(!io.MouseDown[0])Clear();
        return PhotoDrop::None;
    }
    active=false;
    if(action==PhotoDrop::None) Finish(false);
    else dispatching=true;
    return action;
}
}
