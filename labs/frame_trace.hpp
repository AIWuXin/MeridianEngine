#pragma once
#include "metrics.hpp"
#include <meridian/d3d11.hpp>
#include <array>
#include <string>

namespace lab {
// Optional diagnostic only. Record the intervals around existing submissions,
// with no extra flushes and no GPU readback on the frame's critical path.
class FrameTrace {
    using U32=std::uint32_t;
    using U64=std::uint64_t;
    using Renderer=meridian::d3d11::Renderer;
    struct Costs {
        std::array<Samples,5> cpu;
        std::array<Samples,4> gpu;
        void print(const char* label) const {
            constexpr std::array names={"surface","people","blocks","symbols","board"};
            for (U32 i=0;i<cpu.size();++i) {
                cpu[i].print(std::string(label)+"_cpu_"+names[i]);
                if (i!=1) gpu[i-(i>1)].print(std::string(label)+"_gpu_"+names[i]);
            }
        }
    };
    std::array<Costs,3> layers;
    std::vector<U32> mode;
    std::array<double,5> times{};
    Stopwatch phase;
    bool started=false;
    U64 rejected{},valid{},disjoint{},received{};
    U32 index{};
public:
    void begin(Renderer& gpu) {
        started=gpu.begin_timing(mode.size());
        rejected+=!started;
        index=0;
        phase={};
    }
    void split(Renderer& gpu,bool stamp=true) {
        require(index<times.size()-1,"unexpected render stage");
        times[index++]=phase.ms();
        if (started && stamp) require(gpu.mark_timing(),"too many GPU marks");
        phase={};
    }
    void submit(Renderer& gpu,float detail) {
        require(index==times.size()-1,"incomplete render sample");
        times[index]=phase.ms();
        if (started) require(gpu.end_timing(),"unbalanced GPU query");
        mode.push_back(detail==1.f?0u:detail>0.f?1u:2u);
        auto& stats=layers[mode.back()];
        for (U32 i=0;i<times.size();++i) stats.cpu[i].add(times[i]);
    }
    void collect(Renderer& gpu) {
        while (auto x=gpu.poll_timing()) {
            ++received;
            require(x->tag<mode.size() && x->count==4,"wrong GPU sample");
            if (!x->valid) { ++disjoint; continue; }
            ++valid;
            auto& stats=layers[mode[x->tag]];
            for (U32 i=0;i<4;++i) stats.gpu[i].add(x->milliseconds[i]);
        }
    }
    void report() const {
        std::cout<<"trace_frames="<<mode.size()<<" gpu_valid="<<valid<<" disjoint="<<disjoint
            <<" gpu_unavailable="<<rejected<<" outstanding="<<mode.size()-rejected-received<<'\n';
        layers[0].print("close");
        layers[1].print("blend");
        layers[2].print("far");
    }
};

// Sampling the CPU at the ends of an interval can reveal migration, but
// absence of an observed change does not imply the thread ran throughout.
class ThreadTrace {
    struct Record {
        std::uint32_t tick,start_cpu,last_cpu;
        std::uint64_t work;
        double logic,publish,late;
    };
    std::vector<Record> costs;
    std::uint64_t work{};
    std::uint32_t processor{};
public:
    explicit ThreadTrace(unsigned capacity) {costs.reserve(capacity);}
    void begin() noexcept {
        processor=GetCurrentProcessorNumber();
        work=ThreadWork::sample();
    }
    void add(std::uint32_t tick,double logic,double total,double late) {
        costs.push_back({tick,processor,GetCurrentProcessorNumber(),ThreadWork::since(work),
            logic,total-logic,late});
    }
    void report() {
        if (costs.empty()) return;
        using U32=std::uint32_t;
        std::array<Samples,64> times;
        std::array<std::uint64_t,64> active{};
        U32 moved=0,different=0;
        for (std::size_t k=0;k<costs.size();++k) {
            const auto& r=costs[k];
            moved+=r.start_cpu!=r.last_cpu;
            different+=k && r.start_cpu!=costs[k-1].last_cpu;
            times[r.start_cpu].add(r.logic+r.publish);
            active[r.start_cpu]+=r.work;
        }
        std::cout<<"observed_switches="<<moved<<" after_sleep="<<different<<'\n';
        for (U32 cpu=0;cpu<times.size();++cpu) if (!times[cpu].data.empty()) {
            std::cout<<"cpu="<<cpu<<" mean_"<<ThreadWork::unit<<'='<<active[cpu]/times[cpu].data.size()<<' ';
            times[cpu].print("service");
        }
        std::sort(costs.begin(),costs.end(),[](auto& a,auto& b){return a.late>b.late;});
        for (std::size_t i=0;i<std::min<std::size_t>(costs.size(),12);++i) {
            auto& r=costs[i];
            std::cout<<"tick_trace="<<r.tick<<" from_cpu="<<r.start_cpu<<" to_cpu="<<r.last_cpu
                <<" "<<ThreadWork::unit<<'='<<r.work<<" logic_ms="<<r.logic
                <<" publish_ms="<<r.publish<<" due_to_done_ms="<<r.late<<'\n';
        }
    }
};
} // namespace lab
