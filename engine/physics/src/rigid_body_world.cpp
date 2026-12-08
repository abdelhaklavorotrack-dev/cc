// NOVA Advanced Physics Core — Jolt Physics v5.2.0 Backend (MIT, SIMD, Multithreaded).
// Exposes NOVA's clean PhysicsWorld facade while leveraging Jolt's AAA solver,
// MeshShape, HeightFieldShape, ConvexHullShape, LinearCast CCD, Island Sleeping,
// ContactListener, NarrowPhaseQuery, and True Constraints.

#include "nova/physics/rigid_body_world.hpp"
#include "nova/physics/active_ragdoll.hpp"
#include "nova/physics/jolt_buoyancy.hpp"
#include "nova/physics/jolt_fracture_backend.hpp"

#include "nova/core/log.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLockMulti.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/PlaneShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace nova::physics {

namespace {

// ---- Global one-time Jolt initialization ----
void ensure_jolt_initialized() {
    static std::once_flag s_once;
    std::call_once(s_once, []() {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
    });
}

[[nodiscard]] inline JPH::Vec3 to_jph(const Vec3& v) noexcept { return JPH::Vec3(v.x, v.y, v.z); }
[[nodiscard]] inline JPH::RVec3 to_jph_r(const Vec3& v) noexcept { return JPH::RVec3(v.x, v.y, v.z); }
[[nodiscard]] inline JPH::Quat to_jph(const Quat& q) noexcept { return JPH::Quat(q.x, q.y, q.z, q.w).Normalized(); }
[[nodiscard]] inline Vec3 from_jph(JPH::Vec3Arg v) noexcept { return {v.GetX(), v.GetY(), v.GetZ()}; }
[[nodiscard]] inline Vec3 from_jph_r(const JPH::RVec3& v) noexcept {
    return {static_cast<f32>(v.GetX()), static_cast<f32>(v.GetY()), static_cast<f32>(v.GetZ())};
}
[[nodiscard]] inline Quat from_jph(JPH::QuatArg q) noexcept { return {q.GetX(), q.GetY(), q.GetZ(), q.GetW()}; }

// ---- Jolt Object & BroadPhase Layers ----
namespace Layers {
    static constexpr JPH::ObjectLayer NON_MOVING = 0;
    static constexpr JPH::ObjectLayer MOVING     = 1;
    static constexpr JPH::ObjectLayer TRIGGER    = 2;
    static constexpr JPH::ObjectLayer NUM_LAYERS = 3;
} // namespace Layers

namespace BroadPhaseLayers {
    static constexpr JPH::BroadPhaseLayer NON_MOVING(0);
    static constexpr JPH::BroadPhaseLayer MOVING(1);
    static constexpr JPH::uint NUM_LAYERS = 2;
} // namespace BroadPhaseLayers

class BPLayerInterfaceImpl final : public JPH::BroadPhaseLayerInterface {
public:
    BPLayerInterfaceImpl() {
        map_[Layers::NON_MOVING] = BroadPhaseLayers::NON_MOVING;
        map_[Layers::MOVING]     = BroadPhaseLayers::MOVING;
        map_[Layers::TRIGGER]    = BroadPhaseLayers::MOVING;
    }
    JPH::uint GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::NUM_LAYERS; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override {
        return inLayer < Layers::NUM_LAYERS ? map_[inLayer] : BroadPhaseLayers::MOVING;
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override {
        return (inLayer == BroadPhaseLayers::NON_MOVING) ? "NON_MOVING" : "MOVING";
    }
#endif
private:
    JPH::BroadPhaseLayer map_[Layers::NUM_LAYERS];
};

class ObjectVsBroadPhaseLayerFilterImpl final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const override {
        switch (inLayer1) {
            case Layers::NON_MOVING: return inLayer2 == BroadPhaseLayers::MOVING;
            case Layers::MOVING:     return true;
            case Layers::TRIGGER:    return inLayer2 == BroadPhaseLayers::MOVING;
            default:                 return false;
        }
    }
};

class ObjectLayerPairFilterImpl final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer inObject1, JPH::ObjectLayer inObject2) const override {
        switch (inObject1) {
            case Layers::NON_MOVING: return inObject2 == Layers::MOVING;
            case Layers::MOVING:     return true;
            case Layers::TRIGGER:    return inObject2 == Layers::MOVING;
            default:                 return false;
        }
    }
};

// Custom query filter respecting NOVA's 32-bit layer mask & trigger-ignore toggle
class NovaQueryBodyFilter final : public JPH::BodyFilter {
public:
    NovaQueryBodyFilter(const std::unordered_map<u32, BodyId>& jph_to_nova,
                        const std::vector<RigidBody>& bodies,
                        const std::unordered_map<BodyId, usize>& id_to_idx,
                        u32 mask, bool ignore_triggers)
        : jph_to_nova_(jph_to_nova), bodies_(bodies), id_to_idx_(id_to_idx),
          mask_(mask), ignore_triggers_(ignore_triggers) {}

    bool ShouldCollide(const JPH::BodyID& inBodyID) const override {
        const auto it = jph_to_nova_.find(inBodyID.GetIndexAndSequenceNumber());
        if (it == jph_to_nova_.end()) return (kLayerStatic & mask_) != 0u; // Terrain heightfield
        const auto idx_it = id_to_idx_.find(it->second);
        if (idx_it == id_to_idx_.end()) return false;
        const RigidBody& b = bodies_[idx_it->second];
        if ((b.filter.layer & mask_) == 0u) return false;
        if (ignore_triggers_ && b.is_trigger) return false;
        return true;
    }

private:
    const std::unordered_map<u32, BodyId>& jph_to_nova_;
    const std::vector<RigidBody>& bodies_;
    const std::unordered_map<BodyId, usize>& id_to_idx_;
    u32 mask_;
    bool ignore_triggers_;
};

// Build a Jolt Shape from NOVA's CollisionShape (including Box, Sphere, Capsule, ConvexHull, Plane, TriangleMesh!)
// Shapes are immutable and refcounted, so identical descriptors share one Jolt shape (and one
// MeshShape BVH / convex hull) across bodies. The key is a byte-exact serialization of the descriptor.
struct ShapeCache {
    std::unordered_map<std::string, JPH::ShapeRefC> shapes;
    std::unordered_map<u64, JPH::ShapeRefC> mesh_by_id; // O(1) shared unscaled MeshShape BVH cache for large cities!
    u64 hits = 0;
};

