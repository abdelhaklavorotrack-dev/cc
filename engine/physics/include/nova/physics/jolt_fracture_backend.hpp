#pragma once

// Jolt Physics 5.x backend for FractureBridge.
//
// One Jolt body per fracture cluster: a JPH::StaticCompoundShape of JPH::ConvexHullShape
// children (a bare hull for single-piece clusters). Hull points stay in the asset frame, so the
// body position/rotation IS the cluster's asset-frame transform. Mass is taken from the exact
// fracture mass properties; Jolt derives the inertia from the hull geometry scaled to that mass.
//
// Build with the engine's Jolt (third_party) on the include path; nothing else in the engine
// needs Jolt headers.

#include "nova/physics/fracture_bridge.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>

namespace nova::physics {

class JoltFractureBackend final : public FractureBodyBackend {
public:
    JoltFractureBackend(JPH::BodyInterface& bodies, JPH::ObjectLayer moving_layer, JPH::ObjectLayer static_layer,
                        f32 max_convex_radius = 0.02f) noexcept
        : bodies_(&bodies), moving_layer_(moving_layer), static_layer_(static_layer),
          max_convex_radius_(max_convex_radius) {}

    FractureBodyHandle create_body(const FractureBodyCreateInfo& info) override;
    void destroy_body(FractureBodyHandle body) override;
    void get_transform(FractureBodyHandle body, math::Vec3& position, math::Quat& rotation) const override;
    void get_velocity(FractureBodyHandle body, math::Vec3& linear, math::Vec3& angular) const override;
    void add_impulse(FractureBodyHandle body, const math::Vec3& linear, const math::Vec3& angular) override;

    [[nodiscard]] static JPH::BodyID to_body_id(FractureBodyHandle handle) noexcept;
    [[nodiscard]] static FractureBodyHandle to_handle(JPH::BodyID id) noexcept;

private:
    JPH::BodyInterface* bodies_;
    JPH::ObjectLayer moving_layer_;
    JPH::ObjectLayer static_layer_;
    f32 max_convex_radius_;
};

} // namespace nova::physics
