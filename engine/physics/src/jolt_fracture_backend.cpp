#include "nova/physics/jolt_fracture_backend.hpp"
#include "nova/physics/rigid_body_world.hpp" // kFractureBodyUserDataTag

#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>

#include <algorithm>

namespace nova::physics {
namespace {

JPH::Vec3 to_jph(const math::Vec3& v) noexcept { return JPH::Vec3(v.x, v.y, v.z); }
JPH::Quat to_jph(const math::Quat& q) noexcept { return JPH::Quat(q.x, q.y, q.z, q.w).Normalized(); }

// Fallback axis-aligned box in asset frame if a thin/degenerate sliver fails convex hull creation.
JPH::Ref<JPH::ShapeSettings> make_piece_box_fallback(const FracturePiece& piece) {
    const math::Vec3 ext = piece.bounds_max - piece.bounds_min;
    const math::Vec3 center = (piece.bounds_min + piece.bounds_max) * 0.5f;
    const JPH::Vec3 he(std::max(ext.x * 0.5f, 0.015f),
                       std::max(ext.y * 0.5f, 0.015f),
                       std::max(ext.z * 0.5f, 0.015f));
    const f32 radius = std::min({he.GetX(), he.GetY(), he.GetZ()}) * 0.1f;
    return new JPH::RotatedTranslatedShapeSettings(to_jph(center), JPH::Quat::sIdentity(),
                                                   new JPH::BoxShapeSettings(he, radius));
}

// Hull for one piece. The convex radius is capped at 10% of the piece's thinnest extent so small
// shards keep sharp, correct silhouettes instead of being rounded into pebbles.
JPH::Ref<JPH::ShapeSettings> make_hull(const FracturePiece& piece, f32 max_radius) {
    // Freshly split neighbours share faces exactly; with slanted Voronoi faces the contact solver treats the
    // wall as a jammed assembly and debris stays wedged in place. A small inset (collision only; rendering and
    // mass properties use the real piece) lets debris separate.
    constexpr f32 kFractureGap = 0.002f;
    math::Vec3 centroid{0.0f, 0.0f, 0.0f};
    for (const math::Vec3& v : piece.vertices) centroid = centroid + v;
    if (!piece.vertices.empty()) centroid = centroid * (1.0f / static_cast<f32>(piece.vertices.size()));
    const math::Vec3 ext = piece.bounds_max - piece.bounds_min;
    const f32 thinnest = std::min({ext.x, ext.y, ext.z});
    const f32 gap = std::min(kFractureGap, 0.1f * thinnest);
    JPH::Array<JPH::Vec3> points;
    points.reserve(piece.vertices.size());
    for (const math::Vec3& v : piece.vertices) {
        const math::Vec3 d = v - centroid;
        const f32 len = math::length(d);
        points.push_back(to_jph(len > gap ? v - d * (gap / len) : v));
    }
    const f32 radius = std::clamp(0.1f * thinnest, 0.0f, max_radius);
    JPH::Ref<JPH::ShapeSettings> hull = new JPH::ConvexHullShapeSettings(points, radius);
    if (hull->Create().HasError()) {
        return make_piece_box_fallback(piece);
    }
    return hull;
}

} // namespace

JPH::BodyID JoltFractureBackend::to_body_id(FractureBodyHandle handle) noexcept {
    return handle == kInvalidFractureBody ? JPH::BodyID() : JPH::BodyID(static_cast<JPH::uint32>(handle - 1u));
}

FractureBodyHandle JoltFractureBackend::to_handle(JPH::BodyID id) noexcept {
    return id.IsInvalid() ? kInvalidFractureBody : static_cast<FractureBodyHandle>(id.GetIndexAndSequenceNumber()) + 1u;
}

FractureBodyHandle JoltFractureBackend::create_body(const FractureBodyCreateInfo& info) {
    if (info.pieces.empty()) return kInvalidFractureBody;

    JPH::Shape::ShapeResult shape;
    if (info.pieces.size() == 1u) {
        shape = make_hull(*info.pieces.front(), max_convex_radius_)->Create();
    } else {
        JPH::StaticCompoundShapeSettings compound;
        for (const FracturePiece* piece : info.pieces) {
            compound.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), make_hull(*piece, max_convex_radius_));
        }
        shape = compound.Create();
    }
    if (shape.HasError()) return kInvalidFractureBody;

    const JPH::EMotionType motion = info.is_static ? JPH::EMotionType::Static : JPH::EMotionType::Dynamic;
    JPH::BodyCreationSettings settings(shape.Get(), JPH::RVec3(to_jph(info.position)), to_jph(info.rotation), motion,
                                       info.is_static ? static_layer_ : moving_layer_);
    settings.mFriction = info.friction;
    settings.mRestitution = info.restitution;
    if (!info.is_static) {
        settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        settings.mMassPropertiesOverride.mMass = std::max(info.mass_kg, 0.05f);
        settings.mGravityFactor = 1.0f;
        settings.mLinearDamping = 0.04f;
        settings.mAngularDamping = 0.08f;
        settings.mLinearVelocity = to_jph(info.linear_velocity);
        settings.mAngularVelocity = to_jph(info.angular_velocity);
        settings.mMotionQuality = JPH::EMotionQuality::LinearCast; // fast debris must not tunnel
    }
    const JPH::BodyID id = bodies_->CreateAndAddBody(
        settings, info.is_static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
    if (id.IsInvalid()) return kInvalidFractureBody;
    // Tag the body so contact events can be routed to its fracture cluster (see CollisionEvent).
    // Bodies are created between physics steps (FractureBridge::update), so no contact sees it untagged.
    const FractureBodyHandle handle = to_handle(id);
    bodies_->SetUserData(id, kFractureBodyUserDataTag | handle);
    return handle;
}

void JoltFractureBackend::add_impulse(FractureBodyHandle body, const math::Vec3& linear, const math::Vec3& angular) {
    const JPH::BodyID id = to_body_id(body);
    if (id.IsInvalid() || bodies_->GetMotionType(id) != JPH::EMotionType::Dynamic) return;
    bodies_->ActivateBody(id);
    bodies_->AddImpulse(id, to_jph(linear));          // at the centre of mass
    bodies_->AddAngularImpulse(id, to_jph(angular));
}

void JoltFractureBackend::destroy_body(FractureBodyHandle body) {
    const JPH::BodyID id = to_body_id(body);
    if (id.IsInvalid()) return;
    bodies_->RemoveBody(id);
    bodies_->DestroyBody(id);
}

void JoltFractureBackend::get_transform(FractureBodyHandle body, math::Vec3& position, math::Quat& rotation) const {
    const JPH::BodyID id = to_body_id(body);
    if (id.IsInvalid()) return;
    JPH::RVec3 p;
    JPH::Quat q;
    bodies_->GetPositionAndRotation(id, p, q);
    position = {static_cast<f32>(p.GetX()), static_cast<f32>(p.GetY()), static_cast<f32>(p.GetZ())};
    rotation = {q.GetX(), q.GetY(), q.GetZ(), q.GetW()};
}

void JoltFractureBackend::get_velocity(FractureBodyHandle body, math::Vec3& linear, math::Vec3& angular) const {
    const JPH::BodyID id = to_body_id(body);
    if (id.IsInvalid()) return;
    JPH::Vec3 v, w;
    bodies_->GetLinearAndAngularVelocity(id, v, w);
    linear = {v.GetX(), v.GetY(), v.GetZ()};
    angular = {w.GetX(), w.GetY(), w.GetZ()};
}

} // namespace nova::physics