[[nodiscard]] inline std::string shape_cache_key(const CollisionShape& s) {
    std::string key;
    key.reserve(64u + s.hull_points.size() * 12u + s.mesh_indices.size() * 4u);
    const auto append = [&key](const auto& value) {
        key.append(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    append(static_cast<u8>(s.type));
    append(s.half_extents.x); append(s.half_extents.y); append(s.half_extents.z);
    append(s.radius); append(s.half_height);
    append(s.plane_normal.x); append(s.plane_normal.y); append(s.plane_normal.z);
    append(s.plane_distance);
    append(s.local_offset.x); append(s.local_offset.y); append(s.local_offset.z);
    for (const Vec3& p : s.hull_points) { append(p.x); append(p.y); append(p.z); }
    for (u32 i : s.mesh_indices) append(i);
    return key;
}

JPH::ShapeRefC build_jolt_shape(const CollisionShape& s, ShapeCache& cache) {
    // Ultra-fast O(1) path for instanced city TriangleMesh shapes (avoids serializing 100KB+ vertex arrays per instance!)
    if (s.type == ShapeType::TriangleMesh && s.mesh_cache_key != 0u) {
        JPH::ShapeRefC base_mesh;
        if (const auto it = cache.mesh_by_id.find(s.mesh_cache_key); it != cache.mesh_by_id.end()) {
            ++cache.hits;
            base_mesh = it->second;
        } else if (s.hull_points.size() >= 3 && s.mesh_indices.size() >= 3) {
            JPH::VertexList verts;
            verts.reserve(s.hull_points.size());
            for (const Vec3& p : s.hull_points) verts.push_back(JPH::Float3(p.x, p.y, p.z));
            JPH::IndexedTriangleList tris;
            tris.reserve(s.mesh_indices.size() / 3u);
            const usize vcount = s.hull_points.size();
            for (usize i = 0; i + 2 < s.mesh_indices.size(); i += 3u) {
                const u32 i0 = s.mesh_indices[i], i1 = s.mesh_indices[i + 1], i2 = s.mesh_indices[i + 2];
                if (i0 >= vcount || i1 >= vcount || i2 >= vcount || i0 == i1 || i1 == i2 || i2 == i0) continue;
                const Vec3 cr = math::cross(s.hull_points[i1] - s.hull_points[i0], s.hull_points[i2] - s.hull_points[i0]);
                if (math::dot(cr, cr) < 1e-10f) continue; // Strip microscopic sliver triangles
                tris.push_back(JPH::IndexedTriangle(i0, i1, i2));
            }
            if (!tris.empty()) {
                JPH::MeshShapeSettings mesh_cfg(verts, tris);
                mesh_cfg.mMaxTrianglesPerLeaf = 8; // Tight SIMD 4-wide BVH leaves
                const auto res = mesh_cfg.Create();
                if (res.IsValid()) {
                    base_mesh = res.Get();
                    cache.mesh_by_id[s.mesh_cache_key] = base_mesh;
                }
            }
        }
        if (base_mesh) {
            JPH::ShapeRefC out = base_mesh;
            if (std::abs(s.mesh_scale.x - 1.0f) > 1e-4f ||
                std::abs(s.mesh_scale.y - 1.0f) > 1e-4f ||
                std::abs(s.mesh_scale.z - 1.0f) > 1e-4f) {
                JPH::ScaledShapeSettings sc(out, to_jph(s.mesh_scale));
                if (const auto r = sc.Create(); r.IsValid()) out = r.Get();
            }
            if (math::dot(s.local_offset, s.local_offset) > 1e-8f) {
                JPH::RotatedTranslatedShapeSettings rt(to_jph(s.local_offset), JPH::Quat::sIdentity(), out);
                if (const auto r = rt.Create(); r.IsValid()) out = r.Get();
            }
            return out;
        }
    }

    std::string key = shape_cache_key(s);
    if (const auto it = cache.shapes.find(key); it != cache.shapes.end()) {
        ++cache.hits;
        return it->second;
    }

    JPH::ShapeRefC inner;
    switch (s.type) {
        case ShapeType::Sphere: {
            inner = new JPH::SphereShape(std::max(s.radius, 0.01f));
            break;
        }
        case ShapeType::Capsule: {
            inner = new JPH::CapsuleShape(std::max(s.half_height, 0.005f), std::max(s.radius, 0.01f));
            break;
        }
        case ShapeType::Plane: {
            const Vec3 n = math::normalize(s.plane_normal);
            // Jolt Plane(normal, constant) satisfies dot(normal, x) + constant = 0 -> constant = -plane_distance
            inner = new JPH::PlaneShape(JPH::Plane(to_jph(n), -s.plane_distance), nullptr, 5000.0f);
            break;
        }
        case ShapeType::ConvexHull: {
            if (s.hull_points.size() >= 4) {
                JPH::Array<JPH::Vec3> pts;
                pts.reserve(s.hull_points.size());
                for (const Vec3& p : s.hull_points) pts.push_back(to_jph(p));
                JPH::ConvexHullShapeSettings hull_cfg(pts);
                hull_cfg.mMaxConvexRadius = std::min(0.05f, s.min_extent() * 0.25f);
                const auto res = hull_cfg.Create();
                if (res.IsValid()) inner = res.Get();
            }
            if (!inner) {
                const Vec3 he{std::max(s.half_extents.x, 0.02f), std::max(s.half_extents.y, 0.02f), std::max(s.half_extents.z, 0.02f)};
                inner = new JPH::BoxShape(to_jph(he), std::min(0.02f, s.min_extent() * 0.2f));
            }
            break;
        }
        case ShapeType::TriangleMesh: {
            if (s.hull_points.size() >= 3 && s.mesh_indices.size() >= 3) {
                JPH::VertexList verts;
                verts.reserve(s.hull_points.size());
                for (const Vec3& p : s.hull_points) verts.push_back(JPH::Float3(p.x, p.y, p.z));
                JPH::IndexedTriangleList tris;
                tris.reserve(s.mesh_indices.size() / 3u);
                for (usize i = 0; i + 2 < s.mesh_indices.size(); i += 3u) {
                    tris.push_back(JPH::IndexedTriangle(s.mesh_indices[i], s.mesh_indices[i + 1], s.mesh_indices[i + 2]));
                }
                JPH::MeshShapeSettings mesh_cfg(verts, tris);
                const auto res = mesh_cfg.Create();
                if (res.IsValid()) inner = res.Get();
            }
            if (!inner) {
                const Vec3 he{std::max(s.half_extents.x, 0.02f), std::max(s.half_extents.y, 0.02f), std::max(s.half_extents.z, 0.02f)};
                inner = new JPH::BoxShape(to_jph(he), std::min(0.02f, s.min_extent() * 0.2f));
            }
            break;
        }
        case ShapeType::Box:
        default: {
            const Vec3 he{std::max(s.half_extents.x, 0.02f), std::max(s.half_extents.y, 0.02f), std::max(s.half_extents.z, 0.02f)};
            const f32 cr = std::min(0.02f, std::min({he.x, he.y, he.z}) * 0.25f);
            inner = new JPH::BoxShape(to_jph(he), cr);
            break;
        }
    }

    JPH::ShapeRefC shape;
    if (s.type != ShapeType::Plane && math::dot(s.local_offset, s.local_offset) > 1e-8f) {
        JPH::RotatedTranslatedShapeSettings rt(to_jph(s.local_offset), JPH::Quat::sIdentity(), inner);
        const auto res = rt.Create();
        if (res.IsValid()) shape = res.Get();
    }
    if (!shape) shape = inner;

    cache.shapes.emplace(std::move(key), shape);
    return shape;
}

} // namespace

// ============================================================================
// JoltBackend Pimpl (holds Jolt PhysicsSystem, JobSystem, ContactListener, Maps)
// ============================================================================
struct PhysicsWorld::JoltBackend final : public JPH::ContactListener {
    // MUST be first member so JPH::RegisterDefaultAllocator() runs before TempAllocatorImpl / JobSystemThreadPool!
    struct InitGuard {
        InitGuard() { ensure_jolt_initialized(); }
    } init_guard_;

    JPH::TempAllocatorImplWithMallocFallback temp_alloc;
    const JPH::uint max_bodies; // fixed at Init(); Jolt cannot resize an initialized world
    JPH::JobSystemThreadPool job_system{
        JPH::cMaxPhysicsJobs,
        JPH::cMaxPhysicsBarriers,
        std::max(1, static_cast<int>(std::thread::hardware_concurrency()) - 1)};
    BPLayerInterfaceImpl bp_layer_interface{};
    ObjectVsBroadPhaseLayerFilterImpl obj_vs_bp_filter{};
    ObjectLayerPairFilterImpl obj_vs_obj_filter{};
    JPH::PhysicsSystem system{};

    std::unordered_map<BodyId, JPH::BodyID> nova_to_jph;
    std::unordered_map<u32, BodyId> jph_to_nova; // key = BodyID::GetIndexAndSequenceNumber()
    std::unordered_map<JointId, JPH::Ref<JPH::Constraint>> nova_to_constraint;
    ShapeCache shape_cache;
    JPH::BodyID heightfield_body_id{};

    struct CharacterSlot {
        JPH::Ref<JPH::CharacterVirtual> character;
        CharacterDesc desc{};
    };
    std::unordered_map<CharacterId, CharacterSlot> characters;
    CharacterId next_character_id = 1u;

    // Thread-safe contact/trigger capture buffers (flushed on main thread after Update)
    struct PairState {
        BodyId a = kInvalidBody;
        BodyId b = kInvalidBody;
        u64 tag_a = 0;
        u64 tag_b = 0;
        bool is_trigger = false;
        u64 last_stay_step = 0; // prevents duplicate CollisionStay per pair per step
    };
    std::mutex event_mtx;
    std::vector<CollisionEvent> pending_events;
    std::vector<DebugContactVis> pending_contacts;
    std::unordered_map<u64, PairState> active_pairs; // key = unordered BodyID pair
    std::unordered_map<BodyId, u64> body_tags;       // full 64-bit tag, never truncated into Jolt user data
    u64 step_serial = 0;                             // incremented once per step_fixed under event_mtx

    explicit JoltBackend(const PhysicsWorldConfig& cfg)
        : temp_alloc(static_cast<JPH::uint>(
              std::clamp<usize>(cfg.temp_allocator_bytes, usize{1} << 20, usize{512} << 20))),
          max_bodies(std::max(cfg.max_bodies, 1u)) {
        ensure_jolt_initialized();
        constexpr JPH::uint kNumBodyMutexes = 0; // auto
        system.Init(max_bodies,
                    kNumBodyMutexes,
                    static_cast<JPH::uint>(std::max(cfg.max_body_pairs, 1u)),
                    static_cast<JPH::uint>(std::max(cfg.max_contact_constraints, 1u)),
                    bp_layer_interface, obj_vs_bp_filter, obj_vs_obj_filter);
        system.SetContactListener(this);
    }

    // Fracture bodies carry kFractureBodyUserDataTag | handle: truncating that to a BodyId would alias an
    // unrelated ordinary body (and its tag), so they map to kInvalidBody and report their handle separately.
    [[nodiscard]] static BodyId body_id_of(JPH::uint64 user_data) noexcept {
        return (user_data & kFractureBodyUserDataTag) != 0 ? kInvalidBody : static_cast<BodyId>(user_data);
    }
    [[nodiscard]] static u64 fracture_handle_of(JPH::uint64 user_data) noexcept {
        return (user_data & kFractureBodyUserDataTag) != 0 ? (user_data & ~kFractureBodyUserDataTag) : 0ull;
    }

    [[nodiscard]] u64 tag_of(BodyId id) const noexcept {
        const auto it = body_tags.find(id);
        return it != body_tags.end() ? it->second : 0ull;
    }

    ~JoltBackend() override {
        system.SetContactListener(nullptr);
    }

    static u64 pair_key(u32 a, u32 b) noexcept {
        const u32 lo = std::min(a, b);
        const u32 hi = std::max(a, b);
        return (static_cast<u64>(lo) << 32) | static_cast<u64>(hi);
    }

    void OnContactAdded(const JPH::Body& inBody1, const JPH::Body& inBody2,
                        const JPH::ContactManifold& inManifold, JPH::ContactSettings& /*ioSettings*/) override {
        const bool is_trig = inBody1.IsSensor() || inBody2.IsSensor();
        const BodyId a = body_id_of(inBody1.GetUserData());
        const BodyId b = body_id_of(inBody2.GetUserData());
        const u64 ta = tag_of(a);
        const u64 tb = tag_of(b);
        const u64 key = pair_key(inBody1.GetID().GetIndexAndSequenceNumber(),
                                 inBody2.GetID().GetIndexAndSequenceNumber());

        CollisionEvent ev{};
        ev.type = is_trig ? CollisionEventType::TriggerEnter : CollisionEventType::CollisionEnter;
        ev.body_a = a;
        ev.body_b = b;
        ev.fracture_body_a = fracture_handle_of(inBody1.GetUserData());
        ev.fracture_body_b = fracture_handle_of(inBody2.GetUserData());
        ev.user_tag_a = ta;
        ev.user_tag_b = tb;
        ev.normal = from_jph(inManifold.mWorldSpaceNormal);
        if (inManifold.mRelativeContactPointsOn1.size() > 0) {
            const JPH::RVec3 p0 = inManifold.GetWorldSpaceContactPointOn1(0);
            ev.point = {static_cast<f32>(p0.GetX()), static_cast<f32>(p0.GetY()), static_cast<f32>(p0.GetZ())};
        }
        // Approximate impact momentum for impact audio hooks
        const Vec3 rel_v = from_jph(inBody2.GetLinearVelocity() - inBody1.GetLinearVelocity());
        const f32 vn = std::abs(math::dot(rel_v, ev.normal));
        const f32 inv_m = (inBody1.IsDynamic() ? inBody1.GetMotionProperties()->GetInverseMass() : 0.0f)
                        + (inBody2.IsDynamic() ? inBody2.GetMotionProperties()->GetInverseMass() : 0.0f);
        ev.impact_impulse = inv_m > 1e-6f ? (vn / inv_m) : 0.0f;

        std::lock_guard<std::mutex> lk(event_mtx);
        const auto [it, inserted] = active_pairs.try_emplace(key, PairState{a, b, ta, tb, is_trig, step_serial});
        if (inserted) {
            pending_events.push_back(ev); // first manifold of this body pair -> Enter once per pair
        }
        // Additional sub-shape manifolds of the same pair in this step stay silent; OnContactPersisted
        // emits CollisionStay on later steps.
        if (!is_trig) {
            for (JPH::uint i = 0; i < inManifold.mRelativeContactPointsOn1.size(); ++i) {
                const JPH::RVec3 pt = inManifold.GetWorldSpaceContactPointOn1(i);
                pending_contacts.push_back({
                    {static_cast<f32>(pt.GetX()), static_cast<f32>(pt.GetY()), static_cast<f32>(pt.GetZ())},
                    ev.normal,
                    inManifold.mPenetrationDepth,
                });
            }
        }
    }

    void OnContactPersisted(const JPH::Body& inBody1, const JPH::Body& inBody2,
                            const JPH::ContactManifold& inManifold, JPH::ContactSettings& /*ioSettings*/) override {
        if (inBody1.IsSensor() || inBody2.IsSensor()) return;
        const BodyId a = body_id_of(inBody1.GetUserData());
        const BodyId b = body_id_of(inBody2.GetUserData());
        const u64 key = pair_key(inBody1.GetID().GetIndexAndSequenceNumber(),
                                 inBody2.GetID().GetIndexAndSequenceNumber());
        const Vec3 n = from_jph(inManifold.mWorldSpaceNormal);
        std::lock_guard<std::mutex> lk(event_mtx);
        auto it = active_pairs.find(key);
        if (it == active_pairs.end()) {
            // Defensive: some Jolt configurations can persist before Add is observed.
            it = active_pairs.emplace(key, PairState{a, b, tag_of(a), tag_of(b), false, step_serial}).first;
            CollisionEvent ev{};
            ev.type = CollisionEventType::CollisionEnter;
            ev.body_a = a;
            ev.body_b = b;
            ev.user_tag_a = it->second.tag_a;
            ev.user_tag_b = it->second.tag_b;
            ev.normal = n;
            pending_events.push_back(ev);
        } else if (it->second.last_stay_step != step_serial) {
            it->second.last_stay_step = step_serial;
            CollisionEvent ev{};
            ev.type = CollisionEventType::CollisionStay;
            ev.body_a = it->second.a;
            ev.body_b = it->second.b;
            ev.user_tag_a = it->second.tag_a;
            ev.user_tag_b = it->second.tag_b;
            ev.normal = n;
            if (inManifold.mRelativeContactPointsOn1.size() > 0) {
                const JPH::RVec3 p0 = inManifold.GetWorldSpaceContactPointOn1(0);
                ev.point = {static_cast<f32>(p0.GetX()), static_cast<f32>(p0.GetY()), static_cast<f32>(p0.GetZ())};
            }
            pending_events.push_back(ev);
        }
        for (JPH::uint i = 0; i < inManifold.mRelativeContactPointsOn1.size(); ++i) {
            const JPH::RVec3 pt = inManifold.GetWorldSpaceContactPointOn1(i);
            pending_contacts.push_back({
                {static_cast<f32>(pt.GetX()), static_cast<f32>(pt.GetY()), static_cast<f32>(pt.GetZ())},
                n,
                inManifold.mPenetrationDepth,
            });
        }
    }

    void OnContactRemoved(const JPH::SubShapeIDPair& inSubShapePair) override {
        const u64 key = pair_key(inSubShapePair.GetBody1ID().GetIndexAndSequenceNumber(),
                                 inSubShapePair.GetBody2ID().GetIndexAndSequenceNumber());
        std::lock_guard<std::mutex> lk(event_mtx);
        const auto it = active_pairs.find(key);
        if (it == active_pairs.end()) return;
        CollisionEvent ev{};
        ev.type = it->second.is_trigger ? CollisionEventType::TriggerExit : CollisionEventType::CollisionExit;
        ev.body_a = it->second.a;
        ev.body_b = it->second.b;
        ev.user_tag_a = it->second.tag_a;
        ev.user_tag_b = it->second.tag_b;
        pending_events.push_back(ev);
        active_pairs.erase(it);
    }
};

// ============================================================================
// PhysicsWorld Facade Implementation
// ============================================================================

PhysicsWorld::PhysicsWorld(const PhysicsWorldConfig& cfg) noexcept
    : jolt_(std::make_unique<JoltBackend>(cfg)), cfg_(cfg) {
    set_config(cfg);
}

PhysicsWorld::~PhysicsWorld() {
    clear();
}

PhysicsWorld::PhysicsWorld(PhysicsWorld&&) noexcept = default;
PhysicsWorld& PhysicsWorld::operator=(PhysicsWorld&&) noexcept = default;

void PhysicsWorld::set_config(const PhysicsWorldConfig& cfg) noexcept {
    cfg_ = cfg;
    if (!jolt_) return;
    jolt_->system.SetGravity(to_jph(cfg_.gravity));
    JPH::PhysicsSettings ps = jolt_->system.GetPhysicsSettings();
    ps.mNumVelocitySteps = std::max(cfg_.velocity_iterations, 10u);
    ps.mNumPositionSteps = std::max(cfg_.position_iterations, 4u);
    ps.mTimeBeforeSleep = cfg_.sleep_time_threshold;
    ps.mPointVelocitySleepThreshold = cfg_.sleep_linear_threshold;
    ps.mMinVelocityForRestitution = cfg_.restitution_velocity_threshold;
    jolt_->system.SetPhysicsSettings(ps);
}

void PhysicsWorld::clear() noexcept {
    if (jolt_) {
        auto& bi = jolt_->system.GetBodyInterface();
        for (auto& [jid, c] : jolt_->nova_to_constraint) {
            jolt_->system.RemoveConstraint(c);
        }
        jolt_->nova_to_constraint.clear();
        jolt_->characters.clear();
        jolt_->next_character_id = 1u;
        for (auto& [nid, jid] : jolt_->nova_to_jph) {
            if (!jid.IsInvalid()) {
                bi.RemoveBody(jid);
                bi.DestroyBody(jid);
            }
        }
        jolt_->nova_to_jph.clear();
        jolt_->jph_to_nova.clear();
        if (!jolt_->heightfield_body_id.IsInvalid()) {
            bi.RemoveBody(jolt_->heightfield_body_id);
            bi.DestroyBody(jolt_->heightfield_body_id);
            jolt_->heightfield_body_id = JPH::BodyID();
        }
        {
            std::lock_guard<std::mutex> lk(jolt_->event_mtx);
            jolt_->pending_events.clear();
            jolt_->pending_contacts.clear();
            jolt_->active_pairs.clear();
            jolt_->body_tags.clear();
        }
    }
    bodies_.clear();
    id_to_index_.clear();
    joints_.clear();
    events_.clear();
    frame_events_.clear();
    stepping_frame_ = false;
    debug_contacts_.clear();
    accumulator_ = 0.0f;
    next_body_id_ = 1u;
    next_joint_id_ = 1u;
    stats_ = {};
}

void PhysicsWorld::set_ground_height_callback(GroundHeightFn fn) {
    ground_height_fn_ = std::move(fn);
    rebuild_heightfield();
}

void PhysicsWorld::rebuild_heightfield() {
    if (!jolt_) return;
    auto& bi = jolt_->system.GetBodyInterface();
    if (!jolt_->heightfield_body_id.IsInvalid()) {
        bi.RemoveBody(jolt_->heightfield_body_id);
        bi.DestroyBody(jolt_->heightfield_body_id);
        jolt_->heightfield_body_id = JPH::BodyID();
    }
    if (!ground_height_fn_) return;

    // Sample live terrain into a native Jolt HeightFieldShape (129x129 @ 2.0m = 256m x 256m SIMD BVH!)
    constexpr JPH::uint32 kN = 129u;
    constexpr f32 kCell = 2.0f;
    constexpr f32 kHalf = 0.5f * static_cast<f32>(kN - 1u) * kCell;
    std::vector<f32> samples(static_cast<usize>(kN) * kN);
    for (JPH::uint32 z = 0; z < kN; ++z) {
        const f32 wz = -kHalf + static_cast<f32>(z) * kCell;
        for (JPH::uint32 x = 0; x < kN; ++x) {
            const f32 wx = -kHalf + static_cast<f32>(x) * kCell;
            samples[static_cast<usize>(z) * kN + x] = ground_height_fn_(wx, wz);
        }
    }
    JPH::HeightFieldShapeSettings hf_cfg(samples.data(), JPH::Vec3(-kHalf, 0.0f, -kHalf), JPH::Vec3(kCell, 1.0f, kCell), kN);
    const auto res = hf_cfg.Create();
    if (!res.IsValid()) return;

    JPH::BodyCreationSettings bcs(res.Get(), JPH::RVec3::sZero(), JPH::Quat::sIdentity(),
                                  JPH::EMotionType::Static, Layers::NON_MOVING);
    bcs.mFriction = 0.65f;
    bcs.mRestitution = 0.08f;
    bcs.mUserData = 0u;
    jolt_->heightfield_body_id = bi.CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
}

int PhysicsWorld::find_body_index(BodyId id) const noexcept {
    const auto it = id_to_index_.find(id);
    if (it == id_to_index_.end()) return -1;
    return static_cast<int>(it->second);
}

BodyId PhysicsWorld::create_body(const RigidBodyDesc& desc) {
    if (bodies_.size() >= static_cast<usize>(jolt_->max_bodies)) {
        NOVA_WARN("physics", "create_body rejected: world capacity reached ({}/{})",
                  bodies_.size(), jolt_->max_bodies);
        return kInvalidBody;
    }

    RigidBody b{};
    b.id = next_body_id_++;
    b.user_tag = desc.user_tag;
    b.type = (desc.shape.type == ShapeType::Plane || desc.shape.type == ShapeType::TriangleMesh)
           ? BodyType::Static : desc.type;
    b.shape = desc.shape;
    b.material = desc.material;
    b.filter = desc.filter;
    if (b.type == BodyType::Static && b.filter.layer == kLayerDynamic) b.filter.layer = kLayerStatic;
    b.is_trigger = desc.is_trigger;
    b.enable_ccd = desc.enable_ccd;
    b.allow_sleep = desc.allow_sleep;
    b.lock_rotation_x = desc.lock_rotation_x;
    b.lock_rotation_y = desc.lock_rotation_y;
    b.lock_rotation_z = desc.lock_rotation_z;
    b.position = desc.position;
    b.rotation = math::normalize(desc.rotation);
    b.prev_position = b.position;
    b.prev_rotation = b.rotation;
    b.linear_velocity = desc.linear_velocity;
    b.angular_velocity = desc.angular_velocity;
    b.gravity_scale = desc.gravity_scale;
    b.recompute_mass_properties(desc.mass);
    b.update_aabb();

    const JPH::ShapeRefC jshape = build_jolt_shape(b.shape, jolt_->shape_cache);
    const JPH::EMotionType mt = (b.type == BodyType::Dynamic) ? JPH::EMotionType::Dynamic
                              : (b.type == BodyType::Kinematic) ? JPH::EMotionType::Kinematic
                              : JPH::EMotionType::Static;
    const JPH::ObjectLayer ol = b.is_trigger ? Layers::TRIGGER
                              : (b.type == BodyType::Static ? Layers::NON_MOVING : Layers::MOVING);

    JPH::BodyCreationSettings bcs(jshape, to_jph_r(b.position), to_jph(b.rotation), mt, ol);
    bcs.mIsSensor = b.is_trigger;
    bcs.mAllowSleeping = b.allow_sleep;
    bcs.mFriction = std::clamp(b.material.dynamic_friction, 0.0f, 1.0f);
    bcs.mRestitution = std::clamp(b.material.restitution, 0.0f, 1.0f);
    bcs.mLinearDamping = std::clamp(b.material.linear_damping, 0.0f, 1.0f);
    bcs.mAngularDamping = std::clamp(b.material.angular_damping, 0.0f, 1.0f);
    bcs.mGravityFactor = b.gravity_scale;
    bcs.mLinearVelocity = to_jph(b.linear_velocity);
    bcs.mAngularVelocity = to_jph(b.angular_velocity);
    bcs.mMotionQuality = (b.type == BodyType::Dynamic && b.enable_ccd)
                       ? JPH::EMotionQuality::LinearCast
                       : JPH::EMotionQuality::Discrete;
    bcs.mUserData = static_cast<u64>(b.id);

    if (b.type == BodyType::Dynamic) {
        bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        bcs.mMassPropertiesOverride.mMass = std::max(b.mass, 0.05f);
        JPH::EAllowedDOFs dofs = JPH::EAllowedDOFs::TranslationX | JPH::EAllowedDOFs::TranslationY | JPH::EAllowedDOFs::TranslationZ;
        if (!b.lock_rotation_x) dofs |= JPH::EAllowedDOFs::RotationX;
        if (!b.lock_rotation_y) dofs |= JPH::EAllowedDOFs::RotationY;
        if (!b.lock_rotation_z) dofs |= JPH::EAllowedDOFs::RotationZ;
        bcs.mAllowedDOFs = dofs;
    }

    auto& bi = jolt_->system.GetBodyInterface();
    const bool activate_now = (b.type == BodyType::Dynamic && !desc.start_sleeping);
    const JPH::BodyID jid = bi.CreateAndAddBody(
        bcs, activate_now ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
    b.is_sleeping = !activate_now;
    jolt_->nova_to_jph[b.id] = jid;
    jolt_->jph_to_nova[jid.GetIndexAndSequenceNumber()] = b.id;
    jolt_->body_tags[b.id] = b.user_tag;

    const usize idx = bodies_.size();
    bodies_.push_back(std::move(b));
    id_to_index_[bodies_.back().id] = idx;
    return bodies_.back().id;
}

bool PhysicsWorld::destroy_body(BodyId id) {
    const int idx = find_body_index(id);
    if (idx < 0) return false;

    // Remove referencing joints first
    for (auto it = joints_.begin(); it != joints_.end(); ) {
        if (it->desc.body_a == id || it->desc.body_b == id) {
            if (const auto cit = jolt_->nova_to_constraint.find(it->id); cit != jolt_->nova_to_constraint.end()) {
                jolt_->system.RemoveConstraint(cit->second);
                jolt_->nova_to_constraint.erase(cit);
            }
            it = joints_.erase(it);
        } else {
            ++it;
        }
    }

    if (const auto jit = jolt_->nova_to_jph.find(id); jit != jolt_->nova_to_jph.end()) {
        auto& bi = jolt_->system.GetBodyInterface();
        jolt_->jph_to_nova.erase(jit->second.GetIndexAndSequenceNumber());
        bi.RemoveBody(jit->second);
        bi.DestroyBody(jit->second);
        jolt_->nova_to_jph.erase(jit);
    }

    // Drop per-pair contact bookkeeping for this body so a reused Jolt body id cannot inherit
    // stale Enter/Stay state, and destroyed bodies do not leak pair entries.
    {
        std::lock_guard<std::mutex> lk(jolt_->event_mtx);
        jolt_->body_tags.erase(id);
        std::erase_if(jolt_->active_pairs, [id](const auto& kv) {
            return kv.second.a == id || kv.second.b == id;
        });
    }

    const usize last = bodies_.size() - 1u;
    if (static_cast<usize>(idx) != last) {
        bodies_[static_cast<usize>(idx)] = std::move(bodies_[last]);
        id_to_index_[bodies_[static_cast<usize>(idx)].id] = static_cast<usize>(idx);
    }
    bodies_.pop_back();
    id_to_index_.erase(id);
    return true;
}

RigidBody* PhysicsWorld::get_body(BodyId id) noexcept {
    const int idx = find_body_index(id);
    return idx >= 0 ? &bodies_[static_cast<usize>(idx)] : nullptr;
}

const RigidBody* PhysicsWorld::get_body(BodyId id) const noexcept {
    const int idx = find_body_index(id);
    return idx >= 0 ? &bodies_[static_cast<usize>(idx)] : nullptr;
}

void PhysicsWorld::apply_force(BodyId id, const Vec3& force) {
    if (const auto it = jolt_->nova_to_jph.find(id); it != jolt_->nova_to_jph.end()) {
        jolt_->system.GetBodyInterface().AddForce(it->second, to_jph(force));
    }
}

void PhysicsWorld::apply_force_at_point(BodyId id, const Vec3& force, const Vec3& world_point) {
    if (const auto it = jolt_->nova_to_jph.find(id); it != jolt_->nova_to_jph.end()) {
        jolt_->system.GetBodyInterface().AddForce(it->second, to_jph(force), to_jph_r(world_point));
    }
}

void PhysicsWorld::apply_impulse(BodyId id, const Vec3& impulse, const Vec3& world_point_offset) {
    const auto it = jolt_->nova_to_jph.find(id);
    if (it == jolt_->nova_to_jph.end()) return;
    auto& bi = jolt_->system.GetBodyInterface();
    bi.ActivateBody(it->second);
    if (math::dot(world_point_offset, world_point_offset) > 1e-8f) {
        const JPH::RVec3 com = bi.GetCenterOfMassPosition(it->second);
        bi.AddImpulse(it->second, to_jph(impulse), com + to_jph(world_point_offset));
    } else {
        bi.AddImpulse(it->second, to_jph(impulse));
    }
    // Refresh only this body instead of syncing the whole world (apply_impulse is called per bullet hit).
    if (auto* b = get_body(id)) {
        b->linear_velocity = from_jph(bi.GetLinearVelocity(it->second));
        b->angular_velocity = from_jph(bi.GetAngularVelocity(it->second));
        b->is_sleeping = false;
    }
}

void PhysicsWorld::apply_torque(BodyId id, const Vec3& torque) {
    if (const auto it = jolt_->nova_to_jph.find(id); it != jolt_->nova_to_jph.end()) {
        jolt_->system.GetBodyInterface().AddTorque(it->second, to_jph(torque));
    }
}

void PhysicsWorld::set_body_transform(BodyId id, const Vec3& pos, const Quat& rot, bool reset_velocity) {
    const auto it = jolt_->nova_to_jph.find(id);
    if (it == jolt_->nova_to_jph.end()) return;
    auto& bi = jolt_->system.GetBodyInterface();
    bi.SetPositionAndRotation(it->second, to_jph_r(pos), to_jph(rot), JPH::EActivation::Activate);
    if (reset_velocity) {
        bi.SetLinearAndAngularVelocity(it->second, JPH::Vec3::sZero(), JPH::Vec3::sZero());
    }
    if (auto* b = get_body(id)) {
        b->position = pos;
        b->rotation = math::normalize(rot);
        b->prev_position = b->position;
        b->prev_rotation = b->rotation;
        b->wake();
    }
}

void PhysicsWorld::move_kinematic(BodyId id, const Vec3& target_pos, const Quat& target_rot, f32 dt) {
    if (const auto it = jolt_->nova_to_jph.find(id); it != jolt_->nova_to_jph.end()) {
        jolt_->system.GetBodyInterface().MoveKinematic(it->second, to_jph_r(target_pos), to_jph(target_rot), std::max(dt, 1e-4f));
    }
}

void PhysicsWorld::wake_all() noexcept {
    if (!jolt_) return;
    auto& bi = jolt_->system.GetBodyInterface();
    for (auto& b : bodies_) {
        if (!b.is_movable()) continue;
        if (const auto it = jolt_->nova_to_jph.find(b.id); it != jolt_->nova_to_jph.end()) {
            bi.ActivateBody(it->second);
            b.wake();
        }
    }
}

u32 PhysicsWorld::apply_explosion(const Vec3& center, f32 radius, f32 impulse_strength, f32 upward_lift,
                                  bool include_fracture_bodies) {
    if (radius <= 1e-4f || !jolt_) return 0u;
    auto& bi = jolt_->system.GetBodyInterface();
    u32 affected = 0u;
    std::unordered_map<u32, bool> pushed_jph;
    for (auto& b : bodies_) {
        if (!b.is_movable()) continue;
        const auto it = jolt_->nova_to_jph.find(b.id);
        if (it == jolt_->nova_to_jph.end()) continue;
        const JPH::RVec3 jcom = bi.GetCenterOfMassPosition(it->second);
        const Vec3 bc{static_cast<f32>(jcom.GetX()), static_cast<f32>(jcom.GetY()), static_cast<f32>(jcom.GetZ())};
        const Vec3 delta = bc - center;
        const f32 dist = math::length(delta);
        if (dist >= radius) continue;
        const f32 t = 1.0f - (dist / radius);
        const f32 falloff = t * (0.45f + 0.55f * t);
        const Vec3 dir = math::normalize(delta + Vec3{0.0f, upward_lift * std::max(dist, 1.5f), 0.0f});
        const Vec3 imp = dir * (impulse_strength * falloff);
        bi.ActivateBody(it->second);
        bi.AddImpulse(it->second, to_jph(imp), jcom + JPH::Vec3(0.0f, -b.shape.min_extent() * 0.35f, 0.0f));
        b.wake();
        pushed_jph[it->second.GetIndexAndSequenceNumber()] = true;
        ++affected;
    }
    if (!include_fracture_bodies) {
        sync_from_jolt();
        return affected;
    }
    // Also blast dynamic FractureBridge bodies inside the same Jolt world (mass-aware velocity cap!)
    JPH::SphereShape blast_sphere(std::max(radius, 0.05f));
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
    jolt_->system.GetNarrowPhaseQuery().CollideShape(
        &blast_sphere, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sTranslation(to_jph_r(center)),
        JPH::CollideShapeSettings{}, JPH::RVec3::sZero(), collector,
        jolt_->system.GetDefaultBroadPhaseLayerFilter(Layers::MOVING),
        jolt_->system.GetDefaultLayerFilter(Layers::MOVING));
    for (const auto& h : collector.mHits) {
        const JPH::BodyID jid = h.mBodyID2;
        const u32 key = jid.GetIndexAndSequenceNumber();
        if (pushed_jph.contains(key)) continue;
        pushed_jph[key] = true;
        if (bi.GetMotionType(jid) != JPH::EMotionType::Dynamic) continue;
        const JPH::RVec3 jcom = bi.GetCenterOfMassPosition(jid);
        const Vec3 bc{static_cast<f32>(jcom.GetX()), static_cast<f32>(jcom.GetY()), static_cast<f32>(jcom.GetZ())};
        const Vec3 delta = bc - center;
        const f32 dist = math::length(delta);
        if (dist >= radius) continue;
        const f32 t = 1.0f - (dist / radius);
        const f32 falloff = t * (0.45f + 0.55f * t);
        const Vec3 dir = math::normalize(delta + Vec3{0.0f, upward_lift * std::max(dist, 1.2f), 0.0f});
        // True F = m*a weight response: heavy concrete chunks move slower than light bricks/glass, capped at realistic peak speed!
        f32 inv_mass = 0.0f;
        {
            const JPH::BodyLockRead lock(jolt_->system.GetBodyLockInterface(), jid);
            if (lock.Succeeded() && lock.GetBody().GetMotionProperties()) {
                inv_mass = lock.GetBody().GetMotionProperties()->GetInverseMass();
            }
        }
        const f32 mass_kg = inv_mass > 1e-6f ? (1.0f / inv_mass) : 25.0f;
        const f32 max_imp = mass_kg * 22.0f; // cap peak launch speed at 22 m/s so tiny glass shards never teleport
        const f32 j_mag = std::min(impulse_strength * falloff, max_imp);
        bi.ActivateBody(jid);
        bi.AddImpulse(jid, to_jph(dir * j_mag), jcom + JPH::Vec3(0.0f, -0.08f, 0.0f));
        ++affected;
    }
    sync_from_jolt();
    return affected;
}

JointId PhysicsWorld::create_joint(const JointDesc& desc) {
    const auto ita = jolt_->nova_to_jph.find(desc.body_a);
    const auto itb = jolt_->nova_to_jph.find(desc.body_b);
    if (ita == jolt_->nova_to_jph.end() || itb == jolt_->nova_to_jph.end() || desc.body_a == desc.body_b) {
        return kInvalidJoint;
    }

    // Two bodies must be locked together: two separate BodyLockWrites can hit the same mutex bucket, which
    // Jolt asserts on in debug and which deadlocks in release. BodyLockMultiWrite locks each bucket once.
    auto& lock_iface = jolt_->system.GetBodyLockInterface();
    const JPH::BodyID pair_ids[2] = {ita->second, itb->second};
    JPH::BodyLockMultiWrite lock(lock_iface, pair_ids, 2);
    JPH::Body* body_a = lock.GetBody(0);
    JPH::Body* body_b = lock.GetBody(1);
    if (body_a == nullptr || body_b == nullptr) return kInvalidJoint;

    JPH::Body& ba = *body_a;
    JPH::Body& bb = *body_b;
    const JPH::RVec3 pa = ba.GetPosition() + ba.GetRotation() * to_jph(desc.local_anchor_a);
    const JPH::RVec3 pb = bb.GetPosition() + bb.GetRotation() * to_jph(desc.local_anchor_b);

    JPH::Ref<JPH::Constraint> constraint;
    if (desc.type == JointType::DistanceSpring) {
        JPH::DistanceConstraintSettings s;
        s.mSpace = JPH::EConstraintSpace::WorldSpace;
        s.mPoint1 = pa;
        s.mPoint2 = pb;
        const f32 rl = desc.rest_length >= 0.0f ? desc.rest_length : static_cast<f32>((pb - pa).Length());
        s.mMinDistance = rl;
        s.mMaxDistance = rl;
        s.mLimitsSpringSettings.mMode = JPH::ESpringMode::StiffnessAndDamping;
        s.mLimitsSpringSettings.mStiffness = std::max(desc.stiffness, 1.0f);
        s.mLimitsSpringSettings.mDamping = std::max(desc.damping, 0.1f);
        constraint = s.Create(ba, bb);
    } else if (desc.type == JointType::Fixed) {
        JPH::FixedConstraintSettings s;
        s.mSpace = JPH::EConstraintSpace::WorldSpace;
        s.mPoint1 = pa;
        s.mPoint2 = pb;
        constraint = s.Create(ba, bb);
    } else if (desc.type == JointType::Hinge) {
        JPH::HingeConstraintSettings s;
        s.mSpace = JPH::EConstraintSpace::WorldSpace;
        s.mPoint1 = pa;
        s.mPoint2 = pb;
        const JPH::Vec3 ax = (ba.GetRotation() * to_jph(math::normalize(desc.local_axis_a))).Normalized();
        s.mHingeAxis1 = ax;
        s.mHingeAxis2 = ax;
        constraint = s.Create(ba, bb);
    } else {
        JPH::PointConstraintSettings s;
        s.mSpace = JPH::EConstraintSpace::WorldSpace;
        s.mPoint1 = pa;
        s.mPoint2 = pb;
        constraint = s.Create(ba, bb);
    }

    if (!constraint) return kInvalidJoint;
    jolt_->system.AddConstraint(constraint);

    Joint j{};
    j.id = next_joint_id_++;
    j.desc = desc;
    jolt_->nova_to_constraint[j.id] = constraint;
    joints_.push_back(j);
    return j.id;
}

bool PhysicsWorld::destroy_joint(JointId id) {
    if (const auto cit = jolt_->nova_to_constraint.find(id); cit != jolt_->nova_to_constraint.end()) {
        jolt_->system.RemoveConstraint(cit->second);
        jolt_->nova_to_constraint.erase(cit);
    }
    const usize before = joints_.size();
    std::erase_if(joints_, [id](const Joint& j) { return j.id == id; });
    return joints_.size() < before;
}

CharacterId PhysicsWorld::create_character(const CharacterDesc& desc) {
    if (!jolt_) return kInvalidCharacter;

    const f32 radius = std::max(desc.radius, 0.05f);
    const f32 total_height = std::max(desc.total_height, 2.0f * radius + 0.05f);
    const f32 half_height = total_height * 0.5f - radius;

    JPH::CharacterVirtualSettings settings;
    settings.mMass = std::max(desc.mass, 1.0f);
    settings.mMaxStrength = std::max(desc.max_strength, 1.0f);
    settings.mMaxSlopeAngle = JPH::DegreesToRadians(std::clamp(desc.slope_limit_degrees, 0.0f, 89.0f));
    settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -radius);
    const auto shape_result = JPH::RotatedTranslatedShapeSettings(
        JPH::Vec3(0.0f, half_height + radius, 0.0f), JPH::Quat::sIdentity(),
        new JPH::CapsuleShape(half_height, radius)).Create();
    if (!shape_result.IsValid()) return kInvalidCharacter;
    settings.mShape = shape_result.Get();

    auto* character = new JPH::CharacterVirtual(&settings, to_jph_r(desc.feet_position),
                                                JPH::Quat::sIdentity(), 0, &jolt_->system);
    const CharacterId id = jolt_->next_character_id++;
    jolt_->characters.emplace(id, JoltBackend::CharacterSlot{JPH::Ref<JPH::CharacterVirtual>(character), desc});
    return id;
}

bool PhysicsWorld::destroy_character(CharacterId id) {
    if (!jolt_) return false;
    return jolt_->characters.erase(id) != 0u;
}

u32 PhysicsWorld::character_count() const noexcept {
    return jolt_ ? static_cast<u32>(jolt_->characters.size()) : 0u;
}

CharacterState PhysicsWorld::character_state(CharacterId id) const noexcept {
    CharacterState out{};
    if (!jolt_) return out;
    const auto it = jolt_->characters.find(id);
    if (it == jolt_->characters.end()) return out;

    const auto* ch = it->second.character.GetPtr();
    out.feet_position = from_jph_r(ch->GetPosition());
    out.velocity = from_jph(ch->GetLinearVelocity());
    const auto ground = ch->GetGroundState();
    out.grounded = ground == JPH::CharacterBase::EGroundState::OnGround
                || ground == JPH::CharacterBase::EGroundState::OnSteepGround;
    out.ground_normal = from_jph(ch->GetGroundNormal());
    const JPH::BodyID gid = ch->GetGroundBodyID();
    if (!gid.IsInvalid()) {
        const auto nit = jolt_->jph_to_nova.find(gid.GetIndexAndSequenceNumber());
        if (nit != jolt_->jph_to_nova.end()) out.ground_body = nit->second;
    }
    return out;
}

void PhysicsWorld::set_character_position(CharacterId id, const Vec3& feet_position, bool reset_velocity) {
    if (!jolt_) return;
    const auto it = jolt_->characters.find(id);
    if (it == jolt_->characters.end()) return;
    auto* ch = it->second.character.GetPtr();
    ch->SetPosition(to_jph_r(feet_position));
    ch->RefreshContacts(jolt_->system.GetDefaultBroadPhaseLayerFilter(Layers::MOVING),
                        jolt_->system.GetDefaultLayerFilter(Layers::MOVING),
                        {}, {}, jolt_->temp_alloc);
    if (reset_velocity) ch->SetLinearVelocity(JPH::Vec3::sZero());
}

bool PhysicsWorld::has_character(CharacterId id) const noexcept {
    return jolt_ && id != kInvalidCharacter && jolt_->characters.find(id) != jolt_->characters.end();
}

namespace {
// Upright capsule whose origin is at the feet (same layout as create_character).
JPH::ShapeRefC make_feet_capsule(f32 radius, f32 total_height) {
    radius = std::max(radius, 0.05f);
    total_height = std::max(total_height, 2.0f * radius + 0.05f);
    const f32 half_height = total_height * 0.5f - radius;
    const auto r = JPH::RotatedTranslatedShapeSettings(JPH::Vec3(0.0f, half_height + radius, 0.0f),
                                                       JPH::Quat::sIdentity(),
                                                       new JPH::CapsuleShape(half_height, radius)).Create();
    return r.IsValid() ? r.Get() : JPH::ShapeRefC{};
}
} // namespace

bool PhysicsWorld::set_character_height(CharacterId id, f32 total_height, u32 layer_mask) {
    if (!jolt_) return false;
    const auto it = jolt_->characters.find(id);
    if (it == jolt_->characters.end()) return false;
    const JPH::ShapeRefC shape = make_feet_capsule(it->second.desc.radius, total_height);
    if (shape.GetPtr() == nullptr) return false;
    const bool growing = total_height > it->second.desc.total_height;
    NovaQueryBodyFilter body_filter(jolt_->jph_to_nova, bodies_, id_to_index_, layer_mask, true);
    const f32 max_pen = growing ? 1.5f * jolt_->system.GetPhysicsSettings().mPenetrationSlop : FLT_MAX;
    const bool ok = it->second.character->SetShape(shape.GetPtr(), max_pen,
                                                   jolt_->system.GetDefaultBroadPhaseLayerFilter(Layers::MOVING),
                                                   jolt_->system.GetDefaultLayerFilter(Layers::MOVING), body_filter,
                                                   {}, jolt_->temp_alloc);
    if (ok) it->second.desc.total_height = total_height;
    return ok;
}

CharacterState PhysicsWorld::move_character_velocity(CharacterId id, f32 dt, const Vec3& velocity, f32 gravity,
                                                     u32 layer_mask) {
    if (!jolt_) return {};
    const auto it = jolt_->characters.find(id);
    if (it == jolt_->characters.end()) return {};
    auto* ch = it->second.character.GetPtr();
    const f32 safe_dt = std::clamp(dt, 1.0f / 480.0f, 0.10f);
    const Vec3 before = from_jph_r(ch->GetPosition());

    ch->SetLinearVelocity(to_jph(velocity));
    NovaQueryBodyFilter body_filter(jolt_->jph_to_nova, bodies_, id_to_index_, layer_mask, true);
    JPH::CharacterVirtual::ExtendedUpdateSettings ext;
    // Moving up (jump, launch pad): never pull the capsule back onto the floor.
    ext.mStickToFloorStepDown = velocity.y > 0.1f
        ? JPH::Vec3::sZero()
        : JPH::Vec3(0.0f, -std::max(it->second.desc.stick_to_floor_distance, 0.0f), 0.0f);
    ext.mWalkStairsStepUp = JPH::Vec3(0.0f, std::max(it->second.desc.step_height, 0.0f), 0.0f);
    ext.mWalkStairsMinStepForward = 0.03f;
    ext.mWalkStairsStepForwardTest = 0.18f;
    ext.mWalkStairsCosAngleForwardContact = std::cos(math::radians(75.0f));
    ext.mWalkStairsStepDownExtra = JPH::Vec3(0.0f, -0.08f, 0.0f);
    ch->ExtendedUpdate(safe_dt, JPH::Vec3(0.0f, -std::max(gravity, 0.0f), 0.0f), ext,
                       jolt_->system.GetDefaultBroadPhaseLayerFilter(Layers::MOVING),
                       jolt_->system.GetDefaultLayerFilter(Layers::MOVING), body_filter, {}, jolt_->temp_alloc);

    CharacterState out = character_state(id);
    // Moving up (a jump) is never grounded, even while the floor is still within contact distance.
    out.grounded = ch->GetGroundState() == JPH::CharacterBase::EGroundState::OnGround && velocity.y <= 0.1f;
    // Achieved velocity from the actual displacement. Horizontal speed is only ever reduced (walls), never
    // increased by depenetration; stair steps and floor snapping do not count as vertical speed.
    const Vec3 d = (out.feet_position - before) * (1.0f / safe_dt);
    Vec3 v = velocity;
    const f32 want_h = std::sqrt(velocity.x * velocity.x + velocity.z * velocity.z);
    const f32 got_h = std::sqrt(d.x * d.x + d.z * d.z);
    if (got_h < want_h) {
        v.x = d.x;
        v.z = d.z;
    }
    if (out.grounded && v.y < 0.0f) v.y = 0.0f;                    // landed / walking
    if (velocity.y > 0.0f && d.y < 0.5f * velocity.y) v.y = std::min(v.y, std::max(d.y, 0.0f)); // head hit a ceiling
    out.velocity = v;
    return out;
}

CharacterState PhysicsWorld::move_character(CharacterId id, f32 dt, const CharacterInput& input) {
    CharacterState state = character_state(id);
    if (!jolt_) return state;
    const auto it = jolt_->characters.find(id);
    if (it == jolt_->characters.end()) return state;

    auto* ch = it->second.character.GetPtr();
    const f32 safe_dt = std::clamp(dt, 1.0f / 240.0f, 0.10f);
    const f32 gravity = std::max(input.gravity, 0.0f);
    // A small downward velocity keeps ground contact; in air we integrate gravity ourselves.
    f32 vertical = state.grounded ? -1.0f : state.velocity.y - gravity * safe_dt;
    if (input.jump && state.grounded) vertical = std::max(input.jump_speed, 0.0f);
    ch->SetLinearVelocity(JPH::Vec3(input.desired_velocity.x, vertical, input.desired_velocity.z));

    JPH::CharacterVirtual::ExtendedUpdateSettings ext;
    ext.mStickToFloorStepDown = JPH::Vec3(0.0f, -std::max(it->second.desc.stick_to_floor_distance, 0.0f), 0.0f);
    ext.mWalkStairsStepUp = JPH::Vec3(0.0f, std::max(it->second.desc.step_height, 0.0f), 0.0f);
    ext.mWalkStairsMinStepForward = 0.03f;
    ext.mWalkStairsStepForwardTest = 0.18f;
    ext.mWalkStairsCosAngleForwardContact = std::cos(math::radians(75.0f));
    ext.mWalkStairsStepDownExtra = JPH::Vec3(0.0f, -0.08f, 0.0f);
    ch->ExtendedUpdate(safe_dt, JPH::Vec3(0.0f, -gravity, 0.0f), ext,
                       jolt_->system.GetDefaultBroadPhaseLayerFilter(Layers::MOVING),
                       jolt_->system.GetDefaultLayerFilter(Layers::MOVING),
                       {}, {}, jolt_->temp_alloc);
    return character_state(id);
}

void PhysicsWorld::sync_from_jolt() noexcept {
    if (!jolt_) return;
    const auto& bi = jolt_->system.GetBodyInterface();
    for (auto& b : bodies_) {
        const auto it = jolt_->nova_to_jph.find(b.id);
        if (it == jolt_->nova_to_jph.end()) continue;
        JPH::RVec3 jpos;
        JPH::Quat jrot;
        bi.GetPositionAndRotation(it->second, jpos, jrot);
        b.position = {static_cast<f32>(jpos.GetX()), static_cast<f32>(jpos.GetY()), static_cast<f32>(jpos.GetZ())};
        b.rotation = from_jph(jrot);
        if (b.type != BodyType::Static) {
            b.linear_velocity = from_jph(bi.GetLinearVelocity(it->second));
            b.angular_velocity = from_jph(bi.GetAngularVelocity(it->second));
            b.is_sleeping = !bi.IsActive(it->second);
        }
    }
}

u32 PhysicsWorld::step(f32 frame_dt) {
    const f32 safe_dt = std::clamp(frame_dt, 0.0f, 0.10f);
    accumulator_ += safe_dt;
    u32 steps = 0u;
    const f32 fdt = std::max(cfg_.fixed_dt, 1.0f / 240.0f);
    frame_events_.clear();
    stepping_frame_ = true;
    while (accumulator_ >= fdt && steps < cfg_.max_substeps) {
        step_fixed(fdt);
        accumulator_ -= fdt;
        ++steps;
    }
    stepping_frame_ = false;
    events_ = std::move(frame_events_); // expose every substep's events, not just the last one
    if (steps == cfg_.max_substeps && accumulator_ > fdt) {
        accumulator_ = fdt;
    }
    return steps;
}

void PhysicsWorld::step_fixed(f32 dt) {
    if (!jolt_) return;
    const auto t0 = std::chrono::steady_clock::now();

    // Sync live gravity slider changes cleanly
    jolt_->system.SetGravity(to_jph(cfg_.gravity));

    for (auto& b : bodies_) {
        b.prev_position = b.position;
        b.prev_rotation = b.rotation;
    }

    {
        std::lock_guard<std::mutex> lk(jolt_->event_mtx);
        jolt_->pending_events.clear();
        jolt_->pending_contacts.clear();
        ++jolt_->step_serial;
    }

    // Run Jolt's multithreaded SIMD solver (1 collision sub-step per 60Hz fixed tick)
    jolt_->system.Update(dt, 1, &jolt_->temp_alloc, &jolt_->job_system);

    // Check breakable constraints via real Jolt reaction impulses!
    const f32 inv_dt = dt > 1e-5f ? 1.0f / dt : 60.0f;
    for (auto& j : joints_) {
        if (j.broken || j.desc.break_force <= 0.0f) continue;
        const auto cit = jolt_->nova_to_constraint.find(j.id);
        if (cit == jolt_->nova_to_constraint.end()) continue;
        f32 reaction_force = 0.0f;
        if (j.desc.type == JointType::DistanceSpring) {
            reaction_force = std::abs(static_cast<JPH::DistanceConstraint*>(cit->second.GetPtr())->GetTotalLambdaPosition()) * inv_dt;
        } else if (j.desc.type == JointType::Fixed) {
            const auto* fc = static_cast<const JPH::FixedConstraint*>(cit->second.GetPtr());
            reaction_force = std::sqrt(fc->GetTotalLambdaPosition().LengthSq()
                                     + fc->GetTotalLambdaRotation().LengthSq()) * inv_dt;
        } else if (j.desc.type == JointType::Hinge) {
            const auto* hc = static_cast<const JPH::HingeConstraint*>(cit->second.GetPtr());
            reaction_force = std::sqrt(hc->GetTotalLambdaPosition().LengthSq()
                                     + hc->GetTotalLambdaRotation().LengthSq()) * inv_dt;
        } else if (j.desc.type == JointType::BallSocket) {
            reaction_force = static_cast<JPH::PointConstraint*>(cit->second.GetPtr())->GetTotalLambdaPosition().Length() * inv_dt;
        }
        if (reaction_force > j.desc.break_force) {
            j.broken = true;
            jolt_->system.RemoveConstraint(cit->second);
            jolt_->nova_to_constraint.erase(cit);
        }
    }

    sync_from_jolt();

    // Flush ContactListener events & debug contact points onto main thread
    std::vector<CollisionEvent> step_events;
    {
        std::lock_guard<std::mutex> lk(jolt_->event_mtx);
        step_events = std::move(jolt_->pending_events);
        debug_contacts_ = std::move(jolt_->pending_contacts);
    }
    if (!stepping_frame_) frame_events_.clear();
    frame_events_.insert(frame_events_.end(),
                         std::make_move_iterator(step_events.begin()),
                         std::make_move_iterator(step_events.end()));
    if (!stepping_frame_) events_ = frame_events_; // standalone step_fixed publishes immediately
    if (event_cb_) {
        for (const auto& ev : step_events) event_cb_(ev);
    }

    // Telemetry
    stats_ = {};
    stats_.total_bodies = static_cast<u32>(bodies_.size());
    stats_.body_capacity = jolt_->max_bodies;
    stats_.shape_cache_entries = static_cast<u32>(jolt_->shape_cache.shapes.size());
    stats_.shape_cache_hits = static_cast<u32>(jolt_->shape_cache.hits);
    for (const auto& b : bodies_) {
        if (b.type == BodyType::Static) ++stats_.static_bodies;
        else if (b.type == BodyType::Dynamic) {
            ++stats_.dynamic_bodies;
            if (b.is_sleeping) ++stats_.sleeping_bodies;
            else ++stats_.awake_bodies;
        }
    }
    stats_.active_contacts = static_cast<u32>(debug_contacts_.size());
    for (const auto& j : joints_) if (!j.broken) ++stats_.active_joints;
    const auto t1 = std::chrono::steady_clock::now();
    stats_.last_step_ms = std::chrono::duration<f32, std::milli>(t1 - t0).count();
}

void PhysicsWorld::get_interpolated_transform(BodyId id, Vec3& out_pos, Quat& out_rot) const noexcept {
    const auto* b = get_body(id);
    if (!b) return;
    const f32 alpha = interpolation_alpha();
    out_pos = math::lerp(b->prev_position, b->position, alpha);
    out_rot = math::nlerp(b->prev_rotation, b->rotation, alpha);
}

// ---- Native Jolt NarrowPhaseQuery Scene Queries (O(log N) BVH!) ----
std::optional<RaycastHit> PhysicsWorld::raycast(const Vec3& origin, const Vec3& dir, f32 max_dist,
                                                u32 layer_mask, bool ignore_triggers) const {
    if (!jolt_) return std::nullopt;
    const Vec3 ndir = math::normalize(dir);
    const JPH::RRayCast ray(to_jph_r(origin), to_jph(ndir * max_dist));
    JPH::RayCastResult hit{};
    NovaQueryBodyFilter body_filter(jolt_->jph_to_nova, bodies_, id_to_index_, layer_mask, ignore_triggers);
    if (!jolt_->system.GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, body_filter)) {
        return std::nullopt;
    }

    RaycastHit out{};
    out.distance = hit.mFraction * max_dist;
    out.point = origin + ndir * out.distance;
    const JPH::BodyLockRead lock(jolt_->system.GetBodyLockInterface(), hit.mBodyID);
    if (lock.Succeeded()) {
        const JPH::Body& jb = lock.GetBody();
        out.normal = from_jph(jb.GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, ray.GetPointOnRay(hit.mFraction)));
        if (const auto it = jolt_->jph_to_nova.find(hit.mBodyID.GetIndexAndSequenceNumber()); it != jolt_->jph_to_nova.end()) {
            out.body = it->second;
            if (const auto* nb = get_body(out.body)) {
                out.user_tag = nb->user_tag;
                out.material = nb->material.preset;
            }
        }
    }
    return out;
}

