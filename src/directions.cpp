#include "direction_data.hpp"
#include <algorithm>
#include <bit>
#include <functional>
#include <queue>
#include <utility>

namespace meridian {
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;
using Data=detail::DirectionData;

struct Arc {
    NodeId start;
    U32 code,cost;
};
struct Input {
    std::vector<U32> begin;
    std::vector<Arc> incoming;
    U32 maximum=0;
    explicit Input(const Data& table) :begin(table.source.size()+1) {
        for (auto& e:table.edges) if (e.cost) {
            ++begin[e.to];
            maximum=std::max(maximum,e.cost);
        }
        for (std::size_t i=1;i<begin.size();++i) begin[i]+=begin[i-1];
        incoming.resize(begin.back());
        for (std::size_t u=table.source.size();u-- >0;) {
            const auto first=table.source[u].base;
            const auto end=u+1<table.source.size()?table.source[u+1].base:
                static_cast<U32>(table.choices.size());
            for (auto i=end;i>first;) {
                auto& link=table.edges[table.choices[--i]];
                if (link.cost) incoming[--begin[link.to]]={static_cast<NodeId>(u),i-first+1,link.cost};
            }
        }
    }
};

// All costs are strictly positive. Equal alternatives into a source
// are therefore known before that source is settled. The ordinal of
// each choice is in original link-id order, including parallel links.
class Search {
    std::vector<U64> dist;
    std::vector<U32> code;
    using Entry=std::pair<U64,NodeId>;
    std::priority_queue<Entry,std::vector<Entry>,std::greater<>> heap;
    std::vector<std::vector<NodeId>> buckets;
    const Input& graph;
    template<class Push>
    void relax(NodeId node,U64 at,Push&& push) {
        for (auto i=graph.begin[node];i<graph.begin[node+1];++i) {
            const auto a=graph.incoming[i];
            const auto next=at+a.cost;
            auto& old=dist[a.start];
            if (next<old) {
                old=next;
                code[a.start]=a.code;
                push(next,a.start);
            } else if (next==old && a.code<code[a.start]) code[a.start]=a.code;
        }
    }
    void broad(NodeId terminal) {
        heap.emplace(0,terminal);
        while (!heap.empty()) {
            const auto [at,node]=heap.top();
            heap.pop();
            if (dist[node]==at)
                relax(node,at,[&](U64 d,NodeId u){heap.emplace(d,u);});
        }
    }
    void narrow(NodeId terminal) {
        // The ring is strictly wider than every admissible edge. No
        // higher distance can alias the bucket currently being drained.
        const auto mask=buckets.size()-1;
        std::size_t left=1;
        buckets[0].push_back(terminal);
        for (U64 at=0;left;++at) {
            auto& group=buckets[at&mask];
            left-=group.size();
            for (auto node:group) if (dist[node]==at) {
                relax(node,at,[&](U64 d,NodeId u){buckets[d&mask].push_back(u);++left;});
            }
            group.clear();
        }
    }
public:
    explicit Search(const Input& input):dist(input.begin.size()-1),code(dist.size()),
        buckets(input.maximum<=255?std::bit_ceil(input.maximum+1):0),graph(input) {}
    void build(const std::vector<Data::Cell>& cells,NodeId terminal,U32* words) {
        std::fill(dist.begin(),dist.end(),UINT64_MAX);
        std::fill(code.begin(),code.end(),0u);
        dist[terminal]=0;
        if (buckets.empty()) broad(terminal);
        else narrow(terminal);
        for (std::size_t i=0;i<cells.size();++i) {
            const auto s=cells[i];
            // Sink nodes have no bit field and may sit one past the row.
            if (s.mask) words[s.word]|=code[i]<<s.shift;
        }
    }
};
} // namespace

std::optional<DirectionTable> DirectionTable::build(const Routes& graph,
        std::span<const NodeId> targets,Executor& pool,RouteProfile profile,U64 max_bytes) {
    if (!profile.access || !profile.units || targets.empty())
        throw std::invalid_argument("empty direction profile or destination list");
    const auto n=graph.nodes();
    const auto edges=graph.links();
    for (auto dest:targets) if (dest>=n) throw std::out_of_range("direction destination");
    const auto fixed=U64{n}*(sizeof(Data::Cell)+sizeof(U32))+
        U64{edges.size()}*(sizeof(Data::Edge)+sizeof(LinkId));
    if (fixed>max_bytes) return std::nullopt;
    auto p=std::make_shared<Data>();
    p->profile=profile;
    p->row.assign(n,UINT32_MAX);
    for (auto dest:targets) p->row[dest]=0;
    std::vector<NodeId> goals;
    for (U32 i=0;i<n;++i) if (p->row[i]!=UINT32_MAX) {
        p->row[i]=static_cast<U32>(goals.size());
        goals.push_back(i);
    }
    p->count=static_cast<U32>(goals.size());
    p->source.resize(n);
    const auto exits=graph.outgoing();
    U32 word=0,bits=0,base=0;
    for (NodeId u=0;u<n;++u) {
        const auto degree=static_cast<U32>(exits.at(u).size());
        const auto width=static_cast<U32>(std::bit_width(degree));
        if (bits+width>32) {++word;bits=0;}
        const auto mask=static_cast<U32>((U64{1}<<width)-1);
        p->source[u]={word,bits,mask,base};
        bits+=width;
        base+=degree;
    }
    p->stride=word+(bits!=0);
    const auto row_bytes=U64{p->stride}*sizeof(U32);
    if (row_bytes>(max_bytes-fixed)/p->count) return std::nullopt;
    p->bytes=fixed+row_bytes*p->count;
    p->edges.reserve(edges.size());
    for (const auto& e:edges) p->edges.push_back({e.from,e.to,p->weight(e.passage)});
    p->choices.reserve(edges.size());
    for (NodeId u=0;u<n;++u) {
        const auto row=exits.at(u);
        p->choices.insert(p->choices.end(),row.begin(),row.end());
    }
    if (p->stride) {
        Input input(*p);
        const auto count=U64{p->stride}*p->count;
        if (count>p->packed.max_size()) return std::nullopt;
        p->packed.resize(static_cast<std::size_t>(count));
        const auto grain=1+(p->count-1)/(pool.lanes()*4);
        pool.run(p->count,grain,[&](U32,Range r) {
            Search search(input);
            for (U32 k=r.begin;k<r.end;++k)
                search.build(p->source,goals[k],p->packed.data()+std::size_t{k}*p->stride);
        });
    }
    return DirectionTable{std::move(p)};
}
RouteProfile DirectionTable::profile() const noexcept {return data_?data_->profile:RouteProfile{};}
U32 DirectionTable::nodes() const noexcept {return data_?static_cast<U32>(data_->source.size()):0;}
U32 DirectionTable::destinations() const noexcept {return data_?data_->count:0;}
U64 DirectionTable::payload_bytes() const noexcept {return data_?data_->bytes:0;}
std::optional<LinkId> DirectionTable::lookup(NodeId from,NodeId to) const noexcept {
    return data_?data_->get(from,to):std::nullopt;
}
} // namespace meridian
