#include "rivergate.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <thread>

namespace river {
using namespace meridian;
namespace {
constexpr std::array<Road,8> streets{{
    {1,{0,1,{3,8}}}, {2,{1,2,{4,1}}}, {3,{2,3,{3,8}}},
    {4,{1,4,{4,1}}}, {5,{4,5,{6,1}}}, {6,{5,2,{4,1}}},
    {7,{6,0,{3,2}}}, {8,{3,7,{4,2}}}
}};
constexpr std::array<Plot,4> sites{{
    {granary,-10,-4,4,4},{oven,7,1,4,4},{mill,-10,6,3,3},{market,7,-9,4,4}
}};
constexpr std::array<Transfer,3> recipe{{
    {east_grain,used_grain,1},{wood_stack,used_wood,1},{flour_source,bread_rack,1}
}};
constexpr std::array<Transfer,1> delivery{{{west_grain,east_grain,1}}};
constexpr std::array<Transfer,1> purchase{{{bread_rack,sold_bread,1}}};
Reason failure(Result code) {
    switch (code) {
    case Result::full:return Reason::full;
    case Result::insufficient:return Reason::insufficient;
    case Result::overflow:return Reason::overflow;
    case Result::missing:return Reason::missing;
    default:return Reason::invalid;
    }
}
bool connected(const EntityView& actors) {
    const auto target=actors.find({domain,oven});
    for (const auto& n:actors.outgoing(actors.find({domain,granary}),supplies))
        if (n.entity==target) return true;
    return false;
}
void set_field(Entities& actors,Entity e,Field field,std::optional<std::int64_t> v) {
    require(actors.apply({{},{},{},std::array{ComponentEdit{e,field,v}}}).has_value(),"component update failed");
}
}
State::State(Id value)
    :seed(value),roads({0,0,1,1,0,1,0,1},streets),
     stock({{1,64},{1,0,64},{1,0},{2,64},{2,0,64},{2,0},{3,64},{3,0}}),
     timer(std::array{Meter{}}) {
    std::vector<Spawn> initial{{grain_store,0},{bakery,1},{windmill,0},{quay,1}};
    initial.resize(10,{courier,0});
    require(actors.apply({initial}).has_value(),"initial entities");
    std::vector<RelationEdit> edges{{key(granary),key(oven),supplies},{key(mill),key(granary),supplies},
                                    {key(oven),key(market),supplies}};
    for (Id i=tracked;i<=10;++i) edges.push_back({key(granary),key(i),employs});
    require(actors.apply({{},{},{},{},edges}).has_value(),"initial relations");
    require(land.apply(sites).accepted(),"initial sites");
    update_index(true);
}
Entity State::key(Id value) const {return actors.freeze().find({domain,value});}
void State::fact(const StepView& step,Tick at,Topic topic,Reason reason,Id object,Id first,Id second) {
    facts.push_back({step.tick(),at,topic,reason,object,first,second});
    step.emit(static_cast<U>(reason)+1);
}
Receipt State::book(Tick t,Operation op,Id id,std::span<const Transfer> legs) {
    const std::array<Instruction,1> instruction{{{op,id,{0,static_cast<U>(legs.size())}}}};
    return stock.apply(std::array{Event{t,0,0,serial++,0}},instruction,legs).front();
}
void State::send(const StepView& step,U count) {
    const auto at=step.tick();
    const auto view=actors.freeze();
    if (!connected(view)) {
        fact(step,at,Topic::supply,Reason::no_supply,granary,oven);
        return;
    }
    std::vector<Id> ready;
    view.each([&](const auto& row) {
        if (row.kind==courier && !row.group && !view.component(row.entity,cargo) &&
            !view.component(row.entity,delivered)) ready.push_back(row.id.serial);
    });
    std::sort(ready.begin(),ready.end());
    if (!count || ready.empty()) fact(step,at,Topic::transit,Reason::missing,granary);
    for (auto id:ready) {
        if (!count) break;
        --count;
        const auto hold=book(at,Operation::reserve,0,delivery);
        if (!hold.accepted()) {
            fact(step,at,Topic::ledger,failure(hold.result),id,hold.required,hold.available);
            break;
        }
        if (!roads.submit({id,0,3})) {
            require(book(at,Operation::cancel,hold.ticket).accepted(),"failed to cancel delivery");
            fact(step,at,Topic::transit,Reason::duplicate,id);
            continue;
        }
        require(book(at,Operation::send,hold.ticket).accepted(),"lost delivery reservation");
        set_field(actors,key(id),cargo,static_cast<std::int64_t>(hold.ticket));
        fact(step,at,Topic::ledger,Reason::shipped,id,hold.ticket,stock.balance(west_grain).account.stock);
    }
}
void State::run_command(const StepView& step,Op op,std::span<const U> a) {
    const auto t=step.tick();
    const Id subject=a.empty()?0:a.front();
    const auto e=key(subject);
    const auto view=actors.freeze();
    const auto row=view.row(e);
    auto refuse=[&](Topic topic,Reason why) {fact(step,t,topic,why,subject);};
    if (op==Op::dispatch) {send(step,a.front());return;}
    if (op==Op::capacity || op==Op::road || op==Op::erase_road) {
        RoadEdit command{roads.revision(),RoadAction::remove,subject};
        auto why=Reason::removed;
        if (op==Op::capacity) {
            const auto* old=roads.find(subject);
            if (!old) {refuse(Topic::roads,Reason::missing);return;}
            command.action=RoadAction::passage;
            command.link=*old;
            command.link.passage.capacity=a[1];
            why=!a[1]?Reason::closed:(!old->passage.capacity?Reason::opened:Reason::capacity);
        } else if (op==Op::road) {
            command={roads.revision(),RoadAction::add,roads.last_id()+1,{a[0],a[1],{a[2],a[3]}}};
            why=Reason::added;
        }
        if (roads.preview(command)!=RoadError::none) {refuse(Topic::roads,Reason::invalid);return;}
        const auto result=roads.apply(command);
        require(result.accepted(),"road preview mismatch");
        edits.push_back(result);
        fact(step,t,Topic::roads,why,command.id,command.link.passage.capacity,result.replanned);
        return;
    }
    if (op==Op::spawn || op==Op::place) {
        const bool building=op==Op::place;
        const auto x=building?std::bit_cast<std::int32_t>(a[0]):0;
        const auto y=building?std::bit_cast<std::int32_t>(a[1]):0;
        if (building && (x < -15 || x>13 || (x> -5 && x<4) || y < -12 || y>10)) {
            refuse(Topic::entities,Reason::invalid);
            return;
        }
        // Stage identity first. A rejected footprint cannot consume an id.
        auto draft=actors;
        const auto started=draft.apply({std::array{Spawn{building?shed:courier,x>0?1u:0u}}});
        require(started.has_value(),"identity space exhausted");
        const auto entity=started->created.front();
        const auto id=draft.freeze().row(entity)->id.serial;
        if (building) {
            const std::array<Plot,1> plot{{{id,x,y,2,2}}};
            const auto preview=land.preview(plot);
            if (!preview.accepted()) {
                fact(step,t,Topic::entities,Reason::occupied,id,preview.occupant);
                return;
            }
            require(land.apply(plot).accepted(),"site preview mismatch");
        } else {
            require(draft.apply({{},{},{},{},std::array{RelationEdit{key(granary),entity,employs}}}).has_value(),
                    "employer association failed");
        }
        actors=std::move(draft);
        fact(step,t,Topic::entities,building?Reason::placed:Reason::created,id,entity.handle.slot,entity.handle.generation);
        return;
    }
    if (!row) {refuse(Topic::entities,Reason::missing);return;}
    if (op==Op::supply) {
        const auto target=key(a[1]);
        if (a[2]>1 || row->kind==courier || !target.domain || view.row(target)->kind==courier ||
            !actors.apply({{},{},{},{},std::array{RelationEdit{e,target,supplies,a[2]!=0}}})) {
            refuse(Topic::supply,Reason::invalid);return;
        }
        fact(step,t,Topic::supply,a[2]?Reason::connected:Reason::disconnected,subject,a[1]);
    } else if (op==Op::buy) {
        if (row->kind!=courier) {refuse(Topic::ledger,Reason::invalid);return;}
        const auto sale=book(t,Operation::settle,0,purchase);
        fact(step,t,Topic::ledger,sale.accepted()?Reason::sold:failure(sale.result),subject,
             stock.balance(bread_rack).account.stock,stock.balance(sold_bread).account.stock);
    } else {
        // Issuance, a live booking or work in progress pins the owner.
        if (subject<=market || view.component(e,cargo) || active==subject ||
            std::find(waiting.begin(),waiting.end(),subject)!=waiting.end()) {
            refuse(Topic::entities,Reason::in_use);return;
        }
        if (op==Op::move) {
            if (row->kind!=courier || view.component(e,delivered) ||
                !actors.apply({{},{},std::array{TransferGroup{e,row->group,a[1]}}})) {
                refuse(Topic::entities,Reason::invalid);return;
            }
            fact(step,t,Topic::entities,Reason::migrated,subject,row->group,a[1]);
            return;
        }
        const bool building=op==Op::remove;
        if (row->kind!=(building?shed:courier)) {refuse(Topic::entities,Reason::invalid);return;}
        auto draft=actors;
        const auto retired=draft.apply({{},std::array{e}});
        require(retired.has_value(),"retire entity");
        if (building) require(land.apply({},std::array{subject}).accepted(),"remove plot");
        actors=std::move(draft);
        fact(step,t,Topic::entities,Reason::retired,subject,retired->removed_relations);
    }
}
void State::inputs(const StepView& step) {
    require(roads.traffic().now()==step.tick() && timer.now()==step.tick(),"inconsistent simulation boundary");
    facts.clear();
    edits.clear();
    applied.clear();
    serial=0;
    for (const auto& c:step.commands()) {
        const auto& input=applied.emplace_back(Input{c.event.tick,c.event.sequence,
            static_cast<Op>(c.event.payload),std::vector<U>(c.arguments.begin(),c.arguments.end())});
        require(input.command().event==c.event,"invalid recorded command");
        fact(step,step.tick(),Topic::command,Reason::submitted,c.arguments.empty()?0:c.arguments.front(),
             c.event.payload,c.event.sequence);
        run_command(step,input.op,c.arguments);
    }
}
void State::travel(const StepView& step) {
    const Tick t=step.tick();
    std::vector<Journey> before;
    roads.traffic().copy_journeys(before);
    std::vector<Admission> admitted;
    const auto reached=roads.step(&admitted);
    arrivals.assign(reached.begin(),reached.end());
    for (const auto& a:admitted)
        fact(step,t,Topic::transit,Reason::admitted,a.id,roads.key(a.link),a.due);
    for (const auto& j:before) {
        const auto* now=roads.traffic().find(j.request.id);
        if (!now || (now->link==j.link && now->stage==j.stage)) continue;
        if (now->stage==Stage::queued)
            fact(step,t,Topic::transit,Reason::queued,j.request.id,roads.key(now->link),now->ready);
        if (now->stage==Stage::blocked)
            fact(step,t,Topic::transit,Reason::blocked,j.request.id,now->node,now->ready);
    }
    for (const auto& a:arrivals) fact(step,a.finish,Topic::transit,Reason::arrived,a.id,a.waited,a.hops);
}

void State::produce(const StepView& step) {
    const auto t=step.tick(),end=t+1;
    // Settle [t,t+1) first. A new delivery may start a job on boundary
    // t+1, but cannot have contributed to the interval just completed.
    for (auto hit:timer.advance(end)) {
        require(active && ticket && hit.id==0,"unexpected meter hit");
        require(book(t,Operation::send,ticket).accepted(),"reserved recipe unavailable");
        require(book(t,Operation::receive,ticket).accepted(),"reserved recipe cannot settle");
        set_field(actors,key(active),finished,1);
        fact(step,end,Topic::production,Reason::completed,active,stock.balance(bread_rack).account.stock,
             stock.balance(east_grain).account.stock);
        active=ticket=0;
    }
    for (auto arrival:arrivals) {
        const auto e=key(arrival.id);
        const auto booking=actors.freeze().component(e,cargo);
        require(booking && *booking>0 &&
                book(t,Operation::receive,static_cast<Id>(*booking)).accepted(),"cargo receipt failed");
        const std::array<ComponentEdit,2> fields{{{e,cargo,{}},{e,delivered,1}}};
        require(actors.apply({{},{},std::array{TransferGroup{e,0,1}},fields}).has_value(),"arrival ownership");
        waiting.push_back(arrival.id);
        fact(step,end,Topic::ledger,Reason::received,arrival.id,stock.balance(east_grain).account.stock,
             static_cast<Id>(*booking));
    }
    arrivals.clear();
    if (!active && !waiting.empty()) {
        const auto hold=book(t,Operation::reserve,0,recipe);
        if (!hold.accepted()) {
            fact(step,end,Topic::ledger,failure(hold.result),waiting.front(),hold.account,hold.available);
            return;
        }
        ticket=hold.ticket;
        active=waiting.front();
        waiting.pop_front();
        fact(step,end,Topic::ledger,Reason::reserved,active,ticket);
        require(timer.apply(std::array{MeterEdit{0,timer.at(0),{0,work_ticks,1}}}),"start recipe");
        fact(step,end,Topic::production,Reason::started,active,end+work_ticks,ticket);
    }
}

Session::Session(Settings settings)
    :engine_({settings.seed,content,settings.lanes,UINT32_MAX,settings.profile}) {
    require(settings.grain!=0,"zero block size");
    engine_.resource(world_key,State(settings.seed),1,
        [](const State& world,ArchiveWriter& w,U& tag){world.write(w,tag);},State::read);
    engine_.resource(signal_key,Id{},1,[](Id value,ArchiveWriter& w,U& tag) {
        w.begin({tag++,1,8});
        w.integer(value);
        w.end();
    },[](ArchiveReader& r,U& tag,U version) {
        if (version!=1 || r.expect(tag++).bytes!=8) throw ArchiveError("bad signal");
        const auto value=r.integer<Id>();
        r.end();
        return value;
    });
    auto edits=[&] {
        engine_.system({10,{},{world_key}},[](const StepView& step) {
            step.write<State>(world_key).inputs(step);
        });
    };
    auto jobs=[&] {
        engine_.system({30,{},{world_key},{20}},[](const StepView& step) {
            auto& state=step.write<State>(world_key);
            state.produce(step);
            state.update_index();
        });
        engine_.system({20,{},{world_key},{10}},[](const StepView& step) {
            step.write<State>(world_key).travel(step);
        });
    };
    if (settings.reverse) {jobs();edits();}
    else {edits();jobs();}
    // Independent signal samples. Identity and tick select the values.
    // Worker completion order cannot change their canonical reduction.
    engine_.system({40,{},{signal_key},{},{},{},Partition::independent},[settings](const StepView& step) {
        std::array<Id,12> values{};
        for (U i=0;i<values.size();++i) values[i]=step.sample(i);
        step.workers().run(static_cast<U>(values.size()),settings.grain,[&](U,Range range) {
            if (settings.jitter && (range.begin%3)==0) std::this_thread::yield();
            for (U i=range.begin;i<range.end;++i) values[i]^=values[i]>>29;
        });
        auto& light=step.write<Id>(signal_key);
        for (auto n:values) light=light*31+n;
    });
    engine_.check_restore([](const BoundaryView& candidate) {
        const auto& world=candidate.read<State>(world_key);
        const auto events=candidate.events();
        if (world.seed!=candidate.seed() || world.timer.now()!=candidate.tick() ||
            world.facts.size()!=events.size()) throw ArchiveError("inconsistent Rivergate boundary");
        for (std::size_t i=0;i<events.size();++i) {
            const auto& fact=world.facts[i];
            const bool travel=fact.topic==Topic::transit && (fact.reason==Reason::admitted ||
                fact.reason==Reason::arrived || fact.reason==Reason::queued || fact.reason==Reason::blocked);
            const U source=travel?20:fact.at==fact.step?10:30;
            if (events[i].payload!=static_cast<U>(fact.reason)+1 || events[i].source!=source)
                throw ArchiveError("inconsistent Rivergate publication");
        }
        candidate.pending([](const Command& cmd) {
            const Input input{cmd.event.tick,cmd.event.sequence,static_cast<Op>(cmd.event.payload),
                              std::vector<U>(cmd.arguments.begin(),cmd.arguments.end())};
            try {
                if (input.command().event==cmd.event) return;
            } catch (const std::runtime_error&) {}
            throw ArchiveError("unsupported pending Rivergate command");
        });
    });
    engine_.start();
}
void Session::load(const std::filesystem::path& path) {
    ArchiveInput in(path);
    engine_.restore(in);
}
void Session::audit() const {
    const auto boundary=now();
    engine_.inspect<State>(world_key,[&](const State& s) {
        require(s.valid() && s.timer.now()==boundary,"world audit failed");
    });
}
} // namespace river
