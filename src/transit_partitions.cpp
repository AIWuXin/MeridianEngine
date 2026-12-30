#include <meridian/range_transit.hpp>
#include <algorithm>
#include <queue>
#include <stdexcept>

namespace meridian {
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;

void check(bool ok) {
    if (!ok) throw std::invalid_argument("incompatible transit partitions");
}
struct Part {
    U32 node,link;
    NetworkExtent size;
    bool inside(NodeId v) const noexcept {return v>=node && v-node<size.nodes;}
    Journey local(Journey row) const {
        auto& r=row.request;
        check(inside(r.origin) && inside(r.destination) && inside(row.node));
        r.origin-=node;
        r.destination-=node;
        row.node-=node;
        if (row.link!=no_link) {
            check(row.link>=link && row.link-link<size.links);
            row.link-=link;
        }
        return row;
    }
    Journey global(Journey row) const {
        auto& r=row.request;
        check(r.origin<size.nodes && r.destination<size.nodes && row.node<size.nodes);
        r.origin+=node;
        r.destination+=node;
        row.node+=node;
        if (row.link!=no_link) {
            check(row.link<size.links);
            row.link+=link;
        }
        return row;
    }
};
void validate(const TransitRuns& data) {
    const auto& h=data.heads;
    check(data.valid() && h.nodes && h.links.size()<=no_link && h.timetable.valid(h.links.size()));
}
struct Cursor {
    TripId id;
    std::size_t part,row;
    bool operator<(const Cursor& other) const noexcept {return id>other.id;}
};
} // namespace

std::vector<TransitRuns> partition_transit(const TransitRuns& whole,
                                         std::span<const NetworkExtent> layout) {
    validate(whole);
    const auto& h=whole.heads;
    check(!layout.empty() && layout.size()<=h.nodes);
    std::vector<Part> parts;
    parts.reserve(layout.size());
    U32 node=0,link=0;
    for (const auto& size:layout) {
        check(size.nodes && size.nodes<=h.nodes-node && size.links<=h.links.size()-link);
        parts.push_back({node,link,size});
        node+=size.nodes;
        link+=size.links;
    }
    check(node==h.nodes && link==h.links.size());

    std::vector<TransitRuns> result(layout.size());
    auto line=h.timetable.lines.begin();
    for (std::size_t i=0;i<parts.size();++i) {
        const auto& p=parts[i];
        auto& t=result[i].heads;
        t.now=h.now;
        t.nodes=p.size.nodes;
        t.links.reserve(p.size.links);
        for (const auto& e:std::span{h.links}.subspan(p.link,p.size.links)) {
            check(p.inside(e.from) && p.inside(e.to));
            t.links.push_back({e.from-p.node,e.to-p.node,e.passage});
        }
        t.timetable.routing=h.timetable.routing;
        while (line!=h.timetable.lines.end() && line->link<p.link+p.size.links) {
            t.timetable.lines.push_back({line->link-p.link,line->period,line->offsets});
            ++line;
        }
        check(t.timetable.valid(p.size.links));
    }
    // Ordered global ids need not be grouped by region. Avoid allocating
    // any table proportional to the largest id or to the number of people.
    std::size_t index=0;
    for (std::size_t i=0;i<h.journeys.size();++i) {
        const auto& record=h.journeys[i];
        const auto origin=record.request.origin;
        if (!parts[index].inside(origin)) {
            auto it=std::upper_bound(parts.begin(),parts.end(),origin,
                [](NodeId key,const Part& p){return key<p.node;});
            index=static_cast<std::size_t>(it-parts.begin()-1);
        }
        auto& out=result[index];
        out.heads.journeys.push_back(parts[index].local(record));
        out.lengths.push_back(whole.lengths[i]);
    }
    return result;
}

TransitRuns assemble_transit(std::span<const TransitRuns> parts) {
    check(!parts.empty());
    TransitRuns result;
    auto& h=result.heads;
    h.now=parts.front().heads.now;
    h.timetable.routing=parts.front().heads.timetable.routing;
    std::vector<Part> layout;
    layout.reserve(parts.size());
    U64 runs=0;
    U32 edges=0;
    for (const auto& x:parts) {
        validate(x);
        const auto& t=x.heads;
        check(t.now==h.now && t.timetable.routing==h.timetable.routing &&
              t.nodes<=UINT32_MAX-h.nodes && t.links.size()<=no_link-edges);
        const auto n=static_cast<U32>(t.links.size());
        layout.push_back({h.nodes,edges,{t.nodes,n}});
        h.nodes+=t.nodes;
        edges+=n;
        runs+=t.journeys.size();
        check(runs<=UINT32_MAX);
    }
    h.links.reserve(edges);
    h.journeys.reserve(static_cast<std::size_t>(runs));
    result.lengths.reserve(static_cast<std::size_t>(runs));
    std::priority_queue<Cursor> pending;
    for (std::size_t i=0;i<parts.size();++i) {
        const auto& t=parts[i].heads;
        const auto& p=layout[i];
        for (const auto& e:t.links) {
            check(e.from<t.nodes && e.to<t.nodes);
            h.links.push_back({p.node+e.from,p.node+e.to,e.passage});
        }
        for (const auto& line:t.timetable.lines)
            h.timetable.lines.push_back({p.link+line.link,line.period,line.offsets});
        if (!t.journeys.empty()) pending.push({t.journeys.front().request.id,i,0});
    }
    while (!pending.empty()) {
        const auto cursor=pending.top();
        pending.pop();
        const auto i=cursor.part;
        const auto& t=parts[i].heads;
        // Consume a whole consecutive stretch from this source until a
        // different partition owns the next id. For disjoint id bands this
        // needs only one heap operation per nonempty partition.
        auto row=cursor.row;
        do {
            h.journeys.push_back(layout[i].global(t.journeys[row]));
            result.lengths.push_back(parts[i].lengths[row]);
            ++row;
        } while (row<t.journeys.size() && (pending.empty() || t.journeys[row].request.id<pending.top().id));
        if (row<t.journeys.size()) pending.push({t.journeys[row].request.id,i,row});
    }
    validate(result); // includes cross-partition id collisions and total count
    return result;
}
} // namespace meridian
