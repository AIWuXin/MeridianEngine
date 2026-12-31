#include <meridian/entities.hpp>
#include <meridian/codec.hpp>
#include <meridian/paged_table.hpp>
#include <algorithm>
#include <array>
#include <map>
#include <stdexcept>
#include <tuple>

namespace meridian {
namespace {
using U=std::uint32_t;
using Serial=std::uint64_t;
constexpr U rows_per_page=2048, block_width=256;
using Rows=PagedTable<rows_per_page,Serial,U>;

// A sparse inverse map. The last retirement within a serial range releases
// the corresponding index page. Never allocate in proportion to a disk id.
struct SerialPage {
    U live{};
    std::array<U,rows_per_page> slots{}; // slot + 1, zero is missing.
};
struct Serials {
    std::map<Serial,CowBlock<SerialPage>> blocks;
    U lookup(Serial n) const noexcept {
        const auto p=blocks.find(n/rows_per_page);
        return (p==blocks.end()?0:p->second.read().slots[n%rows_per_page])-1;
    }
    bool insert(Serial n,U i) {
        auto& block=blocks[n/rows_per_page].edit();
        auto& slot=block.slots[n%rows_per_page];
        if (slot) return false;
        slot=i+1;
        ++block.live;
        return true;
    }
    void erase(Serial n) {
        const auto found=blocks.find(n/rows_per_page);
        auto& block=found->second.edit();
        block.slots[n%rows_per_page]=0;
        if (!--block.live) blocks.erase(found);
    }
};
struct Attribute {
    U slot,type;
    std::int64_t value;
    auto key() const { return std::tie(slot,type); }
    bool operator==(const Attribute&) const=default;
};
struct Arc {
    U slot,type,peer;
    auto key() const { return std::tie(slot,type,peer); }
    Arc reversed() const {return {peer,type,slot};}
    bool operator==(const Arc&) const=default;
};
template<class Row> struct Update {
    Row row;
    bool present;
    bool operator==(const Update&) const=default;
};

// Sorted adjacency lists with immutable, independently replaceable blocks.
// Index each direction by its own endpoint. A retirement touches only
// blocks with an incident link. New versions share all unmodified payloads.
template<class Row> struct Sparse {
    using List=std::vector<Row>;
    std::vector<std::shared_ptr<const List>> blocks;
    Serial count=0;
    std::span<const Row> block(U index) const {
        if (index>=blocks.size() || !blocks[index]) return {};
        return *blocks[index];
    }
    std::span<const Row> rows(U i) const {
        const auto list=block(i/block_width);
        const auto first=std::lower_bound(list.begin(),list.end(),i,[](const auto& a,U b){return a.slot<b;});
        const auto last=std::upper_bound(first,list.end(),i,[](U a,const auto& b){return a<b.slot;});
        return {first,last};
    }
    Serial bytes() const noexcept {
        Serial size=sizeof(typename decltype(blocks)::value_type)*blocks.capacity();
        for (auto& b:blocks) if (b) size+=sizeof(List)+b->capacity()*sizeof(Row);
        return size;
    }
    bool merge(std::vector<Update<Row>>& items,Serial& removed) {
        if (items.empty()) return true;
        auto less=[](const auto& a,const auto& b){return a.row.key()<b.row.key();};
        if (!std::is_sorted(items.begin(),items.end(),less)) std::sort(items.begin(),items.end(),less);
        for (std::size_t i=1;i<items.size();++i)
            if (!less(items[i-1],items[i]) && items[i-1]!=items[i]) return false;
        items.erase(std::unique(items.begin(),items.end()),items.end());
        const auto n=items.back().row.slot/block_width+1;
        if (blocks.size()<n) blocks.resize(n);
        for (std::size_t pos=0;pos<items.size();) {
            const auto index=items[pos].row.slot/block_width;
            auto end=pos+1;
            while (end<items.size() && items[end].row.slot/block_width==index) ++end;
            auto next=std::make_shared<List>();
            const auto old=block(index);
            auto it=old.begin();
            next->reserve(old.size()+end-pos);
            for (;pos<end;++pos) {
                const auto& e=items[pos];
                while (it!=old.end() && it->key()<e.row.key()) next->push_back(*it++);
                if (it!=old.end() && it->key()==e.row.key()) {
                    ++it;
                    if (!e.present) ++removed;
                }
                if (e.present) next->push_back(e.row);
            }
            next->insert(next->end(),it,old.end());
            count=count-old.size()+next->size();
            if (next->empty()) blocks[index].reset();
            else {
                if (next->capacity()>next->size()+next->size()/8) next->shrink_to_fit();
                blocks[index]=std::move(next);
            }
        }
        return true;
    }
    template<class Visitor> void each(Visitor visit) const {
        for (auto& ptr:blocks) if (ptr) for (const auto& row:*ptr) visit(row);
    }
};
}
namespace detail {
struct EntityState {
    U domain;
    Serial next=1,revision=0;
    Rows rows;
    std::shared_ptr<const Membership> owners;
    Serials serials;
    Sparse<Attribute> fields;
    Sparse<Arc> forward,reverse;
    explicit EntityState(U d):domain(d) {}
    Serial serial(U i) const {return rows.page(i/rows_per_page).column<0>()[i%rows_per_page];}
    U kind(U i) const {return rows.page(i/rows_per_page).column<1>()[i%rows_per_page];}
    Entity at(U i) const noexcept {
        const auto h=rows.handle_at(i);
        return {h.generation?domain:0,h};
    }
    std::vector<Neighbour> adjacent(const Sparse<Arc>& edges,Entity e,U type) const {
        std::vector<Neighbour> result;
        if (e.domain==domain && rows.contains(e.handle)) {
            for (const auto& arc:edges.rows(e.handle.slot))
                if (!type || type==arc.type) result.push_back({arc.type,at(arc.peer)});
        }
        return result;
    }
    // Bulk loads are linear. For small changes use Membership's validated
    // incremental merge, preserving untouched assignment pages.
    void affiliations(const EntityBatch& batch,const std::vector<Entity>& born) {
        const auto changed=batch.move.size()+batch.retire.size()+born.size();
        if (!changed) return;
        if (changed>rows.extent()/8) {
            auto base=owners->snapshot();
            base.slots.resize(rows.extent());
            for (auto e:batch.retire) base.slots[e.handle.slot]={e.handle.generation,no_group,0};
            for (auto m:batch.move) base.slots[m.entity.handle.slot].group=m.to;
            for (std::size_t i=0;i<born.size();++i) {
                const auto h=born[i].handle;
                base.slots[h.slot]={h.generation,batch.spawn[i].group,1};
            }
            owners=std::make_shared<Membership>(std::move(base));
            return;
        }
        auto next_owners=owners->branch();
        next_owners.grow(rows.extent());
        std::vector<Move> changes;
        for (auto e:batch.retire) changes.push_back({e.handle,owners->owner(e.handle),no_group});
        for (auto m:batch.move) changes.push_back({m.entity.handle,m.from,m.to});
        if (!next_owners.apply(changes)) throw std::logic_error("inconsistent ownership change");
        changes.clear();
        for (std::size_t i=0;i<born.size();++i)
            changes.push_back({born[i].handle,no_group,batch.spawn[i].group,1});
        if (!next_owners.apply(changes)) throw std::logic_error("inconsistent enrolment");
        owners=std::make_shared<Membership>(std::move(next_owners));
    }
};
}
using detail::EntityState;
Entities::Entities(U domain,U groups):current_(nullptr) {
    if (!domain || !groups) throw std::invalid_argument("empty entity domain or group set");
    auto p=std::make_shared<EntityState>(domain);
    p->owners=std::make_shared<Membership>(MembershipState{groups,{}});
    current_=EntityView(std::move(p));
}
U EntityView::domain() const noexcept {return p_->domain;}
Serial EntityView::revision() const noexcept {return p_->revision;}
U EntityView::size() const noexcept {return p_->rows.size();}
U EntityView::extent() const noexcept {return p_->rows.extent();}
Entity EntityView::at(U i) const noexcept {return p_->at(i);}
Entity EntityView::find(Identity id) const noexcept {
    return id.domain==domain() && id.serial?at(p_->serials.lookup(id.serial)):Entity{};
}
bool EntityView::contains(Entity e) const noexcept {
    return e.domain==domain() && p_->rows.contains(e.handle);
}
const Membership& EntityView::membership() const & noexcept {return *p_->owners;}
std::optional<EntityRow> EntityView::row(Entity e) const {
    if (!contains(e)) return {};
    const auto i=e.handle.slot;
    return EntityRow{e,{domain(),p_->serial(i)},p_->kind(i),membership().owner(e.handle)};
}
std::optional<std::int64_t> EntityView::component(Entity e,U type) const {
    if (contains(e)) for (const auto& a:p_->fields.rows(e.handle.slot)) if (a.type==type) return a.value;
    return {};
}
std::vector<Neighbour> EntityView::outgoing(Entity e,U type) const {return p_->adjacent(p_->forward,e,type);}
std::vector<Neighbour> EntityView::incoming(Entity e,U type) const {return p_->adjacent(p_->reverse,e,type);}
EntityStorage EntityView::storage() const {
    return {p_->rows.page_count(),static_cast<U>(p_->serials.blocks.size()),p_->fields.count,p_->forward.count,
            p_->forward.bytes()+p_->reverse.bytes()};
}

std::optional<EntityChanges> Entities::apply(const EntityBatch& b) {
    const auto& base=*current_.p_;
    const auto groups=base.owners->groups();
    if (b.spawn.empty() && b.retire.empty() && b.move.empty() &&
        b.components.empty() && b.relations.empty()) return EntityChanges{};
    if (base.revision==UINT64_MAX || b.spawn.size()>UINT64_MAX-base.next ||
        b.retire.size()>current_.size() || b.spawn.size()>UINT32_MAX-current_.size()+b.retire.size()) return {};
    for (auto x:b.spawn) if (!x.kind || x.group>=groups) return {};
    for (auto e:b.retire) if (!current_.contains(e)) return {};
    std::vector<U> removed;
    removed.reserve(b.retire.size());
    for (auto e:b.retire) removed.push_back(e.handle.slot);
    if (!std::is_sorted(removed.begin(),removed.end())) std::sort(removed.begin(),removed.end());
    if (std::adjacent_find(removed.begin(),removed.end())!=removed.end()) return {};
    auto alive=[&](Entity e){return current_.contains(e) &&
        !std::binary_search(removed.begin(),removed.end(),e.handle.slot);};
    std::vector<U> moved;
    for (const auto& m:b.move) {
        if (!alive(m.entity) || m.from==m.to || m.to>=groups || base.owners->owner(m.entity.handle)!=m.from) return {};
        moved.push_back(m.entity.handle.slot);
    }
    std::sort(moved.begin(),moved.end());
    if (std::adjacent_find(moved.begin(),moved.end())!=moved.end()) return {};
    std::vector<Update<Attribute>> fields;
    std::vector<Update<Arc>> arcs;
    fields.reserve(b.components.size());
    arcs.reserve(b.relations.size());
    for (const auto& c:b.components) {
        if (!c.type || !alive(c.entity)) return {};
        fields.push_back({{c.entity.handle.slot,c.type,c.value.value_or(0)},c.value.has_value()});
    }
    for (const auto& e:b.relations) {
        if (!e.type || !alive(e.from) || !alive(e.to) || e.from==e.to) return {};
        arcs.push_back({{e.from.handle.slot,e.type,e.to.handle.slot},e.present});
    }
    if (base.fields.count || base.forward.count) for (auto i:removed) {
        for (auto a:base.fields.rows(i)) fields.push_back({a,false});
        for (auto a:base.forward.rows(i)) arcs.push_back({a,false});
        for (auto a:base.reverse.rows(i)) arcs.push_back({a.reversed(),false});
    }

    auto p=std::make_shared<EntityState>(base);
    EntityChanges changes;
    Serial ignored=0;
    if (!p->fields.merge(fields,ignored) || !p->forward.merge(arcs,changes.removed_relations)) return {};
    for (auto& arc:arcs) arc.row=arc.row.reversed();
    if (!p->reverse.merge(arcs,ignored)) throw std::logic_error("inconsistent reverse edit");
    for (auto i:removed) {
        p->serials.erase(base.serial(i));
        if (!p->rows.erase(base.rows.handle_at(i))) throw std::logic_error("retiring missing entity");
    }
    changes.created.reserve(b.spawn.size());
    for (auto x:b.spawn) {
        const auto h=p->rows.create();
        if (h.slot<base.rows.extent()) ++changes.reused_slots;
        const auto page=p->rows.edit(h.slot/rows_per_page);
        const auto offset=h.slot%rows_per_page;
        page.column<0>()[offset]=p->next;
        page.column<1>()[offset]=x.kind;
        if (!p->serials.insert(p->next,h.slot)) throw std::logic_error("duplicate serial");
        ++p->next;
        changes.created.push_back({p->domain,h});
    }
    p->affiliations(b,changes.created);
    ++p->revision;
    current_=EntityView(std::move(p));
    return changes;
}

void EntityView::write(ArchiveWriter& out,U& tag) const {
    out.begin({tag++,1,20});
    out.integer(domain());
    out.integer(revision());
    out.integer(p_->next);
    out.end();
    p_->rows.write(out,tag++);
    write_membership(out,tag++,p_->owners->snapshot());
    out.begin({tag++,1,16*p_->fields.count});
    p_->fields.each([&](Attribute a){out.integer(a.slot);out.integer(a.type);out.integer(a.value);});
    out.end();
    out.begin({tag++,1,12*p_->forward.count});
    p_->forward.each([&](Arc a){out.integer(a.slot);out.integer(a.type);out.integer(a.peer);});
    out.end();
}
Entities Entities::read(ArchiveReader& in,U& tag,EntityLimits limits) {
    if (in.expect(tag++).bytes!=20) throw ArchiveError("entity header length");
    auto p=std::make_shared<EntityState>(in.integer<U>());
    p->revision=in.integer<Serial>();
    p->next=in.integer<Serial>();
    if (!p->domain || !p->next) throw ArchiveError("invalid domain or serial allocator");
    in.end();
    p->rows=Rows::read(in,tag++,limits.extent);
    auto owners=read_membership(in,tag++,limits.groups,limits.extent);
    if (!owners.groups || owners.slots.size()!=p->rows.extent()) throw ArchiveError("entity membership extent");
    for (U i=0;i<p->rows.extent();++i) {
        const auto a=owners.slots[i];
        const auto g=p->rows.page(i/rows_per_page).generations()[i%rows_per_page];
        const auto n=p->serial(i);
        if (g&1) {
            if (a.generation!=g || a.group==no_group || a.units!=1 || !n || n>=p->next || !p->kind(i) ||
                !p->serials.insert(n,i)) throw ArchiveError("invalid entity ownership or identity");
        } else if (n || p->kind(i) || a.group!=no_group || a.generation!=g-1) {
            throw ArchiveError("invalid retired entity");
        }
    }
    p->owners=std::make_shared<Membership>(std::move(owners));
    Serial ignored=0;
    const auto bytes=in.expect(tag++).bytes;
    if (bytes%16 || bytes/16>limits.components) throw ArchiveError("component limit");
    std::vector<Update<Attribute>> attrs;
    for (Serial i=0;i<bytes/16;++i) {
        Attribute a{in.integer<U>(),in.integer<U>(),in.integer<std::int64_t>()};
        if (!a.type || !p->at(a.slot).domain || (!attrs.empty() && attrs.back().row.key()>=a.key()))
            throw ArchiveError("invalid component");
        attrs.push_back({a,true});
    }
    in.end();
    if (!p->fields.merge(attrs,ignored)) throw ArchiveError("component collision");
    const auto links=in.expect(tag++).bytes;
    if (links%12 || links/12>limits.relations) throw ArchiveError("relation limit");
    std::vector<Update<Arc>> arcs;
    for (Serial i=0;i<links/12;++i) {
        Arc a{in.integer<U>(),in.integer<U>(),in.integer<U>()};
        if (!a.type || !p->at(a.slot).domain || !p->at(a.peer).domain || a.peer==a.slot ||
            (!arcs.empty() && arcs.back().row.key()>=a.key())) throw ArchiveError("invalid relation");
        arcs.push_back({a,true});
    }
    in.end();
    if (!p->forward.merge(arcs,ignored)) throw ArchiveError("relation collision");
    for (auto& arc:arcs) arc.row=arc.row.reversed();
    if (!p->reverse.merge(arcs,ignored)) throw ArchiveError("inverse collision");
    return Entities(EntityView(std::move(p)));
}
} // namespace meridian
