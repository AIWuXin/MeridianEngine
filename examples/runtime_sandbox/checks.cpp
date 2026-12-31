#include "trace.hpp"
#include <algorithm>
#include <array>
#include <future>
#include <iostream>
#include <sstream>

namespace {
using namespace river;
using namespace meridian;
using Path=std::filesystem::path;
bool has(const View& v,Reason reason,Id id) {
    return std::any_of(v.facts.begin(),v.facts.end(),[&](const Fact& f){return f.reason==reason && f.object==id;});
}
void same(const Session& a,const Session& b) {
    require(a.engine().events()==b.engine().events(),"published event mismatch");
    require(a.engine().freeze().bytes()==b.engine().freeze().bytes(),"canonical state mismatch");
    const auto x=a.view(),y=b.view();
    require(x.facts==y.facts && x.surface_version==x.now && y.surface_version==x.now,"fact or surface version");
    for (auto& p:x.people) {
        const auto* left=x.surface.find(p.id);
        const auto* right=y.surface.find(p.id);
        require(left && right && planet::angle(left->direction,right->direction)<1.e-14,"spatial mismatch");
    }
}
void replay(const Path& path,bool closed) {
    Session single({471,1}),multi({471,8,true,true,true,1}),reload({11,4,false,true,false,5});
    require(single.engine().advance(2)==2 && multi.engine().advance(2)==2,"prepare S0");
    const auto s0=single.engine().freeze();
    require(single.view().main_open,"S0 should be open");
    multi.engine().restore(s0);
    const auto input=read_inputs(path);
    auto reversed=input;
    std::reverse(reversed.begin(),reversed.end());
    require(single.submit(input) && multi.submit(reversed) && !single.submit(input),"command key uniqueness");
    require(single.engine().freeze().bytes()==multi.engine().freeze().bytes(),"unstable command order");
    multi.engine().pause();
    require(multi.engine().advance(8)==0 && multi.now()==2,"paused advance");
    bool detour=false,queued=false,reopened=false;
    Tick arrived=0,start=0,end=0;
    for (Tick t=2;t<default_end;++t) {
        require(single.engine().step() && multi.engine().step(),"single step");
        same(single,multi);
        single.audit();
        const auto view=single.view();
        require(single.engine().events().size()==view.facts.size(),"missing publication");
        for (const auto& f:view.facts) {
            if (f.reason==Reason::queued) queued=true;
            if (f.reason==Reason::opened && f.object==bridge) reopened=true;
            if (f.object!=tracked) continue;
            if (f.reason==Reason::admitted && f.first==4) detour=true;
            if (f.reason==Reason::arrived) arrived=f.at;
            if (f.reason==Reason::started) start=f.at;
            if (f.reason==Reason::completed) end=f.at;
        }
        if (view.now==8) {
            require(view.main_open!=closed && view.in_flight==6 && view.person(tracked)->journey->stage==Stage::moving,
                    "S1 needs actual traffic");
            reload.engine().restore(single.engine().freeze());
        } else if (view.now>8) require(reload.engine().step(),"restart step");
        if (view.now>=8) same(single,reload);
    }
    expected(single.view(),closed);
    require(closed==detour && closed==reopened && queued,"route witness");
    require(arrived==(closed?23u:13u) && start==(closed?std::max(24u,18+2*work_ticks):14u) &&
            end==start+work_ticks,"unexpected production chronology");
    std::cout<<"branch="<<(closed?"B":"A")<<" tracked="<<tracked<<" arrived="<<arrived
             <<" started="<<start<<" completed="<<end<<" bread="<<single.view().bread<<"\n";
    reload.engine().restore(s0);
    require(reload.submit(input) && reload.engine().advance(13)==13 && reload.engine().advance(default_end-15)==default_end-15,
            "mixed batches");
    same(single,reload);
    auto broken=s0.bytes();
    broken[broken.size()/2]^=1;
    std::istringstream in(broken,std::ios::binary);
    bool rejected=false;
    try {single.engine().restore(in);} catch (const ArchiveError&) {rejected=true;}
    require(rejected,"corrupted archive accepted");
    same(single,reload);
}
void edits(const Path& path) {
    Session w({12,4});
    require(w.submit(read_inputs(path)),"edits rejected");
    Entity deleted{};
    for (Tick t=0;t<25;++t) {
        require(w.engine().step(),"edit step");
        w.audit();
        const auto v=w.view();
        if (t==0) require(v.plots.size()==5 && has(v,Reason::occupied,12),"site collision");
        if (t==1) require(!v.supplies && v.west==64 && has(v,Reason::no_supply,1),"supply removed");
        if (t==2) {
            deleted=v.actors.find({domain,12});
            require(deleted.domain && v.supplies,"reconnect");
        }
        if (t==4) require(has(v,Reason::in_use,5) && v.in_flight==6,"retire during shipment");
        if (t==5) require(v.road(9) && !v.road(9)->removed,"road add");
        if (t==6) require(v.road(9)->removed && v.person(5)->journey && v.person(5)->journey->link!=no_link,"road retirement");
        if (t==7) require(v.plots.size()==4 && v.actors.row(deleted)->group==1,"migration");
        if (t==8) require(has(v,Reason::retired,12) && has(v,Reason::missing,12) && !v.sold,"owner retired before spend");
        if (t==9) require(!v.actors.contains(deleted) && v.actors.find({domain,13}).handle.slot==deleted.handle.slot,
                          "stale identity");
        if (t==10) require(has(v,Reason::in_use,2) && v.road(2)->link.passage.capacity==3,"issuance owner");
    }
}
void coincidence() {
    Session w;
    const std::array<Input,2> actions{{{0,1,Op::dispatch,{1}},{work_ticks,2,Op::dispatch,{1}}}};
    require(w.submit(actions),"timed dispatch");
    require(w.engine().advance(11+work_ticks)==11+work_ticks,"advance to joint deadline");
    const auto v=w.view();
    const auto first=std::find_if(v.facts.begin(),v.facts.end(),[](auto f){return f.reason==Reason::completed;});
    const auto second=std::find_if(v.facts.begin(),v.facts.end(),[](auto f){return f.reason==Reason::received;});
    require(first<second && second!=v.facts.end() && first->at==second->at && v.progress==0 && v.active==6,
            "old work must settle before new arrivals");
}
// Both producers are real, independent asynchronous calls. Gate the
// second one on a completed future to force opposite completion orders
// without relying on a timer or the OS scheduler for test coverage.
template<class T> std::array<T,2> complete(std::array<T,2> jobs,U flip) {
    auto first=std::async(std::launch::async,[value=jobs[flip]]{return value;}).share();
    auto second=std::async(std::launch::async,[first,value=jobs[1-flip]] {
        first.wait();
        return value;
    });
    return {first.get(),second.get()};
}
void stock_contest() {
    Session w({25,1}),other({25,4,true,true,true});
    constexpr Tick t=12+work_ticks;
    // Deletion sorts before purchases even with the largest sequence.
    // A valid stock unit exists, so a stale owner could really spend it.
    const std::array<Input,3> initial{{{0,0,Op::dispatch,{1}},{t,9,Op::retire,{8}},{t,1,Op::buy,{8}}}};
    for (auto* x:{&w,&other}) {
        require(x->submit(initial) && x->engine().advance(t)==t && x->view().bread==1,"missing first loaf");
    }
    const std::array<Input,2> customers{{{t,3,Op::buy,{7}},{t,2,Op::buy,{6}}}};
    const auto a=complete(customers,0),b=complete(customers,1);
    require(a[0].sequence!=b[0].sequence && w.submit(a) && other.submit(b) && !w.submit(a),
            "duplicate/ordering guard");
    same(w,other);
    require(w.engine().step() && other.engine().step(),"shop step");
    same(w,other);
    const auto v=w.view();
    require(has(v,Reason::missing,8) && has(v,Reason::sold,6) && has(v,Reason::insufficient,7) &&
            !v.bread && v.sold==1,"sale ordering or ownership");
    w.audit();
    other.audit();
}
void accounting() {
    // Independent tasks finish in different orders. Only their logical
    // source and sequence determine which one obtains the last free slot.
    for (U reverse=0;reverse<2;++reverse) {
        Ledger ledger({{1,2},{1,0,1},{2,0},{2,0}});
        const std::array<Transfer,2> legs{{{0,1,1},{2,3,1}}};
        const std::array<Instruction,2> ops{{{Operation::settle,0,{0,2}},{Operation::settle,0,{0,1}}}};
        auto a=ledger.apply(std::array{Event{0,1,1,0,0}},ops,legs);
        require(a.front().result==Result::insufficient && ledger.balance(0).available()==2,"partial exchange");
        const auto orders=complete(std::array<Event,2>{{{1,0,5,0,1},{1,0,2,0,1}}},reverse);
        const auto receipts=ledger.apply(orders,ops,legs);
        require(receipts.size()==2 && receipts[0].key.source==2 && receipts[0].accepted() &&
                receipts[1].result==Result::full && ledger.balance(0).available()==1 && ledger.audit(),"slot conflict");
        const auto before=ledger.snapshot();
        bool rejected=false;
        try {static_cast<void>(ledger.apply(orders,ops,legs));}
        catch (const std::invalid_argument&) {rejected=true;}
        require(rejected && before==ledger.snapshot(),"double spend");
        const std::vector<Transfer> many(17,{0,1,1});
        const std::array<Instruction,1> wide{{{Operation::settle,0,{0,17}}}};
        require(ledger.apply(std::array{Event{2,0,1,1,0}},wide,many)[0].result==Result::invalid &&
                ledger.snapshot().accounts==before.accounts,"split 17 legs");
    }
    Ledger maxed({{1,UINT64_MAX},{1,0}});
    const std::array<Transfer,2> overflow{{{0,1,UINT64_MAX},{0,1,1}}};
    const auto receipt=maxed.apply(std::array{Event{0,0,1,1,0}},
        std::array{Instruction{Operation::reserve,0,{0,2}}},overflow);
    require(receipt[0].result==Result::overflow && !maxed.balance(0).held && maxed.audit(),"overflow");
}
}
#ifdef _WIN32
int wmain(int argc,wchar_t** argv) try {
#else
int main(int argc,char** argv) try {
#endif
    require(argc==2,"input directory required");
    const Path folder=argv[1];
    replay(folder/"A.txt",false);
    replay(folder/"B.txt",true);
    edits(folder/"edited.txt");
    coincidence();
    stock_contest();
    accounting();
    std::cout<<"stepwise=1 reload=1 parallel=1 ledger=1 stock_contest=1 opposite_task_completion=1 deletion=1 simultaneous_completion=1 result=PASS\n";
} catch (const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
