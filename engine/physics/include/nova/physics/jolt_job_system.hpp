#pragma once
// Jolt JobSystem on top of nova::jobs (P1-05): one compute pool for physics, renderer and gameplay.
// Only available when the engine is built with Jolt.

#include <Jolt/Jolt.h>

#include <Jolt/Core/FixedSizeFreeList.h>
#include <Jolt/Core/JobSystemWithBarrier.h>

#include <atomic>

namespace nova::jobs {
class JobSystem;
}

namespace nova::physics {

class JoltJobSystem final : public JPH::JobSystemWithBarrier {
public:
    // pool == nullptr runs every Jolt job on the thread that waits on the barrier (deterministic single-thread
    // mode). Jobs go to the pool at High priority: physics is on the frame's critical path.
    explicit JoltJobSystem(jobs::JobSystem* pool, JPH::uint max_jobs = JPH::cMaxPhysicsJobs,
                           JPH::uint max_barriers = JPH::cMaxPhysicsBarriers);
    ~JoltJobSystem() override;

    JoltJobSystem(const JoltJobSystem&) = delete;
    JoltJobSystem& operator=(const JoltJobSystem&) = delete;

    [[nodiscard]] int GetMaxConcurrency() const override;
    JobHandle CreateJob(const char* name, JPH::ColorArg color, const JobFunction& fn,
                        JPH::uint32 num_dependencies = 0) override;

    [[nodiscard]] jobs::JobSystem* pool() const noexcept { return pool_; }

protected:
    void QueueJob(Job* job) override;
    void QueueJobs(Job** jobs, JPH::uint count) override;
    void FreeJob(Job* job) override;

private:
    using JobList = JPH::FixedSizeFreeList<Job>;

    jobs::JobSystem* pool_;
    JobList jobs_;
    // Pool tasks that still hold a reference to a Job; the destructor drains them before jobs_ goes away.
    std::atomic<int> in_flight_{0};
};

// Picks the pool PhysicsWorld uses: nullptr (single thread) when NOVA_PHYSICS_THREADS=1 or NOVA_JOBS=0,
// otherwise jobs::global().
[[nodiscard]] jobs::JobSystem* default_physics_pool();

} // namespace nova::physics
