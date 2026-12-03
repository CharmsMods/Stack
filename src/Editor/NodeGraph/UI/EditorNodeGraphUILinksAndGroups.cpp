#include "Utils/HoverHints.h"
#include "ContinuousLinkStroke.h"
#include "App/UiPerformanceTrace.h"
#include "Editor/NodeGraph/EditorNodeGraphUI.h"

#include "Editor/EditorModule.h"
#include "Editor/NodeGraph/GraphConnectionPresentation.h"
#include "Editor/NodeGraph/GraphWireReadout.h"
#include "Editor/NodeGraph/EditorNodeGraphUIMetrics.h"
#include "Editor/NodeGraph/SocketPresentation.h"
#include "Editor/NodeGraph/UI/EditorNodeGraphUIVisuals.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <imgui.h>
#include <string>
#include <unordered_set>

namespace {

using EditorNodeGraphUIMetrics::LinkBezierHandle;
using EditorNodeGraphUIMetrics::LinkThicknessScaleFromZoom;
using EditorNodeGraphUIMetrics::NodeUiScaleFromZoom;

using namespace Stack::Editor::NodeGraphUIVisuals;

ImVec2 ToImVec2(const EditorNodeGraph::Vec2& value) {
    return ImVec2(value.x, value.y);
}

EditorNodeGraph::Vec2 ToGraphVec2(const ImVec2& value) {
    return EditorNodeGraph::Vec2{ value.x, value.y };
}

void PrepareAnchoredDetailCard(const ImVec2& anchor) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 workMin = viewport ? viewport->WorkPos : ImVec2(0.0f, 0.0f);
    const ImVec2 workMax = viewport
        ? ImVec2(viewport->WorkPos.x + viewport->WorkSize.x, viewport->WorkPos.y + viewport->WorkSize.y)
        : ImGui::GetIO().DisplaySize;
    constexpr float kCardWidth = 340.0f;
    constexpr float kEstimatedHeight = 260.0f;
    constexpr float kMargin = 12.0f;
    const bool placeRight = anchor.x + kMargin + kCardWidth <= workMax.x - 8.0f;
    const bool placeBelow = anchor.y + kMargin + kEstimatedHeight <= workMax.y - 8.0f;
    const ImVec2 position(
        std::clamp(anchor.x + (placeRight ? kMargin : -kMargin), workMin.x + 8.0f, workMax.x - 8.0f),
        std::clamp(anchor.y + (placeBelow ? kMargin : -kMargin), workMin.y + 8.0f, workMax.y - 8.0f));
    const ImVec2 pivot(placeRight ? 0.0f : 1.0f, placeBelow ? 0.0f : 1.0f);
    ImGui::SetNextWindowPos(position, ImGuiCond_Always, pivot);
    ImGui::SetNextWindowSizeConstraints(ImVec2(300.0f, 0.0f), ImVec2(380.0f, FLT_MAX));
}

