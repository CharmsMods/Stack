#pragma once
#include "Renderer/GalleryTransitionOrigin.h"
#include <array>
#include <filesystem>
#include <vector>

namespace Stack::Editor::RawLabInternal {
enum class PhotoDrop { None, Group, Merge, Denoise, Export, NewFolder, Trash };

// A collapsed card can represent a selection even when its cover is unselected.
bool GalleryCardSelected(const std::vector<std::string>& selected, const std::string& key,
                         const std::vector<std::string>* collapsedMembers);

struct GalleryThrow {
    std::vector<std::string> keys;
    std::vector<std::filesystem::path> paths;
    std::array<Renderer::GalleryTransitionOrigin,3> photos{};
    ImVec2 previous{},velocity{},pressed{},minimum{},maximum{};
    std::array<float, 6> hover{};
    float compression = 0.f;
    double began=0.,lastSample=0.;
    double fadeStarted = -1.;
    bool returning = false;
    bool cameraCapturesOnly = true;
    int lastFrame=-1;
    bool active=false, dispatching=false;
    void Start(ImVec2 pointer);
    PhotoDrop Draw();
    void Finish(bool returnPhoto);
    bool Animating() const { return active || fadeStarted >= 0.; }
    void Clear();
};
}
