#include "nova/physics/jolt_job_system.hpp"

#include "nova/jobs/job_system.hpp"

#include <cstdlib>
#include <thread>

namespace nova::physics {

JoltJobSystem::JoltJobSystem(jobs::JobSystem* pool, JPH::uint max_jobs, JPH::uint max_barriers)
    : JPH::JobSystemWithBarrier(max_barriers), pool_(pool) {
    jobs_.Init(max_jobs, max_jobs);
}

JoltJobSystem::~JoltJobSystem() {
    // A barrier waiter may have executed a job before its pool task ran; that task still holds a reference.
    while (in_flight_.load(std::memory_order_acquire) != 0) std::this_thread::yield();
}

int JoltJobSystem::GetMaxConcurrency() const {
    return pool_ ? static_cast<int>(pool_->worker_count()) + 1 : 1;
}

JPH::JobHandle JoltJobSystem::CreateJob(const char* name, JPH::ColorArg color, const JobFunction& fn,
                                        JPH::uint32 num_dependencies) {
    JPH::uint32 index = JobList::cInvalidObjectIndex;
    for (;;) {
        index = jobs_.ConstructObject(name, color, this, fn, num_dependencies);
        if (index != JobList::cInvalidObjectIndex) break;
        JPH_ASSERT(false, "No jobs available!");
        std::this_thread::yield();
    }
    Job* job = &jobs_.Get(index);
    JobHandle handle(job);
    if (num_dependencies == 0) QueueJob(job);
    return handle;
}

void JoltJobSystem::QueueJob(Job* job) {
    // Without a pool, Barrier::Wait executes the job on the waiting thread.
    if (!pool_) return;
    job->AddRef();
    in_flight_.fetch_add(1, std::memory_order_relaxed);
    (void)pool_->submit(
        [this, job] {
            job->Execute(); // no-op if a barrier waiter already ran it
            job->Release();
            in_flight_.fetch_sub(1, std::memory_order_release);
        },
        jobs::Priority::High);
}

void JoltJobSystem::QueueJobs(Job** jobs, JPH::uint count) {
    for (JPH::uint i = 0; i < count; ++i) QueueJob(jobs[i]);
}

void JoltJobSystem::FreeJob(Job* job) { jobs_.DestructObject(job); }

jobs::JobSystem* default_physics_pool() {
    if (!jobs::enabled()) return nullptr;
    if (const char* v = std::getenv("NOVA_PHYSICS_THREADS"); v && v[0] == '1' && v[1] == '\0') return nullptr;
    return &jobs::global();
}

} // namespace nova::physics