float SmoothStep01(float value) {
    const float t = std::clamp(value, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float ResolveLinkHandle(const ImVec2& p1, const ImVec2& p2, bool straightLinks) {
    return straightLinks ? 0.0f : LinkBezierHandle(p1, p2);
}

void DrawStraightLinkStroke(
    ImDrawList* drawList,
    const ImVec2& start,
    const ImVec2& end,
    ImU32 color,
    float thickness,
    bool dotted) {
    if (!drawList) {
        return;
    }

    if (dotted) {
        const float dx = end.x - start.x;
        const float dy = end.y - start.y;
        const float length = std::sqrt((dx * dx) + (dy * dy));
        if (length <= 1e-4f) {
            return;
        }

        const float radius = std::max(0.25f, thickness * 0.5f);
        const float spacing = std::max(1.4f, radius * 2.6f);
        for (float distance = 0.0f; distance <= length; distance += spacing) {
            const float t = distance / length;
            const ImVec2 dotPos(
                start.x + dx * t,
                start.y + dy * t);
            drawList->AddCircleFilled(dotPos, radius, color);
        }
        return;
    }

    drawList->AddLine(start, end, color, thickness);
}

ImU32 ScaleColorAlpha(ImU32 color, float alphaScale) {
    ImVec4 rgba = ImGui::ColorConvertU32ToFloat4(color);
    rgba.w *= std::clamp(alphaScale, 0.0f, 1.0f);
    return ImGui::ColorConvertFloat4ToU32(rgba);
}

float LinkEdgeFadeAlpha(const ImVec2& point, const ImVec2& min, const ImVec2& max, float fadeDistance) {
    if (fadeDistance <= 0.0f) {
        return 1.0f;
    }
    const float left = (point.x - min.x) / fadeDistance;
    const float right = (max.x - point.x) / fadeDistance;
    const float top = (point.y - min.y) / fadeDistance;
    const float bottom = (max.y - point.y) / fadeDistance;
    const float fade = SmoothStep01(std::min(std::min(left, right), std::min(top, bottom)));
    return fade * fade;
}

bool RectOverlapsExpandedCanvas(
    const ImVec2& rectMin,
    const ImVec2& rectMax,
    const ImVec2& canvasMin,
    const ImVec2& canvasMax,
    float margin) {
    return rectMax.x >= canvasMin.x - margin &&
        rectMin.x <= canvasMax.x + margin &&
        rectMax.y >= canvasMin.y - margin &&
        rectMin.y <= canvasMax.y + margin;
}

struct LinkTextContent {
    std::string primary;
    std::string secondary;
    EditorNodeGraph::WireReadout::Attention attention =
        EditorNodeGraph::WireReadout::Attention::None;
};

LinkTextContent BuildLinkTextContent(
    EditorModule* editor,
    const EditorNodeGraph::Graph& graph,
    const EditorNodeGraph::Link& link) {
    EditorNodeGraph::WireReadout::Input input;
    if (!editor || !editor->TryGetGraphLinkWireReadoutInput(link, input)) {
        if (!graph.FindSocket(link.fromNodeId, link.fromSocketId, &input.sourceSocket)) {
            input.sourceSocket.id = link.fromSocketId;
            input.sourceSocket.nodeId = link.fromNodeId;
            input.sourceSocket.direction = EditorNodeGraph::SocketDirection::Output;
            input.sourceSocket.label = "Unknown";
            EditorNodeGraph::SocketPresentation::NormalizeSocketDefinition(
                EditorNodeGraph::NodeKind::Output,
                input.sourceSocket);
        }
    }
    const EditorNodeGraph::WireReadout::Readout readout =
        EditorNodeGraph::WireReadout::Build(input);
    return { readout.primary, readout.secondary, readout.attention };
}

void DrawRotatedText(
    ImDrawList* drawList,
    ImFont* font,
    float fontSize,
    const ImVec2& center,
    const ImVec2& measuredSize,
    float angle,
    ImU32 color,
    const char* text) {
    if (!drawList || !font || !text || text[0] == '\0') return;
    const int vertexStart = drawList->VtxBuffer.Size;
    drawList->AddText(
        font,
        fontSize,
        ImVec2(center.x - measuredSize.x * 0.5f, center.y - measuredSize.y * 0.5f),
        color,
        text);
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    for (int index = vertexStart; index < drawList->VtxBuffer.Size; ++index) {
        ImVec2 delta(
            drawList->VtxBuffer[index].pos.x - center.x,
            drawList->VtxBuffer[index].pos.y - center.y);
        drawList->VtxBuffer[index].pos = ImVec2(
            center.x + delta.x * c - delta.y * s,
            center.y + delta.x * s + delta.y * c);
    }
}

void DrawSemanticLinkInspection(
    EditorModule* editor,
    const EditorNodeGraph::Link& link,
    const ImVec2& anchor) {
    if (!editor) return;
    EditorNodeGraph::WireReadout::Input input;
    if (!editor->TryGetGraphLinkWireReadoutInput(link, input)) return;
    const EditorNodeGraph::WireReadout::Readout readout =
        EditorNodeGraph::WireReadout::Build(input);
    PrepareAnchoredDetailCard(anchor);
    if (!ImGui::BeginTooltip()) return;
    ImGui::TextUnformatted("Wire state");
    ImGui::Separator();
    for (const EditorNodeGraph::WireReadout::DetailFact& fact : readout.detailFacts) {
        ImGui::TextWrapped("%s: %s", fact.label.c_str(), fact.value.c_str());
    }
    if (input.hasDescriptor &&
        input.descriptor.spatial.state == Stack::NodeMath::KnowledgeState::Known) {
        const auto& rect = input.descriptor.spatial.value.dataWindow;
        ImGui::Text("Extent: %lld x %lld", static_cast<long long>(rect.width), static_cast<long long>(rect.height));
    } else {
        ImGui::TextDisabled("Extent: Unknown");
    }
    if (input.hasDescriptor &&
        input.descriptor.range.state == Stack::NodeMath::KnowledgeState::Known) {
        ImGui::Text(
            "Nominal range: %.4g to %.4g%s%s",
            input.descriptor.range.value.nominalMinimum,
            input.descriptor.range.value.nominalMaximum,
            input.descriptor.range.value.allowsBelowNominal ? " | below allowed" : "",
            input.descriptor.range.value.allowsAboveNominal ? " | above allowed" : "");
    } else {
        ImGui::TextDisabled("Range: Unknown");
    }
    if (input.hasDescriptor &&
        input.descriptor.precision.state == Stack::NodeMath::KnowledgeState::Known) {
        ImGui::TextDisabled("Precision: %s",
            EditorNodeGraph::SocketPresentation::PrecisionName(
                input.descriptor.precision.value));
    } else {
        ImGui::TextDisabled("Precision: Unknown");
    }
    if (input.hasDescriptor &&
        input.descriptor.provenance.state == Stack::NodeMath::KnowledgeState::Known) {
        const std::string provenance = input.descriptor.provenance.value.operationIdentity.empty()
            ? input.descriptor.provenance.value.sourceIdentity
            : input.descriptor.provenance.value.operationIdentity;
        if (!provenance.empty()) ImGui::TextWrapped("From: %s", provenance.c_str());
    }
    ImGui::EndTooltip();
}

void DrawLinkStrokeWithEdgeFade(
    ImDrawList* drawList,
    const ImVec2& p0,
    const ImVec2& p1,
    const ImVec2& p2,
    const ImVec2& p3,
    ImU32 color,
    float thickness,
    bool dotted,
    bool straight,
    const ImVec2& fadeMin,
    const ImVec2& fadeMax,
    float fadeDistance,
    float gapStartT = -1.0f,
    float gapEndT = -1.0f,
    const std::vector<CurveSample>* preparedSamples = nullptr) {
    if (!drawList || thickness <= 0.0f) {
        return;
    }
    const ImVec2 middle((p0.x+p3.x)*0.5f,(p0.y+p3.y)*0.5f);
    const auto generatedSamples=preparedSamples ? std::vector<CurveSample>{}
        : SampleLinkCurve(p0,straight ? middle : p1,straight ? middle : p2,p3);
    const auto& samples=preparedSamples ? *preparedSamples : generatedSamples;
    if (!dotted) {
        DrawContinuousLinkStroke(drawList,samples,color,thickness,
            fadeMin,fadeMax,fadeDistance,gapStartT,gapEndT);
        return;
    }
    const bool hasGap=gapStartT>=0 && gapEndT>gapStartT;
    const float radius=std::max(0.25f,thickness*0.5f), spacing=std::max(1.4f,radius*2.6f);
    float distanceToNextDot=0;
    for (size_t i=1;i<samples.size();++i) {
        const auto previous=samples[i-1].point, current=samples[i].point;
        const ImVec2 delta(current.x-previous.x,current.y-previous.y);
        const float length=std::hypot(delta.x,delta.y);
        if (length<1e-4f) continue;
        while (distanceToNextDot<=length) {
            const float u=distanceToNextDot/length;
            const float t=samples[i-1].t+(samples[i].t-samples[i-1].t)*u;
            const ImVec2 point(previous.x+delta.x*u,previous.y+delta.y*u);
            const float alpha=LinkEdgeFadeAlpha(point,fadeMin,fadeMax,fadeDistance);
            if (!(hasGap && t>=gapStartT && t<=gapEndT) && alpha>0.001f)
                drawList->AddCircleFilled(point,radius,ScaleColorAlpha(color,alpha));
            distanceToNextDot+=spacing;
        }
        distanceToNextDot-=length;
    }

}

} // namespace

void EditorNodeGraphUI::RenderLinks(const EditorNodeGraph::Graph& graph) {
    Stack::UiPerformance::Span timing(Stack::UiPerformance::Stage::Links);
    Stack::UiPerformance::Add(Stack::UiPerformance::Counter::Links, graph.GetLinks().size());
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const GraphStyleTokens graphStyle = BuildGraphStyleTokens(m_ActiveEditor);
    const StackAppearance::AppearanceManager* appearance = m_ActiveEditor ? m_ActiveEditor->GetAppearance() : nullptr;
    const bool wallpaperSurfaces = appearance && appearance->GetSeamlessSurfaceStylingEnabled();
    const ImVec2 fadeMin(m_CanvasMin.x, m_CanvasMin.y);
    const ImVec2 fadeMax(m_CanvasMax.x, m_CanvasMax.y);
    const float edgeFadeDistance = wallpaperSurfaces ? 132.0f : 0.0f;
    const float thicknessScale = LinkThicknessScaleFromZoom(m_Zoom);
    const float deltaTime = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.05f);
    const bool labelRevealHeld = !m_RenderPreviewOnly && !m_RenderCaptureOnly && m_NodeNotes.Revealed();
    const bool labelsVisible =
        EditorNodeGraph::ConnectionPresentation::ConnectionLabelsAreVisible(
            labelRevealHeld,
            m_LinkLabelRevealAlpha);
    const bool straightLinks = GraphStraightLinksEnabled(m_ActiveEditor);
    const float linkCullMargin = std::clamp(
        std::min(m_CanvasMax.x - m_CanvasMin.x, m_CanvasMax.y - m_CanvasMin.y) * 0.35f,
        180.0f,
        560.0f);
    std::unordered_set<std::string> activeLinkKeys;
    activeLinkKeys.reserve(graph.GetLinks().size());
    std::vector<CachedRect> occupiedLabelRects;
    // Stroke consumers finish synchronously; reuse one trim buffer across
    // animated wires instead of allocating for each wire on every frame.
    std::vector<CurveSample> tracedSamples;
    m_LinkLabelHitRects.clear();
    // Moving labels need fresh hit geometry. With labels hidden, immutable
    // endpoint geometry and an unchanged pointer can reuse the previous hit.
    if (labelsVisible) m_LinkHitTestFrame = -1;
    EditorNodeGraph::Link hoveredLink = (!m_MiddlePanCaptureActive && IsGraphCanvasHovered())
        ? FindLinkAt(graph, ToGraphVec2(ImGui::GetMousePos()))
        : EditorNodeGraph::Link{};
    for (const EditorNodeGraph::Link& link : graph.GetLinks()) {
        const float trace=ExpansionLinkProgress(link);
        if(trace<=0)continue;
        const EditorNodeGraph::Node* from = FindCachedNode(graph, link.fromNodeId);
        const EditorNodeGraph::Node* to = FindCachedNode(graph, link.toNodeId);
        if (!from || !to) {
            continue;
        }

        ImVec2 p1 = ToImVec2(OutputPinScreenPos(*from, link.fromSocketId));
        ImVec2 p2 = ToImVec2(InputPinScreenPos(*to, link.toSocketId));
        const bool selected = graph.GetSelectedLink() &&
            graph.GetSelectedLink()->fromNodeId == link.fromNodeId &&
            graph.GetSelectedLink()->fromSocketId == link.fromSocketId &&
            graph.GetSelectedLink()->toNodeId == link.toNodeId &&
            graph.GetSelectedLink()->toSocketId == link.toSocketId;
        bool hovered =
            hoveredLink.fromNodeId == link.fromNodeId &&
            hoveredLink.fromSocketId == link.fromSocketId &&
            hoveredLink.toNodeId == link.toNodeId &&
            hoveredLink.toSocketId == link.toSocketId;
        const auto& wirePath=WirePath(graph,link);
        const ImVec2 linkMin{wirePath.geometry.bounds.min.x,wirePath.geometry.bounds.min.y};
        const ImVec2 linkMax{wirePath.geometry.bounds.max.x,wirePath.geometry.bounds.max.y};
        if (!RectOverlapsExpandedCanvas(linkMin, linkMax, fadeMin, fadeMax, linkCullMargin) && !selected && !hovered) {
            continue;
        }
        Stack::UiPerformance::Add(Stack::UiPerformance::Counter::VisibleLinks);
        if(trace<1)Stack::UiPerformance::Add(Stack::UiPerformance::Counter::LayoutTracingLinks);
        LinkVisualStyle visualStyle = ResolveLinkVisualStyle(graph, link, m_ActiveEditor);
        if (from->rawLayerOwnerId == Stack::Project::kRawPreparedSourceGraph && link.fromSocketId == "imageOut")
            visualStyle.kind = LinkVisualKind::DenoiseRgb;
        if (!GraphDottedMaskLinksEnabled(m_ActiveEditor)) visualStyle.dotted = false;
        const std::string& channel = visualStyle.channel;
        const std::string animationKey = LinkAnimationKey(link);
        const float screenLength = wirePath.geometry.length;
        if(trace<1)tracedSamples=wirePath.samples;
        const auto& strokeSamples=trace<1?tracedSamples:wirePath.samples;
        if(trace<1) {
            // Reuse the canonical sampled curve and every existing wire style.
            // Trim its untraced suffix, preserving joined strokes and dots.
            const float end=trace;
            auto boundary=std::lower_bound(tracedSamples.begin(),tracedSamples.end(),end,
                [](const CurveSample& sample,float t){return sample.t<t;});
            if(boundary!=tracedSamples.end() && boundary!=tracedSamples.begin()) {
                const auto prior=*(boundary-1);const float t=(end-prior.t)/(boundary->t-prior.t);
                const CurveSample cut{{prior.point.x+(boundary->point.x-prior.point.x)*t,
                    prior.point.y+(boundary->point.y-prior.point.y)*t},end};
                *boundary=cut;tracedSamples.erase(boundary+1,tracedSamples.end());
            }
        }
        const StackAppearance::GraphConnectionTextLayout textLayout = appearance
            ? appearance->GetGraphConnectionTextLayout()
            : StackAppearance::GraphConnectionTextLayout::Floating;
        const StackAppearance::GraphConnectionTextSizing textSizing = appearance
            ? appearance->GetGraphConnectionTextSizing()
            : StackAppearance::GraphConnectionTextSizing::ZoomAware;
        const float textBaseSize = appearance
            ? appearance->GetGraphConnectionTextSize()
            : StackAppearance::kGraphConnectionTextSizeDefault;
        const bool textOutline = appearance && appearance->GetGraphConnectionTextOutline();

        int labelLineCount = labelsVisible ? 2 : 0;

        LinkTextContent linkText;
        const float labelFontSize = EditorNodeGraph::ConnectionPresentation::ConnectionTextSize(
            textBaseSize, m_Zoom, textSizing);
        float labelFontScale = labelFontSize / std::max(1.0f, ImGui::GetFontSize());
        ImVec2 primarySize {};
        ImVec2 secondarySize {};
        const auto wireMiddle=Stack::GraphRouting::PointAt(wirePath.geometry,.5f);
        ImVec2 labelCenter{wireMiddle.x,wireMiddle.y};
        ImVec2 primaryCenter {};
        ImVec2 secondaryCenter {};
        ImVec2 labelTangent(1.0f, 0.0f);
        ImVec2 labelNormal(0.0f, 1.0f);
        float labelAngle = 0.0f;
        float labelT = 0.5f;
        float labelNormalOffset = 0.0f;
        CachedRect combinedLabelRect {};
        bool drawLabels = false;
        if (labelLineCount > 0) {
            linkText = BuildLinkTextContent(m_ActiveEditor, graph, link);
            const ImVec2 rawPrimarySize = ImGui::CalcTextSize(linkText.primary.c_str());
            const ImVec2 rawSecondarySize = ImGui::CalcTextSize(linkText.secondary.c_str());
            primarySize = ImVec2(rawPrimarySize.x * labelFontScale, rawPrimarySize.y * labelFontScale);
            secondarySize = ImVec2(rawSecondarySize.x * labelFontScale, rawSecondarySize.y * labelFontScale);

            auto overlaps = [](const CachedRect& left, const CachedRect& right, float padding) {
                return left.max.x + padding >= right.min.x &&
                    left.min.x - padding <= right.max.x &&
                    left.max.y + padding >= right.min.y &&
                    left.min.y - padding <= right.max.y;
            };
            auto candidateRect = [&](
                float t,
                float normalOffset,
                int lines,
                ImVec2* centerOut,
                ImVec2* primaryCenterOut,
                ImVec2* secondaryCenterOut,
                ImVec2* tangentOut,
                ImVec2* normalOut,
                float* angleOut) {
                Stack::GraphRouting::Vec2 direction;
                const auto point=Stack::GraphRouting::PointAt(wirePath.geometry,t,&direction);
                ImVec2 center{point.x,point.y};
                const ImVec2 tangent{direction.x,direction.y};
                const ImVec2 normal(-tangent.y, tangent.x);
                center.x += normal.x * normalOffset;
                center.y += normal.y * normalOffset;
                const float angle = EditorNodeGraph::ConnectionPresentation::NormalizeUprightAngle(
                    std::atan2(tangent.y, tangent.x));
                const ImVec2 primaryLineCenter(
                    center.x - normal.x * (primarySize.y * 0.5f + 4.0f),
                    center.y - normal.y * (primarySize.y * 0.5f + 4.0f));
                const ImVec2 secondaryLineCenter(
                    center.x + normal.x * (secondarySize.y * 0.5f + 4.0f),
                    center.y + normal.y * (secondarySize.y * 0.5f + 4.0f));
                const auto primaryBounds = EditorNodeGraph::ConnectionPresentation::BoundsForRotatedRect(
                    primaryLineCenter, primarySize, angle);
                ImVec2 minimum = primaryBounds.minimum;
                ImVec2 maximum = primaryBounds.maximum;
                if (lines > 1) {
                    const auto secondaryBounds = EditorNodeGraph::ConnectionPresentation::BoundsForRotatedRect(
                        secondaryLineCenter, secondarySize, angle);
                    minimum.x = std::min(minimum.x, secondaryBounds.minimum.x);
                    minimum.y = std::min(minimum.y, secondaryBounds.minimum.y);
                    maximum.x = std::max(maximum.x, secondaryBounds.maximum.x);
                    maximum.y = std::max(maximum.y, secondaryBounds.maximum.y);
                }
                if (centerOut) *centerOut = center;
                if (primaryCenterOut) *primaryCenterOut = primaryLineCenter;
                if (secondaryCenterOut) *secondaryCenterOut = secondaryLineCenter;
                if (tangentOut) *tangentOut = tangent;
                if (normalOut) *normalOut = normal;
                if (angleOut) *angleOut = angle;
                return CachedRect{ minimum, maximum };
            };
            auto collides = [&](const CachedRect& rect) {
                for (const CachedRect& occupied : occupiedLabelRects) {
                    if (overlaps(rect, occupied, 4.0f)) return true;
                }
                for (const CachedRect& nodeRect :
                     m_VisibleNodeFrameRects) {
                    if (overlaps(rect, nodeRect, 3.0f)) return true;
                }
                return false;
            };

            const struct Candidate { float t; float y; } candidates[] = {
                { 0.50f, 0.0f }, { 0.42f, 0.0f }, { 0.58f, 0.0f },
                { 0.50f, -18.0f }, { 0.50f, 18.0f },
                { 0.32f, -36.0f }, { 0.68f, 36.0f },
                { 0.50f, -54.0f }, { 0.50f, 54.0f }
            };
            for (int requestedLines = labelLineCount; requestedLines >= 1 && !drawLabels; --requestedLines) {
                for (const Candidate& candidate : candidates) {
                    ImVec2 candidateCenter;
                    ImVec2 candidatePrimaryCenter;
                    ImVec2 candidateSecondaryCenter;
                    ImVec2 candidateTangent;
                    ImVec2 candidateNormal;
                    float candidateAngle = 0.0f;
                    const CachedRect rect = candidateRect(
                        candidate.t,
                        candidate.y,
                        requestedLines,
                        &candidateCenter,
                        &candidatePrimaryCenter,
                        &candidateSecondaryCenter,
                        &candidateTangent,
                        &candidateNormal,
                        &candidateAngle);
                    if (selected || hovered || !collides(rect)) {
                        labelLineCount = requestedLines;
                        labelCenter = candidateCenter;
                        primaryCenter = candidatePrimaryCenter;
                        secondaryCenter = candidateSecondaryCenter;
                        labelTangent = candidateTangent;
                        labelNormal = candidateNormal;
                        labelAngle = candidateAngle;
                        labelT = candidate.t;
                        labelNormalOffset = candidate.y;
                        combinedLabelRect = rect;
                        drawLabels = true;
                        break;
                    }
                }
            }
            if (drawLabels) {
                occupiedLabelRects.push_back(combinedLabelRect);
                m_LinkLabelHitRects[animationKey] = combinedLabelRect;
                const ImVec2 mouse = ImGui::GetMousePos();
                if (combinedLabelRect.Contains(mouse)) {
                    hovered = true;
                    hoveredLink = link;
                }
            }
        }

        float gapStartT = -1.0f;
        float gapEndT = -1.0f;
        if (drawLabels &&
            textLayout == StackAppearance::GraphConnectionTextLayout::BreakLine &&
            std::abs(labelNormalOffset) < 0.01f) {
            const float textWidth = std::max(primarySize.x,
                labelLineCount > 1 ? secondarySize.x : 0.0f);
            EditorNodeGraph::ConnectionPresentation::BreakLineGap(
                screenLength, textWidth, labelT, gapStartT, gapEndT);
        }
        activeLinkKeys.insert(animationKey);
        const float emphasis = UpdateAnimatedState(
            m_LinkEmphasisAnim,
            animationKey,
            selected ? 1.0f : (hovered ? 0.62f : 0.0f),
            deltaTime,
            18.0f,
            11.0f);
        auto drawConnectionLabels = [&](ImU32 color) {
            if(trace<1)return;
            if (!drawLabels ||
                m_LinkLabelRevealAlpha <=
                    EditorNodeGraph::ConnectionPresentation::kConnectionLabelRevealMinimumAlpha) {
                return;
            }
            const ImU32 shadow = ScaleColorAlpha(
                IM_COL32(0, 0, 0, 185),
                m_LinkLabelRevealAlpha);
            const ImU32 textColor = ScaleColorAlpha(color, m_LinkLabelRevealAlpha);
            const ImU32 warningColor = ScaleColorAlpha(
                IM_COL32(238, 180, 78, 255),
                m_LinkLabelRevealAlpha);
            const ImU32 errorColor = ScaleColorAlpha(
                IM_COL32(244, 102, 94, 255),
                m_LinkLabelRevealAlpha);
            auto drawText = [&](const ImVec2& center,
                                const ImVec2& size,
                                ImU32 drawColor,
                                const char* text) {
                if (textOutline) {
                    const ImVec2 offsets[] = {
                        ImVec2(labelTangent.x, labelTangent.y),
                        ImVec2(-labelTangent.x, -labelTangent.y),
                        ImVec2(labelNormal.x, labelNormal.y),
                        ImVec2(-labelNormal.x, -labelNormal.y)
                    };
                    for (const ImVec2& offset : offsets) {
                        DrawRotatedText(
                            drawList,
                            ImGui::GetFont(),
                            labelFontSize,
                            ImVec2(center.x + offset.x, center.y + offset.y),
                            size,
                            labelAngle,
                            shadow,
                            text);
                    }
                }
                DrawRotatedText(
                    drawList,
                    ImGui::GetFont(),
                    labelFontSize,
                    center,
                    size,
                    labelAngle,
                    drawColor,
                    text);
            };
            drawText(primaryCenter, primarySize, textColor, linkText.primary.c_str());
            if (labelLineCount > 1) {
                const ImU32 secondaryColor =
                    linkText.attention == EditorNodeGraph::WireReadout::Attention::Error
                        ? errorColor
                        : linkText.attention == EditorNodeGraph::WireReadout::Attention::Warning
                            ? warningColor
                            : textColor;
                drawText(
                    secondaryCenter,
                    secondarySize,
                    secondaryColor,
                    linkText.secondary.c_str());
            }
        };
        auto drawDelayedWireDetail = [&]() {
            if (hovered && Stack::Ui::HoverHintsEnabled() && DetailCardDelayElapsed("link:" + animationKey)) {
                DrawSemanticLinkInspection(m_ActiveEditor, link, labelCenter);
            }
        };

        const float keyboardOpacity = m_KeyboardInsertion ? KeyboardWireOpacity(link) : 1.f;
        if (graphStyle.enabled) {
            const float handle = ResolveLinkHandle(p1, p2, straightLinks);
            const ImVec2 c1(p1.x + handle, p1.y);
            const ImVec2 c2(p2.x - handle, p2.y);
            ImVec4 linkColor = LinkColorVec(visualStyle, graphStyle);
            if (emphasis > 0.001f) {
                const ImVec4 emphasisColor = selected ? graphStyle.text : graphStyle.spotlightHalo;
                linkColor = WithAlpha(
                    BlendColor(linkColor, emphasisColor, selected ? (0.18f + emphasis * 0.12f) : (0.08f + emphasis * 0.16f)),
                    std::clamp(linkColor.w + emphasis * 0.10f, 0.0f, 1.0f));
            }

            linkColor.w *= keyboardOpacity;
            DrawLinkStrokeWithEdgeFade(
                drawList,
                p1,
                c1,
                c2,
                p2,
                ColorWithAlpha(graphStyle.linkUnderlay, keyboardOpacity * (0.48f + emphasis * (selected ? 0.34f : 0.22f))),
                (4.6f + emphasis * (selected ? 2.8f : 1.6f)) * thicknessScale,
                visualStyle.dotted,
                straightLinks,
                fadeMin,
                fadeMax,
                edgeFadeDistance,
                gapStartT,
                gapEndT, &strokeSamples);
            if (emphasis > 0.01f) {
                DrawLinkStrokeWithEdgeFade(
                    drawList,
                    p1,
                    c1,
                    c2,
                    p2,
                    ColorWithAlpha(selected ? graphStyle.selected : graphStyle.spotlightHalo, selected ? (0.34f + emphasis * 0.30f) : (0.14f + emphasis * 0.22f)),
                    (3.2f + emphasis * (selected ? 2.0f : 1.45f)) * thicknessScale,
                    visualStyle.dotted,
                    straightLinks,
                    fadeMin,
                    fadeMax,
                    edgeFadeDistance,
                    gapStartT,
                    gapEndT, &strokeSamples);
            }
            DrawLinkStrokeWithEdgeFade(
                drawList,
                p1,
                c1,
                c2,
                p2,
                ColorToU32(linkColor),
                (2.35f + emphasis * (selected ? 1.15f : 0.80f)) * thicknessScale,
                visualStyle.dotted,
                straightLinks,
                fadeMin,
                fadeMax,
                edgeFadeDistance,
                gapStartT,
                gapEndT, &strokeSamples);
            if (selected) {
                DrawLinkStrokeWithEdgeFade(
                    drawList,
                    p1,
                    c1,
                    c2,
                    p2,
                    ColorWithAlpha(graphStyle.text, 0.44f),
                    std::max(1.0f, 1.05f * thicknessScale),
                    visualStyle.dotted,
                    straightLinks,
                    fadeMin,
                    fadeMax,
                    edgeFadeDistance,
                    gapStartT,
                    gapEndT, &strokeSamples);
            }
            drawConnectionLabels(ColorToU32(linkColor));
            drawDelayedWireDetail();
            continue;
        }

        const float handle = LinkBezierHandle(p1, p2);
        DrawLinkStrokeWithEdgeFade(
            drawList,
            p1,
            ImVec2(p1.x + handle, p1.y),
            ImVec2(p2.x - handle, p2.y),
            p2,
            keyboardOpacity == 1.f ? LinkColorClassic(visualStyle, selected) :
                ColorToU32(WithAlpha(ImGui::ColorConvertU32ToFloat4(LinkColorClassic(visualStyle, selected)), keyboardOpacity)),
            (3.0f + emphasis * (selected ? 1.5f : 0.9f)) * thicknessScale,
            visualStyle.dotted,
            straightLinks,
            fadeMin,
            fadeMax,
            edgeFadeDistance,
            gapStartT,
            gapEndT, &strokeSamples);
        drawConnectionLabels(LinkColorClassic(visualStyle, selected));
        drawDelayedWireDetail();
    }
    if (!m_MiddlePanCaptureActive && IsGraphCanvasHovered()) {
        CacheLinkHitTest(
            graph,
            ToGraphVec2(ImGui::GetMousePos()),
            hoveredLink);
    }
    PruneAnimatedState(m_LinkEmphasisAnim, activeLinkKeys);
}

