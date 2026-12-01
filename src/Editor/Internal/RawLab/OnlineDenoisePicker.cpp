#include "OnlineDenoisePicker.h"
#include "OnlineDenoise/OnlineDenoiseModels.h"
#include <imgui.h>

namespace Stack::Editor::RawLabInternal {
namespace {
using namespace OnlineDenoise;
using Method=RawRecipe::RawRgbDenoiseMethod;

bool Use(RawRecipe::RawRgbDenoiseRecipe& recipe,const OnlineModel& model)
{
    recipe.method=Method::DownloadedRgbV1;
    recipe.packageId=RawRecipe::kDownloadedDenoisePackageId;
    recipe.adapterVersion=RawRecipe::kDownloadedRgbAdapterVersion;
    recipe.packageVersion=model.version;
    recipe.modelSha256=model.sha256;
    return true;
}
}

const char* OnlineDenoiseMethodLabel(const RawRecipe::RawRgbDenoiseRecipe& recipe)
{
    const auto* model=FindOnlineModel(recipe.modelSha256);
    return model ? model->name : "Saved RGB model";
}

int DrawOnlineDenoiseChoices(const RawRecipe::RawRgbDenoiseRecipe& recipe)
{
    int choice=-1;
    const auto& models=Models();
    for (int i=0;i<static_cast<int>(models.size());++i) {
        const auto& model=models[i];
        const bool selected=recipe.method==Method::DownloadedRgbV1 && recipe.modelSha256==model.sha256;
        if (ImGui::Selectable(model.name,selected)) choice=i;
        if (selected) ImGui::SetItemDefaultFocus();
    }
    return choice;
}

bool DrawOnlineDenoiseInstall(RawRecipe::RawRgbDenoiseRecipe& recipe,int requested)
{
    constexpr char popup[]="Denoise model";
    const auto key=ImGui::GetID("##downloaded-denoise-model-index");
    const auto& models=Models();
    bool recheck=false;
    if (recipe.method==Method::DownloadedRgbV1) {
        if (const auto* selected=FindOnlineModel(recipe.modelSha256)) {
            if (ImGui::SmallButton("Model files…")) {
                requested=static_cast<int>(selected-models.data());
                recheck=true;
            }
        } else ImGui::TextWrapped("This project uses a model version outside this catalog. Choose a model from Method to replace it.");
    }
    if (requested>=0 && requested<static_cast<int>(models.size())) {
        const auto& model=models[requested];
        if (!recheck && GetOnlineModelStatus(model).state==DownloadState::Installed) return Use(recipe,model);
        InspectOnlineModel(model,recheck);
        ImGui::GetStateStorage()->SetInt(key,requested);
        ImGui::OpenPopup(popup);
    }
    if (!ImGui::IsPopupOpen(popup)) return false;
    const int index=ImGui::GetStateStorage()->GetInt(key,-1);
    if (index<0 || index>=static_cast<int>(models.size())) return false;
    if (!ImGui::BeginPopup(popup)) return false;
    const auto& model=models[index];
    const auto status=GetOnlineModelStatus(model);
    bool changed=false;
    ImGui::TextUnformatted(model.name);
    ImGui::TextDisabled("RGB after demosaic  ·  %.1f MB",static_cast<double>(model.bytes)/1e6);
    ImGui::Separator();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+ImGui::GetFontSize()*23);
    ImGui::TextWrapped("%s",model.attribution);
    ImGui::TextLinkOpenURL("Model source",model.source);
    ImGui::SameLine();
    ImGui::TextLinkOpenURL(model.license,model.licenseUrl);
    if (!status.detail.empty()) ImGui::TextUnformatted(status.detail.c_str());
    switch (status.state) {
        case DownloadState::Unchecked:
        case DownloadState::Checking:
            ImGui::TextDisabled("Checking local model files…");
            break;
        case DownloadState::Verifying:
        case DownloadState::Downloading:
            if (status.state==DownloadState::Verifying) ImGui::TextDisabled("Verifying download…");
            else ImGui::ProgressBar(status.total ? static_cast<float>(static_cast<double>(status.downloaded)/status.total) : 0.f,
                                    {ImGui::GetFontSize()*16,0});
            if (ImGui::Button("Cancel")) CancelOnlineModelDownload(model);
            break;
        case DownloadState::Installed:
            if (ImGui::Button("Use model")) {
                changed=Use(recipe,model);
                ImGui::CloseCurrentPopup();
            }
            break;
        default:
            if (ImGui::Button(status.state==DownloadState::Failed || status.state==DownloadState::Canceled
                    ? "Retry download" : "Download model"))
                DownloadOnlineModel(model);
            break;
    }
    ImGui::PopTextWrapPos();
    ImGui::EndPopup();
    return changed;
}
}
