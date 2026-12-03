#include "GalleryJobAdmission.h"
#include "Async/TaskGroup.h"
#include "App/PlatformHelpers.h"
#include <imgui.h>
#include "Notifications/Notifier.h"
#include "OnlineDenoise/OnlineDenoiseModels.h"
#include "Raw/Bracketing/Processor.h"
#include "Raw/Bracketing/CaptureWarnings.h"
#include "Raw/RawCaptureCompatibility.h"
#include "Raw/RawTechnicalEvidence.h"
#include "Utils/HashUtils.h"
#include <array>
#include <fstream>
#include <limits>
#include <thread>
#include <map>
#include <unordered_map>
#include "Raw/RawLoader.h"
#include "Renderer/GpuMemoryBudget.h"

#include <algorithm>

namespace Stack::App {
using namespace std::chrono;
namespace capacity = BurstEngine::QueueCapacity;

namespace {
// Equality here is only a reason to verify the complete files. A sample
// collision can never exclude a capture or establish its identity.
std::optional<std::size_t> SampleOriginal(const std::filesystem::path& path, std::uintmax_t size) {
    std::array<unsigned char,4096> bytes{};
    const auto length = static_cast<std::streamsize>(std::min<std::uintmax_t>(size,bytes.size()));
    std::ifstream input(path,std::ios::binary);
    if (!input || !length || size > static_cast<std::uintmax_t>(std::numeric_limits<std::streamoff>::max()))
        return std::nullopt;
    const auto last = static_cast<std::streamoff>(size) - length;
    std::size_t hash = 0;
    std::streamoff previous = -1;
    for (const auto offset : std::array<std::streamoff,3>{0,last / 2,last}) {
        if (offset == previous) continue;
        input.seekg(offset);
        if (!input.read(reinterpret_cast<char*>(bytes.data()),length)) return std::nullopt;
        StackHash::HashCombine(hash, StackHash::HashBytes(bytes.data(),static_cast<std::size_t>(length)));
        previous = offset;
    }
    return hash;
}

void CheckCaptures(const std::vector<std::filesystem::path>& captures, GalleryWork::Dimensions& result,
    const std::shared_ptr<std::atomic_bool>& canceled) {
    std::vector<Raw::Bracketing::CaptureTimeAndLens> metadata(captures.size());
    std::map<std::uintmax_t,std::vector<std::size_t>> sameSize;
    std::optional<Project::RawCaptureCompatibilitySummary> reference;
    for (std::size_t i = 0; i < captures.size(); ++i) {
        if (*canceled) return;
        Raw::RawMetadata raw;
        if (!Raw::RawLoader::LoadMetadata(captures[i].u8string(), raw)) {
            result.issues.push_back({i, "The camera RAW header could not be read.", true});
            continue;
        }
        result.width = std::max({result.width,raw.rawWidth,raw.visibleWidth});
        result.height = std::max({result.height,raw.rawHeight,raw.visibleHeight});
        if (captures.size() == 1) return;
        auto candidate = Project::BuildRawCaptureCompatibilitySummary(raw);
        metadata[i] = {candidate.captureTimestamp,candidate.focalLengthMm};
        std::string reason = candidate.rejectionReason;
        if (reason.empty() && reference) {
            const int candidateOrientation = std::max(candidate.orientation,1);
            const int referenceOrientation = std::max(reference->orientation,1);
            if (candidateOrientation != referenceOrientation) {
                result.issues.push_back({i,"The orientation tag differs. Merging all will match the reference orientation.",false});
                result.orientationOverrides[candidate.orientation] = referenceOrientation;
            }
            candidate.orientation = reference->orientation;
            Project::AreHdrCapturesStructurallyCompatible(*reference,candidate,&reason);
        }
        if (!reason.empty()) result.issues.push_back({i,std::move(reason),true});
        else if (!reference) reference = candidate;
        std::error_code ec;
        const auto size = std::filesystem::file_size(captures[i],ec);
        if (!ec) sameSize[size].push_back(i);
    }
    for (const auto& [size,members] : sameSize) {
        if (members.size() < 2) continue;
        // Uncompressed camera files often have the same length. Bound the
        // first pass to three small reads per candidate, even for large RAWs.
        std::unordered_map<std::size_t,std::vector<std::size_t>> samples;
        for (const auto index : members) {
            if (*canceled) return;
            const auto sample = SampleOriginal(captures[index],size);
            if (sample) samples[*sample].push_back(index);
            else result.issues.push_back({index,"Could not read this original to check for identical copies.",true});
        }
        for (const auto& bucket : samples) {
            if (bucket.second.size() < 2) continue;
            std::unordered_map<std::string,std::size_t> identities;
            for (const auto index : bucket.second) {
                if (*canceled) return;
                const auto id = RawEvidence::ComputeSourceIdentity(captures[index],[&]{return canceled->load();});
                if (!id.valid) result.issues.push_back({index,"Could not verify the original file contents.",true});
                else {
                    const auto prior = identities.emplace(id.sha256,index);
                    if (!prior.second) result.issues.push_back({index,"Identical to " +
                        captures[prior.first->second].filename().u8string() + ".",true});
                }
            }
        }
    }
    Raw::Bracketing::FindCaptureWarnings(metadata, [&](auto index, auto ref, const char* message) {
        result.issues.push_back({index,std::string(message) + " Reference: " + captures[ref].filename().u8string(),false});
    });
}
}

void GalleryJobAdmission::RequestReview(const std::shared_ptr<GalleryWork>& job,
    const Notifications::Notifier& notifier) {
    using namespace Notifications;
    NoticeSpec notice;
    notice.title = "Review selected captures";
    notice.message = "Check these originals before merging the selected set.";
    notice.severity = Severity::Warning;
    notice.foreground = true;
    notice.dialogSize = DialogSize::Large;
    std::vector<bool> flagged(job->captureCount);
    bool hard = false;
    for (const auto& issue : job->dimensions->issues) {
        flagged[issue.index] = true;
        hard |= issue.incompatible;
        notice.items.push_back({job->captures[issue.index].u8string(),issue.reason});
    }
    const std::weak_ptr<GalleryWork> weak = job;
    notice.customBody = [weak,notifier] {
        const auto pending = weak.lock();
        if (!pending || !ImGui::CollapsingHeader("Inspect originals")) return;
        // Keep the decision open while the user locates any source or reference.
        ImGui::TextUnformatted("Select a file to show it in Explorer.");
        ImGui::BeginChild("##review-originals", ImVec2(0,ImGui::GetTextLineHeightWithSpacing()*5.f));
        ImGuiListClipper rows;
        rows.Begin(static_cast<int>(pending->captures.size()));
        while (rows.Step()) for (int i=rows.DisplayStart;i<rows.DisplayEnd;++i) {
            ImGui::PushID(i);
            const auto& path = pending->captures[static_cast<std::size_t>(i)];
            if (ImGui::Selectable(path.filename().u8string().c_str())) {
                std::string error;
                if (!PlatformHelpers::RevealPathInExplorer(path,&error))
                    notifier.Error(error.empty() ? "Could not show this original in Explorer." : error);
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
    };
    const auto action = [&](const char* label, GalleryWork::Review result) {
        ActionSpec item;
        item.label = label;
        item.safeCancel = result == GalleryWork::Review::Cancel;
        item.canInvoke = [weak] { return !weak.expired(); };
        item.invoke = [weak,result] {
            if (const auto pending = weak.lock()) pending->review = result;
            return ActionResult::Success();
        };
        notice.actions.push_back(std::move(item));
    };
    if (!hard) action("Merge all selected",GalleryWork::Review::Keep);
    if (std::count(flagged.begin(),flagged.end(),false) >= 2)
        action("Remove flagged and merge",GalleryWork::Review::Remove);
    action("Cancel",GalleryWork::Review::Cancel);
    job->review = GalleryWork::Review::Asked;
    if (!notifier.RequestDecision(std::move(notice))) job->review = GalleryWork::Review::Cancel;
}

GalleryJobAdmission::Result GalleryJobAdmission::Try(const std::shared_ptr<GalleryWork>& job,
    Async::TaskGroup& tasks, std::string& error) {
    if (job->workers) return Result::Ready;
    const auto now = steady_clock::now();
    if (now < job->retryAt) return Result::Waiting;
    job->retryAt = now + milliseconds(240);
    if (job->modelApproval) {
        using Approval = RawWorkspace::GalleryModelApproval::State;
        if (job->modelApproval->state == Approval::Waiting) return Result::Waiting;
        if (job->modelApproval->state == Approval::Canceled) return Result::Failed;
        job->modelApproval.reset();
    }
    if (!job->dimensions) {
        job->dimensions = std::make_shared<GalleryWork::Dimensions>();
        if (!tasks.Submit("Reading capture dimensions", [dims=job->dimensions, captures=job->captures, cancel=job->canceled] {
            try { CheckCaptures(captures,*dims,cancel); }
            catch (...) { dims->issues.push_back({0,"Could not check the complete set of originals.",true}); }
            dims->ready = true;
        })) {
            error = "Could not schedule the capture header check.";
            return Result::Failed;
        }
    }
    if (!job->dimensions->ready) return Result::Waiting;
    if (!job->dimensions->issues.empty() && job->review != GalleryWork::Review::Keep) {
        if (job->captureCount == 1) {
            error = job->dimensions->issues.front().reason;
            return Result::Failed;
        }
        return Result::Review;
    }
    if (!capacity_ || (capacity_->ready && capacity_->considered &&
            now - capacity_->completedAt >= milliseconds(450))) {
        capacity_ = std::make_shared<Capacity>();
        if (!tasks.Submit("Checking processing capacity", [sample=capacity_, cpu=cpu_] {
            try {
                sample->cpu = cpu->Sample();
                if (sample->cpu.sampling) {
                    // A cold CPU monitor needs a fresh pair of counters. Collect
                    // the pair on its worker even if the minimized UI ticks slowly.
                    std::this_thread::sleep_for(milliseconds(200));
                    sample->cpu = cpu->Sample();
                }
                sample->host = Raw::Mfd::QueryPhysicalMemorySnapshot();
                sample->graphics = Renderer::QueryGpuMemoryBudget();
            } catch (...) {}
            sample->completedAt = steady_clock::now();
            sample->ready = true;
        })) {
            capacity_.reset();
            error = "Could not schedule a check of available memory.";
            return Result::Failed;
        }
    }
    if (!capacity_->ready) return Result::Waiting;
    capacity_->considered = true;
    const auto width = job->dimensions->width, height = job->dimensions->height;
    if (width <= 0 || height <= 0) {
        error = "Could not read the RAW dimensions for " + job->captures.front().filename().u8string() + ".";
        return Result::Failed;
    }

    std::uint64_t hostReserved=0, graphicsReserved=0;
    unsigned cpuReserved=0;
    bool denoiseActive=false, directMlActive=false;
    active_.erase(std::remove_if(active_.begin(), active_.end(), [&](const auto& reference) {
        const auto active = reference.lock();
        if (!active || !active->workers) return true;
        hostReserved += active->hostBytes;
        graphicsReserved += active->graphicsBytes;
        cpuReserved += active->workers;
        if (!active->denoiseModel.empty()) {
            denoiseActive = true;
            directMlActive |= active->graphicsBytes != 0;
        }
        return false;
    }), active_.end());
    const auto available = capacity::HostBytes(capacity_->host, hostReserved);
    const bool denoise = job->captureCount == 1;
    const auto* model = denoise ? OnlineDenoise::FindOnlineModel(job->denoiseModel) : nullptr;
    const auto required = [&](unsigned workers) -> std::uint64_t {
        // Use the pinned model's worker arena and per-pixel source/preview storage.
        if (denoise) {
            const auto fixed = (!model || model->fixedExtent ? 1536ull : 1024ull) * capacity::MiB;
            const auto pixels = std::uint64_t(width) * unsigned(height);
            return pixels > (UINT64_MAX-fixed)/88 ? UINT64_MAX : fixed + pixels*88;
        }
        return std::max({job->minimumHostBytes, 512*capacity::MiB, Raw::Bracketing::EstimateBracketingPeakResidentBytes(
            width, height, job->captureCount, job->captureCount, workers, true)});
    };
    const auto minimum = required(1);
    if (capacity_->host.valid && minimum > capacity::MaximumHostBytes(capacity_->host)) {
        error = "This job needs more working memory than this computer can provide (" +
            std::to_string(minimum/capacity::MiB) + " MiB estimated).";
        return Result::Failed;
    }
    if (minimum > available) return Result::Waiting;
    // The inference client owns a single model session. A DirectML session
    // also shares its adapter with merge registration and the interactive UI.
    const bool directMl = denoise && (!model || model->provider == OnlineDenoise::ModelProvider::DirectML);
    if ((denoise && denoiseActive) || (directMl && graphicsReserved) || (!denoise && directMlActive))
        return Result::Waiting;
    const auto cpu = capacity_->cpu.AvailableWorkers(cpuReserved);
    if (!cpu) return Result::Waiting;
    unsigned workers = denoise ? 1u : std::min(cpu, std::max(1u, (capacity_->cpu.processors-1)/2));
    if (job->retryWorkerLimit) workers = std::min(workers, job->retryWorkerLimit);
    while (workers > 1 && required(workers) > available) --workers;
    const auto host = required(workers);
    const auto graphics = denoise && model && model->provider == OnlineDenoise::ModelProvider::Cpu
        ? capacity::GraphicsAdmission{true,0} : capacity::Graphics(capacity_->graphics, host, graphicsReserved);
    if (!graphics.fits) return Result::Waiting;
    job->workers = workers;
    job->hostBytes = host;
    job->graphicsBytes = graphics.reservation;
    active_.emplace_back(job);
    return Result::Ready;
}

RawWorkspace::GalleryMemoryGrant GalleryJobAdmission::Readmit(const std::shared_ptr<GalleryWork>& job,
    std::uint64_t minimumHostBytes, Async::TaskGroup& tasks) {
    RawWorkspace::GalleryMemoryGrant grant;
    if (job->workers) {
        // The worker has exited. Return all execution reservations immediately;
        // the same job still owns the original captures and their visibility.
        job->retryWorkerLimit = job->workers;
        job->workers = 0;
        job->hostBytes = job->graphicsBytes = 0;
        job->minimumHostBytes = minimumHostBytes;
        job->retryAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        return grant;
    }
    if (Try(job,tasks,grant.error) == Result::Ready) {
        grant.hostBytes = job->hostBytes;
        grant.workers = job->workers;
    }
    return grant;
}
}
