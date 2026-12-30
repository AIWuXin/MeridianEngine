#pragma once

#include <meridian/archive.hpp>
#include <meridian/table.hpp>
#include <array>
#include <meridian/cow_block.hpp>
#include <bit>
#include <memory>
#include <span>
#include <algorithm>
#include <stdexcept>

namespace meridian {
// Columnar pages retain stable global handles. Copying a table copies only
// the directory; on a later edit only the affected page is detached.
// No mutable view may survive a fork, structural change or ownership transfer.
// Different pages of one version may be edited concurrently at fixed extent.
template<std::uint32_t N, DiskInteger... Fields>
class PagedTable {
    static_assert(sizeof...(Fields)>0 && std::has_single_bit(N));
    using U32=std::uint32_t;
    struct Storage {
        std::tuple<std::array<Fields,N>...> columns{};
        std::array<U32,N> generations;
        Storage() { generations.fill(1); }
    };
    using Stack=std::array<U32,N>;
    std::vector<CowBlock<Storage>> pages_;
    std::vector<CowBlock<Stack>> free_;
    U32 extent_{},live_{},reusable_{};
    static constexpr U32 blocks(U32 n) noexcept { return n ? 1+(n-1)/N : 0; }
    U32 generation(U32 i) const noexcept { return pages_[i/N].read().generations[i%N]; }
    void swap(PagedTable& rhs) noexcept {
        pages_.swap(rhs.pages_);
        free_.swap(rhs.free_);
        std::swap(extent_,rhs.extent_);
        std::swap(live_,rhs.live_);
        std::swap(reusable_,rhs.reusable_);
    }
public:
    static constexpr U32 page_size=N;
    PagedTable()=default;
    PagedTable(const PagedTable&)=default;
    PagedTable(PagedTable&& other) noexcept { swap(other); }
    PagedTable& operator=(PagedTable other) noexcept { swap(other); return *this; }

    template<bool Writable>
    class View {
        friend class PagedTable;
        using Base=std::conditional_t<Writable,Storage,const Storage>;
        Base* data_;
        U32 first_,count_;
        View(Base& storage,U32 first,U32 count)
            : data_(&storage),first_(first),count_(count) {}
    public:
        U32 first() const noexcept { return first_; }
        U32 size() const noexcept { return count_; }
        template<std::size_t I> auto column() const noexcept {
            return std::span{std::get<I>(data_->columns)}.first(count_);
        }
        std::span<const U32> generations() const noexcept {
            return {data_->generations.data(),count_};
        }
        Handle handle(U32 local) const noexcept {
            if (local>=count_) return {};
            const auto g=data_->generations[local];
            return (g&1u) ? Handle{first_+local,g} : Handle{};
        }
    };
    [[nodiscard]] U32 extent() const noexcept { return extent_; }
    [[nodiscard]] U32 size() const noexcept { return live_; }
    [[nodiscard]] U32 page_count() const noexcept { return blocks(extent_); }
    [[nodiscard]] bool contains(Handle h) const noexcept {
        return (h.generation&1u) && h.slot<extent_ && generation(h.slot)==h.generation;
    }
    [[nodiscard]] Handle handle_at(U32 i) const noexcept {
        if (i>=extent_) return {};
        const auto g=generation(i);
        return (g&1u) ? Handle{i,g} : Handle{};
    }
    [[nodiscard]] View<false> page(U32 index) const {
        if (index>=page_count()) throw std::out_of_range("invalid page");
        return {pages_[index].read(),index*N,std::min(N,extent_-index*N)};
    }
    [[nodiscard]] View<true> edit(U32 index) {
        if (index>=page_count()) throw std::out_of_range("invalid page");
        return {pages_[index].edit(),index*N,std::min(N,extent_-index*N)};
    }
    [[nodiscard]] U32 shared_pages_with(const PagedTable& rhs) const noexcept {
        U32 total=0;
        for (U32 i=0;i<std::min(page_count(),rhs.page_count());++i)
            if (&pages_[i].read()==&rhs.pages_[i].read()) ++total;
        return total;
    }
    [[nodiscard]] PagedTable snapshot() const { return *this; }
    U32 append(U32 count) {
        if (count>UINT32_MAX-extent_) throw std::length_error("slot limit");
        const auto start=extent_;
        pages_.resize(blocks(start+count));
        extent_+=count;
        live_+=count;
        return start;
    }
    [[nodiscard]] Handle create() {
        if (!reusable_) return {append(1),1};
        const auto top=reusable_-1;
        const auto i=free_[top/N].read()[top%N];
        auto& g=pages_[i/N].edit().generations[i%N];
        --reusable_;
        if (reusable_%N==0) free_.pop_back();
        ++live_;
        return {i,++g};
    }
    [[nodiscard]] bool erase(Handle h) {
        if (!contains(h)) return false;
        auto& data=pages_[h.slot/N].edit();
        if (h.generation!=UINT32_MAX) {
            if (reusable_%N==0) free_.emplace_back();
            free_[reusable_/N].edit()[reusable_%N]=h.slot;
            ++reusable_;
        }
        ++data.generations[h.slot%N];
        --live_;
        std::apply([&](auto&... col) { ((col[h.slot%N]=Fields{}),...); },data.columns);
        return true;
    }

