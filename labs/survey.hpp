#pragma once
#include "overland.hpp"
#include "district_sites.hpp"
#include <meridian/ledger.hpp>
#include <meridian/corridor_graph.hpp>
#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <meridian/stream.hpp>

// Counterfactual land-only routing, on the exact district ids used by the
// global census. Its water stages never alter live shipments or their clocks.
namespace lab::survey {
using namespace overland;
constexpr std::array<Elevation,3> levels{low,0,high};
constexpr U32 towns=DistrictSites::capacity;
constexpr std::uint8_t depth=9;

// Overlay classification uses exactly the cells whose wetness can change.
// Tile workers copy a shared immutable mask once per page. Replacing it
// invalidates outstanding tickets before any upload can reach the renderer.
struct Shore {
    std::vector<std::uint8_t> first_wet;
    std::array<TileChanges,3> refresh; // low-mid, mid-high, both
    explicit Shore(const Terrain& world):first_wet(world.grid.size()) {
        std::vector<Cell> edits;
        edits.reserve(world.ocean->changes(low,high).size());
        for (U32 stage=1;stage<=2;++stage) {
            const auto start=edits.size();
            for (auto i:world.ocean->changes(levels[stage-1],levels[stage])) {
                first_wet[i]=static_cast<std::uint8_t>(stage);
                edits.push_back(world.grid.cell(i));
            }
            refresh[stage-1]=TileChanges(std::span<const Cell>{edits}.subspan(start));
        }
        refresh[2]=TileChanges(edits);
    }
    void apply(Cell c,std::span<std::uint8_t> data,U32 stage) const {
        if (!refresh[2].intersects(c)) return;
        constexpr U32 side=1u<<depth;
        // Sample the same half-open, face-local cells as the route solver.
        auto axis=[&](U32 page,U32 offset) {
            return static_cast<U32>((((U64{page}<<7)+2*offset+1)<<depth)>>(c.level+7));
        };
        const auto face=static_cast<U32>(c.face)*side*side;
        for (U32 y=0;y<64;++y) {
            const auto row=face+axis(c.y,y)*side;
            for (U32 x=0;x<64;++x) {
                const auto threshold=first_wet[row+axis(c.x,x)];
                if (!threshold) continue;
                auto& material=data[64*y+x];
                if (stage>=threshold) material=material<5?5:6;
                else material=material<7?14:7;
            }
        }
    }
};
class Coast {
    std::shared_ptr<const Shore> current_;
    U32 stage_=1;
    std::mutex mutex_;
public:
    void change(TileStream& stream,std::shared_ptr<const Shore> next,U32 stage) {
        if (next==current_ && stage==stage_) return;
        const auto refresh=current_?current_:next;
        const auto set=current_==next && (stage_+1==stage || stage+1==stage_)?
            std::min(stage_,stage):2u;
        {
            std::lock_guard lock(mutex_);
            current_=std::move(next);
            stage_=stage;
        }
        if (refresh) stream.invalidate(refresh->refresh[set]);
    }
    void decode(Cell c,std::span<std::uint8_t> data) {
        std::shared_ptr<const Shore> source;
        U32 stage;
        {
            std::lock_guard lock(mutex_);
            source=current_;
            stage=stage_;
        }
        terrain::decode(c,data);
        if (source) source->apply(c,data,stage);
    }
};

struct Trace {
    U64 cost=UINT64_MAX;
    std::vector<Vec> points,stops;
    bool found() const noexcept { return cost!=UINT64_MAX; }
};
struct Layer {
    std::unique_ptr<Routes> router;
    CorridorCatalog::Layer graph;
    void load(const Terrain& world,std::span<const CellIndex> stops,Elevation level) {
        std::vector<TravelCell> cells(world.grid.size());
        for (CellIndex i=0;i<world.grid.size();++i) cells[i]=world.travel(i,level);
        for (auto id:stops) cells[id].terminal=true;
        AccessMap map(world.grid,std::move(cells));
        graph=std::make_shared<const CorridorGraph>(map,stops);
    }
    void index(const CorridorCatalog& common,U32 stage) {
        std::vector<Link> links;
        links.reserve(common.entries().size()*2);
        for (const auto& entry:common.entries()) {
            auto edge=entry.segment;
            require(edge.cost<=UINT32_MAX,"oversize survey edge");
            // Different local anchors may share one coarse survey cell.
            const Passage p{std::max(1u,static_cast<U32>(edge.cost)),entry.available(stage)?4u:0u};
            links.push_back({edge.from,edge.to,p});
            links.push_back({edge.to,edge.from,p});
        }
        router=std::make_unique<Routes>(towns,std::move(links),1);
    }
};
struct Pair { NodeId a,b; bool operator==(const Pair&) const=default; };
struct Report {
    Pair selected{};
    std::array<Trace,3> paths;
    Frame frame;
    double radius{};
};
class Atlas {
    Lattice grid_=Lattice::globe(depth);
    std::array<Layer,3> layers_;
    std::vector<Vec> centers_;
    std::unique_ptr<CorridorCatalog> common_;
    Pair demo_{};
    std::shared_ptr<const Shore> shore_;
    Trace trace(U32 index,Pair pair) {
        auto& layer=layers_[index];
        auto& router=*layer.router;
        Trace line;
        auto [a,b]=pair;
        line.cost=router.next(a,b).cost;
        if (!line.found()) return line;
        line.points.push_back(centers_[a]);
        line.stops.push_back(centers_[a]);
        U64 cost=0;
        for (U32 k=0;a!=b;++k) {
            require(k<towns,"loop in demonstration route");
            const auto link=router.first_link(a,b);
            require(link!=no_link,"unreachable intermediate stop");
            auto segment=common_->trace(link/2);
            for (std::size_t j=1;j+1<segment.size();++j) {
                auto at=segment[link&1?segment.size()-1-j:j];
                line.points.push_back(grid_.cell(at.cell).sample());
            }
            const auto edge=router.links()[link];
            line.points.push_back(centers_[edge.to]);
            cost+=edge.passage.ticks;
            a=edge.to;
            require(line.points.back()==centers_[a],"broken physical route");
            line.stops.push_back(centers_[a]);
        }
        require(cost==line.cost,"route duration mismatch");
        return line;
    }
    Pair detour(const Terrain& land) {
        auto& dry=layers_.front();
        auto& tide=*layers_.back().router;
        struct Choice { U32 blocked,edge; };
        std::vector<Choice> options;
        for (U32 i=0;i<dry.graph->segments().size();++i) {
            const auto walk=dry.graph->trace(i);
            U32 blocked=0;
            for (auto sample:walk) blocked+=land.ocean->wet(sample.cell,high);
            if (blocked && walk.size()>=5) options.push_back({blocked,i});
        }
        std::sort(options.begin(),options.end(),[](Choice a,Choice b) {
            return a.blocked!=b.blocked?a.blocked>b.blocked:a.edge<b.edge;
        });
        Pair result{};
        double merit=0;
        for (std::size_t i=0;i<std::min<std::size_t>(48,options.size());++i) {
            const auto c=dry.router->links()[options[i].edge*2];
            auto from=c.from,to=c.to;
            const auto next=tide.next(from,to);
            if (!next.reachable() || next.cost<=c.passage.ticks || next.cost>275) continue;
            const auto earliest=dry.router->next(from,to);
            const auto score=(static_cast<double>(next.cost)/static_cast<double>(earliest.cost))*
                std::min(6u,options[i].blocked);
            if (score>merit) { result={from,to};merit=score; }
        }
        require(merit>0,"no flood detour in test fixture");
        return result;
    }
public:
    // One worker owns the three route caches. UI only receives value reports.
    Atlas() {
        Terrain land(depth,0,3);
        shore_=std::make_shared<Shore>(land);
        centers_=district_sites().centers;
        Ids stops;
        stops.reserve(centers_.size());
        for (auto p:centers_) stops.push_back(grid_.index(Cell::locate(p,depth)));
        for (U32 i=0;i<levels.size();++i) layers_[i].load(land,stops,levels[i]);
        common_=std::make_unique<CorridorCatalog>(std::vector<CorridorCatalog::Layer>{
            layers_[0].graph,layers_[1].graph,layers_[2].graph});
        for (U32 i=0;i<levels.size();++i) layers_[i].index(*common_,i);
        demo_=detour(land);
    }
    std::span<const Link> network(U32 level) const { return layers_.at(level).router->links(); }
    const CorridorCatalog& catalog() const { return *common_; }
    Vec position(LinkId link,double t) const {
        if (link>=network(0).size()) throw std::out_of_range("unknown land link");
        const auto& e=network(0)[link];
        auto a=center(e.from),b=center(e.to);
        if (t<=0.) return a;
        if (t>=1.) return b;
        if (common_->trace(link/2).size()==1) return unit(a*(1.-t)+b*t);
        auto pos=common_->position(link/2,(link&1)?1.-t:t);
        auto sample=[&](CellIndex i) {
            const auto stops=common_->layer(0).stops();
            if (i==stops[e.from]) return a;
            if (i==stops[e.to]) return b;
            return grid_.cell(i).sample();
        };
        return unit(sample(pos.a)*(1.-pos.fraction)+sample(pos.b)*pos.fraction);
    }
    std::shared_ptr<const Shore> mask() const noexcept { return shore_; }
    Pair example() const noexcept { return demo_; }
    Vec center(NodeId i) const { return centers_.at(i); }
    NodeId nearest(Vec p) const noexcept {
        NodeId chosen=0;
        double best=-2.;
        for (NodeId i=0;i<centers_.size();++i) {
            const auto d=dot(p,centers_[i]);
            if (d>best) {best=d;chosen=i;}
        }
        return chosen;
    }
    Report route(Pair endpoints) {
        Report out;
        out.selected=endpoints;
        auto a=centers_.at(endpoints.a),b=centers_.at(endpoints.b);
        auto sum=a+b;
        for (U32 i=0;i<levels.size();++i) {
            auto& line=out.paths[i];
            line=trace(i,endpoints);
            if (!line.points.empty()) sum=sum+line.points[line.points.size()/2];
        }
        auto axis=length(sum)<1.e-8?a:unit(sum);
        out.frame=Frame(axis);
        out.radius=std::max(length(a-axis),length(b-axis));
        for (auto& line:out.paths) for (auto p:line.points)
            out.radius=std::max(out.radius,length(p-axis));
        return out;
    }
};

// Independent transport exercise. A new water stage swaps a prepared
// network. A truck on a retired segment keeps its exact geometry and exit.
// Goods leave the source on first admission, not merely on submission.
class Trial {
    std::array<std::unique_ptr<Transit>,3> prepared_;
    std::unique_ptr<Transit> traffic_;
    Ledger book_;
    std::vector<TicketId> tickets_;
    std::vector<Event> keys_;
    std::vector<Instruction> work_;
    std::vector<Admission> admitted_;
    U32 level_;
    void push(Tick tick,U32 phase,U32 id,Instruction item) {
        keys_.push_back({tick,phase,id,0,static_cast<U32>(work_.size())});
        work_.push_back(item);
    }
public:
    static constexpr U32 standard=512;
    U32 dispatched{},delivered{},switches{};
    U64 hops{},digest{};
    double prepare_ms{},warm_ms{};
    explicit Trial(const Atlas& map,const Report& report,U32 level,U32 count=standard)
        :book_({{1,count,count},{1,0,count}}),tickets_(count),level_(level) {
        const auto [from,to]=report.selected;
        require(from!=to && level<levels.size() && count && count<=40'000,"invalid trial");
        Stopwatch timer;
        for (U32 i=0;i<levels.size();++i) {
            const auto links=map.network(i);
            auto& network=prepared_[i];
            network=std::make_unique<Transit>(towns,std::vector<Link>(links.begin(),links.end()),1);
            Stopwatch warm;
            const auto check=network->route(from,to);
            warm_ms+=warm.ms();
            require(check.cost==report.paths[i].cost,"survey and transport disagree");
        }
        traffic_=std::move(prepared_[level]);
        std::vector<Transfer> legs(count,{0,1,1});
        for (U32 i=0;i<count;++i) {
            require(traffic_->submit({i,from,to}),"trial submission failed");
            push(0,0,i,{Operation::reserve,0,{i,i+1}});
        }
        for (auto r:book_.apply(keys_,work_,legs)) {
            require(r.accepted(),"trial inventory rejected");
            tickets_[r.key.source]=r.ticket;
        }
        prepare_ms=timer.ms();
    }
    U32 total() const noexcept { return static_cast<U32>(tickets_.size()); }
    U32 level() const noexcept { return level_; }
    bool complete() const noexcept { return delivered==total(); }
    const Transit& traffic() const noexcept { return *traffic_; }
    std::span<const Admission> admissions() const noexcept { return admitted_; }
    bool conserved() const {
        const auto a=book_.balance(0),b=book_.balance(1);
        return dispatched<=total() && dispatched>=delivered &&
            a.account.stock==total()-dispatched && a.held==a.account.stock &&
            b.account.stock==delivered && b.inbound==total()-delivered &&
            book_.outstanding()==total()-delivered &&
            traffic_->counts().total()==total()-delivered;
    }
    void change(U32 next) {
        if (next==level_) return;
        auto& target=prepared_.at(next);
        require(traffic_->exchange_network(*target),"incompatible tide network");
        prepared_[level_]=std::move(target);
        level_=next;
        ++switches;
        require(conserved(),"lost goods on network exchange");
    }
    std::span<const Arrival> step() {
        const auto tick=traffic_->now();
        auto arrived=traffic_->step(UINT32_MAX,&admitted_);
        keys_.clear(); work_.clear();
        for (const auto& a:admitted_) {
            require(traffic_->network().links()[a.link].passage.capacity,
                    "admission on retired corridor");
            const auto* live=traffic_->find(a.id);
            require(live && live->due==a.due,"lost admission");
            if (live->hops==1) {
                const auto id=static_cast<U32>(a.id);
                push(tick,1,id,{Operation::send,tickets_[id]});
            }
            ++hops;
            digest=mix64(digest+draw(a.id,a.link,a.entered,a.due));
        }
        for (auto a:arrived) {
            const auto id=static_cast<U32>(a.id);
            push(tick,2,id,{Operation::receive,tickets_[id]});
            digest=mix64(digest+draw(a.id,a.finish,a.waited,a.hops));
        }
        if (!keys_.empty()) for (auto r:book_.apply(keys_,work_)) {
            require(r.accepted() && tickets_[r.key.source]==r.ticket,"trial ledger mismatch");
            if (r.key.phase==1) ++dispatched;
            else ++delivered;
        }
        require(conserved() && (!complete() || book_.audit()),"lost trial inventory");
        return arrived;
    }
};

struct Demonstration {
    Trial sim;
    bool paused=false;
    double position=0.;
    std::vector<Journey> active;
    U32 retired=0;
    Demonstration(const Atlas& map,const Report& report,U32 level):sim(map,report,level) {}
    // Display the last completed decision, interpolating on committed arcs.
    // Rendering a second time at the same position never advances the trial.
    void advance(U32 stage,double to) {
        require(std::isfinite(to) && to>=position && to<1.e12,"invalid preview time");
        bool updated=stage!=sim.level();
        if (updated) sim.change(stage);
        const auto target=static_cast<Tick>(to)+1;
        while (sim.traffic().now()<target && !sim.complete()) {
            sim.step();
            updated=true;
        }
        position=to;
        if (!updated) return;
        sim.traffic().copy_journeys(active);
        retired=0;
        for (auto& j:active)
            if (j.stage==Stage::moving && !sim.traffic().network().links()[j.link].passage.capacity)
                ++retired;
    }
};

class Session {
    struct Result { std::shared_ptr<Atlas> atlas; Report report; };
    std::future<Result> pending_;
    std::future<std::unique_ptr<Demonstration>> preparing_;
    std::shared_ptr<Atlas> atlas_;
public:
    bool enabled=false;
    U32 stage=2;
    std::optional<Report> report;
    std::unique_ptr<Demonstration> delivery;
    bool busy() const noexcept { return pending_.valid() || preparing_.valid(); }
    bool dispatch(bool sync=false) {
        if (!enabled || busy() || !atlas_ || !report || report->selected.a==report->selected.b)
            return false;
        if (delivery && !delivery->sim.complete()) {
            delivery->paused=!delivery->paused;
            return true;
        }
        auto prepare=[atlas=atlas_,route=*report,level=stage,prior=std::move(delivery)]() mutable {
            prior.reset();
            return std::make_unique<Demonstration>(*atlas,route,level);
        };
        if (sync) delivery=prepare();
        else preparing_=std::async(std::launch::async,std::move(prepare));
        return true;
    }
    void update(double dt) {
        if (!enabled || !delivery) return;
        const bool run=!delivery->paused && !delivery->sim.complete();
        delivery->advance(stage,delivery->position+(run?dt*10.:0.));
    }
    Vec moving(const Journey& j) const {
        const auto t=(delivery->position-static_cast<double>(j.entered))/
            static_cast<double>(j.due-j.entered);
        return atlas_->position(j.link,std::clamp(t,0.,1.));
    }
    void open(bool sync=false) {
        enabled=true;
        if (atlas_ || busy()) return;
        auto generate=[]{
            auto atlas=std::make_shared<Atlas>();
            return Result{atlas,atlas->route(atlas->example())};
        };
        if (sync) {
            auto result=generate();
            atlas_=std::move(result.atlas);
            report=std::move(result.report);
        } else pending_=std::async(std::launch::async,generate);
    }
    void select(std::optional<Vec> p,bool origin=false) {
        if (!atlas_ || busy()) return;
        auto endpoints=report->selected;
        if (!p) endpoints=atlas_->example();
        else (origin?endpoints.a:endpoints.b)=atlas_->nearest(*p);
        if (endpoints==report->selected) return;
        pending_=std::async(std::launch::async,[atlas=atlas_,endpoints,prior=std::move(delivery)]() mutable {
            prior.reset();
            return Result{atlas,atlas->route(endpoints)};
        });
    }
    bool poll() {
        using namespace std::chrono_literals;
        if (preparing_.valid()) {
            if (preparing_.wait_for(0s)!=std::future_status::ready) return false;
            delivery=preparing_.get();
            return true;
        }
        if (!pending_.valid() || pending_.wait_for(0s)!=std::future_status::ready) return false;
        auto result=pending_.get();
        atlas_=std::move(result.atlas);
        report=std::move(result.report);
        return true;
    }
    Vec center(NodeId i) const { return atlas_->center(i); }
    std::shared_ptr<const Shore> coast() const noexcept {
        return enabled && atlas_?atlas_->mask():nullptr;
    }
    double zoom(const Camera& cam) const {
        const auto& lens=cam.lens();
        return std::clamp(std::log2(std::max(.035,report->radius*2.7)*cam.radius()/
            lens.base_span),11.5,lens.max_zoom);
    }
};
} // namespace lab::survey
