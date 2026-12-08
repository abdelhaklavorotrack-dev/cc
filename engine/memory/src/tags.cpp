#include "nova/memory/tags.hpp"

#include "nova/core/log.hpp"

#include <atomic>
#include <new>

namespace nova::memory {

namespace {

struct AtomicTagStats {
    std::atomic<u64> live_bytes{0};
    std::atomic<u64> peak_bytes{0};
    std::atomic<u64> live_allocs{0};
    std::atomic<u64> total_allocs{0};
};

std::array<AtomicTagStats, kMemTagCount>& stats_table() noexcept {
    static std::array<AtomicTagStats, kMemTagCount> table;
    return table;
}

AtomicTagStats& stats_for(MemTag tag) noexcept {
    const usize i = static_cast<usize>(tag);
    return stats_table()[i < kMemTagCount ? i : 0];
}

void on_alloc(MemTag tag, usize size) noexcept {
    AtomicTagStats& s = stats_for(tag);
    const u64 live = s.live_bytes.fetch_add(size, std::memory_order_relaxed) + size;
    s.live_allocs.fetch_add(1, std::memory_order_relaxed);
    s.total_allocs.fetch_add(1, std::memory_order_relaxed);
    u64 peak = s.peak_bytes.load(std::memory_order_relaxed);
    while (live > peak && !s.peak_bytes.compare_exchange_weak(peak, live, std::memory_order_relaxed)) {
    }
}

void on_free(MemTag tag, usize size) noexcept {
    AtomicTagStats& s = stats_for(tag);
    s.live_bytes.fetch_sub(size, std::memory_order_relaxed);
    s.live_allocs.fetch_sub(1, std::memory_order_relaxed);
}

} // namespace

std::string_view tag_name(MemTag tag) noexcept {
    switch (tag) {
    case MemTag::General: return "General";
    case MemTag::Renderer: return "Renderer";
    case MemTag::Physics: return "Physics";
    case MemTag::Animation: return "Animation";
    case MemTag::Audio: return "Audio";
    case MemTag::Assets: return "Assets";
    case MemTag::Scripting: return "Scripting";
    case MemTag::World: return "World";
    case MemTag::Editor: return "Editor";
    case MemTag::FrameTemp: return "FrameTemp";
    case MemTag::Count: break;
    }
    return "Unknown";
}

void* tagged_alloc(MemTag tag, usize size, usize alignment) noexcept {
    if (!is_power_of_two(alignment)) return nullptr;
    void* p = ::operator new(size == 0 ? 1 : size, std::align_val_t{alignment}, std::nothrow);
    if (p) on_alloc(tag, size);
    return p;
}

void tagged_free(MemTag tag, void* p, usize size, usize alignment) noexcept {
    if (!p) return;
    on_free(tag, size);
    ::operator delete(p, std::align_val_t{alignment});
}

void tag_track_alloc(MemTag tag, usize size) noexcept { on_alloc(tag, size); }
void tag_track_free(MemTag tag, usize size) noexcept { on_free(tag, size); }

TagStats tag_stats(MemTag tag) noexcept {
    const AtomicTagStats& s = stats_for(tag);
    return {s.live_bytes.load(std::memory_order_relaxed), s.peak_bytes.load(std::memory_order_relaxed),
            s.live_allocs.load(std::memory_order_relaxed), s.total_allocs.load(std::memory_order_relaxed)};
}

std::array<TagStats, kMemTagCount> all_tag_stats() noexcept {
    std::array<TagStats, kMemTagCount> out{};
    for (usize i = 0; i < kMemTagCount; ++i) out[i] = tag_stats(static_cast<MemTag>(i));
    return out;
}

usize report_leaks() noexcept {
    usize leaking = 0;
    for (usize i = 0; i < kMemTagCount; ++i) {
        const auto tag = static_cast<MemTag>(i);
        const TagStats s = tag_stats(tag);
        if (s.live_allocs == 0) continue;
        ++leaking;
        NOVA_WARN("memory", "leak: tag {} still holds {} bytes in {} allocation(s) (peak {} bytes)", tag_name(tag),
                  s.live_bytes, s.live_allocs, s.peak_bytes);
    }
    return leaking;
}

void* TaggedResource::do_allocate(std::size_t bytes, std::size_t alignment) {
    void* p = tagged_alloc(tag_, bytes, alignment);
    // std::pmr requires an exception on failure; it never leaves this call chain's container.
    if (!p) throw std::bad_alloc();
    return p;
}

void TaggedResource::do_deallocate(void* p, std::size_t bytes, std::size_t alignment) {
    tagged_free(tag_, p, bytes, alignment);
}

bool TaggedResource::do_is_equal(const std::pmr::memory_resource& other) const noexcept {
    const auto* o = dynamic_cast<const TaggedResource*>(&other);
    return o && o->tag_ == tag_;
}

} // namespace nova::memory
