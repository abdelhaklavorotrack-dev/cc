#include "nova/core/log.hpp"
#include "nova/memory/allocators.hpp"
#include "nova/memory/frame_arena.hpp"
#include "nova/memory/tags.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory_resource>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace nova;
using namespace nova::memory;

namespace {
bool aligned(const void* p, usize a) { return reinterpret_cast<std::uintptr_t>(p) % a == 0; }
} // namespace

TEST_CASE("linear: respects alignment and capacity") {
    LinearAllocator arena(256);
    void* a = arena.allocate(1, 1);
    void* b = arena.allocate(8, 64);
    REQUIRE(a);
    REQUIRE(b);
    CHECK(aligned(b, 64));
    CHECK(arena.used() <= arena.capacity());

    CHECK(arena.allocate(1024) == nullptr); // too big, arena unchanged
    const usize before = arena.used();
    CHECK(arena.allocate(arena.capacity()) == nullptr);
    CHECK(arena.used() == before);
}

TEST_CASE("linear: markers rewind and reset reuses memory") {
    LinearAllocator arena(128);
    void* first = arena.allocate(16);
    const auto m = arena.marker();
    void* second = arena.allocate(32);
    arena.rewind(m);
    CHECK(arena.allocate(32) == second);
    CHECK(arena.peak() >= arena.used());

    arena.reset();
    CHECK(arena.used() == 0);
    CHECK(arena.allocate(16) == first);
}

TEST_CASE("linear: create constructs objects in place") {
    struct Vec3 {
        float x, y, z;
    };
    LinearAllocator arena(64);
    Vec3* v = arena.create<Vec3>(1.0f, 2.0f, 3.0f);
    REQUIRE(v);
    CHECK(v->y == 2.0f);
    CHECK(aligned(v, alignof(Vec3)));
}

TEST_CASE("pool: hands out distinct aligned blocks until exhausted") {
    PoolAllocator pool(24, 8, 32);
    CHECK(pool.block_size() % 32 == 0);

    std::set<void*> blocks;
    for (int i = 0; i < 8; ++i) {
        void* p = pool.allocate();
        REQUIRE(p);
        CHECK(aligned(p, 32));
        CHECK(pool.owns(p));
        blocks.insert(p);
    }
    CHECK(blocks.size() == 8);
    CHECK(pool.allocate() == nullptr);
    CHECK(pool.used_blocks() == 8);

    void* any = *blocks.begin();
    pool.free(any);
    CHECK(pool.used_blocks() == 7);
    CHECK(pool.allocate() == any); // LIFO reuse
    CHECK(pool.peak_blocks() == 8);
}

TEST_CASE("pool: rejects foreign pointers") {
    PoolAllocator pool(16, 4);
    int local = 0;
    CHECK_FALSE(pool.owns(&local));
    auto* p = static_cast<std::byte*>(pool.allocate());
    CHECK_FALSE(pool.owns(p + 1)); // not on a block boundary
    pool.free(nullptr); // no-op
}

TEST_CASE("frame_arena: double buffer keeps last frame's memory and reclaims the one before") {
    FrameArena arena(1024);
    auto* a = static_cast<std::byte*>(arena.allocate(64));
    REQUIRE(a != nullptr);
    std::memset(a, 0x11, 64);
    CHECK(arena.used() >= 64);

    arena.begin_frame(); // frame 1: `a` (frame 0) must survive
    auto* b = static_cast<std::byte*>(arena.allocate(64));
    REQUIRE(b != nullptr);
    CHECK(b != a);
    CHECK(a[0] == std::byte{0x11});
    CHECK(a[63] == std::byte{0x11});

    arena.begin_frame(); // frame 2: frame-0 buffer is reclaimed and reused
    CHECK(arena.used() == 0);
    auto* c = static_cast<std::byte*>(arena.allocate(64));
    CHECK(c == a);
    CHECK(arena.frame_index() == 2u);
    CHECK(arena.peak() >= 64u);
}

#if defined(NOVA_ENABLE_ASSERTS)
TEST_CASE("frame_arena: reclaimed memory is poisoned in debug builds") {
    FrameArena arena(256);
    auto* a = static_cast<std::byte*>(arena.allocate(32));
    std::memset(a, 0x42, 32);
    arena.begin_frame();
    arena.begin_frame(); // back on a's buffer, which was just reclaimed
    CHECK(a[0] == FrameArena::kPoison);
    CHECK(a[31] == FrameArena::kPoison);
}
#endif

