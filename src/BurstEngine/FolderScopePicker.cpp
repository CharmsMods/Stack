#include "FolderScopePicker.h"
#include "FolderGalleryCatalog.h"
#include "Library/LibraryControls.h"

#include <imgui_internal.h>
#include <algorithm>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace Stack::BurstEngine {
namespace {
using Path=std::filesystem::path;
struct Folder {
    Path path;
    std::string label, directCount, subtreeCount;
    std::vector<std::size_t> children;
    bool expanded=false;
};
struct Row { std::size_t folder, depth; };
bool Before(const Folder& left, const Folder& right) {
    const auto& a=left.path.native();
    const auto& b=right.path.native();
    const int result=CompareStringOrdinal(a.data(),int(a.size()),b.data(),int(b.size()),TRUE);
    return result==CSTR_EQUAL ? a<b : result==CSTR_LESS_THAN;
}
void LabelAndCount(const char* label,const std::string& count,ImVec2 from,ImVec2 to,float unit) {
    auto* draw=ImGui::GetWindowDrawList();
    const float y=(from.y+to.y-ImGui::GetFontSize())*.5f;
    const float countLeft=to.x-ImGui::CalcTextSize(count.c_str()).x;
    if(countLeft>from.x)draw->AddText({countLeft,y},ImGui::GetColorU32(ImGuiCol_TextDisabled),count.c_str());
    const float right=std::max(from.x,countLeft-9*unit);
    ImGui::RenderTextEllipsis(draw,{from.x,y},{right,to.y},right,label,nullptr,nullptr);
}
}
struct FolderScopePicker::State {
    Path root,selected;
    std::uint64_t generation=0;
    std::size_t catalogFolderCount=0;
    std::string scopeLabel,fullPath;
    std::vector<Folder> folders;
    std::unordered_map<Path,std::size_t> indices;
    std::vector<Row> rows;
    std::size_t active=0;

    void Activate(std::size_t index) {
        active=index;
        selected=folders[active].path;
        fullPath=(selected.empty()?root:root/selected).u8string();
        if(selected.empty()) {
            const auto name=root.has_filename()?root.filename():root.parent_path().filename();
            scopeLabel=name.empty()?fullPath:name.u8string();
        } else scopeLabel=selected.u8string();
    }

    void Flatten() {
        rows.clear();
        if(folders.empty())return;
        std::vector<Row> todo{{0,0}};
        while(!todo.empty()) {
            const auto row=todo.back();
            todo.pop_back();rows.push_back(row);
            const auto& folder=folders[row.folder];
            if(folder.expanded)for(auto i=folder.children.rbegin();i!=folder.children.rend();++i)
                todo.push_back({*i,row.depth+1});
        }
    }
};

FolderScopePicker::FolderScopePicker() : state_(std::make_unique<State>()) {}
FolderScopePicker::~FolderScopePicker()=default;
FolderScopePicker::FolderScopePicker(FolderScopePicker&&) noexcept=default;
FolderScopePicker& FolderScopePicker::operator=(FolderScopePicker&&) noexcept=default;
void FolderScopePicker::SetCatalog(const FolderGalleryResult& catalog) {
    auto& s=*state_;
    if(s.root==catalog.root && s.generation==catalog.generation && s.catalogFolderCount==catalog.folders.size() && !s.folders.empty())return;
    const bool sameRoot=s.root==catalog.root;
    std::unordered_map<Path,std::size_t> previousIndices=std::move(s.indices);
    auto previous=std::move(s.folders);
    s.root=catalog.root;s.generation=catalog.generation;s.catalogFolderCount=catalog.folders.size();
    if(!sameRoot)s.selected.clear();
    s.folders.clear();s.indices.clear();
    s.folders.reserve(catalog.folders.size()+1);s.indices.reserve(catalog.folders.size()+1);
    s.folders.push_back({{}, {}, "0", "0", {}, true});
    s.indices.emplace(Path{},0);
    for(const auto& item:catalog.folders) {
        if(item.relativePath.empty()) {
            s.folders[0].directCount=std::to_string(item.directCount);
            s.folders[0].subtreeCount=std::to_string(item.subtreeCount);
            continue;
        }
        bool expanded=false;
        if(sameRoot)if(const auto old=previousIndices.find(item.relativePath);old!=previousIndices.end())
            expanded=previous[old->second].expanded;
        const auto index=s.folders.size();
        s.indices.emplace(item.relativePath,index);
        s.folders.push_back({item.relativePath,item.relativePath.filename().u8string(),std::to_string(item.directCount),
            std::to_string(item.subtreeCount),{},expanded});
    }
    for(std::size_t i=1;i<s.folders.size();++i) {
        const auto parent=s.indices.find(s.folders[i].path.parent_path());
        if(parent!=s.indices.end())s.folders[parent->second].children.push_back(i);
    }
    for(auto& folder:s.folders)std::sort(folder.children.begin(),folder.children.end(),
        [&](auto a,auto b){return Before(s.folders[a],s.folders[b]);});
    const auto found=s.indices.find(s.selected);
    s.Activate(found==s.indices.end()?0:found->second);
    s.Flatten();
}

void FolderScopePicker::SelectRoot() {
    auto& s=*state_;
    if(!s.folders.empty() && !s.selected.empty())s.Activate(0);
}

void FolderScopePicker::RestoreScope(const Path& relativePath) {
    auto& s=*state_;
    const auto found=s.indices.find(relativePath);
    if (found!=s.indices.end()) s.Activate(found->second);
}

