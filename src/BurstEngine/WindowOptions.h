#pragma once
#include "Batch.h"
#include <optional>
namespace Stack::BurstEngine {
std::optional<BatchOptions> DrawMergeOptions(const BatchOptions& options);
}
