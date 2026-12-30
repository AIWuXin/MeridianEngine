#pragma once
#include <meridian/transit.hpp>
#include <algorithm>
#include <array>
#include <cassert>
#include <iterator>
#include <map>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

namespace meridian::detail {

// Ordered starts of non-overlapping id intervals. Keep the large payload
// in stable slabs: an insertion moves only short directory entries, never
// an address borrowed by a priority queue or a future arrival bucket.
// Page separators are inclusive upper bounds for STARTS only. An interval
// may span any number of separators after its earlier neighbors retire.
class RunIndex {
    using U32=std::uint32_t;
    using U64=std::uint64_t;
    struct Page;
public:
    struct Run {
        Journey j;
        U32 n;
        union {Page* page;Run* next_free;};
        TripId id() const noexcept {return j.request.id;}
        U64 load() const noexcept {return U64{n}*j.request.units;}
        auto rank() const noexcept {return std::tuple{j.request.priority,j.ready,id()};}
    };
    struct Gap {
        Page* page;
        U32 index;
        Run* previous;
        Run* next;
    };
private:
    static constexpr U32 width=64;
    struct Entry {TripId id;Run* value;};
    struct Page {
        TripId end;
        U32 used=0;
        std::array<Entry,width> items;
        explicit Page(TripId last):end(last) {}
        U32 after(TripId id) const noexcept {
            if (!used || id>=items[used-1].id) return used;
            const auto begin=items.begin();
            return static_cast<U32>(std::upper_bound(begin,begin+used,id,
                [](TripId key,const Entry& e){return key<e.id;})-begin);
        }
        void adopt(U32 count) noexcept {
            for (U32 i=0;i<count;++i) items[i].value->page=this;
        }
    };
    using Tree=std::map<TripId,Page>;
    Tree directory_;
    std::vector<std::unique_ptr<Run[]>> storage_;
    Run* spare_{};
    U32 available_{},chunk_{};
    std::size_t size_{};

    Run* allocate() {
        if (spare_) {
            auto* found=spare_;
            spare_=found->next_free;
            return found;
        }
        if (!available_) {
            const auto n=chunk_?std::min(2*chunk_,1024u):16u;
            storage_.push_back(std::unique_ptr<Run[]>(new Run[n]));
            available_=chunk_=n;
        }
        auto* result=storage_.back().get()+(chunk_-available_);
        --available_;
        return result;
    }
    // The last page is a permanent sentinel, possibly empty. All other
    // pages have at least one entry, so a gap only needs its two neighbors.
    template<class Self>
    static auto locate(Self& self,TripId id) noexcept {
        auto last=std::prev(self.directory_.end());
        if (last==self.directory_.begin() || id>std::prev(last)->first) return last;
        return self.directory_.lower_bound(id);
    }
    template<class Self,class It>
    static Run* previous(Self& self,It it,U32 at) noexcept {
        if (at) return it->second.items[at-1].value;
        if (it==self.directory_.begin()) return nullptr;
        const auto& before=std::prev(it)->second;
        return before.items[before.used-1].value;
    }
    void split(Gap& gap) {
        auto& right=*gap.page;
        const U32 keep=gap.index==width?3*width/4:width/2;
        const auto mark=right.items[keep-1].id;
        auto& left=directory_.try_emplace(mark,mark).first->second;
        left.used=keep;
        std::copy_n(right.items.data(),keep,left.items.data());
        left.adopt(keep);
        right.used=width-keep;
        std::move(right.items.data()+keep,right.items.data()+width,right.items.data());
        if (gap.index<keep) gap.page=&left;
        else gap.index-=keep;
    }
    void merge(Tree::iterator it) noexcept {
        auto* left=&it->second;
        auto* right=&std::next(it)->second;
        if (left->used+right->used>3*width/4) return;
        auto* begin=right->items.data();
        std::move_backward(begin,begin+right->used,begin+left->used+right->used);
        std::copy_n(left->items.data(),left->used,begin);
        right->adopt(left->used);
        right->used+=left->used;
        directory_.erase(it);
    }

public:
    RunIndex() {directory_.try_emplace(UINT64_MAX,UINT64_MAX);}
    RunIndex(const RunIndex&)=delete;
    RunIndex& operator=(const RunIndex&)=delete;
    std::size_t size() const noexcept {return size_;}
    const Run* find(TripId id) const noexcept {
        const auto it=locate(*this,id);
        auto* r=previous(*this,it,it->second.after(id));
        return r && id-r->id()<r->n?r:nullptr;
    }
    Gap gap(TripId id) noexcept {
        const auto it=locate(*this,id);
        auto& p=it->second;
        const auto slot=p.after(id);
        Run* next=nullptr;
        if (slot<p.used) next=p.items[slot].value;
        else if (p.end!=UINT64_MAX) {
            const auto& after=std::next(it)->second;
            if (after.used) next=after.items[0].value;
        }
        return {&p,slot,previous(*this,it,slot),next};
    }
    // Only used after an interval check or to split a known active run.
    Run* insert(Gap where,const Journey& j,U32 n) {
        if (where.page->used==width) split(where);
        auto* r=allocate();
        r->j=j;
        r->n=n;
        r->page=where.page;
        auto& p=*where.page;
        auto* a=p.items.data();
        std::move_backward(a+where.index,a+p.used,a+p.used+1);
        a[where.index]={r->id(),r};
        ++p.used;
        ++size_;
        return r;
    }
    Run* insert(const Journey& j,U32 n) {return insert(gap(j.request.id),j,n);}
    void erase(Run* r) noexcept {
        auto& p=*r->page;
        const auto next=p.after(r->id());
        assert(next && p.items[next-1].value==r);
        auto* a=p.items.data();
        std::move(a+next,a+p.used,a+next-1);
        --p.used;
        --size_;
        r->next_free=spare_;
        spare_=r;
        if (!p.used && p.end!=UINT64_MAX) directory_.erase(p.end);
        else if (p.used==width/4 && directory_.size()>1) {
            const auto it=directory_.find(p.end);
            if (p.end==UINT64_MAX) merge(std::prev(it));
            else merge(it);
        }
    }
    template<class Visitor>
    void visit(Visitor visit) const {
        for (const auto& item:directory_) {
            const auto& p=item.second;
            for (U32 i=0;i<p.used;++i) visit(std::as_const(*p.items[i].value));
        }
    }
};
} // namespace meridian::detail
