#include "QueueCapacity.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <thread>

namespace Stack::BurstEngine::QueueCapacity {
std::uint64_t HostBytes(const Raw::Mfd::PhysicalMemorySnapshot& memory,std::uint64_t reserved) {
    if (!memory.valid || !memory.commitLimitKnown) return 0;
    const auto ram=Raw::Mfd::ResolveMfdProcessingMemoryBudget(0,memory).safeCeilingBytes;
    const auto reserve=std::min(512*MiB,memory.totalPhysicalBytes/32);
    const auto commit=memory.availableCommitBytes>reserve ? memory.availableCommitBytes-reserve : 0;
    const auto safe=std::min(ram,commit);
    return std::min(MaxJobBytes,safe>reserved ? safe-reserved : 0);
}
std::uint64_t MaximumHostBytes(const Raw::Mfd::PhysicalMemorySnapshot& memory) {
    if (!memory.totalPhysicalBytes) return MaxJobBytes;
    auto ideal=memory;
    ideal.valid=true;
    ideal.availablePhysicalBytes=ideal.totalPhysicalBytes;
    return std::min(MaxJobBytes,Raw::Mfd::ResolveMfdProcessingMemoryBudget(0,ideal).safeCeilingBytes);
}
unsigned CpuSample::AvailableWorkers(unsigned reserved) const {
    if (sampling) return 0;
    if (!idleFraction) return reserved ? 0 : 1;
    const auto usable=std::max(1u,processors-1);
    if (reserved>=usable) return 0;
    const double idleCores=*idleFraction*processors;
    const auto idleWorkers=static_cast<unsigned>(idleCores+.10);
    // A small machine can share its one core with a single job if there
    // is meaningful spare time. Never admit a second job on the same core.
    const unsigned minimum=!reserved && *idleFraction>=.20 ? 1u : 0u;
    return std::min(usable-reserved,std::max(minimum,idleWorkers));
}
CpuSample CpuMonitor::Sample() {
    using namespace std::chrono;
    const auto now=steady_clock::now();
    if (now-previous_<milliseconds(180)) return sample_;
    sample_.processors=std::max(1u,std::thread::hardware_concurrency());
    DWORD_PTR processMask,systemMask;
    if (GetProcessAffinityMask(GetCurrentProcess(),&processMask,&systemMask) && processMask) {
        unsigned count=0;
        for (;processMask;processMask&=processMask-1) ++count;
        sample_.processors=std::min(sample_.processors,count);
    }
    FILETIME idle,kernel,user;
    if (!GetSystemTimes(&idle,&kernel,&user)) {
        previous_={};
        sample_.sampling=false;
        sample_.idleFraction.reset();
        return sample_;
    }
    const auto ticks=[](FILETIME t){return (std::uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;};
    const auto currentIdle=ticks(idle),total=ticks(kernel)+ticks(user);
    sample_.sampling=previous_==steady_clock::time_point{} || now-previous_>seconds(4);
    sample_.idleFraction.reset();
    if (!sample_.sampling && total>total_ && currentIdle>=idle_)
        sample_.idleFraction=std::min(1.,double(currentIdle-idle_)/double(total-total_));
    previous_=now;
    idle_=currentIdle;
    total_=total;
    return sample_;
}
GraphicsAdmission Graphics(const Raw::RawGpuMemoryBudgetInput& gpu,std::uint64_t hostBytes,
                           std::uint64_t reserved) {
    // The temporal combining workspace caps its live pool at 512 MiB or a
    // quarter of the admitted host allowance. Keep margin for the display.
    const auto desired=std::min(512*MiB,hostBytes/4);
    if (!gpu.queryAvailable || !gpu.localBudgetBytes) return {!reserved,desired};
    const auto margin=std::min(512*MiB,gpu.localBudgetBytes/8);
    const auto free=gpu.localUsageBytes<gpu.localBudgetBytes ? gpu.localBudgetBytes-gpu.localUsageBytes : 0;
    const auto usable=free>margin ? free-margin : 0;
    const auto need=std::min(desired,gpu.localBudgetBytes/2);
    return {usable>=reserved && usable-reserved>=need,need};
}
}
