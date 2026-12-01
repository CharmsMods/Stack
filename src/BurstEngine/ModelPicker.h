#pragma once

#include "Batch.h"
#include <memory>

namespace Stack::OnlineDenoise { struct OnlineModel; }

namespace Stack::BurstEngine {
class WindowSession;
struct WindowState;

class ModelPicker {
public:
    void OpenDenoise(std::vector<std::filesystem::path> sources);
    void OpenRetry(const WindowState& project);
    bool DrawDenoise(WindowSession& session);
    void DrawAlignment();
    void BeginFrame() { checking_ = false; }
    bool NeedsStatusRefresh() const { return checking_; }

private:
    void Open(const OnlineDenoise::OnlineModel* model);
    void CheckGpu();
    bool DrawGpu();
    struct GpuCheck;
    std::shared_ptr<GpuCheck> gpu_;
    std::vector<std::filesystem::path> sources_;
    const OnlineDenoise::OnlineModel* selected_ = nullptr;
    const OnlineDenoise::OnlineModel* pinned_ = nullptr;
    std::uint64_t retryProject_ = 0;
    OutputLocation location_ = OutputLocation::NewFolder;
    OutputLocation retryLocation_ = OutputLocation::NewFolder;
    bool checking_ = false;
};
}
