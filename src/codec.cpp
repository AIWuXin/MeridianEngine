#include <meridian/codec.hpp>
#include <algorithm>
#include <tuple>

namespace meridian {
namespace {
using U32 = std::uint32_t;
using U64 = std::uint64_t;
U32 low(U64 x) { return static_cast<U32>(x); }
U32 high(U64 x) { return static_cast<U32>(x >> 32); }
U64 join(U32 lo, U32 hi) { return (U64{hi} << 32) | lo; }
void check_order(std::span<const Event> events) {
    const auto key = [](const Event& e) {
        return std::tie(e.tick, e.phase, e.source, e.sequence);
    };
    for (std::size_t i = 1; i < events.size(); ++i)
        if (key(events[i-1]) >= key(events[i])) throw ArchiveError("unordered event stream");
}
constexpr U64 event_bytes = 6 * 4;
constexpr U64 link_bytes = 6 * 4;
constexpr U64 journey_bytes = 21 * 4;
}

void write_events(ArchiveWriter& out, U32 tag, std::span<const Event> ordered) {
    check_order(ordered);
    out.begin({tag,1,event_bytes * ordered.size()});
    for (const auto& e : ordered)
        out.array<U32>(std::array{low(e.tick),high(e.tick),e.phase,e.source,e.sequence,e.payload});
    out.end();
}
std::vector<Event> read_events(ArchiveReader& in, U32 tag, U32 max_events) {
    const auto chunk = in.expect(tag);
    if (chunk.bytes % event_bytes || chunk.bytes / event_bytes > max_events)
        throw ArchiveError("invalid event count");
    std::vector<Event> events(static_cast<std::size_t>(chunk.bytes / event_bytes));
    for (auto& e : events) {
        std::array<U32,6> b;
        in.array<U32>(b);
        e = {join(b[0],b[1]),b[2],b[3],b[4],b[5]};
    }
    in.end();
    check_order(events);
    return events;
}

void write_transit(ArchiveWriter& out, U32 tag, const TransitState& state) {
    if (state.links.size() > UINT32_MAX || state.journeys.size() > UINT32_MAX)
        throw ArchiveError("too many links or journeys");
    const auto links = static_cast<U32>(state.links.size());
    const auto count = static_cast<U32>(state.journeys.size());
    // Keep the original byte stream when every request occupies one unit.
    const auto& table=state.timetable;
    if (!table.valid(links)) throw ArchiveError("invalid timetable");
    const bool scheduled=!table.lines.empty();
    const bool weighted=scheduled || std::any_of(state.journeys.begin(),state.journeys.end(),
        [](const auto& j){return j.request.units!=1;});
    const auto lines=static_cast<U32>(table.lines.size());
    U32 offsets=0;
    for (const auto& line:table.lines) offsets+=static_cast<U32>(line.offsets.size());
    const U64 extra=scheduled?12+12ULL*lines+4ULL*offsets:0;
    out.begin({tag,scheduled?3u:weighted?2u:1u,
               20 + link_bytes * links + (journey_bytes+(weighted?4u:0u))*count + extra});
    out.array<U32>(std::array{low(state.now),high(state.now),state.nodes,links,count});
    if (scheduled) {
        out.array<U32>(std::array{static_cast<U32>(table.routing),lines,offsets});
        for (const auto& l:table.lines) {
            out.array<U32>(std::array{l.link,l.period,static_cast<U32>(l.offsets.size())});
            out.array<U32>(l.offsets);
        }
    }
    for (const auto& [a,b,p] : state.links)
        out.array<U32>(std::array{a,b,p.ticks,p.capacity,p.access,p.penalty});
    for (const auto& j : state.journeys) {
        const auto& r = j.request;
        out.array<U32>(std::array{low(r.id),high(r.id),r.origin,r.destination,r.access,r.priority,
            j.node,static_cast<U32>(j.stage),j.link,low(j.start),high(j.start),low(j.ready),high(j.ready),
            low(j.entered),high(j.entered),low(j.due),high(j.due),low(j.waited),high(j.waited),
            low(j.hops),high(j.hops)});
        if (weighted) out.integer(r.units);
    }
    out.end();
}

TransitState read_transit(ArchiveReader& in, U32 tag, TransitLimits limits) {
    const auto chunk=in.next();
    if (!chunk || chunk->tag!=tag || (chunk->revision<1 || chunk->revision>3))
        throw ArchiveError("unsupported transit revision");
    const bool weighted=chunk->revision>=2;
    const bool scheduled=chunk->revision==3;
    std::array<U32,5> head;
    in.array<U32>(head);
    const auto [lo,hi,nodes,edges,count] = head;
    if (!nodes || nodes > limits.nodes || edges > limits.links || count > limits.journeys)
        throw ArchiveError("invalid transit dimensions");
    const auto baseline=link_bytes * edges + (journey_bytes+(weighted?4u:0u))*count;
    TransitState result{join(lo,hi),nodes,{},{}};
    if (scheduled) {
        std::array<U32,3> spec;
        in.array<U32>(spec);
        const auto [policy,lines,offsets]=spec;
        if (policy>1 || !lines || lines>edges || offsets<lines || offsets>limits.departures ||
            in.remaining()!=baseline+12ULL*lines+4ULL*offsets)
            throw ArchiveError("invalid timetable dimensions");
        auto& table=result.timetable;
        table.routing=static_cast<ServiceRouting>(policy);
        table.lines.resize(lines);
        auto remaining=offsets;
        for (auto& line:table.lines) {
            std::array<U32,3> row;
            in.array<U32>(row);
            line.link=row[0];
            line.period=row[1];
            if (line.link>=edges || !row[2] || row[2]>remaining || row[2]>line.period)
                throw ArchiveError("invalid departure count");
            line.offsets.resize(row[2]);
            in.array<U32>(line.offsets);
            remaining-=row[2];
        }
        if (remaining || !table.valid(edges)) throw ArchiveError("invalid departures");
    }
    if (in.remaining()!=baseline) throw ArchiveError("invalid transit length");
    result.links.resize(edges);
    result.journeys.resize(count);
    for (auto& link : result.links) {
        std::array<U32,6> b;
        in.array<U32>(b);
        link = {b[0],b[1],{b[2],b[3],b[4],b[5]}};
    }
    for (auto& j : result.journeys) {
        std::array<U32,21> b;
        in.array<U32>(b);
        if (b[7] > static_cast<U32>(Stage::blocked)) throw ArchiveError("unknown journey stage");
        j = {{join(b[0],b[1]), b[2],b[3],b[4],b[5]},b[6],static_cast<Stage>(b[7]),b[8],
            join(b[9],b[10]), join(b[11],b[12]), join(b[13],b[14]), join(b[15],b[16]),
            join(b[17],b[18]), join(b[19],b[20])};
        if (weighted) j.request.units=in.integer<U32>();
        if (!j.request.units) throw ArchiveError("invalid capacity demand");
    }
    in.end();
    return result;
}

void write_transit_runs(ArchiveWriter& out,U32 tag,const TransitRuns& runs) {
    if (tag==UINT32_MAX || !runs.valid()) throw ArchiveError("invalid trip ranges");
    write_transit(out,tag,runs.heads);
    out.begin({tag+1,1,4ULL*runs.lengths.size()});
    out.array<U32>(runs.lengths);
    out.end();
}
TransitRuns read_transit_runs(ArchiveReader& in,U32 tag,U32 max_trips,TransitLimits limits) {
    if (tag==UINT32_MAX) throw ArchiveError("invalid trip range tag");
    limits.journeys=std::min(limits.journeys,max_trips);
    TransitRuns result{read_transit(in,tag,limits),{}};
    const auto count=result.heads.journeys.size();
    if (in.expect(tag+1).bytes!=4ULL*count) throw ArchiveError("bad trip range dimensions");
    result.lengths.resize(count);
    in.array<U32>(result.lengths);
    in.end();
    if (!result.valid(max_trips)) throw ArchiveError("invalid or excessive trip ranges");
    return result;
}
} // namespace meridian
