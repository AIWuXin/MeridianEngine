#pragma once
#include <algorithm>
#include <array>
#include <meridian/block_store.hpp>
#include <bit>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace meridian::detail {

// Append-only address space. Allocate or detach every affected page before
// committing related changes to secondary indexes. Only the last page may
// have unused entries, and those entries always retain their default value.
template<class T,std::uint32_t N=2048>
class PagedArray {
    static_assert(std::has_single_bit(N));
    using U32=std::uint32_t;
    BlockStore<std::array<T,N>> blocks_;
    U32 size_{};
    static constexpr U32 count(U32 n) noexcept { return n ? 1+(n-1)/N : 0; }
    void swap(PagedArray& rhs) noexcept {
        std::swap(blocks_,rhs.blocks_);
        std::swap(size_,rhs.size_);
    }
public:
    PagedArray()=default;
    explicit PagedArray(U32 n) { grow(n); }
    explicit PagedArray(std::span<const T> source) {
        if (source.size()>UINT32_MAX) throw std::length_error("slot limit");
        grow(static_cast<U32>(source.size()));
        for (U32 p=0;p<pages();++p) {
            const auto dst=edit_page(p);
            std::copy_n(source.data()+p*N,dst.size(),dst.data());
        }
    }
    PagedArray(const PagedArray&)=default;
    PagedArray(PagedArray&& rhs) noexcept { swap(rhs); }
    PagedArray& operator=(PagedArray rhs) noexcept { swap(rhs); return *this; }
    U32 size() const noexcept { return size_; }
    U32 pages() const noexcept { return count(size_); }
    void reserve(U32 n) {
        const auto target=count(n);
        if (blocks_.size()>=target) return;
        blocks_.reserve(target);
        while (blocks_.size()<target) blocks_.emplace_back();
    }
    void grow(U32 n) {
        if (n<size_) throw std::invalid_argument("cannot shrink slot array");
        reserve(n);
        size_=n;
    }
    const T& operator[](U32 i) const noexcept { return blocks_[i/N][i%N]; }
    T& edit(U32 i) { return blocks_.edit(i/N)[i%N]; }
    std::span<const T> page(U32 p) const {
        if (p>=pages()) throw std::out_of_range("invalid page");
        return std::span{blocks_[p]}.first(std::min(N,size_-p*N));
    }
    std::span<T> edit_page(U32 p) {
        if (p>=pages()) throw std::out_of_range("invalid page");
        return std::span{blocks_.edit(p)}.first(std::min(N,size_-p*N));
    }
    std::vector<T> flatten() const {
        std::vector<T> result;
        result.reserve(size_);
        for (U32 p=0;p<pages();++p) {
            auto data=page(p);
            result.insert(result.end(),data.begin(),data.end());
        }
        return result;
    }
    std::uint64_t detached_bytes(const PagedArray& base) const noexcept {
        const auto common=std::min(pages(),base.pages());
        const auto changed=blocks_.detached_count(base.blocks_,common)+(pages()-common);
        return static_cast<std::uint64_t>(changed)*N*sizeof(T);
    }
};
} // namespace meridian::detail
