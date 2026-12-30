#pragma once
#include "metrics.hpp"
#include <thread>

namespace lab::daily {
// Optional diagnostic recording. Per-block slots are prepared by the
// owner, not a shared counter on the worker hot path. Elapsed block time
// includes preemption. It is neither CPU time nor additive to step time.
struct alignas(64) BlockTime {
    double at{},until{},enter{},retire{};
    std::uint32_t created{},dropped{},reused{},parked{};
    std::thread::id worker;
    bool caller{};
    // Adjacent blocks are timed by different workers.
    unsigned char padding[7]{};
};
static_assert(sizeof(BlockTime)==64);

struct TownProfile {
    using U64=std::uint64_t;
    std::vector<BlockTime> blocks;
    double pop{},buffers{},detach{},workers{},merge{},book{},occupied{},idle{},caller_tail{};
    double enter{},retire{};
    U64 created{},dropped{},reused{},parked{},sorted{},buffer_growth{},rounds{},batches{};
    U64 boundaries{},cross_worker{},shared_line{},overlap{};
    void collect(double start,double end,unsigned lanes,const void* results,std::size_t stride) {
        double sum=0,last=start;
        const auto base=reinterpret_cast<std::uintptr_t>(results);
        for (std::size_t i=1;i<blocks.size();++i) {
            const auto& a=blocks[i-1];
            const auto& b=blocks[i];
            ++boundaries;
            if (a.worker==b.worker) continue;
            ++cross_worker;
            // Adjacent ranges write disjoint Work objects. A line crossing
            // their boundary can bounce. This is exposure, not a HITM event.
            if ((base+i*stride)%64) {
                ++shared_line;
                overlap+=a.at<b.until && b.at<a.until;
            }
        }
        for (const auto& b:blocks) {
            sum+=b.until-b.at;
            enter+=b.enter;
            retire+=b.retire;
            created+=b.created;
            dropped+=b.dropped;
            reused+=b.reused;
            parked+=b.parked;
            if (b.caller) last=std::max(last,b.until);
        }
        if (!blocks.empty()) {
            caller_tail+=end-last;
            batches+=blocks.size();
        }
        occupied+=sum;
        idle+=std::max(0.,(end-start)*lanes-sum);
        workers+=end-start;
        ++rounds;
    }
    void print() const {
        const auto f=1000./static_cast<double>(std::max<U64>(1,rounds));
        std::cout<<"profile_ticks="<<rounds<<" pop_sort_us="<<pop*f<<" buffers_us="<<buffers*f
                 <<" cow_prepare_us="<<detach*f<<" worker_wall_us="<<workers*f
                 <<" merge_us="<<merge*f<<" rebook_us="<<book*f
                 <<" caller_tail_us="<<caller_tail*f<<" idle_lane_sum_us="<<idle*f
                 <<" block_sum_us="<<occupied*f<<" enter_sum_us="<<enter*f
                 <<" retire_sum_us="<<retire*f<<" created="<<created<<" dropped="<<dropped
                 <<" reused="<<reused<<" parked="<<parked
                 <<" reordered="<<sorted<<" buffer_growth="<<buffer_growth<<" blocks="<<batches<<'\n';
        std::cout<<"range_boundaries="<<boundaries<<" cross_worker="<<cross_worker
                 <<" shared_output_line="<<shared_line<<" overlapping_blocks="<<overlap<<'\n';
    }
};
} // namespace lab::daily
