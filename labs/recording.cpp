#include "metrics.hpp"
#include <meridian/access_codec.hpp>
#include <meridian/command_log.hpp>
#include <meridian/executor.hpp>
#include <array>
#include <filesystem>
#include <optional>
#include <string_view>
#include <tuple>
#include <sstream>
#include <vector>

namespace {
using namespace meridian;
using namespace meridian::planet;
using namespace lab;
namespace fs=std::filesystem;
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr U32 side=512,pitch=16,duration=800,edit_at=200,cut=400,until=6'000;
constexpr U32 depart=1,build=2;

struct Image {
    ArchiveId id;
    std::string bytes;
};
template<class Write>
Image image(SaveInfo info,ArchivePacking kind,Write write) {
    std::ostringstream stream(std::ios::binary);
    ArchiveWriter out(stream,info,kind);
    write(out);
    out.finish();
    return {out.identity(),stream.str()};
}
Image encode(const CommandLog& history,ArchivePacking encoding=ArchivePacking::raw) {
    return image(history.header(),encoding,[&](ArchiveWriter& out){history.write(out);});
}
CommandLog decode(const Image& data,ArchiveId base,U32 people) {
    std::istringstream input(data.bytes,std::ios::binary);
    ArchiveReader reader(input);
    auto log=CommandLog::read(reader,base,{until,people+1,2ULL*people+1024,1024});
    require(reader.identity()==data.id,"changed recording identity");
    return log;
}

// Only input generation uses the seed. Replay uses the actual recorded slots,
// addresses and planning decisions, including the edits made while queuing.
U32 origin(U32 id) { return static_cast<U32>(draw(171,id,4,2)%(side*side)); }
std::vector<U32> expansion() {
    std::vector<U32> ids;
    for (U32 y=0;y<side;y+=pitch)
        for (U32 x=0;x<side;x+=pitch) ids.push_back((y+4)*side+x+4);
    return ids;
}

struct World {
    U32 people;
    AccessFlow flow;
    std::vector<Served> receipts;
    U64 walking{},waiting{},queue_area{},moving_area{};
    U32 dispatched{};
    static AccessFlow create(U32 count) {
        std::vector<TravelCell> cells(side*side);
        std::vector<U32> quota(cells.size(),5);
        for (U32 y=0;y<side;y+=pitch) for (U32 x=0;x<side;x+=pitch) {
            const auto id=(y+8)*side+x+8;
            cells[id].terminal=true;
            quota[id]=1;
        }
        return {Lattice::rectangle(side,side),std::move(cells),std::move(quota),count};
    }
    explicit World(U32 n):World(n,create(n)) {}
    World(U32 n,AccessFlow&& loaded):people(n),flow(std::move(loaded)) {receipts.reserve(n);}
    void accept(U32 slot,U32 from) {
        require(slot==dispatched && slot<people && flow.submit(slot,from),"bad starting slot");
        ++dispatched;
    }
    void expand(std::span<const U32> cells) {
        std::vector<FlowEdit> edits;
        for (const auto cell:cells) edits.push_back({{cell,{1,false},{1,true}},5,1});
        require(flow.apply(edits),"stale or duplicate planned terminal");
    }
    void step() {
        for (const auto& receipt:flow.step()) {
            receipts.push_back(receipt);
            waiting+=receipt.waited;
            walking+=receipt.finish-receipt.start-receipt.waited;
        }
        auto counts=flow.counts();
        require(counts.total()+receipts.size()==dispatched && !counts.pending,"population mismatch");
        queue_area+=counts.queued;
        moving_area+=counts.moving;
    }
    void play(const CommandLog& log) {
        require(flow.now()==log.base().info.tick,"wrong resume tick");
        auto cursor=log.scan(flow.now(),log.end_tick());
        auto item=cursor.next();
        while (flow.now()<log.end_tick()) {
            while (item && item->event.tick==flow.now()) {
                const auto a=item->arguments;
                if (item->event.payload==build) {
                    require(item->event.phase==0 && a.size()==1024,"bad construction");
                    expand(a);
                } else {
                    require(item->event.payload==depart && item->event.phase==1 &&
                        a.size()>=2 && a.size()<=16 && a.front()==dispatched,"bad visit");
                    for (const auto x:a.subspan(1)) accept(dispatched,x);
                }
                item=cursor.next();
            }
            step();
        }
        require(!item,"unapplied command");
    }
    void direct(Tick end,bool edit) {
        while (flow.now()<end) {
            if (edit && flow.now()==edit_at) expand(expansion());
            const auto limit=flow.now()<duration?(flow.now()+1)*people/duration:people;
            while (dispatched<limit) accept(dispatched,origin(dispatched));
            step();
        }
    }
    U64 audit() const {
        require(flow.now()==until && dispatched==people && receipts.size()==people &&
            flow.counts().total()==0 && queue_area==waiting && moving_area==walking,"incomplete visits");
        std::vector<bool> seen(people);
        U64 check=0;
        for (const auto& s:receipts) {
            require(s.id<people && !seen[s.id] && s.finish>=s.start &&
                s.start==((U64{s.id}+1)*duration-1)/people && s.finish-s.start>=s.waited,
                "invalid receipt");
            seen[s.id]=true;
            check=mix64(check^draw(s.terminal,s.id,s.finish,s.waited));
        }
        return check;
    }

