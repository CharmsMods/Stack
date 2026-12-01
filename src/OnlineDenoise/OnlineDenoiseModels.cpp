#include "OnlineModelAssets.h"
#include "Raw/RawTechnicalEvidence.h"
#include <windows.h>
#include <shlobj.h>

namespace Stack::OnlineDenoise {
namespace {
constexpr char scunetSha[] = "231be201ab413dbc999d7951caa9844846b93a12a40a41e037d6b5888ed4e88c";
constexpr char nindSha[] = "5d615c5026a3c579455b9082f72b91e109adb54f4125b5b5cde45983bd6776b2";
#ifdef STACK_BURST_PRODUCT
constexpr char drunetSha[] = "2ae3ab5eb15daac2ee79be984d584b908ce7f0f60b27be87d005f728c2aa0087";
constexpr char restormerSha[] = "07dbeeae6d09c4102f31a3111289dcac3c4a5e82559f25a531ab6a78bc7fffb9";
#endif

std::filesystem::path ModelDirectory(const OnlineModel& model) {
    if (!FindOnlineModel(model.sha256)) return {};
    // The renderer and its helper live in different executable directories.
    // Both resolve the same per-user weight store, including portable builds.
    PWSTR folder = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,KF_FLAG_DONT_VERIFY,nullptr,&folder))) return {};
    std::filesystem::path root(folder);
    CoTaskMemFree(folder);
#ifdef STACK_BURST_PRODUCT
    return root / L"Stack Burst" / L"Models" / L"SingleImageDenoise" / model.sha256;
#else
    return root / L"Stack" / L"Models" / L"SingleImageDenoise" / model.sha256;
#endif
}
}

const std::vector<OnlineModel>& Models() {
    static const std::vector<OnlineModel> catalog{
        {"SCUNet · Real photo","6d11417e",scunetSha,3798678+73138176+11409,
         "image","denoised",256,64,0,
         "Kai Zhang, Yawei Li, Jingyun Liang, Jiezhang Cao, Yulun Zhang, Hao Tang, "
         "Deng-Ping Fan, Luc Van Gool and Radu Timofte. ONNX conversion by Heliosoph.",
         "https://huggingface.co/Heliosoph/scunet-onnx/tree/6d11417ee2fbcc73783c502a238ac115097754fe",
         "Apache-2.0","https://github.com/cszn/SCUNet/blob/52e440a80a655b01e0b41e9dd9bfe599bc11625e/LICENSE","scunet-real"},
        {"NIND · Photo U-Net","release-5.6.0",nindSha,55008210+35149,
         "input","output",768,1,768,
         "Benoit Brummer and Christophe De Vleeschouwer. ONNX conversion and packaging by darktable.",
         "https://github.com/darktable-org/darktable-ai/releases/tag/release-5.6.0",
         "GPL-3.0","https://github.com/trougnouf/nind-denoise/blob/272428e60ef8a0a281135db0c39a4a04af802e6b/LICENSE","nind-unet"},
#ifdef STACK_BURST_PRODUCT
        {"DRUNet · Gaussian noise","a2b9fccf",drunetSha,130589232+1066,
         "input","output",256,8,0,
         "Kai Zhang and contributors. Trained with Gaussian noise on photographs. Noise level 10/255. ONNX export by synthscript.",
         "https://huggingface.co/synthscript/drunet-color-onnx/blob/a2b9fccfa27b197f44a3876c567f5e48970c44a7/README.md",
         "MIT","https://github.com/cszn/KAIR/blob/fc1732f4a4514e42ce15e5b3a1e18c828af47a1e/LICENSE",
         "drunet-color",ModelProvider::DirectML,{"b","h","w"},10.f/255.f},
        {"Restormer · Real photo","db2b050b",restormerSha,106992741+1090,
         "image","restored_image",256,8,0,
         "Syed Waqas Zamir and contributors. Real-image denoising checkpoint. ONNX distributed by Kortique.",
         "https://huggingface.co/kortique/photoview-ai-models/blob/db2b050bcecf5c9b9398b92dd4fba38f573c9ae6/README.md",
         "MIT","https://github.com/swz30/Restormer/blob/68dc6ac472db26f16361150cb7a96a1bc87da93f/LICENSE.md",
         "restormer-real",ModelProvider::DirectML,{"batch","height","width"}},
#endif
    };
    return catalog;
}
const OnlineModel* FindOnlineModel(std::string_view sha256) {
    for (const auto& model : Models()) if (model.sha256 == sha256) return &model;
    return nullptr;
}