void EditorNodeGraphUI::RenderPendingOutputLinkDrag(
    EditorModule* editor,
    const EditorNodeGraph::Graph& graph,
    const SocketHit& hoveredInput) {
    const EditorNodeGraph::Node* from = graph.FindNode(m_DragOutputNodeId);
    if (!from) {
        return;
    }

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const StackAppearance::AppearanceManager* appearance = editor ? editor->GetAppearance() : nullptr;
    const bool wallpaperSurfaces = appearance && appearance->GetSeamlessSurfaceStylingEnabled();
    const ImVec2 fadeMin(m_CanvasMin.x, m_CanvasMin.y);
    const ImVec2 fadeMax(m_CanvasMax.x, m_CanvasMax.y);
    const float edgeFadeDistance = wallpaperSurfaces ? 132.0f : 0.0f;
    const bool hoveredInputConnectable = hoveredInput.IsValid() &&
        CanPreviewConnection(graph, m_DragOutputNodeId, m_DragOutputSocketId, hoveredInput.nodeId, hoveredInput.socketId);
    const float dragPulse = GraphReducedMotion() ? 0.5f :
        0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 8.5f);
    LinkVisualStyle visualStyle = ResolveLinkVisualStyle(graph, m_DragOutputNodeId, m_DragOutputSocketId,
        hoveredInputConnectable ? hoveredInput.nodeId : 0,
        hoveredInputConnectable ? hoveredInput.socketId : std::string{}, editor);
    if (from->rawLayerOwnerId == Stack::Project::kRawPreparedSourceGraph && m_DragOutputSocketId == "imageOut")
        visualStyle.kind = LinkVisualKind::DenoiseRgb;
    if (!GraphDottedMaskLinksEnabled(editor)) {
        visualStyle.dotted = false;
    }
    const bool straightLinks = GraphStraightLinksEnabled(editor);
    const GraphStyleTokens graphStyle = BuildGraphStyleTokens(editor);
    ImVec2 sourcePin = ToImVec2(OutputPinScreenPos(*from, m_DragOutputSocketId));
    if(m_CompoundEntryDragOutput>=0 && std::size_t(m_CompoundEntryDragOutput)<m_CompoundEntryRows.size()) {
        const auto& row=m_CompoundEntryRows[m_CompoundEntryDragOutput];
        if(row.source==m_DragOutputNodeId && row.sourceSocket==m_DragOutputSocketId)sourcePin=row.output;
    }
    ImVec2 p1 = sourcePin;
    ImVec2 p2 = ImGui::GetMousePos();
    if (hoveredInputConnectable) if (const auto* target=graph.FindNode(hoveredInput.nodeId))
        p2=ToImVec2(InputPinScreenPos(*target,hoveredInput.socketId));
    if(hoveredInputConnectable && m_CompoundEntryDragInput>=0 && std::size_t(m_CompoundEntryDragInput)<m_CompoundEntryRows.size()) {
        const auto& row=m_CompoundEntryRows[m_CompoundEntryDragInput];
        if(row.target==hoveredInput.nodeId && row.socket==hoveredInput.socketId)p2=row.input;
    }
    const float handle = ResolveLinkHandle(p1, p2, straightLinks);
    const ImU32 dragColor = graphStyle.enabled
        ? ColorToU32(LinkColorVec(visualStyle, graphStyle))
        : LinkColorClassic(visualStyle, false);
    DrawLinkStrokeWithEdgeFade(
        drawList,
        p1,
        ImVec2(p1.x + handle, p1.y),
        ImVec2(p2.x - handle, p2.y),
        p2,
        dragColor,
        (hoveredInputConnectable
            ? (2.8f + dragPulse * 0.45f)
            : 2.5f) * NodeUiScaleFromZoom(m_Zoom),
        visualStyle.dotted,
        straightLinks,
        fadeMin,
        fadeMax,
        edgeFadeDistance);
    drawList->AddCircleFilled(
        sourcePin,
        NodePinRadius() * (1.15f + dragPulse * 0.10f),
        graphStyle.enabled
            ? ColorWithAlpha(graphStyle.selected, 0.32f + dragPulse * 0.12f)
            : ApplyStyleAlpha(IM_COL32(220, 232, 242, 165)),
        18);
    if (hoveredInputConnectable) {
        // The hovered visual endpoint may be a compound gateway, not its node.
        drawList->AddCircle(
            p2,
            NodePinRadius() * (1.55f + dragPulse * 0.24f),
            graphStyle.enabled
                ? ColorWithAlpha(graphStyle.selected, 0.46f + dragPulse * 0.18f)
                : ApplyStyleAlpha(IM_COL32(220, 232, 242, 220)),
            22,
            1.2f * NodeUiScaleFromZoom(m_Zoom));
    }
}

