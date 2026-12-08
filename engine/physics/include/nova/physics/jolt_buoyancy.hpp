#pragma once

// Jolt adapter for BuoyancySolver: reads body state through the locking BodyInterface and applies
// the resulting force/torque (about the centre of mass) with AddForceAndTorque.

#include "nova/physics/buoyancy.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Body/BodyInterface.h>

#include <span>
#include <vector>

namespace nova::physics {

[[nodiscard]] BuoyancyHull make_hull_from_box(const math::Vec3& half_extents);
[[nodiscard]] BuoyancyHull make_hull(std::span<const math::Vec3> vertices, std::span<const u32> indices);

class JoltBuoyancy {
public:
    JoltBuoyancy(JPH::BodyInterface& bodies, BuoyancyParams params = BuoyancyParams{});

    void add_body(JPH::BodyID id, BuoyancyHull hull);
    void remove_body(JPH::BodyID id);

    // Call once per frame before PhysicsSystem::Update. Sleeping bodies are woken only when they
    // are in contact with the water.
    void apply(const WaterSurfaceQuery& water, f32 dt);

    [[nodiscard]] BuoyancySolver& solver() noexcept { return solver_; }
    [[nodiscard]] const BuoyancyResult* last_result(JPH::BodyID id) const noexcept;
    [[nodiscard]] usize body_count() const noexcept { return entries_.size(); }

private:
    struct Entry {
        JPH::BodyID id;
        BuoyancyHull hull;
        BuoyancyResult last;
    };
    JPH::BodyInterface& bodies_;
    BuoyancySolver solver_;
    std::vector<Entry> entries_;
};

} // namespace nova::physics
