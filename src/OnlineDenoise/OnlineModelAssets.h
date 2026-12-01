#pragma once

#include "OnlineDenoiseModels.h"
#include <functional>

namespace Stack::OnlineDenoise {
struct ModelAsset {
    const wchar_t* url;
    const char* file;
    std::uint64_t bytes;
    const char* sha256;
    const char* archiveMember;    // Empty for a directly published ONNX artifact.
    std::uint64_t transferBytes;
    const char* transferSha256;
    bool runtime = true;
};
const std::vector<ModelAsset>& ModelAssets(const OnlineModel& model);
bool VerifyModelFile(const std::filesystem::path& file, std::uint64_t size, const char* sha256,
                     const std::function<bool()>& canceled, std::string& error);
bool ExtractModelMember(const ModelAsset& asset, const std::filesystem::path& archive,
                        const std::filesystem::path& target, const std::function<bool()>& canceled,
                        std::string& error);
} // namespace Stack::OnlineDenoise
