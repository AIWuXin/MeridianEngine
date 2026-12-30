#pragma once

#include <meridian/cow_block.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace meridian {

// Append-only, stable slot numbers. Each slot holds an independently
// forkable value (e.g. a variable-length inventory). A snapshot shares
// directories of N values. The first write forks one directory and one
// affected value. Values need not have a default constructor.
//
// Single owner per version. Fork, append and prepare on the owner. For
// parallel edits prepare one Writer per distinct slot before dispatch.
// Use only those Writers on the workers. No Writer or mutable reference
// may survive a fork, structural change or ownership transfer.
template<class T,std::uint32_t N=32>
class BlockStore {
    static_assert(std::has_single_bit(N));
    using U32=std::uint32_t;
    using Value=CowBlock<T>;
    using Group=std::array<std::optional<Value>,N>;
    std::vector<CowBlock<Group>> groups_;
    U32 size_{};

    void swap(BlockStore& other) noexcept {
        groups_.swap(other.groups_);
        std::swap(size_,other.size_);
    }
    void check(U32 slot) const {
        if (slot>=size_) throw std::out_of_range("invalid block slot");
    }
public:
    class Writer {
        friend class BlockStore;
        Value* value_;
        explicit Writer(Value& value) noexcept:value_(&value) {}
    public:
        [[nodiscard]] const T& read() const noexcept {return value_->read();}
        [[nodiscard]] T& edit() const {return value_->edit();}
    };

    BlockStore()=default;
    BlockStore(const BlockStore&)=default;
    BlockStore(BlockStore&& other) noexcept {swap(other);}
    BlockStore& operator=(BlockStore other) noexcept {swap(other);return *this;}
    [[nodiscard]] BlockStore snapshot() const {return *this;}
    [[nodiscard]] U32 size() const noexcept {return size_;}
    // Reserve directory pointers, not payloads.
    void reserve(U32 count) {if (count) groups_.reserve(1+(count-1)/N);}

    template<class... Args>
    U32 emplace_back(Args&&... args) {
        if (size_==UINT32_MAX) throw std::length_error("block store full");
        Value fresh(std::in_place,std::forward<Args>(args)...);
        if (size_%N==0) groups_.emplace_back();
        auto& slot=groups_.back().edit()[size_%N];
        slot.emplace(std::move(fresh));
        return size_++;
    }
    [[nodiscard]] const T& operator[](U32 slot) const noexcept {
        assert(slot<size_);
        return groups_[slot/N].read()[slot%N]->read();
    }
    [[nodiscard]] const T& at(U32 slot) const {
        check(slot);
        return (*this)[slot];
    }
    // Detach the directory on the calling thread. The payload stays
    // shared until an actual edit; read-only work copies no values.
    [[nodiscard]] Writer prepare(U32 slot) {
        check(slot);
        return Writer(*groups_[slot/N].edit()[slot%N]);
    }
    [[nodiscard]] T& edit(U32 slot) {return prepare(slot).edit();}

    // Count slots whose value is not shared at the corresponding index,
    // including newly appended values. Equal contents can still be distinct.
    [[nodiscard]] U32 detached_count(const BlockStore& base,U32 limit=UINT32_MAX) const noexcept {
        auto changed=std::min(size_,limit);
        const auto common=std::min(changed,base.size_);
        for (U32 i=0;i<common;) {
            const auto n=std::min(N,common-i);
            if (&groups_[i/N].read()==&base.groups_[i/N].read()) {
                changed-=n;
                i+=n;
            } else {
                const auto end=i+n;
                for (;i<end;++i)
                    if (std::addressof((*this)[i])==std::addressof(base[i])) --changed;
            }
        }
        return changed;
    }
};
} // namespace meridian
