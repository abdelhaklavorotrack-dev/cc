#include "nova/jobs/detail/work_stealing_deque.hpp"
#include "nova/jobs/job_system.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <mutex>
#include <random>
#include <string>
#include <atomic>
#include <numeric>
#include <thread>
#include <vector>

using namespace nova;
using namespace nova::jobs;

TEST_CASE("jobs: every submitted job runs exactly once") {
    JobSystem js(4);
    CHECK(js.worker_count() == 4);

    std::atomic<int> counter{0};
    WaitGroup wg;
    for (int i = 0; i < 1000; ++i) {
        js.submit([&] { counter.fetch_add(1, std::memory_order_relaxed); }, &wg);
    }
    js.wait(wg);
    CHECK(wg.done());
    CHECK(counter.load() == 1000);
}

TEST_CASE("jobs: parallel_for covers the range without overlap") {
    JobSystem js(3);
    std::vector<int> hits(10'007, 0);
    js.parallel_for(static_cast<u32>(hits.size()), 64, [&](u32 begin, u32 end) {
        for (u32 i = begin; i < end; ++i) {
            ++hits[i];
        }
    });
    CHECK(std::all_of(hits.begin(), hits.end(), [](int h) { return h == 1; }));

    bool called = false;
    js.parallel_for(0, 16, [&](u32, u32) { called = true; });
    CHECK_FALSE(called);
}

TEST_CASE("jobs: nested waits do not deadlock with a single worker") {
    JobSystem js(1);
    std::atomic<int> leaves{0};
    WaitGroup outer;
    for (int i = 0; i < 8; ++i) {
        js.submit([&] {
            WaitGroup inner;
            for (int j = 0; j < 8; ++j) {
                js.submit([&] { leaves.fetch_add(1); }, &inner);
            }
            js.wait(inner);
        }, &outer);
    }
    js.wait(outer);
    CHECK(leaves.load() == 64);
}

TEST_CASE("jobs: destructor drains queued work") {
    std::atomic<int> ran{0};
    {
        JobSystem js(2);
        for (int i = 0; i < 200; ++i) {
            js.submit([&] { ran.fetch_add(1); });
        }
    }
    CHECK(ran.load() == 200);
}

TEST_CASE("jobs: default worker count is at least one") {
    JobSystem js;
    CHECK(js.worker_count() >= 1);
}

TEST_CASE("jobs: stealing deque is LIFO for the owner and FIFO for thieves") {
    detail::WorkStealingDeque<int*> dq(2); // tiny capacity: exercises growth
    std::vector<int> items(10);
    for (auto& i : items) dq.push(&i);
    CHECK(dq.pop() == &items[9]);
    CHECK(dq.steal() == &items[0]);
    CHECK(dq.steal() == &items[1]);
    CHECK(dq.pop() == &items[8]);
    int left = 0;
    while (dq.pop()) ++left;
    CHECK(left == 6);
    CHECK(dq.pop() == nullptr);
    CHECK(dq.steal() == nullptr);
}

TEST_CASE("jobs: deque concurrent push/pop/steal never loses or duplicates an item") {
    constexpr int kItems = 200'000;
    constexpr int kThieves = 7;
    std::vector<int> values(kItems);
    std::vector<std::atomic<int>> seen(kItems);
    detail::WorkStealingDeque<int*> dq(64);
    std::atomic<int> taken{0};
    std::atomic<bool> owner_done{false};
    auto record = [&](int* p) {
        seen[static_cast<usize>(p - values.data())].fetch_add(1, std::memory_order_relaxed);
        taken.fetch_add(1, std::memory_order_relaxed);
    };

    std::vector<std::thread> thieves;
    for (int t = 0; t < kThieves; ++t) {
        thieves.emplace_back([&] {
            while (!owner_done.load(std::memory_order_acquire) || taken.load() < kItems) {
                if (int* p = dq.steal()) record(p);
                else if (owner_done.load(std::memory_order_acquire) && taken.load() >= kItems) break;
            }
        });
    }
    for (int i = 0; i < kItems; ++i) {
        dq.push(&values[static_cast<usize>(i)]);
        if (i % 3 == 0) {
            if (int* p = dq.pop()) record(p);
        }
    }
    while (int* p = dq.pop()) record(p);
    owner_done.store(true, std::memory_order_release);
    for (auto& th : thieves) th.join();

    CHECK(taken.load() == kItems);
    int bad = 0;
    for (auto& s : seen) bad += s.load() != 1;
    CHECK(bad == 0);
}

TEST_CASE("jobs: dependency chain runs in order") {
    JobSystem js(4);
    std::vector<int> order;
    std::mutex m;
    JobHandle prev;
    for (int i = 0; i < 20; ++i) {
        const JobHandle deps[] = {prev};
        prev = js.submit([&, i] {
            std::scoped_lock lock(m);
            order.push_back(i);
        }, Priority::Normal, deps);
    }
    js.wait(prev);
    std::vector<int> expected(20);
    std::iota(expected.begin(), expected.end(), 0);
    CHECK(order == expected);
}

TEST_CASE("jobs: diamond graph runs the join after both branches") {
    JobSystem js(3);
    for (int round = 0; round < 200; ++round) {
        std::atomic<int> a{0}, b{0};
        std::atomic<bool> join_saw_both{false};
        const JobHandle root = js.submit([] {});
        const JobHandle root_dep[] = {root};
        const JobHandle left = js.submit([&] { a.store(1); }, Priority::Normal, root_dep);
        const JobHandle right = js.submit([&] { b.store(1); }, Priority::Normal, root_dep);
        const JobHandle both[] = {left, right, JobHandle{}}; // empty handles are ignored
        const JobHandle join = js.submit([&] { join_saw_both.store(a.load() == 1 && b.load() == 1); },
                                         Priority::Normal, both);
        js.wait(join);
        REQUIRE(join_saw_both.load());
        CHECK(left.done());
        CHECK(right.done());
    }
}

TEST_CASE("jobs: High priority runs before Background under load") {
    JobSystem js(1);
    std::atomic<bool> gate_running{false}, open{false};
    js.submit([&] {
        gate_running.store(true);
        while (!open.load()) std::this_thread::yield();
    });
    while (!gate_running.load()) std::this_thread::yield();

    std::mutex m;
    std::vector<Priority> order;
    constexpr int kEach = 20;
    for (int i = 0; i < kEach; ++i) {
        js.submit([&] { std::scoped_lock lock(m); order.push_back(Priority::Background); }, Priority::Background);
    }
    for (int i = 0; i < kEach; ++i) {
        js.submit([&] { std::scoped_lock lock(m); order.push_back(Priority::High); }, Priority::High);
    }
    open.store(true);
    // Do not wait() here: the waiting thread would run jobs too. Let the single worker drain the queues.
    while (true) {
        {
            std::scoped_lock lock(m);
            if (order.size() == 2 * kEach) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const auto highs_first = std::count(order.begin(), order.begin() + kEach, Priority::High);
    CHECK(highs_first >= kEach - 2); // anti-starvation may let a Background job slip in early
    CHECK(std::count(order.begin(), order.end(), Priority::Background) == kEach); // and none starve
}

TEST_CASE("jobs: async returns a value and void futures complete") {
    JobSystem js(2);
    auto answer = js.async([] { return 6 * 7; });
    auto text = js.async([] { return std::string(1000, 'x'); }, Priority::High); // too big to store inline
    std::atomic<int> side{0};
    auto nothing = js.async([&] { side.store(5); });
    CHECK(answer.get() == 42);
    CHECK(text.get().size() == 1000u);
    nothing.get();
    CHECK(side.load() == 5);
    CHECK(answer.ready());
}

TEST_CASE("jobs: nested parallel_for from a worker does not deadlock with one worker") {
    JobSystem js(1);
    std::atomic<u64> sum{0};
    WaitGroup outer;
    for (int i = 0; i < 4; ++i) {
        js.submit([&] {
            js.parallel_for(1000, 7, [&](u32 b, u32 e) {
                for (u32 k = b; k < e; ++k) sum.fetch_add(k, std::memory_order_relaxed);
            });
        }, &outer);
    }
    js.wait(outer);
    CHECK(sum.load() == 4ull * (999ull * 1000ull / 2ull));
}

TEST_CASE("jobs: parallel_for covers the range exactly once for random counts and grains") {
    JobSystem js(4);
    std::mt19937 rng(1234);
    for (int iter = 0; iter < 200; ++iter) {
        const u32 count = std::uniform_int_distribution<u32>(0, 5000)(rng);
        const u32 grain = std::uniform_int_distribution<u32>(0, 300)(rng); // 0 is clamped to 1
        std::vector<std::atomic<u8>> hits(count);
        std::atomic<u32> max_chunk{0};
        js.parallel_for(count, grain, [&](u32 b, u32 e) {
            u32 prev = max_chunk.load();
            while (e - b > prev && !max_chunk.compare_exchange_weak(prev, e - b)) {
            }
            for (u32 i = b; i < e; ++i) hits[i].fetch_add(1, std::memory_order_relaxed);
        });
        bool exact = true;
        for (auto& h : hits) exact = exact && h.load() == 1;
        REQUIRE(exact);
        CHECK(max_chunk.load() <= std::max<u32>(1, grain));
    }
}

TEST_CASE("jobs: InlineFunction stores small callables inline and moves them") {
    int calls = 0;
    auto small = [&calls] { ++calls; };
    std::array<char, 200> big_payload{};
    auto big = [&calls, big_payload] { calls += static_cast<int>(big_payload.size()); };
    CHECK(Job::stores_inline<decltype(small)>);
    CHECK_FALSE(Job::stores_inline<decltype(big)>);
    Job a = small;
    Job b = big;
    Job moved = std::move(a);
    CHECK_FALSE(static_cast<bool>(a));
    moved();
    b();
    CHECK(calls == 201);
}
