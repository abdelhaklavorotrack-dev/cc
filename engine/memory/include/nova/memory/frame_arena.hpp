#pragma once

// Double-buffered per-frame scratch memory (spec P1-06).
//
// Memory allocated during frame N stays valid through frame N+1 (e.g. data handed to the GPU or to a job
// that finishes next frame) and is reclaimed by the begin_frame() that starts frame N+2. allocate() is
// lock-free and safe from any number of threads; begin_frame() must not run concurrently with allocate().
// Destructors are never run: store only trivially destructible data, or call them yourself.

#include "nova/core/types.hpp"
#include "nova/memory/allocators.hpp"
#include "nova/memory/tags.hpp"

#include <atomic>
#include <memory_resource>
#include <new>
#include <type_traits>
#include <utility>

namespace nova::memory {

class FrameArena {
public:
    // Debug builds (NOVA_ENABLE_ASSERTS) fill reclaimed memory with this byte so stale reads stand out.
    static constexpr std::byte kPoison{0xDD};

    explicit FrameArena(usize bytes_per_frame, MemTag tag = MemTag::FrameTemp);
    FrameArena(const FrameArena&) = delete;
    FrameArena& operator=(const FrameArena&) = delete;
    ~FrameArena();

    // Switches to the other buffer and reclaims it. Not thread-safe with allocate().
    void begin_frame() noexcept;

    // Thread-safe. Returns nullptr when this frame's buffer is exhausted or alignment is not a power of two.
    [[nodiscard]] void* allocate(usize size, usize alignment = kDefaultAlignment) noexcept;

    template <typename T, typename... Args>
    [[nodiscard]] T* create(Args&&... args) {
        static_assert(std::is_trivially_destructible_v<T>, "FrameArena never runs destructors");
        void* p = allocate(sizeof(T), alignof(T));
        return p ? ::new (p) T(std::forward<Args>(args)...) : nullptr;
    }

    [[nodiscard]] bool owns(const void* p) const noexcept;
    [[nodiscard]] usize capacity_per_frame() const noexcept { return capacity_; }
    // Bytes handed out from the current frame's buffer, including alignment padding.
    [[nodiscard]] usize used() const noexcept;
    // Largest used() seen at the end of any frame, for sizing the arena.
    [[nodiscard]] usize peak() const noexcept { return peak_; }
    // Allocations that did not fit this frame's buffer (resource() serves those from the heap instead).
    [[nodiscard]] u64 overflow_count() const noexcept { return overflows_.load(std::memory_order_relaxed); }
    [[nodiscard]] u64 frame_index() const noexcept { return frame_; }

    // std::pmr view of the current frame. Allocations that do not fit fall back to the upstream heap
    // resource (and bump overflow_count()), so containers never fail mid-frame.
    [[nodiscard]] std::pmr::memory_resource* resource() noexcept { return &resource_; }

private:
    class Resource final : public std::pmr::memory_resource {
    public:
        explicit Resource(FrameArena& arena) noexcept : arena_(arena) {}

    private:
        void* do_allocate(std::size_t bytes, std::size_t alignment) override;
        void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override;
        [[nodiscard]] bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
            return this == &other;
        }
        FrameArena& arena_;
    };

    std::byte* buffers_[2] = {nullptr, nullptr};
    usize capacity_ = 0;
    MemTag tag_;
    u32 current_ = 0;
    u64 frame_ = 0;
    usize peak_ = 0;
    std::atomic<usize> offset_{0};
    std::atomic<u64> overflows_{0};
    Resource resource_{*this};
};

} // namespace nova::memory
