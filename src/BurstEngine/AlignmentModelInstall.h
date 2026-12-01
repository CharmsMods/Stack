#pragma once
#include "OnlineDenoise/OnlineDenoiseModels.h"

namespace Stack::BurstEngine::AlignmentModelInstall {
OnlineDenoise::OnlineModelDownloadStatus GetStatus();
void Inspect(bool force = false);
bool Download();
void Cancel();
}
