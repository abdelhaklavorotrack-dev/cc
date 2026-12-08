#pragma once

#include "nova/core/types.hpp"
#include "nova/jobs/inline_function.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>

namespace nova::jobs {

using Job = InlineFunction<void(), 64>;
using RangeFn = std::function<void(u32 begin, u32 end)>;

enum class Priority : u8 { High, Normal, Background };
inline constexpr usize kPriorityCount = 3;

namespace detail {
struct TaskNode;
}

// Tracks completion of a group of jobs. Must outlive every job submitted against it.
class WaitGroup {
public:
    WaitGroup() = default;
    WaitGroup(const WaitGroup&) = delete;
    WaitGroup& operator=(const WaitGroup&) = delete;

    [[nodiscard]] bool done() const noexcept { return pending_.load(std::memory_order_acquire) == 0; }
    [[nodiscard]] u32 pending() const noexcept { return pending_.load(std::memory_order_acquire); }

private:
    friend class JobSystem;
    std::atomic<u32> pending_{0};
};

// Reference to a submitted job, usable as a dependency of later jobs and for wait(). Cheap to copy
// (reference-counted); an empty handle counts as already done.
class JobHandle {
public:
    JobHandle() noexcept = default;
    JobHandle(const JobHandle& other) noexcept;
    JobHandle(JobHandle&& other) noexcept : node_(std::exchange(other.node_, nullptr)) {}
    JobHandle& operator=(JobHandle other) noexcept {
        std::swap(node_, other.node_);
        return *this;
    }
    ~JobHandle();

    [[nodiscard]] bool done() const noexcept;
    explicit operator bool() const noexcept { return node_ != nullptr; }

private:
    friend class JobSystem;
    explicit JobHandle(detail::TaskNode* adopted) noexcept : node_(adopted) {}
    detail::TaskNode* node_ = nullptr;
};

template <class T>
class Future;

// Work-stealing pool (spec P1-04): one Chase-Lev deque per worker and priority, plus shared injection queues
// for submissions from outside the pool. Workers run their own newest job first and steal the oldest job of
// another worker when idle. High priority runs first; Background is still picked regularly so it cannot starve.
//
// wait() lets the calling thread run jobs, so jobs may submit and wait on nested work without deadlocking,
// even with one worker. Jobs must not throw (an escaping exception terminates).
class JobSystem {
public:
    // worker_count == 0 picks hardware_concurrency() - 1 (at least 1).
    explicit JobSystem(u32 worker_count = 0);
    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;
    // Runs every outstanding job (including ones still waiting on dependencies), then joins the workers.
    ~JobSystem();

    // Runs `job` once every handle in `deps` is done. Empty handles in `deps` are ignored.
    JobHandle submit(Job job, Priority priority = Priority::Normal, std::span<const JobHandle> deps = {});
    // Compatibility form: counts the job in `group` (may be nullptr).
    void submit(Job job, WaitGroup* group);

    void wait(const JobHandle& handle);
    void wait(WaitGroup& group);

    // Runs fn(begin, end) over [0, count) in chunks of at most `grain`, splitting the range in halves so idle
    // workers steal large pieces first. Blocks (helping) until every chunk is done.
    void parallel_for(u32 count, u32 grain, const RangeFn& fn);

    // Runs fn on the pool and returns its result through a Future.
    template <class F>
    [[nodiscard]] auto async(F&& fn, Priority priority = Priority::Normal) -> Future<std::invoke_result_t<std::decay_t<F>&>>;

    [[nodiscard]] u32 worker_count() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

template <class T>
class Future {
public:
    Future() = default;
    [[nodiscard]] bool valid() const noexcept { return system_ != nullptr; }
    [[nodiscard]] bool ready() const noexcept { return handle_.done(); }
    // Blocks (helping the pool) until the job has run. Call at most once.
    T get() {
        system_->wait(handle_);
        if constexpr (!std::is_void_v<T>) return std::move(*state_->value);
    }

private:
    friend class JobSystem;
    struct State {
        std::optional<std::conditional_t<std::is_void_v<T>, char, T>> value;
    };
    Future(std::shared_ptr<State> state, JobHandle handle, JobSystem* system)
        : state_(std::move(state)), handle_(std::move(handle)), system_(system) {}

    std::shared_ptr<State> state_;
    JobHandle handle_;
    JobSystem* system_ = nullptr;
};

template <class F>
auto JobSystem::async(F&& fn, Priority priority) -> Future<std::invoke_result_t<std::decay_t<F>&>> {
    using R = std::invoke_result_t<std::decay_t<F>&>;
    auto state = std::make_shared<typename Future<R>::State>();
    JobHandle handle = submit(
        [state, f = std::forward<F>(fn)]() mutable {
            if constexpr (std::is_void_v<R>) {
                f();
            } else {
                state->value.emplace(f());
            }
        },
        priority);
    return Future<R>(std::move(state), std::move(handle), this);
}

// ---- Process-wide pool for per-frame engine work (render item 5) ----
// Created on first use with hardware_concurrency() - 1 workers (at least 1); the main thread runs jobs while it
// waits. Jolt runs on this pool too (P1-05, nova::physics::JoltJobSystem). NOVA_JOBS=0 turns it off (inline on the
// calling thread) for A/B timing and for hunting races.
[[nodiscard]] JobSystem& global();
[[nodiscard]] bool enabled() noexcept;
// Runs fn(begin, end) over [0, count) in batches of `batch_size` on the global pool, or inline in one call when the
// pool is off or count < 2 * batch_size. Blocks until every batch is done. fn must be safe to run concurrently
// on disjoint ranges.
void parallel_for(u32 count, u32 batch_size, const RangeFn& fn);

} // namespace nova::jobs
