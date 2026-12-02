#pragma once
#include "Output.h"

namespace Stack::BurstEngine::Output {
inline constexpr char EditedLookCameraModel[]="Stack Burst linear Rec.2020 D65";
Result WriteEditedLookDng(const LookScene&, const LookSettings&, const Request&);
}
