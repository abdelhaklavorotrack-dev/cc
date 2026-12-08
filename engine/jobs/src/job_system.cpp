#include "nova/jobs/job_system.hpp"

#include "nova/jobs/detail/work_stealing_deque.hpp"

#include "nova/core/assert.hpp"
#include "nova/core/log.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <pthread.h>
#endif

namespace nova::jobs {

namespace detail {

struct TaskNode {
    Job fn;
    WaitGroup* group = nullptr;
    Priority priority = Priority::Normal;
    std::atomic<u32> refs{1};    // JobHandles + the scheduler's own reference until the job has run
    std::atomic<u32> pending{1}; // unfinished dependencies + 1 held by submit() while wiring them
    std::atomic<bool> done{false};
    std::mutex successors_mutex;
    std::vector<TaskNode*> successors; // guarded by successors_mutex
    bool finished = false;             // guarded by successors_mutex
};

void retain(TaskNode* n) noexcept { n->refs.fetch_add(1, std::memory_order_relaxed); }
void release(TaskNode* n) noexcept {
    if (n->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) delete n;
}

} // namespace detail

using detail::TaskNode;

JobHandle::JobHandle(const JobHandle& other) noexcept : node_(other.node_) {
    if (node_) detail::retain(node_);
}

JobHandle::~JobHandle() {
    if (node_) detail::release(node_);
}

bool JobHandle::done() const noexcept { return !node_ || node_->done.load(std::memory_order_acquire); }

namespace {

constexpr usize kPrio = kPriorityCount;
// Every this many picks a thread looks at Background first, so a steady stream of High work cannot starve it.
constexpr u32 kStarvationPeriod = 16;

struct WorkerQueues {
    std::array<detail::WorkStealingDeque<TaskNode*>, kPrio> deques;
};

// Which pool (if any) the current thread works for, and its worker index.
struct ThreadContext {
    const void* owner = nullptr;
    u32 worker = 0;
    u32 round = 0;
};
thread_local ThreadContext tls{};

// "nova-job-N": shows up in debuggers and profilers, and lets tests count the compute threads.
void name_worker_thread([[maybe_unused]] u32 index) {
#if defined(__linux__)
    char name[16]; // Linux limit, including the terminator
    std::snprintf(name, sizeof(name), "nova-job-%u", index);
    pthread_setname_np(pthread_self(), name);
#endif
}

} // namespace

struct JobSystem::Impl {
    struct InjectionQueue {
        std::mutex mutex;
        std::deque<TaskNode*> tasks;
        std::atomic<u32> size{0};
    };

    std::vector<std::unique_ptr<WorkerQueues>> queues; // one per worker
    std::array<InjectionQueue, kPrio> injection;
    std::vector<std::thread> threads;
    std::atomic<u32> epoch{0};       // bumped on every new runnable job; idle workers wait on it
    std::atomic<u64> outstanding{0}; // submitted but not finished (including jobs waiting on dependencies)
    std::atomic<bool> stopping{false};

    [[nodiscard]] i32 current_worker() const noexcept {
        return tls.owner == this ? static_cast<i32>(tls.worker) : -1;
    }

    void schedule(TaskNode* t) {
        const usize p = static_cast<usize>(t->priority);
        if (const i32 w = current_worker(); w >= 0) {
            queues[static_cast<usize>(w)]->deques[p].push(t);
        } else {
            std::scoped_lock lock(injection[p].mutex);
            injection[p].tasks.push_back(t);
            injection[p].size.fetch_add(1, std::memory_order_release);
        }
        epoch.fetch_add(1, std::memory_order_seq_cst);
        epoch.notify_one();
    }

    TaskNode* take_injected(usize p) {
        InjectionQueue& q = injection[p];
        if (q.size.load(std::memory_order_acquire) == 0) return nullptr;
        std::scoped_lock lock(q.mutex);
        if (q.tasks.empty()) return nullptr;
        TaskNode* t = q.tasks.front();
        q.tasks.pop_front();
        q.size.fetch_sub(1, std::memory_order_release);
        return t;
    }

