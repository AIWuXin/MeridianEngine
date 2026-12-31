#pragma once

#include "metrics.hpp"
#include <bit>
#include <cstdint>
#include <vector>

// Optional Windows lab experiment. No processor numbers, topology or
// placement decisions enter the SDK, the simulation or any archive.
namespace lab::bench {
struct Placement {
    DWORD_PTR owner{},allocation{},drawing{};
    static Placement choose(bool free_renderer) {
        DWORD_PTR allowed=0,system=0;
        require(GetActiveProcessorGroupCount()==1 &&
                GetProcessAffinityMask(GetCurrentProcess(),&allowed,&system),
                "placement requires a single accessible processor group");
        DWORD bytes=0;
        GetLogicalProcessorInformationEx(RelationProcessorCore,nullptr,&bytes);
        require(bytes && GetLastError()==ERROR_INSUFFICIENT_BUFFER,"missing core topology");
        std::vector<std::byte> buffer(bytes);
        auto* const begin=buffer.data();
        require(GetLogicalProcessorInformationEx(RelationProcessorCore,
                reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(begin),&bytes),
                "cannot query core topology");
        struct Core {BYTE efficiency; DWORD_PTR threads;};
        std::vector<Core> cores;
        BYTE fastest=0;
        for (DWORD pos=0;pos<bytes;) {
            auto* row=reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(begin+pos);
            require(row->Relationship==RelationProcessorCore && row->Size && row->Size<=bytes-pos &&
                    row->Processor.GroupCount==1,"unrecognized core topology");
            const auto& proc=row->Processor;
            if (const auto mask=proc.GroupMask[0].Mask&allowed) {
                cores.push_back({proc.EfficiencyClass,mask});
                fastest=std::max(fastest,proc.EfficiencyClass);
            }
            pos+=row->Size;
        }
        // Put the two latency-sensitive owners on different physical cores.
        // Leave the first fast core free and allow the renderer to migrate
        // across the low-power cluster. No change to the other workers.
        Placement out;
        unsigned fast=0;
        for (auto core:cores) {
            if (core.efficiency!=fastest) {out.drawing|=core.threads;continue;}
            const auto first=DWORD_PTR{1}<<std::countr_zero(core.threads);
            ++fast;
            if (fast==2) out.owner=first;
            if (fast==3) out.allocation=first;
        }
        require(out.owner && out.allocation && out.drawing,
                "placement needs at least three performance cores and one efficiency core");
        if (free_renderer) out.drawing=0;
        return out;
    }
};

// Scoped to the current benchmark thread. Never alters process affinity,
// priorities, power settings or other applications.
class OnCores {
    DWORD_PTR previous_{};
public:
    explicit OnCores(DWORD_PTR mask) {
        if (!mask) return;
        previous_=SetThreadAffinityMask(GetCurrentThread(),mask);
        require(previous_!=0,"cannot apply benchmark affinity");
    }
    OnCores(const OnCores&)=delete;
    OnCores& operator=(const OnCores&)=delete;
    ~OnCores() {
        if (previous_) SetThreadAffinityMask(GetCurrentThread(),previous_);
    }
};
} // namespace lab::bench