    // Keep the same revision and canonical column order as Table, independent
    // of the page size, allocator and any free space in the last block.
    void write(ArchiveWriter& out,U32 tag) const {
        out.begin({tag,1,12+types.size()+stride*extent_+4ULL*reusable_});
        out.integer<U32>(static_cast<U32>(types.size()));
        out.array<std::uint8_t>(types);
        out.integer(extent_);
        out.integer(reusable_);
        for (U32 p=0;p<page_count();++p) out.array<U32>(page(p).generations());
        for (U32 p=0;p<free_.size();++p)
            out.array<U32>(std::span{free_[p].read()}.first(std::min(N,reusable_-p*N)));
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (write_column<I>(out),...);
        }(std::index_sequence_for<Fields...>{});
        out.end();
    }
    static PagedTable read(ArchiveReader& in,U32 tag,U32 max_rows) {
        static_cast<void>(in.expect(tag));
        if (in.integer<U32>()!=types.size()) throw ArchiveError("column count mismatch");
        std::array<std::uint8_t,sizeof...(Fields)> stored{};
        in.array<std::uint8_t>(stored);
        if (stored!=types) throw ArchiveError("column type mismatch");
        const auto n=in.integer<U32>();
        const auto f=in.integer<U32>();
        if (n>max_rows || f>n || in.remaining()!=stride*n+4ULL*f)
            throw ArchiveError("invalid table dimensions");
        PagedTable data;
        data.append(n);
        data.reusable_=f;
        data.free_.resize(blocks(f));
        U32 live=0,holes=0;
        for (U32 p=0;p<data.page_count();++p) {
            auto target=std::span{data.pages_[p].edit().generations}.first(std::min(N,n-p*N));
            in.array<U32>(target);
            for (auto g : target) {
                if (g&1u) ++live;
                else if (g) ++holes;
            }
        }
        if (holes!=f) throw ArchiveError("invalid reusable count");
        data.live_=live;
        std::vector<bool> seen(f?n:0);
        for (U32 p=0;p<data.free_.size();++p) {
            auto stack=std::span{data.free_[p].edit()}.first(std::min(N,f-p*N));
            in.array<U32>(stack);
            for (auto i : stack) {
                if (i>=n || seen[i] || !data.generation(i) || (data.generation(i)&1u))
                    throw ArchiveError("invalid table handles");
                seen[i]=true;
            }
        }
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (data.template read_column<I>(in),...);
        }(std::index_sequence_for<Fields...>{});
        in.end();
        return data;
    }
private:
    static constexpr std::uint64_t stride=(4ULL + ... + sizeof(Fields));
    static constexpr std::array<std::uint8_t,sizeof...(Fields)> types{
        static_cast<std::uint8_t>(sizeof(Fields) | (std::is_signed_v<Fields>?128:0))...
    };
    template<std::size_t I> void write_column(ArchiveWriter& out) const {
        using T=std::tuple_element_t<I,std::tuple<Fields...>>;
        for (U32 p=0;p<page_count();++p) out.array<T>(page(p).template column<I>());
    }
    template<std::size_t I> void read_column(ArchiveReader& in) {
        using T=std::tuple_element_t<I,std::tuple<Fields...>>;
        for (U32 p=0;p<page_count();++p) in.array<T>(edit(p).template column<I>());
    }
};

template<std::uint32_t N,DiskInteger... T>
void write_table(ArchiveWriter& out,std::uint32_t tag,const PagedTable<N,T...>& data) {
    data.write(out,tag);
}
} // namespace meridian
