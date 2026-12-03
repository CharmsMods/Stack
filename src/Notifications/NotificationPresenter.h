#pragma once

#include "Notifications/NotificationStore.h"
#include "Utils/UiActivity.h"
#include "Notifications/AnimatedIndicatorLabel.h"
#include <imgui.h>
#include <functional>
#include <unordered_map>

namespace Stack::Notifications {

struct PresentationContext {
    OwnerId currentOwner = 0;
    ImVec2 workspacePosition{};
    ImVec2 workspaceSize{};
    bool reducedMotion = false;
    std::function<void(ImDrawList*)> keepFixed;
    std::function<void(OwnerId)> viewProject;
    // Optional presentation hooks decorate the existing indicator item without
    // giving this presenter a dependency on a particular material renderer.
    std::function<void(ImDrawList*,ImVec2,ImVec2,bool)> beginIndicator;
    std::function<void(ImDrawList*)> endIndicator;
    bool customIndicatorFocus = false;
};

// Owns display state only. Operation state and actions stay with their feature.
class Presenter {
public:
    void BeginFrame(NotificationStore& store);
    bool BlocksInput() const { return m_Dialog != 0 || m_ErrorCenterOpen; }
    void SetErrorCenterOpen(bool open) { m_ErrorCenterOpen=open; }
    bool PanelOpen() const { return m_PanelOpen; }
    void TogglePanel() { m_PanelOpen = !m_PanelOpen; }
    float RenderIndicator(NotificationStore& store,
        const UiActivity::Snapshot& snapshot, UiActivity::Presentation& activity,
        float width, float height, bool openPanel, const PresentationContext& context);
    void RenderActivity(NotificationStore& store, const PresentationContext& context);
    void RenderDialog(NotificationStore& store, const PresentationContext& context);

private:
    bool m_ErrorCenterOpen = false;
    AnimatedIndicatorLabel m_IndicatorLabel;
    void RenderRecord(NotificationStore& store, const Record& record,
        const PresentationContext& context, bool dialog);
    void RenderActions(NotificationStore& store, const Record& record, bool dialog,
        bool appearing = false);
    void UpdatePreview(NotificationStore& store);
    bool m_PanelOpen = false;
    EventId m_Selected = 0;
    EventId m_Dialog = 0;
    EventId m_PopupDialog = 0;
    EventId m_RenderedDialog = 0;
    EventId m_RenderedPreview = 0;
    EventId m_Preview = 0;
    double m_PreviewRemaining = 0.0;
    std::uint64_t m_SeenPreviewRevision = 0;
    ImVec2 m_Anchor{}, m_AnchorMinimum{};
    bool m_HasAnchor = false;
};

bool SystemReducedMotion();

} // namespace Stack::Notifications
