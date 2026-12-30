#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace meridian {

// Bounded single-producer, multi-reader exchange for presentation data.
// A reader pins a complete frame; a writer never mutates a pinned slot.
// Saturation drops only a publication. The simulation must keep advancing.
template<class T, std::size_t N = 3>
class Publication {
    static_assert(N >= 2);
    struct Slot {
        T value{};
        std::size_t pins{};
        std::uint64_t sequence{};
    };
    struct State {
        std::mutex mutex;
        std::array<Slot,N> slots{};
        std::size_t current = N;
        bool busy = false;
        std::uint64_t sequence{}, skipped{};
    };
    std::shared_ptr<State> state_ = std::make_shared<State>();
public:
    Publication() = default;
    Publication(const Publication&) = delete;
    Publication& operator=(const Publication&) = delete;

    class Read {
        friend class Publication;
        Read(std::shared_ptr<State> s, std::size_t i) : state_(std::move(s)), slot_(i) {}
        void release() {
            if (!state_) return;
            std::lock_guard lock(state_->mutex);
            --state_->slots[slot_].pins;
        }
        std::shared_ptr<State> state_;
        std::size_t slot_ = N;
    public:
        Read() = default;
        Read(const Read&) = delete;
        Read& operator=(const Read&) = delete;
        Read(Read&& other) noexcept = default;
        Read& operator=(Read&& other) noexcept {
            if (this != &other) {
                release();
                state_ = std::move(other.state_);
                slot_ = other.slot_;
            }
            return *this;
        }
        ~Read() { release(); }
        explicit operator bool() const noexcept { return state_ != nullptr; }
        const T* operator->() const noexcept { return &state_->slots[slot_].value; }
        const T& operator*() const noexcept { return state_->slots[slot_].value; }
        std::uint64_t sequence() const noexcept {
            return state_ ? state_->slots[slot_].sequence : 0;
        }
    };
    [[nodiscard]] Read latest() const {
        auto& p = *state_;
        std::lock_guard lock(p.mutex);
        if (p.current == N) return {};
        ++p.slots[p.current].pins;
        return Read{state_,p.current};
    }
    [[nodiscard]] std::uint64_t skipped() const {
        std::lock_guard lock(state_->mutex);
        return state_->skipped;
    }
    // Producer callback receives a reusable frame. It must fully replace
    // its logical contents and must not retain references to the storage.
    template<class Fill>
    [[nodiscard]] bool publish(Fill&& fill) {
        auto& p = *state_;
        std::size_t slot = 0;
        {
            std::lock_guard lock(p.mutex);
            if (p.busy) throw std::logic_error("concurrent publication");
            while (slot < N && (slot == p.current || p.slots[slot].pins)) ++slot;
            if (slot == N) {
                ++p.skipped;
                return false;
            }
            p.busy = true;
        }
        try {
            std::invoke(std::forward<Fill>(fill),p.slots[slot].value);
        } catch (...) {
            std::lock_guard lock(p.mutex);
            p.busy = false;
            throw;
        }
        std::lock_guard lock(p.mutex);
        p.slots[slot].sequence = ++p.sequence;
        p.current = slot;
        p.busy = false;
        return true;
    }
};
} // namespace meridian