const std::vector<ModelAsset>& ModelAssets(const OnlineModel& model) {
    static const std::vector<ModelAsset> scunet{
        {L"https://huggingface.co/Heliosoph/scunet-onnx/resolve/6d11417ee2fbcc73783c502a238ac115097754fe/scunet_color_real_psnr.onnx",
         "scunet_color_real_psnr.onnx",3798678,scunetSha,"",3798678,scunetSha},
        {L"https://huggingface.co/Heliosoph/scunet-onnx/resolve/6d11417ee2fbcc73783c502a238ac115097754fe/scunet_color_real_psnr.onnx.data",
         "scunet_color_real_psnr.onnx.data",73138176,"98825ea1210b641c71e5f052f582c70c49fd44b35387ebe2c034268c17df3feb",
         "",73138176,"98825ea1210b641c71e5f052f582c70c49fd44b35387ebe2c034268c17df3feb"},
        {L"https://raw.githubusercontent.com/cszn/SCUNet/52e440a80a655b01e0b41e9dd9bfe599bc11625e/LICENSE","LICENSE.txt",
         11409,"db7c4e3148d7ff287423d0d62716c6519c71cbcabeb0369cf24c4e14a33865cb",
         "",11409,"db7c4e3148d7ff287423d0d62716c6519c71cbcabeb0369cf24c4e14a33865cb",false}
    };
    static const std::vector<ModelAsset> nind{
        {L"https://github.com/darktable-org/darktable-ai/releases/download/release-5.6.0/denoise-nind.dtmodel",
         "nind_unet.onnx",59138823,nindSha,"denoise-nind/model.onnx",55008210,
         "825b3657cbb5193a67432a2f0b44ab86531cc7337f89e8e6c17d93db9665708a"},
        {L"https://raw.githubusercontent.com/trougnouf/nind-denoise/272428e60ef8a0a281135db0c39a4a04af802e6b/LICENSE","LICENSE.txt",
         35149,"3972dc9744f6499f0f9b2dbf76696f2ae7ad8af9b23dde66d6af86c9dfb36986",
         "",35149,"3972dc9744f6499f0f9b2dbf76696f2ae7ad8af9b23dde66d6af86c9dfb36986",false}
    };
    static const std::vector<ModelAsset> unknown;
#ifdef STACK_BURST_PRODUCT
    static const std::vector<ModelAsset> drunet{
        {L"https://huggingface.co/synthscript/drunet-color-onnx/resolve/a2b9fccfa27b197f44a3876c567f5e48970c44a7/drunet_color.onnx",
         "drunet_color.onnx",130589232,drunetSha,"",130589232,drunetSha},
        {L"https://raw.githubusercontent.com/cszn/KAIR/fc1732f4a4514e42ce15e5b3a1e18c828af47a1e/LICENSE",
         "LICENSE.txt",1066,"448e69b705d64f21bf8cb86562301e0edd99ac79026064ddd75af8242b067be5",
         "",1066,"448e69b705d64f21bf8cb86562301e0edd99ac79026064ddd75af8242b067be5",false}
    };
    static const std::vector<ModelAsset> restormer{
        {L"https://huggingface.co/kortique/photoview-ai-models/resolve/db2b050bcecf5c9b9398b92dd4fba38f573c9ae6/permissive/restormer_real_denoise.onnx",
         "restormer_real_denoise.onnx",106992741,restormerSha,"",106992741,restormerSha},
        {L"https://raw.githubusercontent.com/swz30/Restormer/68dc6ac472db26f16361150cb7a96a1bc87da93f/LICENSE.md",
         "LICENSE.txt",1090,"2b93776512924bc095ec5d97a79d76cf1ab401ae641d1ae1f46e94f1c53a2e59",
         "",1090,"2b93776512924bc095ec5d97a79d76cf1ab401ae641d1ae1f46e94f1c53a2e59",false}
    };
    if (std::string_view(model.sha256) == drunetSha) return drunet;
    if (std::string_view(model.sha256) == restormerSha) return restormer;
#endif
    if (std::string_view(model.sha256) == scunetSha) return scunet;
    if (std::string_view(model.sha256) == nindSha) return nind;
    return unknown;
}

std::filesystem::path InstalledModelPath(const OnlineModel& model) {
    const auto root = ModelDirectory(model);
    return root.empty() ? root : root / ModelAssets(model).front().file;
}
std::vector<std::filesystem::path> InstalledArtifactPaths(const OnlineModel& model) {
    std::vector<std::filesystem::path> files;
    const auto root = ModelDirectory(model);
    if (!root.empty()) for (const auto& asset : ModelAssets(model))
        if (asset.runtime) files.push_back(root / asset.file);
    return files;
}
bool VerifyModelFile(const std::filesystem::path& file, std::uint64_t size, const char* sha256,
                     const std::function<bool()>& canceled, std::string& error) {
    std::error_code ec;
    if (std::filesystem::file_size(file,ec) != size || ec) {
        error = "Missing or incomplete file: " + file.filename().u8string();
        return false;
    }
    const auto identity = RawEvidence::ComputeSourceIdentity(file,canceled);
    if (!identity.valid || identity.byteSize != size || identity.sha256 != sha256) {
        error = "Could not verify " + file.filename().u8string() + " against the published SHA-256.";
        return false;
    }
    return true;
}
bool VerifyInstalledModel(const OnlineModel& model, std::string& error) {
    const auto root = ModelDirectory(model);
    if (root.empty()) { error = "The user model folder is unavailable."; return false; }
    for (const auto& asset : ModelAssets(model))
        if (!VerifyModelFile(root / asset.file,asset.bytes,asset.sha256,{},error)) return false;
    return true;
}
} // namespace Stack::OnlineDenoise
