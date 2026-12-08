#include "nova/memory/frame_arena.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace nova::memory {

namespace {
// Buffers are aligned to a cache line so alignments up to 64 need no padding at the start.
constexpr usize kBufferAlignment = 64;
} // namespace

FrameArena::FrameArena(usize bytes_per_frame, MemTag tag) : capacity_(bytes_per_frame), tag_(tag) {
    for (std::byte*& b : buffers_) {
        b = static_cast<std::byte*>(::operator new(std::max<usize>(capacity_, 1), std::align_val_t{kBufferAlignment}));
        tag_track_alloc(tag_, capacity_);
    }
}

FrameArena::~FrameArena() {
    for (std::byte*& b : buffers_) {
        ::operator delete(b, std::align_val_t{kBufferAlignment});
        tag_track_free(tag_, capacity_);
        b = nullptr;
    }
}

void FrameArena::begin_frame() noexcept {
    peak_ = std::max(peak_, used());
    current_ ^= 1u;
    ++frame_;
    offset_.store(0, std::memory_order_relaxed);
#if defined(NOVA_ENABLE_ASSERTS)
    std::memset(buffers_[current_], static_cast<int>(kPoison), capacity_);
#endif
}

void* FrameArena::allocate(usize size, usize alignment) noexcept {
    if (!is_power_of_two(alignment)) return nullptr;
    // Reserve the worst case (size + alignment - 1) atomically, then align inside the reservation; racing
    // threads therefore never overlap, at the cost of up to alignment-1 bytes of padding per call.
    const usize reserve = size + alignment - 1;
    const usize start = offset_.fetch_add(reserve, std::memory_order_relaxed);
    if (start > capacity_ || reserve > capacity_ - start) {
        overflows_.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }
    const auto base = reinterpret_cast<std::uintptr_t>(buffers_[current_]);
    const usize aligned = align_up(base + start, alignment) - base;
    return buffers_[current_] + aligned;
}

bool FrameArena::owns(const void* p) const noexcept {
    const auto* b = static_cast<const std::byte*>(p);
    for (const std::byte* buf : buffers_) {
        if (b >= buf && b < buf + capacity_) return true;
    }
    return false;
}

usize FrameArena::used() const noexcept {
    return std::min(offset_.load(std::memory_order_relaxed), capacity_);
}

void* FrameArena::Resource::do_allocate(std::size_t bytes, std::size_t alignment) {
    if (void* p = arena_.allocate(bytes, alignment)) return p;
    return std::pmr::new_delete_resource()->allocate(bytes, alignment);
}

void FrameArena::Resource::do_deallocate(void* p, std::size_t bytes, std::size_t alignment) {
    // Arena memory is reclaimed by begin_frame(); only heap fallbacks are returned individually.
    if (!arena_.owns(p)) std::pmr::new_delete_resource()->deallocate(p, bytes, alignment);
}

} // namespace nova::memory
