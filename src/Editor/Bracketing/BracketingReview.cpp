#include "BracketingSession.h"
#include "Async/TaskSystem.h"
#include "BurstEngine/Client.h"
#include "Raw/RawTechnicalEvidence.h"
#include "Renderer/GLHelpers.h"

namespace Stack::Editor {
namespace {
using namespace Raw::Bracketing;
std::string ReviewContext(BracketingRecipe recipe) {
    recipe.reviewMarks.clear();
    // Review crops precede highlight reconstruction.
    recipe.clippedHighlights=ClippedHighlightMode::SmoothWhite;
    return Serialize(recipe).dump();
}
void StartReview(BracketingSession& ui) {
    auto job = std::make_shared<Project::BracketingJob>();
    job->recipeIdentity = ui.reviewContext;
    ui.reviewJob = job;
    ui.reviewMessage.clear();
    const auto recipe = ui.recipe;
    std::vector<BracketingDraftSource> selected;
    for (const auto& group : recipe.groups) {
        for (const auto& frame : group.frames) {
            if (frame.id != recipe.originFrameId && (!group.enabled || !frame.enabled))
                continue;
            const auto source = std::find_if(ui.sources.begin(), ui.sources.end(),
                [&](const auto& candidate) { return candidate.frameId == frame.id; });
            if (source != ui.sources.end()) {
                selected.push_back(*source);
            } else if (const auto stored = ui.sourceHistory.find(frame.id); stored != ui.sourceHistory.end()) {
                selected.push_back(stored->second);
            } else {
                ui.reviewMessage = "Locate the missing reference capture to review this burst.";
                ui.reviewJob.reset();
                return;
            }
        }
    }
    if (!Async::TaskSystem::Get().SubmitHighPriority("Preparing burst review", [job, selected, recipe] {
            try {
                ProcessingRequest request;
                request.recipe = recipe;
                request.preparationOnly = true;
                request.reviewOnly = true;
                request.shouldCancel = [job] { return job->canceled.load(); };
                const auto budget =
                    Raw::Mfd::ResolveMfdProcessingMemoryBudget(0, Raw::Mfd::QueryPhysicalMemorySnapshot());
                if (!budget.valid)
                    throw std::runtime_error(budget.message);
                request.memoryBudgetBytes = budget.budgetBytes;
                request.automaticMemoryBudget = true;
                request.workerCount = ResolveBracketingWorkerCount(budget.budgetBytes);
                for (const auto& s : selected) {
                    if (job->canceled)
                        break;
                    const auto id = RawEvidence::ComputeSourceIdentity(s.path, request.shouldCancel);
                    if (!id.valid)
                        throw std::runtime_error(id.reason);
                    request.sources.push_back(
                        {s.frameId, id.sha256, id.byteSize, s.path, s.path.filename().u8string()});
                }
                auto result = BurstEngine::Process(request);
                // The report owns its pixels. Release the temporary worker session here.
                if (result.analysis && result.analysis->review) {
                    auto a = std::make_shared<BracketingAnalysis>();
                    a->review = result.analysis->review;
                    job->result.analysis = a;
                }
                job->result.message = result.message;
            } catch (const std::exception& e) {
                job->result.message = e.what();
            }
            job->done = true;
        })) {
        ui.reviewJob.reset();
        ui.reviewMessage = "Could not schedule burst review.";
    }
}
} // namespace
bool DrawBurstReview(BracketingSession& ui, bool busy) {
    if (busy && ui.reviewJob)
        ui.reviewJob->canceled = true;
    if (ui.recipe.reconstruction == ReconstructionMode::Panorama || ui.sources.size() < 2)
        return false;
    if (ui.reviewRevision != ui.controlsRevision) {
        ui.reviewRevision = ui.controlsRevision;
        auto key = ReviewContext(ui.recipe);
        if (key != ui.reviewContext) {
            ui.draftReview.reset();
            ui.reviewMessage.clear();
            ui.reviewContext = std::move(key);
            if (ui.reviewJob)
                ui.reviewJob->canceled = true;
        }
    }
    if (ui.reviewJob && ui.reviewJob->done) {
        auto job = std::move(ui.reviewJob);
        if (job->recipeIdentity == ui.reviewContext && !job->canceled) {
            if (job->result.analysis)
                ui.draftReview = job->result.analysis->review;
            if (!ui.draftReview)
                ui.reviewMessage = job->result.message;
        }
    }
    auto review = ui.draftReview;
    if (!ui.processRequired && ui.result && ui.result->analysis && ui.result->analysis->review)
        review = ui.result->analysis->review;
    bool changed = false;
    ImGui::BeginDisabled(busy);
    if (ui.reviewJob) {
        ImGui::TextDisabled("Preparing aligned crops...");
        if (ImGui::SmallButton("Cancel review"))
            ui.reviewJob->canceled = true;
    } else if (!review) {
        if (ImGui::Button("Review uncertain areas"))
            StartReview(ui);
        if (!ui.reviewMessage.empty())
            ImGui::TextWrapped("%s", ui.reviewMessage.c_str());
    } else {
        changed = ui.reviewPanel.Draw(
            review, ui.recipe.reviewMarks, [&](unsigned w, unsigned h, const std::vector<unsigned char>& pixels) {
                if (!ui.reviewTexture)
                    glGenTextures(1, &ui.reviewTexture);
                glBindTexture(GL_TEXTURE_2D, ui.reviewTexture);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                glBindTexture(GL_TEXTURE_2D, 0);
                return static_cast<ImTextureID>(ui.reviewTexture);
            });
        if (changed)
            ui.draftReview = review;
    }
    ImGui::EndDisabled();
    return changed;
}
} // namespace Stack::Editor
