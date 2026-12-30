#include <meridian/access.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace meridian::planet {
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;
using Node=CellIndex;
U64 step(TravelCell a,TravelCell b) noexcept {
    return (U64{a.effort}+b.effort+1)/2;
}
void canonical(std::vector<Corridor>& out) {
    std::sort(out.begin(),out.end(),[](auto a,auto b) {
        return std::tie(a.a,a.b,a.cost,a.x,a.y)<std::tie(b.a,b.b,b.cost,b.x,b.y);
    });
    out.erase(std::unique(out.begin(),out.end(),[](auto a,auto b) {
        return a.a==b.a && a.b==b.b;
    }),out.end());
}
} // namespace

struct AccessMap::Impl {
    Lattice grid;
    std::vector<TravelCell> cells;
    std::vector<Access> best;
    // Positive integral costs make Dijkstra's pop keys monotone. The
    // current aligned block uses 256 exact buckets. Above it, bit k of
    // (cost ^ base) gives one of 56 radix buckets. A decrease moves just
    // one list node. Two uint32 arrays replace the indexed binary heap.
    static constexpr U32 bits=8,near_count=1u<<bits,far_word=near_count/64;
    std::array<Node,near_count+64-bits> heads{};
    std::array<U64,far_word+1> pending{};
    U32 words{},queued{};
    U64 base{};
    std::vector<Node> previous,next,touched,origins;
    std::vector<std::uint8_t> marked;
    AccessStats stats{};

