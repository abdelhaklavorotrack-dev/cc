#pragma once

// NOVA Fracture — bridge between FractureSystem and a rigid-body backend.
//
// The bridge consumes FractureSystem::cluster_changes() after every update():
//   - removed cluster  -> backend.destroy_body(), remembering its velocity and world COM
//   - created clusters -> backend.create_body() with one convex child per piece, expressed in
//     the cluster's asset frame, inheriting velocity from the removed parent
// and, every frame, copies body transforms back into the FractureSystem so world-space loads
// (blasts, projectiles) hit the pieces where they really are.
//
// A Jolt implementation maps create_body to a JPH::StaticCompoundShape of JPH::ConvexHullShape
// children (MotionType::Static when anchored, Dynamic otherwise) with explicit mass properties.

#include "nova/physics/fracture_runtime.hpp"

#include <map>
#include <span>
#include <vector>

namespace nova::physics {

using FractureBodyHandle = u64;
inline constexpr FractureBodyHandle kInvalidFractureBody = 0u;

struct FractureBodyCreateInfo {
    FractureClusterId cluster = kInvalidFractureCluster;
    bool is_static = false;
    math::Vec3 position{0.0f, 0.0f, 0.0f};   // world transform of the ASSET frame
    math::Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
    math::Vec3 linear_velocity{0.0f, 0.0f, 0.0f};
    math::Vec3 angular_velocity{0.0f, 0.0f, 0.0f};
    f32 mass_kg = 0.0f;
    math::Vec3 center_of_mass{0.0f, 0.0f, 0.0f}; // asset frame
    Tensor3 inertia{};                            // kg*m^2 about the COM, asset frame axes
    f32 friction = 0.6f;
    f32 restitution = 0.1f;
    std::vector<const FracturePiece*> pieces;     // convex children, asset frame vertices
};

class FractureBodyBackend {
public:
    virtual ~FractureBodyBackend() = default;
    virtual FractureBodyHandle create_body(const FractureBodyCreateInfo& info) = 0;
    virtual void destroy_body(FractureBodyHandle body) = 0;
    // Transform of the body's ASSET frame (not its COM frame).
    virtual void get_transform(FractureBodyHandle body, math::Vec3& position, math::Quat& rotation) const = 0;
    virtual void get_velocity(FractureBodyHandle body, math::Vec3& linear, math::Vec3& angular) const = 0;
    // Momentum from explosions / impacts (world space, angular about the COM). Default: ignored.
    virtual void add_impulse(FractureBodyHandle body, const math::Vec3& linear, const math::Vec3& angular) {
        (void)body; (void)linear; (void)angular;
    }
};

class FractureBridge {
public:
    FractureBridge(FractureSystem& system, FractureBodyBackend& backend) noexcept;

    // 1) pull body transforms into the system, 2) system.update(), 3) apply cluster changes.
    void update();

    [[nodiscard]] FractureBodyHandle body_of(FractureClusterId cluster) const noexcept;
    [[nodiscard]] FractureClusterId cluster_of(FractureBodyHandle body) const noexcept;
    [[nodiscard]] usize body_count() const noexcept { return bodies_.size(); }

private:
    FractureSystem* system_;
    FractureBodyBackend* backend_;
    std::map<FractureClusterId, FractureBodyHandle> bodies_;
    std::map<FractureBodyHandle, FractureClusterId> clusters_;
};

} // namespace nova::physics