    TaskNode* find_in(usize p, i32 self) {
        if (self >= 0) {
            if (TaskNode* t = queues[static_cast<usize>(self)]->deques[p].pop()) return t;
        }
        if (TaskNode* t = take_injected(p)) return t;
        const usize n = queues.size();
        const usize start = self >= 0 ? static_cast<usize>(self) + 1 : tls.round;
        for (usize i = 0; i < n; ++i) {
            const usize victim = (start + i) % n;
            if (static_cast<i32>(victim) == self) continue;
            if (TaskNode* t = queues[victim]->deques[p].steal()) return t;
        }
        return nullptr;
    }

    TaskNode* find_task() {
        const i32 self = current_worker();
        const bool background_first = (++tls.round % kStarvationPeriod) == 0;
        for (usize k = 0; k < kPrio; ++k) {
            const usize p = background_first ? kPrio - 1 - k : k;
            if (TaskNode* t = find_in(p, self)) return t;
        }
        return nullptr;
    }

    void execute(TaskNode* t) {
        t->fn();
        t->fn = nullptr; // drop captures now, not whenever the last handle goes away

        std::vector<TaskNode*> successors;
        {
            std::scoped_lock lock(t->successors_mutex);
            // done before finished: submit() skips finished dependencies, so a dependent job must never be able
            // to start while this handle still reports !done().
            t->done.store(true, std::memory_order_release);
            t->finished = true;
            successors.swap(t->successors);
        }
        if (t->group) t->group->pending_.fetch_sub(1, std::memory_order_acq_rel);
        for (TaskNode* s : successors) {
            if (s->pending.fetch_sub(1, std::memory_order_acq_rel) == 1) schedule(s);
        }
        outstanding.fetch_sub(1, std::memory_order_acq_rel);
        detail::release(t); // the scheduler's reference
    }

    // One step of "help while waiting": run a job if there is one, else back off briefly.
    void help(u32& idle_spins) {
        if (TaskNode* t = find_task()) {
            execute(t);
            idle_spins = 0;
            return;
        }
        if (++idle_spins < 64) {
            std::this_thread::yield();
        } else {
            std::this_thread::sleep_for(std::chrono::microseconds(20));
        }
    }

    void worker_loop(u32 index) {
        name_worker_thread(index);
        tls = ThreadContext{this, index, index};
        for (;;) {
            if (TaskNode* t = find_task()) {
                execute(t);
                continue;
            }
            const u32 seen = epoch.load(std::memory_order_seq_cst);
            if (stopping.load(std::memory_order_acquire)) return;
            // Re-check after reading the epoch: a job scheduled after this point bumps it and wakes us.
            if (TaskNode* t = find_task()) {
                execute(t);
                continue;
            }
            epoch.wait(seen, std::memory_order_seq_cst);
        }
    }