    Impl(Lattice topology,std::vector<TravelCell> costs):grid(topology),cells(std::move(costs)) {
        if (cells.size()!=grid.size()) throw std::invalid_argument("wrong travel dimensions");
        const auto n=grid.size();
        best.resize(n);
        heads.fill(no_cell);
        previous.assign(n,no_cell);
        next.resize(n);
        touched.reserve(n);
        origins.reserve(n);
        marked.resize(n);
        for (Node i=0;i<n;++i) {
            if (cells[i].effort && cells[i].terminal) {
                best[i]={0,i,i};
                queue(i);
            }
        }
        settle(false);
    }
    void dirty(Node terminal) {
        if (terminal==no_cell || (marked[terminal]&2u)) return;
        marked[terminal]|=2;
        origins.push_back(terminal);
    }
    void touch(Node i) {
        if (marked[i]&1u) return;
        marked[i]|=1;
        dirty(best[i].terminal);
        touched.push_back(i);
    }
    U32 bucket(U64 cost) const noexcept {
        const auto diff=cost^base;
        if (diff<near_count) return static_cast<U32>(diff);
        return near_count+63-bits-static_cast<U32>(std::countl_zero(diff));
    }
    void clear(U32 index) noexcept {
        const auto word=index/64;
        auto& mask=pending[word];
        mask&=~(U64{1}<<(index%64));
        if (!mask) words&=~(1u<<word);
    }
    // A head points back to itself. no_cell in previous[] means absent.
    void link(U32 index,Node i) noexcept {
        const auto head=heads[index];
        if (head!=no_cell) previous[head]=i;
        else {
            const auto word=index/64;
            pending[word]|=U64{1}<<(index%64);
            words|=1u<<word;
        }
        previous[i]=i;
        next[i]=head;
        heads[index]=i;
    }
    void unlink(U32 index,Node i) noexcept {
        const auto a=previous[i],b=next[i];
        if (a==i) {
            heads[index]=b;
            if (b==no_cell) clear(index);
            else previous[b]=b;
        } else {
            next[a]=b;
            if (b!=no_cell) previous[b]=a;
        }
        previous[i]=no_cell;
    }
    void queue(Node i,U64 prior=UINT64_MAX) noexcept {
        const auto index=bucket(best[i].cost);
        if (previous[i]!=no_cell) {
            const auto old=bucket(prior);
            if (old==index) return;
            unlink(old,i);
        } else {
            ++queued;
            stats.peak_frontier=std::max(stats.peak_frontier,queued);
        }
        link(index,i);
    }
    U32 first_bucket() const noexcept {
        const auto first=static_cast<U32>(std::countr_zero(words));
        return first*64+static_cast<U32>(std::countr_zero(pending[first]));
    }
    // The old and new base agree above this differing bit. Lists in all
    // higher buckets therefore stay valid. Every redistributed key moves
    // to a strictly lower bucket, including arbitrary 64-bit seed costs.
    void refine(U32 index) noexcept {
        auto i=heads[index];
        auto low=best[i].cost;
        for (auto k=next[i];k!=no_cell;k=next[k]) low=std::min(low,best[k].cost);
        base=low&~U64{near_count-1};
        clear(index);
        heads[index]=no_cell;
        while (i!=no_cell) {
            const auto following=next[i];
            link(bucket(best[i].cost),i);
            i=following;
        }
    }
    Node pop() noexcept {
        auto index=first_bucket();
        if (index>=near_count) {
            refine(index);
            index=first_bucket();
        }
        const auto root=heads[index];
        unlink(index,root);
        --queued;
        return root;
    }
    void relax(Node i,Node parent,bool record) {
        if (!cells[i].effort || !best[parent].reachable()) return;
        const auto& p=best[parent];
        // Positive costs imply simple shortest paths. The largest supported
        // lattice has fewer than 2^32-1 nodes, and a step costs <= 2^32-1.
        const auto cost=p.cost+step(cells[i],cells[parent]);
        auto& old=best[i];
        if (cost>old.cost || (cost==old.cost && p.terminal>old.terminal)) return;
        if (cost==old.cost && p.terminal==old.terminal) {
            if (parent<old.next) {
                old.next=parent;
                if (record) touch(i);
            }
            return;
        }
        if (record) touch(i);
        const auto prior=old.cost;
        old={cost,p.terminal,parent};
        queue(i,prior);
    }
    void settle(bool record) {
        // A strictly positive step means every equal-cost contender
        // comes from a strictly cheaper, already settled parent. Thus the
        // tie rule in relax() is independent of order within a bucket.
        while (words) {
            const auto i=pop();
            ++stats.expanded;
            for (auto j:grid.neighbors(i)) if (j!=no_cell) relax(j,i,record);
        }
        base=0;
    }
    bool apply(std::span<const TravelEdit> batch) {
        std::vector<TravelEdit> copy;
        auto order=[](const TravelEdit& a,const TravelEdit& b){return a.index<b.index;};
        if (!std::is_sorted(batch.begin(),batch.end(),order)) {
            copy.assign(batch.begin(),batch.end());
            std::sort(copy.begin(),copy.end(),order);
            batch=copy;
        }
        Node last=no_cell;
        for (const auto& e:batch) {
            if (e.index>=grid.size() || e.index==last || cells[e.index]!=e.before) return false;
            last=e.index;
        }
        // All allocations and validation precede the commit.
        for (auto i:touched) marked[i]=0;
        for (auto i:origins) marked[i]=0;
        touched.clear();
        origins.clear();
        stats={};
        for (const auto& e:batch) {
            if (e.before==e.after) continue;
            cells[e.index]=e.after;
            touch(e.index);
        }
        // Reverse edges are implicit in the four cardinal neighbors. Drop
        // every old route containing an edited vertex, including terminals.
        for (std::size_t k=0;k<touched.size();++k) {
            const auto i=touched[k];
            best[i]={};
            for (auto j:grid.neighbors(i)) if (j!=no_cell && best[j].next==i) touch(j);
        }
        stats.invalidated=static_cast<U32>(touched.size());
        for (auto i:touched) {
            if (!cells[i].effort) continue;
            if (cells[i].terminal) {
                best[i]={0,i,i};
                queue(i);
            } else {
                for (auto j:grid.neighbors(i))
                    if (j!=no_cell && !(marked[j]&1u)) relax(i,j,false);
            }
        }
        // Decreases and newly accessible terminals can improve labels
        // beyond the invalidated forest. Such improvements propagate too.
        settle(true);
        for (auto i:touched) dirty(best[i].terminal);
        std::sort(origins.begin(),origins.end());
        return true;
    }
    Corridor connection(Node i,Node j) const {
        if (best[i].terminal>best[j].terminal) std::swap(i,j);
        return {best[i].terminal,best[j].terminal,i,j,
                best[i].cost+best[j].cost+step(cells[i],cells[j])};
    }
    void walk(Node i,std::vector<Node>& out) const {
        for (;;) {
            out.push_back(i);
            if (best[i].next==i) return;
            i=best[i].next;
        }
    }
};

