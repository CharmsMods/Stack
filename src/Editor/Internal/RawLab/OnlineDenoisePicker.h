#pragma once
#include "Raw/RawDevelopmentRecipe.h"

namespace Stack::Editor::RawLabInternal {
// Called inside the method combo. The download popup belongs to its parent.
int DrawOnlineDenoiseChoices(const RawRecipe::RawRgbDenoiseRecipe&);
bool DrawOnlineDenoiseInstall(RawRecipe::RawRgbDenoiseRecipe&, int requested, bool* open = nullptr);
const char* DrawOnlineDenoiseModelChoice(const RawRecipe::RawRgbDenoiseRecipe&, int requested, bool* open = nullptr);
void ApplyOnlineDenoiseModel(RawRecipe::RawRgbDenoiseRecipe&, const std::string& sha256);
const std::string& LastGalleryDenoiseModel();
void RememberGalleryDenoiseModel(const std::string& sha256);
const char* OnlineDenoiseMethodLabel(const RawRecipe::RawRgbDenoiseRecipe&);
}