    TaskNode* make_node(Job job, Priority priority, WaitGroup* group) {
        NOVA_ASSERT(static_cast<bool>(job), "cannot submit an empty job");
        NOVA_ASSERT(!stopping.load(std::memory_order_relaxed), "submit after shutdown");
        auto* t = new TaskNode();
        t->fn = std::move(job);
        t->priority = priority;
        t->group = group;
        if (group) group->pending_.fetch_add(1, std::memory_order_relaxed);
        outstanding.fetch_add(1, std::memory_order_relaxed);
        return t;
    }
};

JobSystem::JobSystem(u32 worker_count) : impl_(std::make_unique<Impl>()) {
    if (worker_count == 0) {
        const u32 hw = std::thread::hardware_concurrency();
        worker_count = std::max<u32>(1, hw > 1 ? hw - 1 : 1);
    }
    impl_->queues.reserve(worker_count);
    for (u32 i = 0; i < worker_count; ++i) impl_->queues.push_back(std::make_unique<WorkerQueues>());
    impl_->threads.reserve(worker_count);
    for (u32 i = 0; i < worker_count; ++i) {
        impl_->threads.emplace_back([impl = impl_.get(), i] { impl->worker_loop(i); });
    }
    NOVA_DEBUG("Jobs", "started {} work-stealing worker threads", worker_count);
}

JobSystem::~JobSystem() {
    u32 spins = 0;
    while (impl_->outstanding.load(std::memory_order_acquire) != 0) impl_->help(spins);
    impl_->stopping.store(true, std::memory_order_release);
    impl_->epoch.fetch_add(1, std::memory_order_seq_cst);
    impl_->epoch.notify_all();
    for (auto& t : impl_->threads) t.join();
}

JobHandle JobSystem::submit(Job job, Priority priority, std::span<const JobHandle> deps) {
    TaskNode* t = impl_->make_node(std::move(job), priority, nullptr);
    detail::retain(t); // for the returned handle
    for (const JobHandle& dep : deps) {
        TaskNode* d = dep.node_;
        if (!d) continue;
        std::scoped_lock lock(d->successors_mutex);
        if (!d->finished) {
            t->pending.fetch_add(1, std::memory_order_relaxed);
            d->successors.push_back(t);
        }
    }
    if (t->pending.fetch_sub(1, std::memory_order_acq_rel) == 1) impl_->schedule(t);
    return JobHandle(t);
}

void JobSystem::submit(Job job, WaitGroup* group) {
    TaskNode* t = impl_->make_node(std::move(job), Priority::Normal, group);
    t->pending.store(0, std::memory_order_relaxed);
    impl_->schedule(t);
}

void JobSystem::wait(const JobHandle& handle) {
    u32 spins = 0;
    while (!handle.done()) impl_->help(spins);
}

void JobSystem::wait(WaitGroup& group) {
    u32 spins = 0;
    while (!group.done()) impl_->help(spins);
}

namespace {
// Recursively halves [begin, end): the right half becomes a job (stolen first by idle workers, since it is the
// oldest entry in this thread's deque), the left half is processed by the current thread.
struct RangeSplitter {
    JobSystem* system;
    const RangeFn* fn;
    u32 grain;
    WaitGroup* group;

    void run(u32 begin, u32 end) const {
        while (end - begin > grain) {
            const u32 mid = begin + (end - begin) / 2;
            system->submit([self = *this, mid, end] { self.run(mid, end); }, group);
            end = mid;
        }
        (*fn)(begin, end);
    }
};
// The chunk job captures a RangeSplitter plus two u32s; keep that inside Job's inline buffer.
static_assert(sizeof(RangeSplitter) + 2 * sizeof(u32) <= 64, "parallel_for chunks must not allocate");
} // namespace

void JobSystem::parallel_for(u32 count, u32 grain, const RangeFn& fn) {
    if (count == 0) return;
    WaitGroup group;
    RangeSplitter{this, &fn, std::max<u32>(1, grain), &group}.run(0, count);
    wait(group);
}

u32 JobSystem::worker_count() const noexcept { return static_cast<u32>(impl_->threads.size()); }

bool enabled() noexcept {
    static const bool on = [] {
        const char* v = std::getenv("NOVA_JOBS");
        return !(v && v[0] == '0' && v[1] == '\0');
    }();
    return on;
}

JobSystem& global() {
    static JobSystem pool([] {
        const u32 hw = std::thread::hardware_concurrency();
        return std::max<u32>(1u, hw > 1u ? hw - 1u : 1u);
    }());
    return pool;
}

void parallel_for(u32 count, u32 batch_size, const RangeFn& fn) {
    if (count == 0) return;
    batch_size = std::max<u32>(1u, batch_size);
    if (!enabled() || count < 2u * batch_size) {
        fn(0u, count);
        return;
    }
    global().parallel_for(count, batch_size, fn);
}

} // namespace nova::jobs
