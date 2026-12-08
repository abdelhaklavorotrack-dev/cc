#pragma once

// Chase-Lev work-stealing deque (Chase & Lev 2005; C11 memory orders from Le, Pop, Cohen & Zappa Nardelli
// 2013). The owning thread pushes and pops at the bottom (LIFO, cache-warm); other threads steal from the top
// (FIFO, the oldest and usually largest work). The paper's standalone seq_cst fences are expressed as seq_cst
// operations on top/bottom instead, because ThreadSanitizer does not model std::atomic_thread_fence.
//
// T must be a pointer type; nullptr means "empty / lost the race". Grown arrays are kept until destruction
// because a thief may still be reading an old one.

#include "nova/core/types.hpp"

#include <atomic>
#include <memory>
#include <vector>

namespace nova::jobs::detail {

template <class T>
class WorkStealingDeque {
    static_assert(std::is_pointer_v<T>, "WorkStealingDeque stores pointers");

public:
    explicit WorkStealingDeque(i64 initial_capacity = 256) {
        i64 cap = 1;
        while (cap < initial_capacity) cap <<= 1;
        arrays_.push_back(std::make_unique<Array>(cap));
        array_.store(arrays_.back().get(), std::memory_order_relaxed);
    }
    WorkStealingDeque(const WorkStealingDeque&) = delete;
    WorkStealingDeque& operator=(const WorkStealingDeque&) = delete;

    // Owner thread only.
    void push(T item) {
        const i64 b = bottom_.load(std::memory_order_relaxed);
        const i64 t = top_.load(std::memory_order_acquire);
        Array* a = array_.load(std::memory_order_relaxed);
        if (b - t > a->capacity - 1) a = grow(a, t, b);
        a->put(b, item);
        bottom_.store(b + 1, std::memory_order_release);
    }

    // Owner thread only.
    [[nodiscard]] T pop() {
        const i64 b = bottom_.load(std::memory_order_relaxed) - 1;
        Array* a = array_.load(std::memory_order_relaxed);
        bottom_.store(b, std::memory_order_seq_cst);
        i64 t = top_.load(std::memory_order_seq_cst);
        if (t > b) {
            bottom_.store(b + 1, std::memory_order_relaxed); // was empty
            return nullptr;
        }
        T item = a->get(b);
        if (t == b) {
            // Last item: race thieves for it through top.
            if (!top_.compare_exchange_strong(t, t + 1, std::memory_order_seq_cst, std::memory_order_relaxed)) {
                item = nullptr;
            }
            bottom_.store(b + 1, std::memory_order_relaxed);
        }
        return item;
    }

    // Any thread.
    [[nodiscard]] T steal() {
        i64 t = top_.load(std::memory_order_seq_cst);
        const i64 b = bottom_.load(std::memory_order_seq_cst);
        if (t >= b) return nullptr;
        Array* a = array_.load(std::memory_order_acquire);
        T item = a->get(t);
        if (!top_.compare_exchange_strong(t, t + 1, std::memory_order_seq_cst, std::memory_order_relaxed)) {
            return nullptr; // another thief or the owner took it
        }
        return item;
    }

    // Approximate; for heuristics only.
    [[nodiscard]] bool empty() const noexcept {
        return bottom_.load(std::memory_order_relaxed) <= top_.load(std::memory_order_relaxed);
    }

private:
    struct Array {
        explicit Array(i64 cap) : capacity(cap), mask(cap - 1), slots(new std::atomic<T>[static_cast<usize>(cap)]) {}
        [[nodiscard]] T get(i64 i) const noexcept { return slots[static_cast<usize>(i & mask)].load(std::memory_order_relaxed); }
        void put(i64 i, T v) noexcept { slots[static_cast<usize>(i & mask)].store(v, std::memory_order_relaxed); }

        i64 capacity;
        i64 mask;
        std::unique_ptr<std::atomic<T>[]> slots;
    };

    Array* grow(Array* old, i64 t, i64 b) {
        auto bigger = std::make_unique<Array>(old->capacity * 2);
        for (i64 i = t; i < b; ++i) bigger->put(i, old->get(i));
        Array* raw = bigger.get();
        arrays_.push_back(std::move(bigger));
        array_.store(raw, std::memory_order_release);
        return raw;
    }

    alignas(64) std::atomic<i64> top_{0};
    alignas(64) std::atomic<i64> bottom_{0};
    alignas(64) std::atomic<Array*> array_{nullptr};
    std::vector<std::unique_ptr<Array>> arrays_; // owner-only; every array ever used
};

} // namespace nova::jobs::detail
