#pragma once

#include "Look.h"
#include "Output.h"
#include "Protocol.h"
#include "Selection.h"
#include <atomic>
#include <optional>

namespace Stack::BurstEngine {

struct LookProject {
    std::filesystem::path manifest;
    std::string name, identity;
    std::vector<std::filesystem::path> sources;
    std::vector<std::filesystem::path> outputs;
    LookKind active = LookKind::Natural;
    std::array<LookSettings,2> looks{DefaultLook(LookKind::Natural), DefaultLook(LookKind::ProtectHighlights)};
    std::array<std::optional<LookSettings>,2> beforeReset;
    bool collected = false;
    unsigned width = 0, height = 0;
    std::size_t groups = 0;
    // Copies used by a project's ordered save worker share the observed
    // revision. A second independently opened instance detects stale writes.
    std::shared_ptr<std::atomic<std::uint64_t>> revision;
};

Json SerializeLookSettings(const LookSettings&);
LookSettings DeserializeLookSettings(const Json&, LookKind);
// Blocking storage operations. Keep their paths and settings attached to the
// project which initiated an operation; callers schedule them off the UI thread.
LookProject OpenLookProject(const std::filesystem::path& manifest);
void SaveLookProject(const LookProject&); // updates only the two looks and active selection
bool ResetLookToAutomatic(LookProject&,const LookSettings& sceneDefaults);
bool RestoreLookBeforeReset(LookProject&);
void CollectLookOriginals(LookProject&, const std::function<bool()>& cancel = {});
LookProject CreateLookProject(const std::filesystem::path& directory, const SelectedBurst&,
    const Raw::Bracketing::ProcessingRequest&, const Raw::Bracketing::BracketingResult&);
// Native CFA pixels returned here already have the reference comparison gain
// applied. Use Output::Request::calibratedMosaic or PrepareLookScene(...,true).
// Rendering uses the native raster and its measurement maps. Tools that
// inspect alignment can explicitly request the much larger capture analysis.
Raw::Bracketing::BracketingResult LoadLookMaster(const LookProject&,const std::function<bool()>& cancel={},
    bool restoreAlignmentAnalysis=false);
LookScene LoadLookPreview(const LookProject&,const Output::Request&);
Output::Request DefaultLookOperation();
std::vector<std::filesystem::path> ExportLookProject(const LookProject&,
    const std::filesystem::path& folder, const std::vector<Output::Format>&,
    bool bothLooks, const Output::Request& operation = DefaultLookOperation());
}