void EditorNodeGraphUI::RenderPendingInputLinkDrag(
    EditorModule* editor,
    const EditorNodeGraph::Graph& graph,
    const SocketHit& hoveredOutput) {
    const EditorNodeGraph::Node* to = graph.FindNode(m_DragInputNodeId);
    if (!to) {
        return;
    }

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const StackAppearance::AppearanceManager* appearance = editor ? editor->GetAppearance() : nullptr;
    const bool wallpaperSurfaces = appearance && appearance->GetSeamlessSurfaceStylingEnabled();
    const ImVec2 fadeMin(m_CanvasMin.x, m_CanvasMin.y);
    const ImVec2 fadeMax(m_CanvasMax.x, m_CanvasMax.y);
    const float edgeFadeDistance = wallpaperSurfaces ? 132.0f : 0.0f;
    const bool hoveredOutputConnectable = hoveredOutput.IsValid() &&
        CanPreviewConnection(graph, hoveredOutput.nodeId, hoveredOutput.socketId, m_DragInputNodeId, m_DragInputSocketId);
    const float dragPulse = GraphReducedMotion() ? 0.5f :
        0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 8.5f);
    LinkVisualStyle visualStyle = hoveredOutputConnectable
        ? ResolveLinkVisualStyle(graph, hoveredOutput.nodeId, hoveredOutput.socketId, m_DragInputNodeId, m_DragInputSocketId, editor)
        : LinkVisualStyle{};
    if (to->rawLayerOwnerId == Stack::Project::kRawPreparedSourceGraph && m_DragInputSocketId == "imageIn")
        visualStyle.kind = LinkVisualKind::DenoiseRgb;
    if (!GraphDottedMaskLinksEnabled(editor)) {
        visualStyle.dotted = false;
    }
    const bool straightLinks = GraphStraightLinksEnabled(editor);
    const GraphStyleTokens graphStyle = BuildGraphStyleTokens(editor);
    ImVec2 p1 = ImGui::GetMousePos();
    if (hoveredOutputConnectable) if (const auto* source=graph.FindNode(hoveredOutput.nodeId))
        p1=ToImVec2(OutputPinScreenPos(*source,hoveredOutput.socketId));
    if(hoveredOutputConnectable && m_CompoundEntryDragOutput>=0 && std::size_t(m_CompoundEntryDragOutput)<m_CompoundEntryRows.size()) {
        const auto& row=m_CompoundEntryRows[m_CompoundEntryDragOutput];
        if(row.source==hoveredOutput.nodeId && row.sourceSocket==hoveredOutput.socketId)p1=row.output;
    }
    ImVec2 targetPin = ToImVec2(InputPinScreenPos(*to, m_DragInputSocketId));
    if(m_CompoundEntryDragInput>=0 && std::size_t(m_CompoundEntryDragInput)<m_CompoundEntryRows.size()) {
        const auto& row=m_CompoundEntryRows[m_CompoundEntryDragInput];
        if(row.target==m_DragInputNodeId && row.socket==m_DragInputSocketId)targetPin=row.input;
    }
    ImVec2 p2 = targetPin;
    const float handle = ResolveLinkHandle(p1, p2, straightLinks);
    const ImU32 dragColor = graphStyle.enabled
        ? ColorToU32(LinkColorVec(visualStyle, graphStyle))
        : LinkColorClassic(visualStyle, false);
    DrawLinkStrokeWithEdgeFade(
        drawList,
        p1,
        ImVec2(p1.x + handle, p1.y),
        ImVec2(p2.x - handle, p2.y),
        p2,
        dragColor,
        (hoveredOutputConnectable
            ? (2.8f + dragPulse * 0.45f)
            : 2.5f) * NodeUiScaleFromZoom(m_Zoom),
        visualStyle.dotted,
        straightLinks,
        fadeMin,
        fadeMax,
        edgeFadeDistance);
    drawList->AddCircleFilled(
        targetPin,
        NodePinRadius() * (1.15f + dragPulse * 0.10f),
        graphStyle.enabled
            ? ColorWithAlpha(graphStyle.selected, 0.32f + dragPulse * 0.12f)
            : ApplyStyleAlpha(IM_COL32(220, 232, 242, 165)),
        18);
    if (hoveredOutputConnectable) {
        // Share the stroke's resolved node or gateway endpoint with its ring.
        drawList->AddCircle(
            p1,
            NodePinRadius() * (1.55f + dragPulse * 0.24f),
            graphStyle.enabled
                ? ColorWithAlpha(graphStyle.selected, 0.46f + dragPulse * 0.18f)
                : ApplyStyleAlpha(IM_COL32(220, 232, 242, 220)),
            22,
            1.2f * NodeUiScaleFromZoom(m_Zoom));
    }
}

