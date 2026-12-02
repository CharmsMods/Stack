#include "LookEditor.h"
#include <algorithm>
#include <cmath>

namespace Stack::BurstEngine {
namespace {
// Give the occupied range most of the graph. The small end sections remain
// available for an unusually dark recess or a specular light outside it.
struct ToneAxis {
    float low,high;
    float Left() const {return low>0.f?.08f:0.f;}
    float Right() const {return high<1.f?.92f:1.f;}
    float Position(float sceneX) const {
        if(sceneX<low)return Left()*sceneX/low;
        if(sceneX>high)return Right()+(1-Right())*(sceneX-high)/(1-high);
        return Left()+(Right()-Left())*(sceneX-low)/(high-low);
    }
    float Scene(float x) const {
        if(x<Left())return low*x/Left();
        if(x>Right())return high+(1-high)*(x-Right())/(1-Right());
        return low+(high-low)*(x-Left())/(Right()-Left());
    }
};
float SceneEv(float x) {return LookMinEv+x*(LookMaxEv-LookMinEv);}
float LiftEv(float y) {return (2*y-1)*ToneIntentStops;}
}
LookCurve& LookEditor::Curve() {
    if(curve_==EditorCurve::Tone)return Settings().toneIntent;
    if(curve_==EditorCurve::HighlightColor)return Settings().colorCurve;
    return target_==LookTarget::Sdr?Settings().sdrCurve:Settings().hdrCurve;
}
bool LookEditor::SelectTone(float sceneX) {
    auto& points=Settings().toneIntent;
    const auto old=points.size();
    if(points.empty())points=frame_->neutralToneAnchors;
    point_=static_cast<int>(InsertLookPoint(points,sceneX));
    return old!=points.size();
}
CurveChange LookEditor::DrawGraph(const std::optional<LookPoint>& hovered) {
    int mode=static_cast<int>(curve_);
    ImGui::SetNextItemWidth(-1);
    const char* modes=Settings().kind==LookKind::Natural
        ?"Tone adjustments\0Output finishing curve\0Highlight color\0"
        :"Tone adjustments\0Output finishing curve\0";
    if(ImGui::Combo("##curve-view",&mode,modes)) {curve_=static_cast<EditorCurve>(mode);point_=-1;}
    const bool tone=curve_==EditorCurve::Tone;
    const bool color=curve_==EditorCurve::HighlightColor;
    if(tone && !frame_) {ImGui::TextDisabled("Loading recovered tones…");return CurveChange::None;}
    const ToneAxis axis=tone?ToneAxis{frame_->neutralToneAnchors.front().x,frame_->neutralToneAnchors.back().x}:ToneAxis{0,1};
    const float scale=ImGui::GetStyle().FontScaleDpi;
    const float width=std::max(32.f,ImGui::GetContentRegionAvail().x);
    const ImVec2 size{width,std::clamp(width*.58f,110.f*scale,205.f*scale)};
    const auto start=ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##curve-canvas",size,ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_EnableNav);
    const bool inside=ImGui::IsItemHovered();
    const bool focused=ImGui::IsItemFocused();
    auto* draw=ImGui::GetWindowDrawList();
    draw->AddRectFilled(start,{start.x+size.x,start.y+size.y},ImGui::GetColorU32(ImGuiCol_FrameBg),4*scale);
    const float pad=9*scale;
    const float labelWidth=tone?ImGui::CalcTextSize("+3").x+6*scale:0.f;
    const ImVec2 corner{start.x+pad+labelWidth,start.y+pad};
    const ImVec2 extent{std::max(1.f,size.x-2*pad-labelWidth),std::max(1.f,size.y-2*pad)};
    const auto screen=[&](float graphX,float y){return ImVec2{corner.x+graphX*extent.x,corner.y+(1-y)*extent.y};};
    auto& points=Curve();
    const auto visiblePoints=[&]() -> const LookCurve& {return tone && points.empty()?frame_->neutralToneAnchors:points;};
    const auto requested=[&](float x){return tone?.5f+EvaluateToneIntent(points,x)/(2*ToneIntentStops):EvaluateLookCurve(points,x);};
    const auto grid=ImGui::GetColorU32(ImGuiCol_Border,.6f),muted=ImGui::GetColorU32(ImGuiCol_TextDisabled);
    for(int i=0;i<=4;++i) {
        const float t=i*.25f;
        draw->AddLine(screen(t,0),screen(t,1),grid);
        draw->AddLine(screen(0,t),screen(1,t),tone && i==2?muted:grid);
    }
    if(tone) {
        const char* labels[]={"−3","0","+3"};
        for(int i=0;i<3;++i)draw->AddText({start.x+4*scale,screen(0,i*.5f).y-ImGui::GetTextLineHeight()*.5f},muted,labels[i]);
    }
    const auto mouse=ImGui::GetIO().MousePos;
    const float mouseX=(mouse.x-corner.x)/extent.x,mouseY=1-(mouse.y-corner.y)/extent.y;
    const float x=axis.Scene(std::clamp(mouseX,0.f,1.f));
    CurveChange change=CurveChange::None;
    if(inside && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        int nearest=-1;float distance=100*scale*scale;
        const auto& shown=visiblePoints();
        for(size_t i=0;i<shown.size();++i) {
            const auto p=screen(axis.Position(shown[i].x),shown[i].y);
            const auto d=(mouse.x-p.x)*(mouse.x-p.x)+(mouse.y-p.y)*(mouse.y-p.y);
            if(d<distance){distance=d;nearest=static_cast<int>(i);}
        }
        point_=nearest;
        if(nearest<0 && (!color || points.empty() || (x>points.front().x && x<points.back().x))) {
            if(tone) {if(SelectTone(x))change=CurveChange::Anchors;}
            else {
                const auto old=points.size();
                point_=static_cast<int>(InsertLookPoint(points,x));
                if(points.size()!=old)change=CurveChange::Anchors;
            }
        }
        if(point_>=0) {
            const auto& p=visiblePoints()[point_];
            curveGrabOffset_={axis.Position(p.x)-mouseX,p.y-mouseY};
        }
    }
    const bool valid=point_>=0 && point_<static_cast<int>(visiblePoints().size());
    const bool first=point_==0,last=valid && point_+1==int(visiblePoints().size());
    if(valid) {
        const auto p=visiblePoints()[point_];
        const bool fixedX=!tone && !color && (first||last);
        const auto move=[&](float graphX,float height) {
            if(tone) {
                if(points.empty())points=frame_->neutralToneAnchors;
                const float here=axis.Position(p.x),spacing=5*scale/extent.x;
                const float lo=first?0.f:std::min(here,axis.Position(points[point_-1].x)+spacing);
                const float hi=last?1.f:std::max(here,axis.Position(points[point_+1].x)-spacing);
                graphX=std::clamp(graphX,lo,hi);
            }
            const float nextX=fixedX?p.x:axis.Scene(std::clamp(graphX,0.f,1.f));
            const float nextY=color&&first?1.f:std::clamp(height,0.f,1.f);
            if(nextX==p.x && nextY==p.y)return;
            if(tone)MoveToneIntentPoint(points,point_,nextX,nextY);
            else MoveLookPoint(points,point_,nextX,nextY);
            change=CurveChange::Shape;
        };
        if(ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left) &&
           (ImGui::GetIO().MouseDelta.x || ImGui::GetIO().MouseDelta.y))
            move(mouseX+curveGrabOffset_.x,mouseY+curveGrabOffset_.y);
        if(focused && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const float step=ImGui::GetIO().KeyShift?.02f:.002f;
            const int dx=int(ImGui::IsKeyPressed(ImGuiKey_RightArrow))-int(ImGui::IsKeyPressed(ImGuiKey_LeftArrow));
            const int dy=int(ImGui::IsKeyPressed(ImGuiKey_UpArrow))-int(ImGui::IsKeyPressed(ImGuiKey_DownArrow));
            if(dx||dy)move(axis.Position(p.x)+dx*step,p.y+dy*step);
        }
    }
    const bool removable=valid && !points.empty() && (tone || (!first && !last));
    if(focused && removable && (ImGui::IsKeyPressed(ImGuiKey_Delete)||ImGui::IsKeyPressed(ImGuiKey_Backspace))) {
        points.erase(points.begin()+point_);point_=-1;change=CurveChange::Shape;
    }
    if(change!=CurveChange::None || graph_.edit!=editRevision_ || graph_.darkX!=axis.low || graph_.brightX!=axis.high ||
       graph_.curve!=curve_ || graph_.target!=target_ || graph_.look!=document_->active) {
        for(size_t i=0;i<graph_.heights.size();++i) {
            const float t=float(i)/float(graph_.heights.size()-1);
            graph_.heights[i]=requested(axis.Scene(t));
        }
        graph_.edit=editRevision_;graph_.darkX=axis.low;graph_.brightX=axis.high;
        graph_.curve=curve_;graph_.target=target_;graph_.look=document_->active;
    }
    ImVec2 previous;
    for(size_t i=0;i<graph_.heights.size();++i) {
        const float t=float(i)/float(graph_.heights.size()-1);
        const auto p=screen(t,graph_.heights[i]);
        if(i)draw->AddLine(previous,p,ImGui::GetColorU32(ImGuiCol_CheckMark),1.8f*scale);
        previous=p;
    }
    const auto& shown=visiblePoints();
    for(size_t i=0;i<shown.size();++i) {
        const auto p=screen(axis.Position(shown[i].x),shown[i].y);
        draw->AddCircleFilled(p,(int(i)==point_?4.6f:3.f)*scale,ImGui::GetColorU32(ImGuiCol_Text));
    }
    if(tone && hovered) {
        const float gx=axis.Position(hovered->x);
        const auto p=screen(gx,requested(hovered->x));
        draw->AddLine(screen(gx,0),screen(gx,1),muted);
        draw->AddCircle(p,5*scale,ImGui::GetColorU32(ImGuiCol_PlotHistogram),12,2*scale);
    }
    if(inside) {
        if(tone)ImGui::SetTooltip("Recovered light %+.2f EV\nRequested adjustment %+.2f EV",SceneEv(x),LiftEv(requested(x)));
        else if(color)ImGui::SetTooltip("Scene %+.2f EV\nColor retained %.1f%%",SceneEv(x),100*std::clamp(mouseY,0.f,1.f));
        else ImGui::SetTooltip("Input %.1f%%\nOutput %.1f%%",x*100,100*std::clamp(mouseY,0.f,1.f));
    }
    auto labels=std::array<const char*,3>{"0%","50%","100%"};
    if(color)labels={"−12 EV","0","+12 EV"};
    if(tone)labels={"Shadows","Midtones","Highlights"};
    const auto labelPos=ImGui::GetCursorScreenPos();
    draw->AddText({corner.x,labelPos.y},muted,labels[0]);
    draw->AddText({corner.x+(extent.x-ImGui::CalcTextSize(labels[1]).x)*.5f,labelPos.y},muted,labels[1]);
    draw->AddText({corner.x+extent.x-ImGui::CalcTextSize(labels[2]).x,labelPos.y},muted,labels[2]);
    ImGui::Dummy({width,ImGui::GetTextLineHeight()});
    if(tone && hovered)ImGui::TextDisabled("Photo %+.2f EV   ·   %.1f%% of target peak",SceneEv(hovered->x),hovered->y*100);
    else if(tone && point_>=0 && point_<int(shown.size()))ImGui::TextDisabled("Selected tone %+.2f EV   ·   Lift %+.2f EV",SceneEv(shown[point_].x),LiftEv(shown[point_].y));
    else if(tone)ImGui::TextDisabled("Drag up to brighten or down to darken.");
    else if(color)ImGui::TextDisabled("Scene brightness (EV) / Color retained");
    else ImGui::TextDisabled("Input / Output brightness");
    if(ImGui::SmallButton("Add point")) {
        float widest=-1,middle=.5f;
        for(size_t i=1;i<shown.size();++i) {
            const float left=axis.Position(shown[i-1].x),right=axis.Position(shown[i].x);
            if(right-left>widest) {widest=right-left;middle=axis.Scene((left+right)*.5f);}
        }
        if(tone)SelectTone(middle);
        else point_=static_cast<int>(InsertLookPoint(points,middle));
        change=CurveChange::Anchors;
    }
    ImGui::SameLine();
    if(point_>=0 && removable) {
        if(ImGui::SmallButton("Remove point")) {points.erase(points.begin()+point_);point_=-1;change=CurveChange::Shape;}
        ImGui::SameLine();
    }
    if(ImGui::SmallButton("Reset curve")) {
        points=color?DefaultLook(Settings().kind).colorCurve:LookCurve{};
        point_=-1;change=CurveChange::Shape;
    }
    return change;
}
}
