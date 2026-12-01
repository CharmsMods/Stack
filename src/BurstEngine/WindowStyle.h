#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "imgui.h"

namespace Stack::BurstEngine::WindowStyle {

bool HighContrast();
void ConfigureFont();
void Apply(float dpiScale, bool highContrast);
ImVec4 WarningColor();
void PushPrimaryButton();

} // namespace Stack::BurstEngine::WindowStyle