TEST_CASE("frame_arena: respects alignment and reports exhaustion") {
    FrameArena arena(256);
    for (usize align : {usize{1}, usize{8}, usize{16}, usize{64}}) {
        void* p = arena.allocate(3, align);
        REQUIRE(p != nullptr);
        CHECK(reinterpret_cast<std::uintptr_t>(p) % align == 0);
    }
    CHECK(arena.allocate(8, 3) == nullptr); // not a power of two
    CHECK(arena.allocate(1024) == nullptr);
    CHECK(arena.overflow_count() == 1u);
}

TEST_CASE("frame_arena: concurrent allocations never overlap") {
    constexpr int kThreads = 8;
    constexpr int kPerThread = 500;
    constexpr usize kSize = 24;
    FrameArena arena(kThreads * kPerThread * (kSize + kDefaultAlignment));
    std::vector<std::vector<std::byte*>> got(kThreads);
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < kPerThread; ++i) {
                auto* p = static_cast<std::byte*>(arena.allocate(kSize));
                if (!p) continue;
                std::memset(p, t + 1, kSize); // TSan / ASan flag any overlap with another thread's block
                got[static_cast<usize>(t)].push_back(p);
            }
        });
    }
    for (auto& th : threads) th.join();

    std::vector<std::byte*> all;
    for (int t = 0; t < kThreads; ++t) {
        for (std::byte* p : got[static_cast<usize>(t)]) {
            CHECK(p[0] == static_cast<std::byte>(t + 1));
            CHECK(p[kSize - 1] == static_cast<std::byte>(t + 1));
            all.push_back(p);
        }
    }
    CHECK(all.size() == static_cast<usize>(kThreads * kPerThread));
    std::sort(all.begin(), all.end());
    for (usize i = 1; i < all.size(); ++i) {
        CHECK(all[i] >= all[i - 1] + kSize);
    }
}

TEST_CASE("frame_arena: pmr vector allocates from the arena without touching the heap") {
    FrameArena arena(64 * 1024);
    std::pmr::vector<int> v{arena.resource()};
    for (int i = 0; i < 1000; ++i) v.push_back(i);
    CHECK(arena.owns(v.data()));
    CHECK(arena.overflow_count() == 0u);
    CHECK(v[999] == 999);

    FrameArena tiny(64);
    std::pmr::vector<int> big{tiny.resource()};
    big.resize(1000); // does not fit: falls back to the heap instead of failing
    CHECK_FALSE(tiny.owns(big.data()));
    CHECK(tiny.overflow_count() >= 1u);
}

TEST_CASE("tags: live and peak bytes follow tagged_alloc / tagged_free") {
    const TagStats before = tag_stats(MemTag::Audio);
    void* a = tagged_alloc(MemTag::Audio, 100);
    void* b = tagged_alloc(MemTag::Audio, 50, 64);
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    CHECK(reinterpret_cast<std::uintptr_t>(b) % 64 == 0);

    TagStats mid = tag_stats(MemTag::Audio);
    CHECK(mid.live_bytes == before.live_bytes + 150);
    CHECK(mid.live_allocs == before.live_allocs + 2);
    CHECK(mid.total_allocs == before.total_allocs + 2);
    CHECK(mid.peak_bytes >= before.live_bytes + 150);

    tagged_free(MemTag::Audio, a, 100);
    tagged_free(MemTag::Audio, b, 50, 64);
    const TagStats after = tag_stats(MemTag::Audio);
    CHECK(after.live_bytes == before.live_bytes);
    CHECK(after.live_allocs == before.live_allocs);
    CHECK(after.peak_bytes >= before.live_bytes + 150); // peak is sticky

    TaggedResource physics{MemTag::Physics};
    const u64 phys_before = tag_stats(MemTag::Physics).live_bytes;
    {
        std::pmr::vector<double> tagged{&physics};
        tagged.resize(32);
        CHECK(tag_stats(MemTag::Physics).live_bytes >= phys_before + 32 * sizeof(double));
    }
    CHECK(tag_stats(MemTag::Physics).live_bytes == phys_before);
}

TEST_CASE("tags: leak report names the tag that still holds memory") {
    std::vector<std::string> lines;
    const auto sink = log::add_sink([&](const log::Record& r) { lines.emplace_back(r.message); });
    void* leaked = tagged_alloc(MemTag::Scripting, 77);
    const usize leaking = report_leaks();
    log::remove_sink(sink);
    tagged_free(MemTag::Scripting, leaked, 77);

    CHECK(leaking >= 1u);
    const bool named = std::any_of(lines.begin(), lines.end(), [](const std::string& l) {
        return l.find("Scripting") != std::string::npos && l.find("77 bytes") != std::string::npos;
    });
    CHECK(named);
}
