// Standalone scale probes. Timings are for the operation indicated, not
// frame rates and not the linked-population transport experiment.
#include "metrics.hpp"
#include <meridian/entities.hpp>
#include <meridian/road_network.hpp>
#include <meridian/surface_index.hpp>
#include <array>
#include <numbers>
#include <random>

namespace {
using namespace meridian;
using namespace lab;
using U=std::uint32_t;
using Count=std::uint64_t;
constexpr U domains=64;
void report(const Entities& db,const char* phase,U count,double ms,U reused=0) {
    auto v=db.freeze();
    const auto s=v.storage();
    std::cout<<std::fixed<<std::setprecision(4)<<"phase="<<phase<<" edits="<<count<<" live="<<v.size()
             <<" extent="<<v.extent()<<" pages="<<s.pages<<" serial_pages="<<s.serial_pages
             <<" reused="<<reused<<" ms="<<ms<<" per_s="<<(1000.*count/ms)<<'\n';
    memory();
}
void grow(Entities& db,U n,const char* phase) {
    double elapsed;
    U reused=0;
    {
        std::vector<Spawn> input;
        input.reserve(n);
        for (U i=0;i<n;++i) input.push_back({1,i%domains});
        Stopwatch timer;
        auto change=db.apply({input});
        elapsed=timer.ms();
        require(change && change->created.size()==n,"spawn failed");
        reused=change->reused_slots;
    }
    report(db,phase,n,elapsed,reused);
}
void scale() {
    Entities db(1,domains);
    grow(db,100000,"initial");
    grow(db,29900000,"expand");
    const auto pages=db.freeze().storage().pages;
    double elapsed;
    {
        std::vector<Entity> old;
        old.reserve(10000000);
        for (U i=20000000;i<30000000;++i) old.push_back(db.freeze().at(i));
        Stopwatch timer;
        require(db.apply({{},old}).has_value(),"retirement failed");
        elapsed=timer.ms();
    }
    report(db,"retire",10000000,elapsed);
    grow(db,10000000,"refill");
    auto final=db.freeze();
    require(final.size()==30000000 && final.storage().pages==pages,"excess pages");
    U stale=0;
    for (U i=20000000;i<30000000;++i) {
        stale+=final.contains({1,{i,1}}) || final.find({1,Count{i}+1}).domain!=0;
        require(final.at(i).handle.generation==3,"unreused slot");
    }
    require(!stale && final.membership().audit(),"stale entity");
    std::cout<<"stale_hits="<<stale<<" checked=10000000 pages_reused="<<pages-20000000/2048<<"\n";
}
void churn(bool endurance) {
    const U size=endurance?1000000:100000;
    const U change=endurance?size:size/100;
    const U rounds=endurance?500:300;
    Entities db(1,domains);
    grow(db,size,"initial");
    std::vector<Entity> retiring(change);
    std::vector<Spawn> spawn(change);
    for (U i=0;i<change;++i) spawn[i]={1,(i+1)%domains};
    Samples edits;
    Count stale=0;
    Stopwatch all;
    for (U round=0;round<rounds;++round) {
        const auto before=db.freeze();
        for (U i=0;i<change;++i) retiring[i]=before.at(size-1-i*(size/change)-round%(size/change));
        Stopwatch timer;
        const auto result=db.apply({spawn,retiring});
        edits.add(timer.ms());
        require(result && result->reused_slots==change && db.freeze().extent()==size,"failed to recycle");
        const auto next=db.freeze();
        for (const auto& e:retiring) stale+=next.contains(e) || !before.contains(e);
        if (round==0 || (round+1)%(rounds/3)==0) {
            std::cout<<"round="<<round+1<<" held_versions=2\n";
            report(db,"replace",2*change,edits.data.back(),change);
        }
    }
    const double elapsed=all.ms();
    const Count operations=2ULL*rounds*change;
    const auto final=db.freeze();
    require(!stale && final.membership().audit() && final.size()==size,"churn failed");
    edits.print("replace");
    std::cout<<"operations="<<operations<<" rounds="<<rounds<<" stale_hits="<<stale
             <<" wall_ms="<<elapsed<<" operations_per_s="<<1000.*static_cast<double>(operations)/elapsed<<"\n";
    memory();
}
void graph() {
    constexpr U n=1000000,k=10,chunk=25000;
    Entities db(1,domains);
    grow(db,n,"initial");
    Samples insert;
    Stopwatch wall;
    for (U start=0;start<n;start+=chunk) {
        const auto v=db.freeze();
        std::vector<RelationEdit> edges;
        edges.reserve(k*chunk);
        for (U i=start;i<start+chunk;++i) for (U j=0;j<k;++j)
            edges.push_back({v.at(i),v.at((i+(j+1)*7907)%n),1+j%3});
        Stopwatch timer;
        require(db.apply({{},{},{},{},edges}).has_value(),"invalid directed edit");
        insert.add(timer.ms());
    }
    const auto ms=wall.ms();
    insert.print("insert_250000");
    const auto view=db.freeze();
    const auto storage=view.storage();
    require(storage.relations==k*n,"edge count");
    std::cout<<"relations="<<storage.relations<<" relation_bytes="<<storage.relation_bytes
             <<" bytes_per_edge="<<static_cast<double>(storage.relation_bytes)/(k*n)
             <<" insert_wall_ms="<<ms<<" edges_per_s="<<1000.*k*n/ms<<'\n';
    memory();
    Samples reads;
    reads.data.reserve(50000);
    Count hits=0;
    Stopwatch scan;
    for (U i=0;i<50000;++i) {
        const auto e=view.at(static_cast<U>((Count{i}*84521)%n));
        Stopwatch timer;
        const auto result=i%2?view.outgoing(e):view.incoming(e);
        hits+=result.size();
        reads.add(timer.ms());
    }
    const double query_ms=scan.ms();
    reads.print("adjacency");
    require(hits==50000*k,"missing neighbours");
    std::cout<<"queries=50000 matches="<<hits<<" queries_per_s="<<50000000./query_ms<<'\n';
    std::vector<Entity> retired;
    for (U i=0;i<n;i+=100) retired.push_back(view.at(i));
    Stopwatch timer;
    auto result=db.apply({{},retired});
    require(result && result->removed_relations==2*k*retired.size(),"incident removal");
    report(db,"unlink",static_cast<U>(result->removed_relations),timer.ms());
}
// Same amount of traffic in both experiments. Only the return edges
// differ, connecting districts into one ring in the all-origins case.
void roads(bool connected) {
    constexpr U blocks=32,width=32,n=blocks*width,per=100;
    const auto requests=blocks*(width-1)*per;
    std::vector<U> district(n);
    std::vector<Road> streets;
    for (U i=0;i<n;++i) {
        district[i]=i/width;
        const U next=connected?(i+1)%n:district[i]*width+(i+1)%width;
        streets.push_back({i+1,{i,next,{50,1}}});
    }
    RoadNetwork net(district,streets);
    TripId id=0;
    for (U i=0;i<n;++i) {
        const auto destination=district[i]*width+width-1;
        if (i==destination) continue;
        for (U j=0;j<per;++j)
            require(net.submit({++id,i,destination}),"trip submit");
    }
    require(net.step().empty() && net.traffic().counts().moving==blocks*(width-1),"first departures");
    const auto before=*net.traffic().find(requests);
    const auto moving=*net.traffic().find(1);
    const RoadEdit close{0,RoadAction::passage,width-1,{width-2,width-1,{50,0}}};
    require(net.preview(close)==RoadError::none,"preview");
    auto result=net.apply(close);
    const auto affected=connected?blocks:1u;
    require(result.accepted() && result.partitions==affected && result.origins==affected*width &&
            result.replanned==affected*(width-1)*(per-1) && result.invalidated_entries>0 &&
            result.fallback==(connected?RoadFallback::all_origins:RoadFallback::none) &&
            *net.traffic().find(1)==moving && (connected || *net.traffic().find(requests)==before),
            "unexpected edit impact");
    Stopwatch next;
    require(net.step().empty() && net.traffic().counts().blocked==(width-1)*(per-1),"blocked trips");
    const auto resume_ms=next.ms();
    require(!net.route(0,width-1).reachable() && net.route(n-2,n-1).cost==50,"incorrect service area");
    std::cout<<std::fixed<<std::setprecision(6)<<"probe="<<(connected?"global":"local")
             <<" nodes="<<n<<" partitions="<<blocks<<" trips="<<requests<<" origins="<<result.origins
             <<" affected_partitions="<<result.partitions<<" replanned="<<result.replanned
             <<" invalidated_entries="<<result.invalidated_entries
             <<" fallback="<<(connected?"all_origins":"none")
             <<" edit_ms="<<static_cast<double>(result.elapsed_ns)/1.e6<<" next_step_ms="<<resume_ms
             <<" blocked="<<net.traffic().counts().blocked<<'\n';
    memory();
}
using namespace meridian::planet;
void spatial() {
    constexpr U n=1000000;
    auto point=[](U i) {
        const double y=(i+.5)*(2./n)-1.,theta=2.39996322972865*i,r=std::sqrt(1-y*y);
        return Vec{r*std::cos(theta),y,r*std::sin(theta)};
    };
    std::vector<Anchor> input;
    input.reserve(n);
    for (U i=0;i<n;++i) input.push_back({i,point(i),1,0,1u<<(i%4)});
    Stopwatch setup;
    SurfaceIndex world(std::move(input));
    std::cout<<"points="<<n<<" build_ms="<<setup.ms()<<" tree_bytes="<<world.bytes()<<"\n";
    Samples patch;
    for (U i=0;i<10;++i) {
        std::vector<Anchor> edits;
        for (U j=i*1000;j<(i+1)*1000;++j) edits.push_back({j,point(n-1-j),2,0,2});
        Stopwatch timer;
        world=world.edited(edits);
        patch.add(timer.ms());
    }
    patch.print("move_1000");
    std::vector<NearestAnchor> nearest;
    std::vector<Count> result;
    for (U mode=0;mode<3;++mode) {
        Samples times;
        Count matches=0,tested=0;
        Stopwatch wall;
        for (U i=0;i<5000;++i) {
            const auto center=point((i*35731)%n);
            Stopwatch timer;
            QueryStats q;
            if (!mode) q=world.nearest(center,10,6000000,3,nearest);
            else if (mode==1) q=world.nearby(center,60000,6000000,3,result);
            else q=world.region(std::array{SurfacePlane{center,.99995},SurfacePlane{{0,1,0},-.75}},3,result);
            times.add(timer.ms());
            matches+=q.matched;
            tested+=q.tested;
        }
        const auto elapsed=wall.ms();
        const auto name=mode==0?"nearest10":mode==1?"radius":"region";
        times.print(name);
        require(matches && tested>=matches && (mode || matches==50000),"empty queries");
        std::cout<<"query="<<name<<" matches="<<matches<<" tested="<<tested<<" queries_per_s="<<5000000./elapsed<<"\n";
    }
    Stopwatch timer;
    auto compact=world.compacted();
    require(world.revision()==compact.revision() && !compact.pending_edits(),"compaction");
    std::cout<<"compaction_ms="<<timer.ms()<<" revision="<<compact.revision()<<'\n';
    memory();
}
}
int main(int argc,char** argv) try {
    const std::string_view mode=argc==2?argv[1]:"";
    Stopwatch clock;
    if (mode=="scale") scale();
    else if (mode=="churn") churn(false);
    else if (mode=="billion") churn(true);
    else if (mode=="relations") graph();
    else if (mode=="spatial") spatial();
    else if (mode=="roads") {roads(false);roads(true);}
    else throw std::invalid_argument("expected scale | churn | billion | relations | spatial | roads");
    std::cout<<"scenario="<<mode<<" elapsed_ms="<<clock.ms()<<" result=PASS\n";
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