bool PhysicsWorld::resolve_capsule(Vec3& feet, f32 radius, f32 total_height, f32 step_up, f32& stepped_y,
                                   u32 layer_mask, u32 iterations) const {
    if (!jolt_) return false;
    radius = std::max(radius, 0.05f);
    const f32 half_cyl = std::max(0.5f * total_height - radius, 0.01f);
    const JPH::Ref<JPH::Shape> cap = new JPH::CapsuleShape(half_cyl, radius);
    NovaQueryBodyFilter body_filter(jolt_->jph_to_nova, bodies_, id_to_index_, layer_mask, true);
    JPH::CollideShapeSettings cs;
    cs.mMaxSeparationDistance = 0.0f;
    cs.mActiveEdgeMode = JPH::EActiveEdgeMode::CollideOnlyWithActive; // no snagging on internal mesh edges
    cs.mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;       // thin single-sided walls still block
    bool moved = false;
    for (u32 it = 0; it < std::max(iterations, 1u); ++it) {
        const Vec3 centre = feet + Vec3{0.0f, 0.5f * total_height, 0.0f};
        const JPH::RMat44 xf = JPH::RMat44::sTranslation(to_jph_r(centre));
        JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> col;
        jolt_->system.GetNarrowPhaseQuery().CollideShape(cap, JPH::Vec3::sReplicate(1.0f), xf, cs, JPH::RVec3::sZero(),
                                                         col, {}, {}, body_filter);
        if (col.mHits.empty()) break;
        // Deepest contact first: resolving it usually clears the others.
        const JPH::CollideShapeResult* best = nullptr;
        for (const auto& h : col.mHits)
            if (!best || h.mPenetrationDepth > best->mPenetrationDepth) best = &h;
        if (!best || best->mPenetrationDepth <= 1e-4f) break;
        // mPenetrationAxis points from the capsule into the other body -> move the capsule the other way.
        JPH::Vec3 axis = best->mPenetrationAxis;
        if (axis.LengthSq() < 1e-12f) break;
        const Vec3 push = from_jph(-axis.Normalized()) * (best->mPenetrationDepth + 1e-3f);
        const Vec3 contact = from_jph(JPH::Vec3(best->mContactPointOn2));
        const bool floor_like = push.y > 0.70f * math::length(push);
        if (floor_like) {
            // Standing on / stepping onto geometry: a vertical resolve (ground snap handles the landing).
            if (contact.y <= feet.y + step_up + 1e-3f) {
                stepped_y = std::max(stepped_y, feet.y + push.y);
                feet.y += push.y;
            } else {
                feet.y += push.y;
            }
        } else {
            // Walls: slide (horizontal push only) so slopes of walls never launch the player upward.
            feet.x += push.x;
            feet.z += push.z;
            if (push.y < 0.0f) feet.y += push.y; // ceilings push down
        }
        moved = true;
    }
    return moved;
}