AccessMap::AccessMap(Lattice grid,std::vector<TravelCell> cells)
    :impl_(std::make_unique<Impl>(grid,std::move(cells))) {}
AccessMap::~AccessMap()=default;
AccessMap::AccessMap(AccessMap&&) noexcept=default;
AccessMap& AccessMap::operator=(AccessMap&&) noexcept=default;
Lattice AccessMap::grid() const noexcept { return impl_->grid; }
std::span<const TravelCell> AccessMap::cells() const noexcept { return impl_->cells; }
std::span<const Access> AccessMap::labels() const noexcept { return impl_->best; }
AccessStats AccessMap::stats() const noexcept { return impl_->stats; }
std::span<const CellIndex> AccessMap::affected() const noexcept { return impl_->touched; }
U64 AccessMap::storage_bytes() const noexcept {
    const auto& m=*impl_;
    return sizeof(TravelCell)*m.cells.capacity()+sizeof(Access)*m.best.capacity()+
        sizeof(Node)*(m.previous.capacity()+m.next.capacity()+m.touched.capacity()+m.origins.capacity())+
        m.marked.capacity();
}
bool AccessMap::apply(std::span<const TravelEdit> edits) { return impl_->apply(edits); }
bool AccessMap::path(Node start,std::vector<Node>& out) const {
    out.clear();
    if (start>=grid().size() || !labels()[start].reachable()) return false;
    impl_->walk(start,out);
    return true;
}
void AccessMap::corridors(std::vector<Corridor>& out) const {
    out.clear();
    const auto& m=*impl_;
    for (Node i=0;i<m.grid.size();++i) {
        if (!m.best[i].reachable()) continue;
        for (auto j:m.grid.neighbors(i)) {
            if (j==no_cell || j<=i || !m.best[j].reachable() ||
                m.best[i].terminal==m.best[j].terminal) continue;
            out.push_back(m.connection(i,j));
        }
    }
    canonical(out);
}
std::span<const CellIndex> AccessMap::changed_terminals() const noexcept {
    return impl_->origins;
}
void AccessMap::affected_corridors(std::vector<Corridor>& out) const {
    const auto& m=*impl_;
    out.clear();
    std::vector<Node> queue;
    for (auto t:m.origins) {
        if (m.best[t].terminal!=t) continue;
        // A changed cell may have invalidated the previous winning crossing.
        // Search the entire affected service area for its replacement, not
        // just the newly changed boundary cells.
        queue.clear();
        queue.push_back(t);
        for (std::size_t k=0;k<queue.size();++k) {
            const auto i=queue[k];
            for (auto j:m.grid.neighbors(i)) {
                if (j==no_cell) continue;
                const auto other=m.best[j].terminal;
                if (other==t) {
                    if (m.best[j].next==i) queue.push_back(j);
                } else if (other!=no_cell && (t<other || !(m.marked[other]&2u))) {
                    out.push_back(m.connection(i,j));
                }
            }
        }
    }
    canonical(out);
}
bool AccessMap::path(Corridor c,std::vector<Node>& out) const {
    out.clear();
    if (c.x>=grid().size() || c.y>=grid().size() || c.a>=c.b || c.b>=grid().size() ||
        labels()[c.x].terminal!=c.a || labels()[c.y].terminal!=c.b) return false;
    const auto adjacent=grid().neighbors(c.x);
    if (std::find(adjacent.begin(),adjacent.end(),c.y)==adjacent.end() ||
        impl_->connection(c.x,c.y)!=c) return false;
    impl_->walk(c.x,out);
    std::reverse(out.begin(),out.end());
    impl_->walk(c.y,out);
    return true;
}
} // namespace meridian::planet
