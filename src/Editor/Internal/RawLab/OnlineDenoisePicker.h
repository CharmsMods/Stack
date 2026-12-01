#pragma once
#include "Raw/RawDevelopmentRecipe.h"

namespace Stack::Editor::RawLabInternal {
// Called inside the method combo. The download popup belongs to its parent.
int DrawOnlineDenoiseChoices(const RawRecipe::RawRgbDenoiseRecipe&);
bool DrawOnlineDenoiseInstall(RawRecipe::RawRgbDenoiseRecipe&, int requested);
const char* OnlineDenoiseMethodLabel(const RawRecipe::RawRgbDenoiseRecipe&);
}