std::vector<RaycastHit> PhysicsWorld::raycast_all(const Vec3& origin, const Vec3& dir, f32 max_dist,
                                                  u32 layer_mask, bool ignore_triggers) const {
    std::vector<RaycastHit> out;
    if (!jolt_) return out;
    const Vec3 ndir = math::normalize(dir);
    const JPH::RRayCast ray(to_jph_r(origin), to_jph(ndir * max_dist));
    JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
    NovaQueryBodyFilter body_filter(jolt_->jph_to_nova, bodies_, id_to_index_, layer_mask, ignore_triggers);
    jolt_->system.GetNarrowPhaseQuery().CastRay(ray, JPH::RayCastSettings{}, collector, {}, {}, body_filter);
    collector.Sort();
    for (const auto& hit : collector.mHits) {
        RaycastHit r{};
        r.distance = hit.mFraction * max_dist;
        r.point = origin + ndir * r.distance;
        const JPH::BodyLockRead lock(jolt_->system.GetBodyLockInterface(), hit.mBodyID);
        if (lock.Succeeded()) {
            r.normal = from_jph(lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, ray.GetPointOnRay(hit.mFraction)));
        }
        if (const auto it = jolt_->jph_to_nova.find(hit.mBodyID.GetIndexAndSequenceNumber()); it != jolt_->jph_to_nova.end()) {
            r.body = it->second;
            if (const auto* nb = get_body(r.body)) {
                r.user_tag = nb->user_tag;
                r.material = nb->material.preset;
            }
        }
        out.push_back(r);
    }
    return out;
}