void EditorNodeGraphUI::RenderGroups(EditorModule* editor, EditorNodeGraph::Graph& graph) {
    // A hidden canvas can miss the rename input's deactivation while history
    // removes its group. Release only our retained gate, not another input's ID.
    if (m_EditingGroupId > 0 && !graph.FindGroup(m_EditingGroupId)) {
        m_EditingGroupId = -1;
    }
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const GraphStyleTokens graphStyle = BuildGraphStyleTokens(editor);
    const float deltaTime = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.05f);
    std::unordered_set<int> activeGroupIds;
    activeGroupIds.reserve(graph.GetGroups().size());
    auto& groups = graph.GetGroups();
    const ImVec2 canvasMin(m_CanvasMin.x, m_CanvasMin.y);
    const ImVec2 canvasMax(m_CanvasMax.x, m_CanvasMax.y);
    const float groupCullMargin = std::clamp(
        std::min(m_CanvasMax.x - m_CanvasMin.x, m_CanvasMax.y - m_CanvasMin.y) * 0.35f,
        180.0f,
        560.0f);

    for (auto& group : groups) {
        if(!LayoutGroupVisible(group.id))continue;
        const auto displayed=DisplayGroupRect(group);
        ImVec2 minPos = ToImVec2(GraphToScreen(displayed.min));
        ImVec2 maxPos = ToImVec2(GraphToScreen(displayed.max));

        float rounding = 8.0f * m_Zoom;

        bool isHovered = (m_HoveredGroupId == group.id);
        bool isEditing = (m_EditingGroupId == group.id);
        bool isDragged = (m_DragGroupId == group.id);
        bool isResized = (m_ResizingGroupId == group.id);
        if (!isHovered &&
            !isEditing &&
            !isDragged &&
            !isResized &&
            !RectOverlapsExpandedCanvas(minPos, maxPos, canvasMin, canvasMax, groupCullMargin)) {
            continue;
        }
        activeGroupIds.insert(group.id);
        const float emphasis = UpdateAnimatedState(
            m_GroupEmphasisAnim,
            group.id,
            (isDragged || isResized) ? 1.0f : (isHovered ? 0.65f : 0.0f),
            deltaTime,
            16.0f,
            10.0f);

        ImU32 bgColor;
        ImU32 borderColor;
        ImU32 headerColor;

        if (graphStyle.enabled) {
            const float activeBoost = 0.10f * emphasis + ((isDragged || isResized) ? 0.18f : 0.0f);
            bgColor = ColorWithAlpha(graphStyle.groupFill, graphStyle.groupFill.w + activeBoost);
            borderColor = ColorWithAlpha(
                isDragged || isResized ? graphStyle.selected : BlendColor(graphStyle.groupBorder, graphStyle.spotlightHalo, emphasis * 0.28f),
                (isDragged || isResized) ? 0.92f : (graphStyle.groupBorder.w + emphasis * 0.26f));
            headerColor = ColorWithAlpha(graphStyle.groupHeader, graphStyle.groupHeader.w + activeBoost);
        } else if (isDragged || isResized) {
            bgColor = ApplyStyleAlpha(IM_COL32(24, 30, 48, 140));
            borderColor = ApplyStyleAlpha(IM_COL32(90, 160, 255, 230));
            headerColor = ApplyStyleAlpha(IM_COL32(42, 54, 80, 240));
        } else {
            bgColor = ApplyStyleAlpha(IM_COL32(18, 22, 33, 90));
            borderColor = ApplyStyleAlpha(IM_COL32(66, 120, 180, 120));
            headerColor = ApplyStyleAlpha(IM_COL32(32, 40, 56, 190));
        }

        drawList->AddRectFilled(minPos, maxPos, bgColor, rounding);

        ImVec2 headerMin = minPos;
        ImVec2 headerMax = ImVec2(maxPos.x, minPos.y + 28.0f * m_Zoom);
        drawList->AddRectFilled(headerMin, headerMax, headerColor, rounding, ImDrawFlags_RoundCornersTop);

        drawList->AddRect(
            minPos,
            maxPos,
            borderColor,
            rounding,
            0,
            2.0f * m_Zoom);

        if (!group.compoundBoundary.is_object() && (isHovered || isResized || emphasis > 0.20f)) {
            drawList->AddTriangleFilled(
                ImVec2(maxPos.x - 4.0f * m_Zoom, maxPos.y - 12.0f * m_Zoom),
                ImVec2(maxPos.x - 12.0f * m_Zoom, maxPos.y - 4.0f * m_Zoom),
                ImVec2(maxPos.x - 4.0f * m_Zoom, maxPos.y - 4.0f * m_Zoom),
                borderColor);
        }

        if (isEditing) {
            ImGui::PushID(group.id);

            float inputWidth = std::max(1.f,maxPos.x-minPos.x-16.f*m_Zoom);

            ImGui::SetCursorScreenPos(ImVec2(minPos.x + 8.0f * m_Zoom, minPos.y + 4.0f * m_Zoom));
            ImGui::SetNextItemWidth(inputWidth);

            ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, graphStyle.enabled ? ColorToU32(graphStyle.text) : IM_COL32(255, 255, 255, 255));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));

            if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive()) {
                ImGui::SetKeyboardFocusHere();
            }

            const bool cancelRename = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
            if (ImGui::InputText("##rename", m_GroupRenameBuffer, sizeof(m_GroupRenameBuffer), ImGuiInputTextFlags_EnterReturnsTrue) && !cancelRename) {
                if (group.title != m_GroupRenameBuffer) {
                    group.title = m_GroupRenameBuffer;
                    editor->MarkGraphEdited(-1, false);
                }
                m_EditingGroupId = -1;
            }

            if (ImGui::IsItemDeactivated()) {
                if (!cancelRename && ImGui::IsItemDeactivatedAfterEdit() && group.title != m_GroupRenameBuffer) {
                    group.title = m_GroupRenameBuffer;
                    editor->MarkGraphEdited(-1, false);
                }
                m_EditingGroupId = -1;
            }
            if (cancelRename) m_EditingGroupId = -1;

            ImGui::PopStyleVar();
            ImGui::PopStyleColor(3);
            ImGui::PopID();
        } else {
            ImVec2 textPos = ImVec2(minPos.x + 8.0f * m_Zoom, minPos.y + 6.0f * m_Zoom);
            float titleFontSize = ImGui::GetFontSize() * m_Zoom;
            const ImVec4 titleClip(minPos.x + 8.0f * m_Zoom, minPos.y,
                maxPos.x - 8.0f * m_Zoom, headerMax.y);
            drawList->AddText(
                ImGui::GetFont(),
                titleFontSize,
                textPos,
                graphStyle.enabled ? ColorWithAlpha(graphStyle.text, 0.86f) : ApplyStyleAlpha(IM_COL32(255, 255, 255, 220)),
                group.title.c_str(), nullptr, 0.0f, &titleClip);
        }
    }
    PruneAnimatedState(m_GroupEmphasisAnim, activeGroupIds);
    PrepareCompoundEntries(graph);
}
