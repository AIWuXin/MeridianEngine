#include "rivergate.hpp"
#include <algorithm>
#include <set>

namespace river {
using namespace meridian;
namespace {
Cell actor_location(const State& state,const EntityRow& row) {
    const auto id=row.id.serial;
    if (row.kind!=courier) {
        const auto* plot=state.land.find(id);
        require(plot!=nullptr,"entity without site");
        return {plot->x+plot->width*.5,plot->y+plot->height*.5};
    }
    const auto& traffic=state.roads.traffic();
    if (const auto* trip=traffic.find(id)) {
        const auto* link=trip->stage==Stage::moving?&traffic.network().links()[trip->link]:nullptr;
        return position(*trip,link,traffic.now());
    }
    const auto base=nodes[row.group?3:0];
    return {base.x+static_cast<double>(id%3)*.72-.72,base.y+(row.group?-1:1)*(.7+.84*((id/3)%3))};
}
bool check_ticket(const Ledger& ledger,Id id,bool sent,std::span<const Transfer> transfers) {
    const auto* live=ledger.find(id);
    return live && sent==live->sent.has_value() && std::ranges::equal(transfers,live->legs);
}
}
Vec location(Cell p) {
    return planet::Frame{}.surface({(p.x-p.y)*2.5,-(p.x+p.y)*2.5},radius);
}
Cell position(const Journey& j,const Link* link,Tick now,double fraction) {
    const auto a=nodes.at(j.node);
    if (j.stage!=Stage::moving || !link) return a;
    const auto b=nodes.at(link->to);
    const auto alpha=std::clamp((static_cast<double>(now-j.entered)+fraction)/
                                static_cast<double>(j.due-j.entered),0.,1.);
    return {a.x+(b.x-a.x)*alpha,a.y+(b.y-a.y)*alpha};
}
void State::update_index(bool reset) {
    std::vector<planet::Anchor> upserts;
    const auto live=actors.freeze();
    live.each([&](EntityRow row) {
        if (reset || row.kind==courier || !surface.find(row.id.serial))
            upserts.push_back({row.id.serial,location(actor_location(*this,row)),row.kind==courier?1.:6.,0,1u<<row.kind});
    });
    if (reset) {
        surface=planet::SurfaceIndex(std::move(upserts),timer.now());
        return;
    }
    std::vector<Id> gone;
    surface.region({},~0u,gone);
    std::erase_if(gone,[&](Id id){return live.find({domain,id}).domain!=0;});
    if (gone.empty() && upserts.empty()) {update_index(true);return;}
    surface=surface.edited(upserts,gone);
    if (surface.pending_edits()>surface.size()/2) surface=surface.compacted();
}
const Person* View::person(Id id) const noexcept {
    for (auto& item:people) if (item.id==id) return &item;
    return nullptr;
}
const RoadView* View::road(Id id) const noexcept {
    for (auto& item:roads) if (item.id==id) return &item;
    return nullptr;
}
View State::view() const {
    View out(actors.freeze());
    out.seed=seed;
    out.now=timer.now();
    out.road_version=roads.revision();
    out.actor_version=out.actors.revision();
    out.surface=surface;
    out.surface_version=surface.revision();
    out.west=stock.balance(west_grain).account.stock;
    out.east=stock.balance(east_grain).account.stock;
    out.wood=stock.balance(wood_stack).account.stock;
    out.bread=stock.balance(bread_rack).account.stock;
    out.sold=stock.balance(sold_bread).account.stock;
    out.active=active;
    out.waiting=waiting.size();
    out.in_flight=roads.traffic().counts().total();
    out.progress=active?timer.at(0).value:0;
    out.plots=land.snapshot();
    out.facts=facts;
    out.applied=applied;
    for (auto n:out.actors.outgoing(key(granary),supplies)) if (n.entity==key(oven)) out.supplies=true;
    const auto links=roads.traffic().network().links();
    for (LinkId i=0;i<links.size();++i) {
        const auto id=roads.key(i);
        out.roads.push_back({id,links[i],!roads.find(id),roads.traffic().queue_size(i)});
        if (id==bridge) out.main_open=links[i].passage.capacity!=0;
    }
    out.actors.each([&](EntityRow row) {
        if (row.kind!=courier) return;
        Person p{row.id.serial,actor_location(*this,row),row.group,false,false,{}};
        p.done=out.actors.component(row.entity,finished).has_value();
        p.arrived=out.actors.component(row.entity,delivered).has_value();
        if (const auto* j=roads.traffic().find(p.id)) p.journey=*j;
        out.people.push_back(p);
    });
    return out;
}
View Session::view() const {
    std::optional<View> result;
    engine_.inspect([&](const BoundaryView& boundary){
        result.emplace(boundary.read<State>(world_key).view());
        result->signal=boundary.read<Id>(signal_key);
    });
    return std::move(*result);
}

bool State::valid() const {
    const auto v=actors.freeze();
    const auto& traffic=roads.traffic();
    if (v.domain()!=domain || v.membership().groups()!=2 || !v.membership().audit() ||
        traffic.network().nodes()!=nodes.size() || traffic.now()!=timer.now() || timer.size()!=1 ||
        stock.accounts()!=8 || (stock.cursor() && stock.cursor()->tick>=timer.now())) return false;
    for (U i=1;i<=market;++i) {
        const auto row=v.row(key(i));
        if (!row || row->kind!=i) return false;
    }
    const auto live=traffic.counts().total();
    auto amount=[&](AccountId a){return stock.balance(a).account.stock;};
    for (U i=0;i<8;++i) {
        const auto balance=stock.balance(i);
        if (balance.account.token!=(i<3?1u:i<6?2u:3u) || balance.account.stock>64) return false;
    }
    if (live>64 || live+amount(west_grain)+amount(east_grain)+amount(used_grain)!=64 ||
        amount(wood_stack)+amount(used_wood)!=64 || amount(used_grain)!=amount(used_wood) ||
        amount(sold_bread)+amount(bread_rack)!=amount(used_grain) || amount(flour_source)+amount(used_grain)!=64 ||
        stock.outstanding()!=live+(active?1u:0u) || amount(east_grain)!=waiting.size()+(active?1u:0u) ||
        bool(active)!=bool(ticket) || bool(active)!=bool(timer.active())) return false;
    if (active && (timer.at(0).target!=work_ticks || timer.at(0).rate!=1 ||
        !check_ticket(stock,ticket,false,std::array<Transfer,3>{{{east_grain,used_grain,1},
            {wood_stack,used_wood,1},{flour_source,bread_rack,1}}}))) return false;
    std::set<Id> line(waiting.begin(),waiting.end()),cargoes;
    if (line.size()!=waiting.size() || (active && !line.insert(active).second)) return false;
    bool consistent=true;
    std::size_t sites=0;
    v.each([&](EntityRow row) {
        const auto id=row.id.serial;
        const auto booked=v.component(row.entity,cargo);
        const bool received=v.component(row.entity,delivered).has_value();
        const bool done=v.component(row.entity,finished).has_value();
        if (row.kind>river::shed) consistent=false;
        if (row.kind!=courier) {
            ++sites;
            if (!land.find(id) || booked || received || done) consistent=false;
        } else {
            if (bool(booked)!=bool(traffic.find(id)) || (done && !received) ||
                (received && (!row.group || booked))) consistent=false;
            if (booked && (row.group || *booked<=0 || !cargoes.insert(static_cast<Id>(*booked)).second ||
                !check_ticket(stock,static_cast<Id>(*booked),true,std::array{Transfer{west_grain,east_grain,1}})))
                consistent=false;
            if (received && !done && line.erase(id)!=1) consistent=false;
        }
    });
    return consistent && line.empty() && cargoes.size()==live && sites==land.size();
}

void State::write(ArchiveWriter& w,U& tag) const {
    actors.freeze().write(w,tag);
    land.write(w,tag++);
    roads.write(w,tag);
    write_ledger(w,tag++,stock.snapshot());
    timer.write(w,tag++);
    w.begin({tag++,1,32ULL+8*waiting.size()+48*facts.size()});
    w.integer(seed);
    w.integer(active);
    w.integer(ticket);
    w.integer(static_cast<U>(waiting.size()));
    for (Id id:waiting) w.integer(id);
    w.integer(static_cast<U>(facts.size()));
    for (const auto& f:facts) {
        w.integer(f.step);w.integer(f.at);
        w.integer(static_cast<U>(f.topic));w.integer(static_cast<U>(f.reason));
        w.integer(f.object);w.integer(f.first);w.integer(f.second);
    }
    w.end();
}
State State::read(ArchiveReader& r,U& tag,U revision) {
    if (revision!=1) throw ArchiveError("unsupported Rivergate revision");
    State s(0);
    s.actors=Entities::read(r,tag,{100000,2,300000,500000});
    s.land=SiteGrid::read(r,tag++);
    s.roads=RoadNetwork::read(r,tag,{8,100000,64,0});
    if (!s.stock.restore(read_ledger(r,tag++,{8,65,67}))) throw ArchiveError("invalid stock");
    s.timer=Meters::read(r,tag++,1);
    static_cast<void>(r.expect(tag++));
    s.seed=r.integer<Id>();
    s.active=r.integer<Id>();
    s.ticket=r.integer<Id>();
    const auto count=r.integer<U>();
    if (count>64) throw ArchiveError("invalid arrival queue");
    for (U i=0;i<count;++i) s.waiting.push_back(r.integer<Id>());
    const auto total=r.integer<U>();
    if (total>1000000 || r.remaining()!=48ULL*total) throw ArchiveError("invalid event extent");
    for (U i=0;i<total;++i) {
        const Fact f{r.integer<Id>(),r.integer<Id>(),static_cast<Topic>(r.integer<U>()),
                     static_cast<Reason>(r.integer<U>()),r.integer<Id>(),r.integer<Id>(),r.integer<Id>()};
        if (f.topic>Topic::production || f.reason>Reason::placed || !r.info().tick ||
            f.step!=r.info().tick-1 || f.at<f.step || f.at>r.info().tick) throw ArchiveError("invalid event record");
        s.facts.push_back(f);
    }
    r.end();
    if (s.timer.now()!=r.info().tick || !s.valid()) throw ArchiveError("inconsistent Rivergate state");
    s.update_index(true);
    return s;
}
} // namespace river