std::optional<RaycastHit> PhysicsWorld::sphere_cast(const Vec3& origin, f32 radius, const Vec3& dir, f32 max_dist,
                                                    u32 layer_mask, bool ignore_triggers) const {
    if (!jolt_) return std::nullopt;
    const Vec3 ndir = math::normalize(dir);
    JPH::SphereShape sphere(std::max(radius, 0.01f));
    const JPH::RShapeCast shape_cast = JPH::RShapeCast::sFromWorldTransform(
        &sphere, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sTranslation(to_jph_r(origin)), to_jph(ndir * max_dist));
    JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
    NovaQueryBodyFilter body_filter(jolt_->jph_to_nova, bodies_, id_to_index_, layer_mask, ignore_triggers);
    jolt_->system.GetNarrowPhaseQuery().CastShape(shape_cast, JPH::ShapeCastSettings{}, JPH::RVec3::sZero(), collector, {}, {}, body_filter);
    if (!collector.HadHit()) return std::nullopt;

    RaycastHit out{};
    out.distance = collector.mHit.mFraction * max_dist;
    out.point = from_jph(collector.mHit.mContactPointOn2);
    out.normal = math::normalize(-from_jph(collector.mHit.mPenetrationAxis));
    if (const auto it = jolt_->jph_to_nova.find(collector.mHit.mBodyID2.GetIndexAndSequenceNumber()); it != jolt_->jph_to_nova.end()) {
        out.body = it->second;
        if (const auto* nb = get_body(out.body)) {
            out.user_tag = nb->user_tag;
            out.material = nb->material.preset;
        }
    }
    return out;
}

