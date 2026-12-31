// Non-timing differential. Every endpoint starts from the same archive,
// not from the result of the previous short call.
#include "temporal_history.hpp"
#include <sstream>

namespace {
using namespace lab;
std::string image(const Scenario& world,bool wrong=false) {
    auto snapshot=world.snapshot();
    if (wrong) snapshot.header.schema|=0x80000000u;
    std::ostringstream stream(std::ios::binary);
    ArchiveWriter out(stream,snapshot.header);
    snapshot.save(out);
    out.finish();
    return std::move(stream).str();
}
std::unique_ptr<Scenario> read(const std::string& bytes) {
    std::istringstream input(bytes,std::ios::binary);
    ArchiveReader decoder(input,{4ULL<<30,256});
    return Scenario::load(decoder);
}
// Reference path deliberately takes its samples from the live state
// after a single complete step rather than from the worker receipts.
U64 observed(const Scenario& s) {
    auto result=s.calendar.now();
    for (const auto& c:s.cities) {
        const auto load=c.transport.counts();
        result=mix64(result+c.digest+c.hops);
        result=mix64(result+c.wait_total+c.delivered);
        if (const auto& h=c.back) result=mix64(result+h->digest+mix64(h->wait+h->hops)+h->sent+h->arrived);
        result=mix64(result+(U64{load.queued}<<32)+load.moving);
    }
    for (const auto& f:s.freight) result=mix64(result+f.checksum+mix64(f.received));
    result=mix64(result+s.districts->signature());
    result=mix64(result+s.workshops->signature());
    const auto& r=s.settlements->totals();
    const auto load=s.settlements->active();
    result=mix64(result+mix64(r.digest)+r.wait+mix64(r.hops)+r.changes);
    return mix64(result+mix64(r.sent)+r.arrived+(U64{load.queued}<<32)+load.moving);
}
void malformed(Scenario& live,const std::string& valid) {
    const auto before=live.header();
    auto attempt=[&](const std::string& damaged) {
        bool rejected=false;
        std::unique_ptr<Scenario> pending;
        try {pending=read(damaged);}
        catch (const std::exception&) {rejected=true;}
        require(rejected && !pending && live.header()==before && image(live)==valid,
                "invalid restore contaminated the live world");
    };
    auto corrupt=valid;
    corrupt.back()^=1;
    attempt(corrupt);
    attempt(valid.substr(0,valid.size()-1));
    attempt(image(live,true)); // Valid framing and CRC, unsupported schema.
}
struct Coverage {
    U64 endpoints{},ticks{},multi{},single{},bytes{},rejected{},barriers{},events{},inputs{},moves{},joins{};
};
void series(U32 mask,U32 closures,std::span<const Tick> cuts,Coverage& checked) {
    Executor serial(1);
    Scenario dense;
    dense.initialize(600'000,4,2,serial,true,1,1,true,true,true);
    dense.set_closures(closures);
    // General transit and original accounting; no compact transport,
    // special agenda, stream, tier index or reusable decision cache.
    dense.settlements=std::make_unique<daily::Settlements>(dense.settlements->bands(),false,false);
    proof::Difference diff;
    constexpr U32 radius=3,length=2*radius+1;
    const std::array<U32,6> lanes{1,4,8,4,8,8},towns{0,0,6,2,0,4};
    for (const auto center:cuts) {
        const Tick start=center-radius;
        while (dense.calendar.now()<start) dense.step(serial);
        require(dense.calendar.now()==start,"overlapping endpoint probes");
        const auto seed=image(dense);
        diff.checkpoint=start;
        if (center==110 && !checked.rejected) {
            malformed(dense,seed);
            checked.rejected=3;
        }
        std::array<proof::StepLog,length> expected;
        std::array<U64,length> keys{};
        for (U32 n=1;n<=length;++n) {
            dense.step(serial,nullptr,&expected[n-1]);
            keys[n-1]=observed(dense);
            const auto reference=image(dense);
            const auto index=checked.endpoints%lanes.size();
            Temporal method{mask,256};
            Execution engine(lanes[index],towns[index],true,method.enabled(Temporal::split),
                             method.enabled(Temporal::flows),method.enabled(Temporal::lending));
            auto trial=read(seed);
            Methods{index%2?8u:3u,37}.apply(*trial);
            method.apply(*trial);
            std::array<proof::StepLog,length> records;
            for (auto& row:records) row.delay=index%2==0;
            WindowReceipts receipts;
            U32 done=0;
            try {
                while (done<n) {
                    const auto boundary=trial->calendar.now();
                    const auto due=trial->calendar.next_deadline();
                    const auto result=engine.runtime->window(*trial,n-done,nullptr,records,false,&receipts);
                    require(result.steps && result.steps<=n-done && trial->calendar.now()==boundary+result.steps,
                            "bad interval boundary");
                    if (due==boundary) {
                        require(result.steps==1 && !trial->batch.empty(),"current command not executed");
                        ++checked.inputs;
                    } else require(trial->calendar.now()<=due,"crossed an input");
                    if (result.steps==1) ++checked.single;
                    else ++checked.multi;
                    for (U32 k=0;k<result.steps;++k) {
                        diff.tick=boundary+k;
                        const auto& log=expected[done+k];
                        diff.events(log,records[k]);
                        diff.value("display receipt",0,keys[done+k],receipts.digest(k));
                        checked.moves+=log.moves.size();
                        checked.joins+=log.work.joins.size();
                        checked.events+=log.work.hits.size()+log.region.admissions.size();
                        for (const auto& c:log.cities) checked.events+=c.admissions.size();
                        for (const auto& w:log.wakes) checked.events+=w.admissions.size();
                    }
                    done+=static_cast<U32>(result.steps);
                    ++checked.barriers;
                }
                diff.tick=start+n-1;
                diff.boundary(dense,*trial,true);
                require(image(*trial)==reference,"different canonical state");
            } catch (...) {
                std::cerr<<"commit="<<MERIDIAN_REPLAY_BASE<<" scene=temporal_endpoints seed="<<Population::seed
                         <<" mask="<<mask<<" closures="<<closures<<" start="<<start<<" length="<<n
                         <<" expected_boundary="<<dense.calendar.now()<<" actual_boundary="<<trial->calendar.now()
                         <<" lanes="<<lanes[index]<<" towns="<<towns[index]
                         <<" reproduce=meridian_temporal_endpoints "<<mask<<'\n';
                throw;
            }
            ++checked.endpoints;
            checked.ticks+=n;
            checked.bytes+=reference.size();
        }
        std::cout<<"center="<<center<<" closures="<<closures<<" first="<<start+1
                 <<" last="<<start+length<<" endpoints="<<length<<std::endl;
    }
}
}
int main(int argc,char** argv) try {
    const auto mask=argc>1?number(argv[1],0,Temporal::supported):4071u;
    require(argc<=2 && (mask&Temporal::windows),"usage: temporal_endpoints mask");
    std::cout<<"endpoint_seed="<<Population::seed<<" mask="<<mask<<" rows=600000\n";
    Coverage checked;
    series(mask,5,std::array<Tick,8>{100,110,1300,2799,3000,4199,6000,6100},checked);
    series(mask,0,std::array<Tick,1>{100},checked);
    require(checked.endpoints==63 && checked.ticks==252 && checked.multi && checked.single && checked.inputs &&
            checked.rejected==3 && checked.events && checked.barriers<checked.ticks,"missing endpoint coverage");
    std::cout<<"compared_endpoints="<<checked.endpoints<<" ticks="<<checked.ticks
             <<" ranges="<<checked.multi<<" singles="<<checked.single<<" barriers="<<checked.barriers
             <<" inputs="<<checked.inputs<<" events="<<checked.events<<" joins="<<checked.joins
             <<" moves="<<checked.moves<<" equal_bytes="<<checked.bytes<<" rejects="<<checked.rejected
             <<" differences=0 result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