    SaveInfo info() const noexcept {return {2,0x4d52000000000000ULL+people,flow.now()};}
    void write(ArchiveWriter& out) const {
        out.begin({1,1,52});
        out.array<U32>(std::array{side,pitch,duration,people,dispatched});
        out.array<U64>(std::array{walking,waiting,queue_area,moving_area});
        out.end();
        write_access_flow(out,2,flow.snapshot());
        out.begin({3,1,32ULL*receipts.size()});
        for (const auto& r:receipts) {
            out.array<U32>(std::array{r.id,r.terminal});
            out.array<U64>(std::array{r.start,r.finish,r.waited});
        }
        out.end();
    }
    Image save(ArchivePacking packing=ArchivePacking::raw) const {
        return image(info(),packing,[&](ArchiveWriter& out){write(out);});
    }
    // Recover the allocation, time, service map, active queue, receipts
    // and integrals using no data from the previous in-memory instance.
    static World load(ArchiveReader& in,U32 n,bool edited) {
        require(in.info()==SaveInfo{2,0x4d52000000000000ULL+n,cut},"wrong checkpoint");
        std::array<U32,5> meta{};
        std::array<U64,4> totals{};
        require(in.expect(1).bytes==52,"bad city metadata size");
        in.array<U32>(meta);
        in.array<U64>(totals);
        in.end();
        require(meta==std::array{side,pitch,duration,n,n/2},"wrong daily issue count");
        World result(n,read_access_flow(in,2,{side*side,n,n/2}));
        auto& f=result.flow;
        const auto g=f.field().grid();
        require(!g.spherical() && g.width()==side && g.height()==side &&
            f.slots()==n && f.now()==cut && !f.counts().pending,"inconsistent flow frame");
        const auto original=[](U32 cell) {
            return cell%pitch==8 && (cell/side)%pitch==8;
        };
        for (U32 i=0;i<g.size();++i) {
            const auto extra=i%pitch==4 && (i/side)%pitch==4;
            const bool terminal=original(i) || (extra && edited);
            require(f.field().cells()[i]==TravelCell{1,terminal} &&
                f.quota()[i]==(terminal?1u:5u),"changed service capacity");
        }
        result.dispatched=meta[4];
        const auto served=result.dispatched-f.counts().total();
        require(in.expect(3).bytes==32ULL*served,"wrong number of completed visits");
        std::vector<bool> seen(result.dispatched);
        std::vector<Tick> last(g.size(),UINT64_MAX);
        const auto mark=[&](U32 id,Tick start) {
            require(id<result.dispatched && !seen[id] &&
                start==((U64{id}+1)*duration-1)/n,"invalid visited slot");
            seen[id]=true;
        };
        for (U32 i=0;i<served;++i) {
            const Served r{in.integer<U32>(),in.integer<U32>(),in.integer<U64>(),
                           in.integer<U64>(),in.integer<U64>()};
            mark(r.id,r.start);
            require(r.finish>=r.start && r.finish<cut && r.waited<=r.finish-r.start &&
                r.terminal<g.size() && f.field().cells()[r.terminal].terminal &&
                (original(r.terminal) || r.finish>=edit_at) && last[r.terminal]!=r.finish,
                "invalid service receipt");
            if (i) {
                const auto& prev=result.receipts.back();
                require(std::tie(prev.finish,prev.id)<std::tie(r.finish,r.id),"receipt order");
            }
            last[r.terminal]=r.finish;
            result.waiting+=r.waited;
            result.walking+=r.finish-r.start-r.waited;
            result.receipts.push_back(r);
        }
        in.end();
        in.finish();
        result.queue_area=result.waiting;
        result.moving_area=result.walking;
        for (U32 i=0;i<n;++i) if (const auto* v=f.find(i)) {
            mark(v->id,v->start);
            const U64 delay=v->waited+(v->stage==VisitStage::queued?cut-v->ready:0);
            require(delay<=cut-v->start,"bad active age");
            result.queue_area+=delay;
            result.moving_area+=cut-v->start-delay;
        }
        require(totals==std::array{result.walking,result.waiting,result.queue_area,
                                   result.moving_area},"bad integrated totals");
        return result;
    }
};

CommandLog issue(ArchiveId base,U32 people,Executor& workers,Samples& cost) {
    CommandLog log(base);
    std::vector<Command> commands;
    std::vector<std::array<U32,16>> buffer(1+people/duration);
    U32 id=0;
    for (U32 t=0;t<duration;++t) {
        commands.clear();
        const auto last=U64{t+1}*people/duration;
        while (id<last) {
            auto& a=buffer.at(commands.size());
            auto first=id;
            a[0]=first;
            auto stop=std::min<U64>(last,first+1+draw(7,id,t,0)%15);
            while (id<stop) {
                a[id-first+1]=origin(id);
                ++id;
            }
            commands.push_back({{t,1,0,first,depart},std::span<const U32>(a).first(id-first+1)});
        }
        std::reverse(commands.begin(),commands.end());
        Stopwatch submit;
        require(log.append(t+1,commands,&workers),"input rejected");
        cost.add(submit.ms());
    }
    require(id==people && log.append(until,{}),"missing people");
    return log;
}

CommandLog plan(const CommandLog& original,Executor& workers) {
    Stopwatch fork;
    auto result=original.branch(edit_at);
    const auto fork_ms=fork.ms();
    std::vector<Command> inputs;
    auto cursor=original.scan(edit_at,until);
    while (auto cmd=cursor.next()) inputs.push_back(*cmd);
    const auto cells=expansion();
    inputs.push_back({{edit_at,0,0,1,build},cells});
    // Reverse all departures and mix the planning edit into their middle.
    std::reverse(inputs.begin(),inputs.end());
    std::swap(inputs[0],inputs[inputs.size()/2]);
    Stopwatch merge;
    require(result.append(until,inputs,&workers),"cannot append plan");
    const auto append_ms=merge.ms();
    std::cout<<"branch_tick="<<edit_at<<" edits="<<cells.size()<<" prefix_ms="<<fork_ms
        <<" sorted_inputs="<<inputs.size()<<" merge_ms="<<append_ms<<'\n';
    return result;
}

struct Summary {
    U64 stamp,wait,walk;
    Tick last;
};
fs::path location(const fs::path& root,bool edited,bool log) {
    return root/((edited?std::string("expanded"):std::string("base"))+
                 (log?".commands":".world"));
}
Summary replay(U32 people,const CommandLog& log,bool edited,const fs::path& destination) {
    // Independent producer writes individuals directly. The second run only
    // consumes recorded arguments, restoring a live queue halfway through.
    World direct(people);
    direct.direct(cut,edited);
    const auto raw=encode(log);
    Stopwatch save;
    const auto compact=encode(log,ArchivePacking::compact);
    const auto saved=save.ms();
    Stopwatch read;
    const auto restored=decode(compact,log.base(),people);
    const auto loaded=read.ms();
    require(compact.id==raw.id && encode(restored).bytes==raw.bytes,"noncanonical recording");
    const auto checkpoint=direct.save();
    Image encoded{};
    {
        World first(people);
        first.play(restored.branch(cut));
        require(checkpoint.bytes==first.save().bytes,"midday state differs");
        encoded=first.save(ArchivePacking::compact);
    }
    Stopwatch rebuild;
    std::istringstream disk(encoded.bytes,std::ios::binary);
    ArchiveReader input(disk,{64ULL<<20,3});
    World recorded=World::load(input,people,edited);
    const auto rebuild_ms=rebuild.ms();
    require(input.identity()==checkpoint.id && recorded.save().bytes==checkpoint.bytes,
            "checkpoint resume mismatch");
    const auto outstanding=recorded.flow.counts();
    require(outstanding.total()>0,"no midday traffic");
    auto suffix=restored.after(checkpoint.id);
    const auto part=encode(suffix,ArchivePacking::compact);
    auto loaded_suffix=decode(part,checkpoint.id,people);
    if (!destination.empty()) {
        WriteOptions options;
        options.packing=ArchivePacking::compact;
        const auto world=save_atomic(location(destination,edited,false),recorded.info(),
            [&](auto& writer){recorded.write(writer);},options);
        const auto inputs=save_atomic(location(destination,edited,true),suffix.header(),
            [&](auto& writer){suffix.write(writer);},options);
        require(world==checkpoint.id && inputs==part.id,"saved pair mismatch");
    }
    recorded.play(loaded_suffix);
    direct.direct(until,edited);
    const auto stamp=recorded.audit();
    require(stamp==direct.audit() && direct.receipts==recorded.receipts,"receipts differ");
    const auto final=recorded.save();
    require(final.bytes==direct.save().bytes,"final state differs");
    std::cout<<"expanded="<<edited<<" commands="<<log.size()<<" words="<<log.words()<<" pages="<<log.pages()
        <<" raw="<<raw.bytes.size()<<" compact="<<compact.bytes.size()<<" suffix="<<part.bytes.size()
        <<" save_ms="<<saved<<" load_ms="<<loaded<<" checksum="<<raw.id.checksum
        <<" resumed_tick="<<cut<<" active="<<outstanding.total()<<" queued="<<outstanding.queued
        <<" checkpoint_compact="<<encoded.bytes.size()<<" checkpoint_crc="<<checkpoint.id.checksum
        <<" suffix_crc="<<part.id.checksum<<" rebuild_ms="<<rebuild_ms
        <<" mid_equal="<<checkpoint.bytes.size()<<" final_equal="<<final.bytes.size()
        <<" compared="<<recorded.receipts.size()<<" waited="<<recorded.waiting<<" walked="<<recorded.walking
        <<" queue_area="<<recorded.queue_area<<" moving_area="<<recorded.moving_area
        <<" last="<<recorded.receipts.back().finish<<" digest="<<stamp<<'\n';
    return {stamp,recorded.waiting,recorded.walking,recorded.receipts.back().finish};
}
void restart(U32 n,const fs::path& root,bool edited) {
    const auto path=location(root,edited,false),commands=location(root,edited,true);
    ArchiveInput disk(path);
    ArchiveReader in(disk,{64ULL<<20,3});
    auto current=World::load(in,n,edited);
    const auto id=in.identity();
    ArchiveInput journal(commands);
    ArchiveReader reader(journal,{64ULL<<20,1});
    const auto log=CommandLog::read(reader,id,{until-cut,n+1,2ULL*n+1024,1024});
    require(log.end_tick()==until && log.size(),"missing command suffix");
    const auto traffic=current.flow.counts();
    const auto midday=current.save();
    current.play(log);
    const auto check=current.audit();
    // Reconstruct the control only after all restored commands have run.
    World reference(n);
    reference.direct(cut,edited);
    require(midday.bytes==reference.save().bytes,"foreign starting state");
    reference.direct(until,edited);
    const auto final=current.save();
    require(reference.receipts==current.receipts && final.bytes==reference.save().bytes &&
        check==reference.audit(),"foreign receipt mismatch");
    std::cout<<"restart="<<edited<<" resumed_tick="<<id.info.tick
        <<" checkpoint_compact="<<fs::file_size(path)<<" suffix="<<fs::file_size(commands)
        <<" checkpoint_crc="<<id.checksum<<" suffix_crc="<<reader.identity().checksum
        <<" active="<<traffic.total()<<" queued="<<traffic.queued
        <<" mid_equal="<<midday.bytes.size()<<" final_equal="<<final.bytes.size()
        <<" compared="<<current.receipts.size()<<" waited="<<current.waiting
        <<" walked="<<current.walking<<" last="<<current.receipts.back().finish
        <<" digest="<<check<<'\n';
}
}
int main(int argc,char** argv) try {
    const auto count=argc>1?number(argv[1],10'000,1'000'000):1'000'000u;
    const auto lanes=argc>2?number(argv[2],1,16):4u;
    const std::string_view mode=argc==5?argv[3]:"";
    require(argc<=3 || (argc==5 && (mode=="write" || mode=="resume")),
            "expected people workers [write|resume directory]");
    const fs::path directory=argc==5?fs::path(argv[4]):fs::path{};
    if (mode=="resume") {
        require(!directory.empty(),"choose a checkpoint directory");
        restart(count,directory,false);
        restart(count,directory,true);
        std::cout<<"read_pairs=2 repeated_receipts="<<count*2<<" result=PASS\n";
        return 0;
    }
    if (mode=="write") require(fs::create_directory(directory),"choose a new checkpoint directory");
    std::cout<<"recording people="<<count<<" workers="<<lanes<<" side="<<side<<" duration="<<duration
        <<" ticks="<<until<<" initial_terminals="<<(side/pitch)*(side/pitch)<<'\n';
    Executor pool(lanes);
    Samples samples;
    const auto base=World(count).save();
    const auto original=issue(base.id,count,pool,samples);
    samples.print("commit_batch");
    const auto revised=plan(original,pool);
    require(revised.size()==original.size()+1 && revised.words()==original.words()+1024,
        "departure batch lost");
    const auto a=replay(count,original,false,directory);
    const auto b=replay(count,revised,true,directory);
    require(a.stamp!=b.stamp,"no service difference");
    memory();
    std::cout<<"base_equal="<<(original.base()==revised.base())<<" repeated_receipts="<<count*2
        <<" before_total="<<a.wait+a.walk<<" after_total="<<b.wait+b.walk
        <<" before_last="<<a.last<<" after_last="<<b.last<<" result=PASS\n";
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