const Path& FolderScopePicker::RelativeFolder() const {return state_->selected;}
bool FolderScopePicker::Includes(const Path& relativePhotoPath,bool includeSubfolders) const {
    if(relativePhotoPath.empty())return false;
    const auto& selected=state_->selected;
    if(selected.empty())return includeSubfolders || !relativePhotoPath.has_parent_path();
    auto component=relativePhotoPath.begin();
    auto file=relativePhotoPath.end();--file;
    for(const auto& directory:selected) {
        if(component==file || *component!=directory)return false;
        ++component;
    }
    return includeSubfolders || component==file;
}

bool FolderScopePicker::Draw(bool includeSubfolders) {
    const float unit=ImGui::GetFontSize()/16.f;
    auto& s=*state_;
    const bool ready=!s.root.empty() && !s.folders.empty();
    const float width=std::clamp(ImGui::GetContentRegionAvail().x,1.f,276*unit);
    const char* rootLabel=includeSubfolders?"All folders":"Source folder";
    const auto count=[&](const Folder& folder)->const std::string& {
        return includeSubfolders ? folder.subtreeCount : folder.directCount;
    };
    ImGui::PushID(&s);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,5*unit);
    ImGui::BeginDisabled(!ready);
    if(ImGui::Button("##FolderScope",{width,32*unit}))ImGui::OpenPopup("Folders");
    const auto low=ImGui::GetItemRectMin(),high=ImGui::GetItemRectMax();
    const auto ink=ImGui::GetColorU32(ImGuiCol_Text);
    LibraryUi::DrawIcon(LibraryUi::Icon::AllFolders,{low.x+7*unit,low.y+8*unit},16*unit,ink);
    LibraryUi::DrawIcon(LibraryUi::Icon::ChevronDown,{high.x-21*unit,low.y+10*unit},12*unit,ink);
    if(ready) {
        const auto& current=s.folders[s.active];
        LabelAndCount(s.scopeLabel.c_str(),count(current),
            {low.x+31*unit,low.y},{high.x-28*unit,high.y},unit);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))ImGui::SetTooltip("%s",s.fullPath.c_str());
    } else ImGui::GetWindowDrawList()->AddText({low.x+31*unit,low.y+7*unit},ink,"Folders");
    ImGui::EndDisabled();
    bool changed=false;
    const auto* viewport=ImGui::GetWindowViewport();
    const float popupWidth=std::min(344*unit,std::max(1.f,viewport->WorkSize.x-12*unit));
    const auto work=viewport->WorkPos;
    const float below=work.y+viewport->WorkSize.y-high.y-4*unit, above=low.y-work.y-4*unit;
    const float ideal=std::min(440*unit,s.rows.size()*31*unit+2*ImGui::GetStyle().WindowPadding.y);
    const bool upwards=below<ideal && above>below;
    const float popupX=std::clamp(low.x,work.x,std::max(work.x,work.x+viewport->WorkSize.x-popupWidth));
    ImGui::SetNextWindowPos({popupX,upwards ? low.y-2*unit : high.y+2*unit},ImGuiCond_Always,{0,upwards?1.f:0.f});
    ImGui::SetNextWindowSizeConstraints({popupWidth,0},{popupWidth,std::max(1.f,std::min(440*unit,upwards?above:below))});
    if(ImGui::BeginPopup("Folders")) {
        const float rowHeight=31*unit;
        std::optional<std::size_t> toggle;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{0,0});
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(s.rows.size()),rowHeight);
        while(clipper.Step())for(int i=clipper.DisplayStart;i<clipper.DisplayEnd;++i) {
            const auto row=s.rows[i];
            const auto& folder=s.folders[row.folder];
            const auto start=ImGui::GetCursorScreenPos();
            const auto right=start.x+ImGui::GetContentRegionAvail().x;
            const float indent=std::min(float(row.depth)*14*unit,std::max(0.f,right-start.x-145*unit));
            const float arrow=start.x+indent;
            ImGui::PushID(static_cast<int>(row.folder));
            const bool pressed=ImGui::Selectable("##Folder",s.active==row.folder,
                ImGuiSelectableFlags_NoAutoClosePopups,{std::max(1.f,right-start.x),rowHeight});
            auto* draw=ImGui::GetWindowDrawList();
            if(!folder.children.empty()) {
                ImGui::RenderArrow(draw,{arrow+2*unit,start.y+(rowHeight-10*unit)*.5f},
                    ImGui::GetColorU32(ImGuiCol_TextDisabled),folder.expanded ? ImGuiDir_Down : ImGuiDir_Right,.6f);
                if(ImGui::IsItemFocused() && ((folder.expanded && ImGui::IsKeyPressed(ImGuiKey_LeftArrow,false)) ||
                        (!folder.expanded && ImGui::IsKeyPressed(ImGuiKey_RightArrow,false))))toggle=row.folder;
            }
            LibraryUi::DrawIcon(folder.expanded?LibraryUi::Icon::OpenFolder:LibraryUi::Icon::Folder,
                {arrow+18*unit,start.y+(rowHeight-16*unit)*.5f},16*unit,ink);
            LabelAndCount(row.folder ? folder.label.c_str() : rootLabel,count(folder),
                {arrow+41*unit,start.y},{right-6*unit,start.y+rowHeight},unit);
            if(pressed) {
                if(!folder.children.empty() && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
                    ImGui::GetIO().MousePos.x<=arrow+17*unit)toggle=row.folder;
                else {
                    changed=s.active!=row.folder;s.Activate(row.folder);
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::PopID();
        }
        ImGui::PopStyleVar();
        if(toggle){auto& folder=s.folders[*toggle];folder.expanded=!folder.expanded;s.Flatten();}
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();ImGui::PopID();
    return changed;
}
}
