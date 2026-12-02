#pragma once

#include "Raw/MultiFrameDenoise/MemoryPolicy.h"
#include "Raw/RawGpuMemoryBudget.h"
#include <chrono>
#include <optional>

namespace Stack::BurstEngine::QueueCapacity {
inline constexpr std::uint64_t MiB=1024ull*1024;
inline constexpr std::uint64_t MaxJobBytes=256ull*1024*MiB;
std::uint64_t HostBytes(const Raw::Mfd::PhysicalMemorySnapshot&,std::uint64_t reserved);
std::uint64_t MaximumHostBytes(const Raw::Mfd::PhysicalMemorySnapshot&);

struct CpuSample {
    unsigned processors=1;
    std::optional<double> idleFraction;
    bool sampling=false;
    unsigned AvailableWorkers(unsigned reserved) const;
};
// Called on demand by the scheduler under its lock. A fresh pair of Windows
// counters is needed after a long idle gap. No monitoring thread runs at rest.
class CpuMonitor {
public:
    CpuSample Sample();
private:
    std::chrono::steady_clock::time_point previous_{};
    std::uint64_t idle_=0,total_=0;
    CpuSample sample_;
};

struct GraphicsAdmission {
    bool fits=false;
    std::uint64_t reservation=0;
};
GraphicsAdmission Graphics(const Raw::RawGpuMemoryBudgetInput&,std::uint64_t hostBytes,
                           std::uint64_t reserved);
}
