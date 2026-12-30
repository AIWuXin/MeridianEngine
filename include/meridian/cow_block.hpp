#pragma once
#include <atomic>
#include <cassert>
#include <cstddef>
#include <utility>

namespace meridian {

// An independently owned value with cheap forks. Copy the handle at a
// barrier, then give each thread its own handle. The same handle must
// never be read or copied concurrently with an edit, move or destruction.
// An edit reference expires before the next fork. T must have value
// semantics and allow concurrent const reads (including the copy ctor).
template<class T>
class CowBlock {
    struct Node {
        std::atomic<std::size_t> refs{1};
        T value;
        template<class... Args>
        explicit Node(Args&&... args) : value(std::forward<Args>(args)...) {}
    };
    Node* ptr_;
    void release() noexcept {
        if (ptr_ && ptr_->refs.fetch_sub(1,std::memory_order_acq_rel)==1) delete ptr_;
    }
public:
    CowBlock() : ptr_(new Node) {}
    template<class... Args>
    explicit CowBlock(std::in_place_t, Args&&... args)
        : ptr_(new Node(std::forward<Args>(args)...)) {}
    ~CowBlock() { release(); }
    CowBlock(const CowBlock& other) noexcept : ptr_(other.ptr_) {
        if (ptr_) ptr_->refs.fetch_add(1,std::memory_order_relaxed);
    }
    CowBlock(CowBlock&& other) noexcept : ptr_(std::exchange(other.ptr_,nullptr)) {}
    CowBlock& operator=(CowBlock other) noexcept {
        std::swap(ptr_,other.ptr_);
        return *this;
    }
    // A moved-from handle is empty. Assign a value before using it again.
    explicit operator bool() const noexcept { return ptr_!=nullptr; }
    [[nodiscard]] const T& read() const & noexcept {
        assert(ptr_);
        return ptr_->value;
    }
    const T& read() const && = delete;
    [[nodiscard]] T& edit() & {
        assert(ptr_);
        // If the other readers have already retired, acquire their release
        // sequence before reusing the storage. A relaxed count (including
        // shared_ptr::use_count) would not establish this ordering.
        if (ptr_->refs.load(std::memory_order_acquire)!=1) {
            auto* next=new Node(std::as_const(ptr_->value));
            release();
            ptr_=next;
        }
        return ptr_->value;
    }
};

} // namespace meridian
