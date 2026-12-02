#pragma once
#include "LookProject.h"

namespace Stack::BurstEngine::LookProjectInternal {
namespace fs = std::filesystem;
Json ReadManifest(const fs::path&);
constexpr int LookProjectVersion=2;
// Reads just the saved proxy header to recognize untouched looks from version 1.
std::optional<std::array<LookSettings,2>> LegacyDefaultLooks(const LookProject&);
void WriteAtomic(const fs::path&, const Json&);
void RecordExport(const LookProject&,const fs::path&);
constexpr unsigned PreviewDimension=1024;
void WriteLookPreview(const fs::path&,const std::string& identity,const LookScene&);
void WriteLookCover(const fs::path&,const LookScene&,const LookSettings&,Output::Request);
// Only removes the unique directory it created itself, until publication.
class Staging {
public:
    explicit Staging(const fs::path& parent);
    ~Staging();
    Staging(const Staging&) = delete;
    fs::path path;
    void Published() { path.clear(); }
};
class ProjectLock {
public:
    explicit ProjectLock(const fs::path&);
    ~ProjectLock();
    ProjectLock(const ProjectLock&) = delete;
private:
    Handle handle_;
};
void ExportMerged(const LookProject&,const Raw::Bracketing::BracketingResult&,
    const fs::path&,const std::vector<Output::Format>&, bool bothLooks,const Output::Request&,
    const std::function<void(const fs::path&,Output::Format)>& published);
}
