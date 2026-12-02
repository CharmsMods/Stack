#pragma once
#include <cstdint>
#include <vector>
namespace Stack::BurstEngine {
class WindowSession;
class ThumbnailCache;
enum class BurstPage { Folder, Project, Exports };
enum class RailAction { None, ShowFolder, ShowExports, ShowProject, OpenSavedSet, TogglePanel, CloseProject, ForceCloseProject };
class ProjectRail {
public:
    RailAction Draw(WindowSession&, ThumbnailCache&, BurstPage page,bool panelOpen);
    bool Animating() const { return animating_; }
    std::uint64_t CloseTarget() const { return closeTarget_; }
private:
    std::vector<float> rowOffsets_;
    std::uint64_t revision_=0,closeTarget_=0;
    float scale_=0;
    bool animating_=false;
};
}
