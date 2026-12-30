#include "metrics.hpp"
#include <meridian/access_flow.hpp>
#include <meridian/time.hpp>
#include <meridian/scheduled.hpp>
#include <optional>
#include <array>
#include <utility>

namespace {
using namespace lab;
using namespace meridian;
using namespace meridian::planet;
using U32=std::uint32_t;
using U64=std::uint64_t;

constexpr U32 pitch=32;
struct Trial {
    U32 side,people,window,policy;
    bool resume;
    U32 lead;
    CellIndex start(U32 id) const noexcept {
        auto sample=draw(42,id,29,0);
        if (policy==3) return static_cast<U32>(
            ((sample%17)+8)*side+((sample>>32)%17)+8);
        return static_cast<U32>(sample%(side*side));
    }
    U64 begin(U32 id) const noexcept {return U64{id}*window/people;}
    AccessFlow init() const {
        auto grid=Lattice::rectangle(side,side);
        std::vector<TravelCell> cells(grid.size());
        std::vector<U32> limits(grid.size());
        for (U32 i=0;i<grid.size();++i) {
            const auto x=i%side,y=i/side;
            const bool terminal=(x%pitch==16 && y%pitch==16);
            const bool road=!(x%8) || !(y%8);
            cells[i]={road?1u:2u,terminal};
            limits[i]=terminal?1u:(road?8u:3u);
        }
        return {grid,std::move(cells),std::move(limits),people};
    }
    // A quarter of the original sites stop service. Either reopen them
    // on the same routes, or redirect to a temporary network of new sites.
    std::vector<FlowEdit> event(const AccessFlow& f,U64 now) const {
        std::vector<FlowEdit> changes;
        if (!policy || policy==3 || (now!=window/4 && now!=3*window/4)) return changes;
        const bool close=now==window/4;
        const auto change=[&](CellIndex i,bool terminal,U32 slots) {
            const auto old=f.field().cells()[i];
            changes.push_back({{i,old,{old.effort,terminal}},f.quota()[i],slots});
        };
        for (U32 y=0;y<side;y+=pitch)
            for (U32 x=0;x<side;x+=pitch) {
                if (((x+3*y)/pitch)%4!=0) continue;
                change((y+16)*side+x+16,policy==1 || !close,close?(policy==1?0u:8u):1u);
                if (policy==2) {
                    change((y+8)*side+x+8,close,close?1u:8u);
                    change((y+24)*side+x+24,close,close?1u:8u);
                }
            }
        return changes;
    }
    void run() const {
        std::cout<<"mode=visits side="<<side<<" requests="<<people
                 <<" window="<<window<<" policy="<<policy<<" restore="<<resume
                 <<" lead="<<lead<<" terminals="<<(side/pitch)*(side/pitch)
                 <<" threads="<<(lead?2:1)<<" warmup=0"<<std::endl;
        Stopwatch build;
        auto flow=init();
        std::cout<<"prepare_ms="<<build.ms()<<" storage_bytes="<<flow.storage_bytes()<<'\n';
        struct Ready {FlowPreparation field; double work;};
        std::optional<FlowPreparation> spare;
        std::optional<ScheduledTask<Ready>> task;
        if (lead) {
            Stopwatch fork;
            spare.emplace(flow.fork_field());
            auto ms=fork.ms();
            Stopwatch warm;
            spare->warm();
            std::cout<<"fork_ms="<<ms<<" prime_ms="<<warm.ms()
                     <<" spare_bytes="<<spare->storage_bytes()<<'\n';
        }
        std::vector<U32> last_service(side*side,UINT32_MAX);
        std::vector<std::uint8_t> known(people,0);
        U64 waited=0,walk=0,area_wait=0,area_walk=0,stamp=0,max_wait=0;
        U32 sent=0,served=0,peak_queue=0,peak_moving=0,peak_paused=0,peak_done=0,over=0;
        Samples ticks,updates,inclusive;
        ticks.data.reserve(window+512);
        inclusive.data.reserve(window+512);
        Stopwatch loop;
        while (served<people) {
            const auto now=flow.now();
            require(now<window+U64{people}*3+side*4,"stuck queue");
            double extra=0.;
            auto edits=event(flow,now+lead);
            if (lead && !edits.empty()) {
                Stopwatch launch;
                require(!task && spare,"invalid preparation window");
                task.emplace(now,now+lead,
                    [change=std::move(*spare),pending=std::move(edits)](WorkPermit&) mutable {
                        Stopwatch worker;
                        require(change.prepare(pending),"bad staged edit");
                        return Ready{std::move(change),worker.ms()};
                    });
                spare.reset();
                extra+=launch.ms();
            }
            if ((lead && task && task->due()==now) || (!lead && !edits.empty())) {
                const auto count=lead?event(flow,now).size():edits.size();
                Stopwatch rebalance;
                double work=0.,wait=0.,publish=0.;
                if (lead) {
                    auto result=task->advance(now);
                    wait=rebalance.ms();
                    require(result.has_value(),"missed edit");
                    Stopwatch handoff;
                    require(flow.publish(result->field),"stale preparation");
                    publish=handoff.ms();
                    work=result->work;
                    spare.emplace(std::move(result->field));
                    task.reset();
                } else require(flow.apply(edits),"bad edit");
                const auto ms=rebalance.ms();
                extra+=ms;
                updates.add(ms);
                std::cout<<"edit_at="<<now<<" changes="<<count
                         <<" affected="<<flow.field().affected().size()
                         <<" blocked="<<flow.counts().stalled<<" apply_ms="<<ms
                         <<" worker_ms="<<work<<" owner_wait_ms="<<wait
                         <<" publish_ms="<<publish<<'\n';
            }
            Stopwatch dispatch;
            while (sent<people && begin(sent)==now) {
                require(flow.submit(sent,start(sent)),"duplicate admission");
                ++sent;
            }
            const double admission=dispatch.ms();
            if (resume && now==window/2) {
                Stopwatch save;
                auto state=flow.snapshot();
                const auto save_ms=save.ms();
                const auto size=state.visits.size();
                const auto before=flow.counts();
                Stopwatch read;
                require(flow.restore(std::move(state)),"inconsistent restore");
                const auto read_ms=read.ms();
                require(flow.now()==now && flow.counts()==before &&
                    size==sent-served,"lost visitors on restore");
                std::cout<<"restored_at="<<now<<" residents="<<size
                         <<" snapshot_ms="<<save_ms<<" restore_ms="<<read_ms<<'\n';
            }
            Stopwatch advance;
            const auto batch=flow.step();
            const auto ms=advance.ms()+admission;
            over+=ms+extra>12.5;
            ticks.add(ms);
            inclusive.add(ms+extra);
            const auto counts=flow.counts();
            require(!counts.pending && counts.total()+batch.size()==sent-served,
                "inconsistent live balance");
            area_wait+=counts.queued;
            area_walk+=counts.moving;
            peak_queue=std::max(peak_queue,counts.queued);
            peak_paused=std::max(peak_paused,counts.stalled);
            peak_moving=std::max(peak_moving,counts.moving);
            peak_done=std::max(peak_done,static_cast<U32>(batch.size()));
            U32 prior=0;
            for (auto v:batch) {
                require(v.id<sent && !known[v.id] && prior<=v.id && !flow.find(v.id)
                    && v.start==begin(v.id) && v.finish==now && v.waited<=now-v.start,
                    "invalid receipt");
                require(v.terminal<last_service.size() && flow.field().cells()[v.terminal].terminal
                    && flow.quota()[v.terminal]==1 && last_service[v.terminal]!=now,
                    "terminal quota exceeded");
                last_service[v.terminal]=static_cast<U32>(now);
                known[v.id]=1;
                prior=v.id+1;
                ++served;
                waited+=v.waited;
                max_wait=std::max(max_wait,v.waited);
                walk+=now-v.start-v.waited;
                stamp=mix64(stamp+draw(v.start,v.id,v.terminal,v.finish)+v.waited);
            }
        }
        std::cout<<"loop_ms="<<loop.ms()<<" updates="<<updates.data.size()
                 <<" ticks="<<flow.now()<<" over_12.5_ms="<<over<<'\n';
        require(sent==people && !flow.counts().total() && flow.next_action()==UINT64_MAX &&
            waited==area_wait && walk==area_walk,"failed integrated balance");
        ticks.print("submit_and_step");
        inclusive.print("including_edits");
        updates.print("apply");
        std::cout<<"peak_queued="<<peak_queue<<" peak_paused="<<peak_paused
                 <<" peak_moving="<<peak_moving<<" peak_served="<<peak_done
                 <<" max_wait="<<max_wait<<" storage_bytes="<<flow.storage_bytes()<<'\n';
        memory();
        std::cout<<"served="<<served<<" remaining="<<flow.counts().total()
                 <<" wait_ticks="<<waited<<" walk_ticks="<<walk
                 <<" queue_integral="<<area_wait<<" moving_integral="<<area_walk
                 <<" digest="<<stamp<<" result=PASS\n";
    }
};
}
int main(int argc,char** argv) try {
    const Trial trial{
        argc>1?number(argv[1],pitch,2048):512u,
        argc>2?number(argv[2],64,10'000'000):250'000u,
        argc>3?number(argv[3],4,10'000):800u,
        argc>4?number(argv[4],0,3):2u,
        argc>5 && number(argv[5],0,1),
        argc>6?number(argv[6],0,2500):0u};
    require(argc<=7 && !(trial.side%pitch) && trial.window<=trial.people,
            "expected side divisible by 32, people, spread, policy, restore and lead");
    require(!trial.lead || (!trial.resume && trial.lead<=trial.window/4 &&
        (trial.policy==1 || trial.policy==2)),"invalid advance notice");
    trial.run();
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
