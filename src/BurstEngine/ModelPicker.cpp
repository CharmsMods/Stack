#include "ModelPicker.h"
#include "AlignmentModelInstall.h"
#include "WindowSession.h"
#include "WindowStyle.h"
#include "Async/TaskSystem.h"
#include "OnlineDenoise/Inference.h"
#include "OnlineDenoise/OnlineDenoiseModels.h"
#include "Raw/RawGalleryInputPolicy.h"
#include <algorithm>
#include <atomic>

namespace Stack::BurstEngine {
namespace {
using namespace OnlineDenoise;
constexpr char denoisePopup[] = "Single-image denoise";
constexpr char alignmentPopup[] = "Burst alignment model";

bool BeginModelPopup(const char* name)
{
    if (!ImGui::IsPopupOpen(name)) return false;
    const auto viewport = ImGui::GetMainViewport()->WorkSize;
    const float width = std::min(ImGui::GetFontSize() * 27.f, viewport.x - 16.f);
    ImGui::SetNextWindowSizeConstraints({width, 0}, {width, viewport.y - 16.f});
    return ImGui::BeginPopup(name);
}

enum class InstallAction { None, Download, Cancel, Verify };

InstallAction Installation(const OnlineModelDownloadStatus& status, bool& refresh)
{
    switch (status.state) {
    case DownloadState::Unchecked:
    case DownloadState::Checking:
        ImGui::TextDisabled("Checking local model files…");
        refresh = true;
        break;
    case DownloadState::Downloading:
    case DownloadState::Verifying:
        if (status.state == DownloadState::Downloading) {
            ImGui::Text("Downloading  ·  %.1f / %.1f MB", status.downloaded / 1e6, status.total / 1e6);
            ImGui::ProgressBar(status.total ? static_cast<float>(static_cast<double>(status.downloaded) / status.total)
                                            : 0.f, {-1, ImGui::GetTextLineHeight()}, "");
        } else {
            ImGui::TextUnformatted("Verifying downloaded files…");
        }
        refresh = true;
        if (ImGui::Button("Cancel download")) return InstallAction::Cancel;
        break;
    case DownloadState::Installed:
        ImGui::TextUnformatted("Installed and verified");
        ImGui::SameLine();
        if (ImGui::SmallButton("Verify files")) return InstallAction::Verify;
        break;
    case DownloadState::Missing:
    case DownloadState::Failed:
    case DownloadState::Canceled:
        if (status.state == DownloadState::Missing) ImGui::TextDisabled("Model files are missing.");
        if (status.state == DownloadState::Canceled) ImGui::TextDisabled("Download canceled.");
        if (status.state == DownloadState::Failed) ImGui::TextUnformatted("Model setup failed.");
        if (!status.detail.empty()) ImGui::TextWrapped("%s", status.detail.c_str());
        if (ImGui::Button(status.state == DownloadState::Missing ? "Download model" : "Retry download"))
            return InstallAction::Download;
        ImGui::SameLine();
        if (ImGui::SmallButton("Check files")) return InstallAction::Verify;
        break;
    }
    return InstallAction::None;
}

void InspectWhenOpened(const OnlineModel& model)
{
    const auto state = GetOnlineModelStatus(model).state;
    InspectOnlineModel(model, state == DownloadState::Installed || state == DownloadState::Missing);
}
}

struct ModelPicker::GpuCheck {
    std::atomic<bool> finished{false};
    OnlineDenoise::GpuAdapterStatus result;
};

void ModelPicker::CheckGpu()
{
    gpu_ = std::make_shared<GpuCheck>();
    const std::weak_ptr<GpuCheck> owner = gpu_;
    const bool queued = Async::TaskSystem::Get().Submit("Check denoise GPU", [owner] {
        if (owner.expired()) return;
        OnlineDenoise::GpuAdapterStatus result;
        try {
            result = OnlineDenoise::ProbeGpuAdapter([&] { return owner.expired(); });
        } catch (const std::exception& e) {
            result.error = e.what();
        }
        if (const auto state = owner.lock()) {
            state->result = std::move(result);
            state->finished.store(true, std::memory_order_release);
        }
    });
    if (!queued) {
        gpu_->result.error = "The GPU check could not start.";
        gpu_->finished.store(true, std::memory_order_release);
    }
}

bool ModelPicker::DrawGpu()
{
    if (!gpu_) CheckGpu();
    if (!gpu_->finished.load(std::memory_order_acquire)) {
        checking_ = true;
        ImGui::TextDisabled("Checking the DirectML GPU…");
        return false;
    }
    const auto& result = gpu_->result;
    if (result.available) {
        ImGui::TextWrapped("GPU  ·  %s", result.adapter.c_str());
        return true;
    }
    ImGui::TextWrapped("Processing requires a DirectX 12 GPU with DirectML support.");
    if (!result.error.empty()) ImGui::TextWrapped("%s", result.error.c_str());
    if (ImGui::SmallButton("Check GPU again")) {
        CheckGpu();
        checking_ = true;
    }
    return false;
}

void ModelPicker::Open(const OnlineDenoise::OnlineModel* model)
{
    if (model) InspectWhenOpened(*model);
    ImGui::OpenPopup(denoisePopup);
}

void ModelPicker::OpenDenoise(std::vector<std::filesystem::path> sources)
{
    sources.erase(std::remove_if(sources.begin(), sources.end(), [](const auto& path) {
        return !RawWorkspace::IsGalleryRawPath(path);
    }), sources.end());
    sources_ = std::move(sources);
    retryProject_ = 0;
    pinned_ = nullptr;
    const auto& models = OnlineDenoise::Models();
    if (!selected_ && !models.empty()) selected_ = &models.front();
    Open(selected_);
}

void ModelPicker::OpenRetry(const WindowState& project)
{
    sources_.clear();
    retryProject_ = project.id;
    retryLocation_ = project.options.location;
    pinned_ = OnlineDenoise::FindOnlineModel(project.denoiseModelSha256);
    Open(pinned_);
}

bool ModelPicker::DrawDenoise(WindowSession& session)
{
    if (!BeginModelPopup(denoisePopup)) {
        if (!sources_.empty() && !ImGui::IsPopupOpen(denoisePopup)) sources_.clear();
        return false;
    }
    const OnlineModel* model = retryProject_ ? pinned_ : selected_;
    bool queued = false;
    if (model) {
        ImGui::TextUnformatted("Single-image denoise");
        if (retryProject_) ImGui::TextUnformatted(model->name);
        else {
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##Denoise model", model->name)) {
                for (const auto provider : {ModelProvider::DirectML, ModelProvider::Cpu}) {
                    bool first = true;
                    for (const auto& item : Models()) {
                        if (item.provider != provider) continue;
                        if (first) ImGui::SeparatorText(provider == ModelProvider::DirectML ? "GPU · DirectML" : "CPU");
                        first = false;
                        if (ImGui::Selectable(item.name, model == &item) && model != &item) {
                            selected_ = model = &item;
                            InspectWhenOpened(item);
                        }
                        if (model == &item) ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }
        }
        const bool gpu = model->provider == ModelProvider::DirectML;
        ImGui::TextDisabled("%s  ·  RGB after demosaic  ·  %.1f MB", gpu ? "DirectML" : "CPU", model->bytes / 1e6);
        const bool deviceReady = !gpu || DrawGpu();
        if (ImGui::TreeNode("Model details")) {
            ImGui::TextUnformatted(model->version);
            ImGui::TextWrapped("%s", model->attribution);
            ImGui::TextLinkOpenURL("Model source", model->source);
            ImGui::SameLine();
            ImGui::TextLinkOpenURL(model->license, model->licenseUrl);
            ImGui::TextWrapped("Graph SHA-256  %s", model->sha256);
            ImGui::TreePop();
        }
        ImGui::Separator();
        const auto status = GetOnlineModelStatus(*model);
        const auto install = Installation(status, checking_);
        if (install == InstallAction::Download) checking_ |= DownloadOnlineModel(*model);
        if (install == InstallAction::Cancel) CancelOnlineModelDownload(*model);
        if (install == InstallAction::Verify) { InspectOnlineModel(*model, true); checking_ = true; }
        ImGui::Separator();
        if (sources_.empty() && !retryProject_) {
            ImGui::TextWrapped("Select one or more RAW captures in the gallery to denoise.");
        } else {
            const auto count = retryProject_ ? 1u : sources_.size();
            ImGui::Text("%zu %s  ·  One linear DNG per capture", count, count == 1 ? "capture" : "captures");
            if (retryProject_) {
                ImGui::TextDisabled("%s", retryLocation_ == OutputLocation::NewFolder ? "Save in a new subfolder" : "Save beside the original");
            } else {
                int location = location_ == OutputLocation::NewFolder ? 0 : 1;
                if (ImGui::Combo("Save to", &location, "New subfolder\0Beside originals\0"))
                    location_ = location == 0 ? OutputLocation::NewFolder : OutputLocation::BesideOriginals;
            }
            ImGui::BeginDisabled(!deviceReady || status.state != DownloadState::Installed || install != InstallAction::None ||
                                 (retryProject_ && retryProject_ != session.SelectedId()));
            WindowStyle::PushPrimaryButton();
            if (ImGui::Button(retryProject_ ? "Retry with this model" : "Denoise selected photos")) {
                if (retryProject_) session.RetrySingleImageDenoise();
                else {
                    BatchOptions options;
                    options.location = location_;
                    session.QueueSingleImageDenoise(std::move(sources_), model->sha256, std::move(options));
                }
                ImGui::CloseCurrentPopup();
                queued = true;
            }
            ImGui::PopStyleColor(4);
            ImGui::EndDisabled();
        }
    } else {
        ImGui::TextWrapped("This model version is unavailable in the installed catalog.");
    }
    ImGui::EndPopup();
    return queued;
}

void ModelPicker::DrawAlignment()
{
    if (ImGui::Button("Alignment model…")) {
        AlignmentModelInstall::Inspect(AlignmentModelInstall::GetStatus().state == DownloadState::Missing);
        ImGui::OpenPopup(alignmentPopup);
    }
    if (!BeginModelPopup(alignmentPopup)) return;
    ImGui::TextUnformatted("SEA-RAFT-M");
    ImGui::TextWrapped("Optical flow for AI-assisted alignment of burst captures. Requires an NVIDIA GPU on 64-bit Windows.");
    ImGui::Separator();
    const auto status = AlignmentModelInstall::GetStatus();
    if (status.total && status.state != DownloadState::Downloading)
        ImGui::TextWrapped("Full download including CUDA runtime  ·  %.2f GB", status.total / 1e9);
    const auto action = Installation(status, checking_);
    if (action == InstallAction::Download) checking_ |= AlignmentModelInstall::Download();
    if (action == InstallAction::Verify) { AlignmentModelInstall::Inspect(true); checking_ = true; }
    if (action == InstallAction::Cancel) AlignmentModelInstall::Cancel();
    ImGui::EndPopup();
}
}
