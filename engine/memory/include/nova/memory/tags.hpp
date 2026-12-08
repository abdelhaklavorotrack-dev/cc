#pragma once

// Tagged allocation statistics (spec P1-06). Every allocation made through tagged_alloc is counted against a
// MemTag, so a memory panel or a leak report can say *which system* holds memory. Counters are relaxed
// atomics: cheap enough to stay on in every build, and they never take a lock.

#include "nova/core/types.hpp"
#include "nova/memory/allocators.hpp"

#include <array>
#include <memory_resource>
#include <string_view>

namespace nova::memory {

enum class MemTag : u8 {
    General,
    Renderer,
    Physics,
    Animation,
    Audio,
    Assets,
    Scripting,
    World,
    Editor,
    FrameTemp, // FrameArena storage
    Count,
};

inline constexpr usize kMemTagCount = static_cast<usize>(MemTag::Count);

[[nodiscard]] std::string_view tag_name(MemTag tag) noexcept;

struct TagStats {
    u64 live_bytes = 0;
    u64 peak_bytes = 0;
    u64 live_allocs = 0;
    u64 total_allocs = 0;
};

// Returns nullptr on failure (out of memory, or alignment not a power of two). Never throws.
[[nodiscard]] void* tagged_alloc(MemTag tag, usize size, usize alignment = kDefaultAlignment) noexcept;
// `size` and `alignment` must match the tagged_alloc call (sized deallocation, like std::allocator).
void tagged_free(MemTag tag, void* p, usize size, usize alignment = kDefaultAlignment) noexcept;

// Counts memory owned by another allocator (e.g. a FrameArena's buffers) against a tag.
void tag_track_alloc(MemTag tag, usize size) noexcept;
void tag_track_free(MemTag tag, usize size) noexcept;

[[nodiscard]] TagStats tag_stats(MemTag tag) noexcept;
[[nodiscard]] std::array<TagStats, kMemTagCount> all_tag_stats() noexcept;

// Logs one warning per tag that still has live allocations and returns how many tags did.
// Call at shutdown after subsystems (and their FrameArenas) are torn down.
usize report_leaks() noexcept;

// std::pmr adapter that routes allocations through tagged_alloc, e.g.
//   TaggedResource res{MemTag::Physics}; std::pmr::vector<Contact> contacts{&res};
class TaggedResource final : public std::pmr::memory_resource {
public:
    explicit TaggedResource(MemTag tag) noexcept : tag_(tag) {}
    [[nodiscard]] MemTag tag() const noexcept { return tag_; }

private:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override;
    void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override;
    [[nodiscard]] bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override;

    MemTag tag_;
};

} // namespace nova::memory