std::vector<BodyId> PhysicsWorld::overlap_sphere(const Vec3& center, f32 radius, u32 layer_mask) const {
    std::vector<BodyId> out;
    if (!jolt_) return out;
    JPH::SphereShape sphere(std::max(radius, 0.01f));
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
    NovaQueryBodyFilter body_filter(jolt_->jph_to_nova, bodies_, id_to_index_, layer_mask, false);
    jolt_->system.GetNarrowPhaseQuery().CollideShape(
        &sphere, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sTranslation(to_jph_r(center)),
        JPH::CollideShapeSettings{}, JPH::RVec3::sZero(), collector, {}, {}, body_filter);
    for (const auto& h : collector.mHits) {
        if (const auto it = jolt_->jph_to_nova.find(h.mBodyID2.GetIndexAndSequenceNumber()); it != jolt_->jph_to_nova.end()) {
            if (std::find(out.begin(), out.end(), it->second) == out.end()) {
                out.push_back(it->second);
            }
        }
    }
    return out;
}

std::unique_ptr<FractureBodyBackend> PhysicsWorld::create_fracture_backend() {
    if (!jolt_) return nullptr;
    return std::make_unique<JoltFractureBackend>(
        jolt_->system.GetBodyInterface(), Layers::MOVING, Layers::NON_MOVING);
}

std::unique_ptr<JoltBuoyancy> PhysicsWorld::create_buoyancy() {
    if (!jolt_) return nullptr;
    return std::make_unique<JoltBuoyancy>(jolt_->system.GetBodyInterface());
}

std::unique_ptr<ActiveRagdoll> PhysicsWorld::create_active_ragdoll(const RagdollCreateDesc& desc) {
    if (!jolt_) return nullptr;
    return ActiveRagdoll::create_internal(&jolt_->system, static_cast<u16>(Layers::MOVING), desc);
}

u32 PhysicsWorld::jolt_body_raw_id(BodyId id) const noexcept {
    if (!jolt_) return 0xFFFFFFFFu;
    const auto it = jolt_->nova_to_jph.find(id);
    return it == jolt_->nova_to_jph.end() ? 0xFFFFFFFFu : it->second.GetIndexAndSequenceNumber();
}

} // namespace nova::physics
