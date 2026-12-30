#include <meridian/access_codec.hpp>
#include <meridian/command_log.hpp>
#include <array>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace {
using namespace meridian;
using namespace meridian::planet;
using U32=std::uint32_t;
// The application owns the vocabulary. Store resolved cells and slots,
// not pointer values, mouse coordinates, or an index into a UI buffer.
constexpr U32 send=1,add_terminal=2;
struct Start {ArchiveId id; U32 length,slots,service;};
Start baseline() {
    std::ostringstream disk(std::ios::binary);
    ArchiveWriter out(disk,{1,173,0});
    out.begin({1,1,12});
    out.array<U32>(std::array{7u,3u,0u});
    out.end();
    out.finish();
    std::istringstream file(disk.str(),std::ios::binary);
    ArchiveReader reader(file);
    if (reader.expect(1).bytes!=12) throw ArchiveError("invalid street");
    std::array<U32,3> args{};
    reader.array<U32>(args);
    reader.end();
    reader.finish();
    return {reader.identity(),args[0],args[1],args[2]};
}
std::vector<Served> replay(Start base,const CommandLog& log,bool checkpoint=false) {
    if (base.id!=log.base()) throw ArchiveError("wrong starting street");
    std::vector<TravelCell> cells(base.length);
    cells.at(base.service).terminal=true;
    AccessFlow street(Lattice::rectangle(base.length,1),cells,std::vector<U32>(base.length,1),base.slots);
    CommandLog tail=log;
    auto stream=tail.scan(0,tail.end_tick());
    auto cmd=stream.next();
    std::vector<Served> served;
    while (street.now()<log.end_tick()) {
        if (checkpoint && street.now()==1) {
            if (!served.empty()) throw ArchiveError("example expected only active visitors");
            std::ostringstream bytes(std::ios::binary);
            ArchiveWriter writer(bytes,{1,173,1},ArchivePacking::compact);
            write_access_flow(writer,1,street.snapshot());
            writer.finish();
            std::istringstream disk(bytes.str(),std::ios::binary);
            ArchiveReader reader(disk);
            auto restored=read_access_flow(reader,1,{7,3,3});
            reader.finish();
            if (reader.identity()!=writer.identity() || restored.now()!=1 ||
                restored.counts()!=street.counts()) throw ArchiveError("bad service checkpoint");
            street=std::move(restored);
            // We created the checkpoint from this exact prefix. A matching
            // tick alone is insufficient to establish that relationship.
            tail=log.after(reader.identity());
            stream=tail.scan(street.now(),tail.end_tick());
            cmd=stream.next();
        }
        while (cmd && cmd->event.tick==street.now()) {
            const auto args=cmd->arguments;
            if (cmd->event.payload==send && args.size()>=2) {
                for (auto id:args.subspan(1))
                    if (!street.submit(id,args[0])) throw ArchiveError("invalid departure");
            } else if (cmd->event.payload==add_terminal && !args.empty()) {
                std::vector<FlowEdit> edits;
                for (auto x:args) edits.push_back({{x,{1,false},{1,true}},1,1});
                if (!street.apply(edits)) throw ArchiveError("invalid terminal edit");
            } else throw ArchiveError("invalid command");
            cmd=stream.next();
        }
        for (const auto& receipt:street.step()) served.push_back(receipt);
    }
    return served;
}
}

int main() {
    const auto base=baseline();
    CommandLog original(base.id);
    {
        const std::array<U32,4> party{3,2,1,0}; // cell 3, visitors 2, 1, 0
        if (!original.append(6,std::array{Command{{0,1,2,0,send},party}})) return 1;
    }
    auto plan=original.branch(1);
    {
        const std::array<U32,1> chosen{4};
        if (!plan.append(6,std::array{Command{{1,0,1,0,add_terminal},chosen}})) return 2;
    }
    std::ostringstream disk(std::ios::binary);
    ArchiveWriter writer(disk,plan.header(),ArchivePacking::compact);
    plan.write(writer);
    writer.finish();
    std::istringstream file(disk.str(),std::ios::binary);
    ArchiveReader reader(file);
    const auto restored=CommandLog::read(reader,base.id,{6,2,5,4});
    const auto before=replay(base,original),after=replay(base,restored);
    if (after!=replay(base,plan) || before.size()!=3 || after.size()!=3 ||
        after!=replay(base,restored,true) || before!=replay(base,original,true)) return 3;
    if (before[0]!=Served{0,0,0,3,0} || before[1]!=Served{1,0,0,4,1} ||
        before[2]!=Served{2,0,0,5,2}) return 4;
    if (after[0]!=Served{1,4,0,2,1} || after[1]!=before[0] ||
        after[2]!=Served{2,4,0,3,2}) return 5;
    std::cout<<"commands="<<restored.size()<<" words="<<restored.words()
             <<" last_service="<<before.back().finish<<","<<after.back().finish<<" replay=exact\n";
}
