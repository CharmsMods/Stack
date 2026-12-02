#pragma once
#include "LookPreview.h"
#include "WindowRenderer.h"
#include <imgui.h>
#include <set>

namespace Stack::BurstEngine {
class WindowSession;
enum class EditorCurve { Tone, Finish, HighlightColor };
enum class CurveChange { None, Anchors, Shape };
class LookEditor {
public:
    void SetWake(std::function<void()> wake) { worker_.SetWake(std::move(wake)); }
    void Open(const std::filesystem::path& path);
    void PickProject();
    void RequestExport(const std::filesystem::path& manifest) { exportRequest_=manifest; }
    bool Receive(WindowSession&);
    void Hide();
    bool GalleryEditBusy() const { return !galleryPending_.empty() || worker_.Busy(); }
    bool HasCopiedLook() const { return copiedLook_.has_value(); }
    void CopyGalleryLook(const std::filesystem::path&);
    void PasteGalleryLook(const std::vector<std::filesystem::path>&);
    const std::string& GalleryEditStatus() const { return galleryEditStatus_; }
    bool Draw(WindowSession&,WindowRenderer&); // True when a tone is picked on the preview.
    void DrawAdjustments();
    void DrawLookTools();
    bool BoundTo(std::uint64_t id) const { return projectId_==id; }
    bool PendingFor(const std::filesystem::path& path) const { return worker_.PendingFor(path) || galleryPending_.count(path); }
    bool SaveFailedFor(const std::filesystem::path& path) const;
    void Release(const std::filesystem::path& path);
    bool Busy() const { return worker_.Busy(); }
    bool HasPendingOpen() const { return !opening_.empty(); }
    bool Saving() const { return worker_.Saving() || !galleryPending_.empty(); }
    bool SaveFailed() const { return !saveErrors_.empty() || !presetErrors_.empty(); }
    void CancelOperation() { worker_.CancelOperation(); }
    const std::string& OpenError() const { return openError_; }
private:
    void Select(const std::filesystem::path&,std::uint64_t);
    void Render(bool interactive=false);
    void Commit(bool pixelsChanged=true);
    bool DrawControls();
    CurveChange DrawGraph(const std::optional<LookPoint>& sample);
    bool SelectTone(float sceneX);
    std::optional<LookPoint> DrawImage(WindowRenderer&,ImVec2 available);
    void DrawExport(WindowSession&);
    void DrawPreset();
    void Upload(WindowRenderer&);
    LookSettings& Settings() { return document_->looks[static_cast<unsigned>(document_->active)]; }
    const LookSettings& Settings() const { return document_->looks[static_cast<unsigned>(document_->active)]; }
    LookCurve& Curve();
    struct GalleryEdit { std::filesystem::path path; std::optional<LookSettings> paste; };
    std::map<std::uint64_t, GalleryEdit> galleryRequests_;
    std::set<std::filesystem::path> galleryPending_;
    std::optional<LookSettings> copiedLook_;
    std::string galleryEditStatus_;
    void RequestGalleryEdit(const std::filesystem::path&,std::optional<LookSettings>);
    void ApplyGalleryEdit(const GalleryEdit&, LookProject&);
    LookPreview worker_;
    // Small project recipes only. At most one image and its evidence stay resident.
    std::map<std::filesystem::path,std::shared_ptr<LookProject>> docs_;
    std::map<std::filesystem::path,std::uint64_t> projectEdits_;
    std::map<std::filesystem::path,std::string> notices_,saveErrors_,presetErrors_;
    std::filesystem::path manifest_, opening_,exportFolder_,exportRequest_;
    std::string openError_,previewError_;
    std::shared_ptr<LookProject> document_;
    std::shared_ptr<LookFrame> frame_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> image_;
    std::uint64_t projectId_{}, revision_{}, accepted_{}, loadToken_{}, externalToken_{}, externalEdit_{}, editRevision_{};
    bool dirtyTexture_=false, hardware_=false, both_=false, finished_=true, neutralDng_=false, editedDng_=false;
    bool refineOnRelease_=false;
    int exportTarget_=2, sdrFormat_=0, point_=-1, range_=0;
    bool adaptivePreset_=false;
    EditorCurve curve_=EditorCurve::Tone;
    LookTarget target_=LookTarget::Sdr;
    struct GraphCache {
        std::uint64_t edit=~std::uint64_t{};
        float darkX=-1,brightX=-1;
        EditorCurve curve{};
        LookTarget target{};
        LookKind look{};
        std::array<float,97> heights{};
    } graph_;
    std::optional<LookPoint> hovered_;
    ImVec2 curveGrabOffset_{};
};
}
