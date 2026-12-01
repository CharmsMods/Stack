#pragma once
#include "Batch.h"
#include "Protocol.h"

namespace Stack::BurstEngine {
int RunModelCommand(int argc, wchar_t** argv, const std::function<bool()>& canceled);
int RunDenoiseCommand(const Json& manifest, const std::vector<std::filesystem::path>& sources,
                      const BatchOptions& options, const std::function<bool()>& canceled);
void CancelModelInstalls();
}
