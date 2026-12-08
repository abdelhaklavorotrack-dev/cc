#pragma once

// NOVA Rigid Body Physics World — a thin facade over Jolt Physics 5.2.
//
// Jolt owns the solver (SIMD broadphase/narrowphase, CCD, sleeping, constraints). This
// header exposes NOVA-friendly ids, shapes, layers, events and queries so gameplay code
// never includes Jolt headers. The facade adds:
//  - Fixed-timestep accumulator with render-transform interpolation
//  - Breakable joints (Fixed, BallSocket, DistanceSpring, Hinge)
//  - Scene queries (raycast, raycast_all, sphere_cast, overlap_sphere)
//  - Per-pair collision & trigger events (Enter/Stay/Exit) + contact debug data
//  - Virtual capsule character controller (slope limit, step-up, ground snap, wall sliding)
//  - Live telemetry

#include "nova/physics/collision_shapes.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace nova::physics {

using BodyId = u32;
using JointId = u32;
using CharacterId = u32;
inline constexpr BodyId kInvalidBody = 0u;
inline constexpr JointId kInvalidJoint = 0u;
inline constexpr CharacterId kInvalidCharacter = 0u;

// Feet-position based virtual character (backed by JPH::CharacterVirtual).
struct CharacterDesc {
    Vec3 feet_position{0.0f, 0.0f, 0.0f};
    f32 radius = 0.35f;
    f32 total_height = 1.8f;        // cylinder height + 2 * radius
    f32 step_height = 0.35f;        // max ledge the character can step up
    f32 slope_limit_degrees = 50.0f;
    f32 stick_to_floor_distance = 0.3f;
    f32 mass = 70.0f;
    f32 max_strength = 100.0f;      // force available to push dynamic bodies
};

struct CharacterInput {
    Vec3 desired_velocity{0.0f, 0.0f, 0.0f}; // WORLD-SPACE horizontal m/s (y is recomputed)
    bool jump = false;
    f32 jump_speed = 5.5f;
    f32 gravity = 19.6f;            // m/s^2
};

struct CharacterState {
    Vec3 feet_position{0.0f, 0.0f, 0.0f};
    Vec3 velocity{0.0f, 0.0f, 0.0f};
    Vec3 ground_normal{0.0f, 1.0f, 0.0f};
    BodyId ground_body = kInvalidBody; // kInvalidBody when standing on terrain/heightfield
    bool grounded = false;
};

enum class BodyType : u8 {
    Static = 0,
    Dynamic = 1,
    Kinematic = 2,
};

[[nodiscard]] inline const char* body_type_name(BodyType t) noexcept {
    switch (t) {
        case BodyType::Static:    return "Static";
        case BodyType::Dynamic:   return "Dynamic";
        case BodyType::Kinematic: return "Kinematic";
        default:                  return "Static";
    }
}

struct RigidBodyDesc {
    BodyType type = BodyType::Dynamic;
    CollisionShape shape = CollisionShape::make_box({0.5f, 0.5f, 0.5f});
    PhysicsMaterial material = material_from_preset(PhysicsMaterialPreset::Wood);
    CollisionFilter filter{};
    Vec3 position{0.0f, 0.0f, 0.0f};
    Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
    Vec3 linear_velocity{0.0f, 0.0f, 0.0f};
    Vec3 angular_velocity{0.0f, 0.0f, 0.0f};
    f32 mass = 0.0f;           // <= 0 -> auto-computed from shape.compute_volume() * material.density!
    f32 gravity_scale = 1.0f;
    bool is_trigger = false;   // Trigger volume: fires TriggerEnter/Exit without physical impulse
    bool enable_ccd = true;    // Smart Auto-CCD engages automatically when speed*dt > 0.45*min_extent
    bool allow_sleep = true;
    bool start_sleeping = false; // Useful for pre-fractured Voronoi walls that stay intact until struck!
    bool lock_rotation_x = false;
    bool lock_rotation_y = false;
    bool lock_rotation_z = false;
    u64 user_tag = 0;          // Studio Entity GUID or index
};

struct RigidBody {
    BodyId id = kInvalidBody;
    u64 user_tag = 0;
    BodyType type = BodyType::Dynamic;
    CollisionShape shape{};
    PhysicsMaterial material{};
    CollisionFilter filter{};
    bool is_trigger = false;
    bool enable_ccd = true;
    bool allow_sleep = true;
    bool is_sleeping = false;
    bool lock_rotation_x = false;
    bool lock_rotation_y = false;
    bool lock_rotation_z = false;

    Vec3 position{0.0f, 0.0f, 0.0f};
    Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
    Vec3 prev_position{0.0f, 0.0f, 0.0f};
    Quat prev_rotation{0.0f, 0.0f, 0.0f, 1.0f};

    Vec3 linear_velocity{0.0f, 0.0f, 0.0f};
    Vec3 angular_velocity{0.0f, 0.0f, 0.0f};
    Vec3 force_accum{0.0f, 0.0f, 0.0f};
    Vec3 torque_accum{0.0f, 0.0f, 0.0f};

    f32 mass = 1.0f;
    f32 inv_mass = 1.0f;
    f32 gravity_scale = 1.0f;
    Vec3 inv_inertia_local{1.0f, 1.0f, 1.0f};
    Mat3 inv_inertia_world = Mat3::identity();
    Aabb world_aabb{};
    f32 sleep_timer = 0.0f;

    [[nodiscard]] bool is_movable() const noexcept { return type == BodyType::Dynamic && inv_mass > 0.0f; }

    void recompute_mass_properties(f32 explicit_mass = 0.0f) noexcept {
        if (type != BodyType::Dynamic || shape.type == ShapeType::Plane) {
            mass = 0.0f;
            inv_mass = 0.0f;
            inv_inertia_local = {0.0f, 0.0f, 0.0f};
            inv_inertia_world = Mat3::zero();
            return;
        }
        const f32 auto_m = std::clamp(shape.compute_volume() * material.density, 0.05f, 50000.0f);
        mass = explicit_mass > 0.0f ? explicit_mass : auto_m;
        inv_mass = 1.0f / std::max(mass, 1e-4f);
        const Vec3 I = shape.compute_local_inertia(mass);
        inv_inertia_local = {
            lock_rotation_x ? 0.0f : (I.x > 1e-6f ? 1.0f / I.x : 0.0f),
            lock_rotation_y ? 0.0f : (I.y > 1e-6f ? 1.0f / I.y : 0.0f),
            lock_rotation_z ? 0.0f : (I.z > 1e-6f ? 1.0f / I.z : 0.0f),
        };
        update_world_inertia();
    }

    void update_world_inertia() noexcept {
        if (inv_mass <= 0.0f) {
            inv_inertia_world = Mat3::zero();
            return;
        }
        const Mat3 R = quat_to_mat3(rotation);
        const Mat3 D = Mat3::diagonal(inv_inertia_local);
        inv_inertia_world = R * D * R.transpose();
    }

    void update_aabb() noexcept {
        world_aabb = shape.compute_world_aabb(position, rotation, 0.02f);
    }

    void wake() noexcept {
        is_sleeping = false;
        sleep_timer = 0.0f;
    }
};

// ---- Joints / Constraints ----
enum class JointType : u8 {
    BallSocket = 0,     // 3-DOF pivot (chains, ropes, ragdoll joints)
    DistanceSpring = 1, // Spring-damper rod / tether with rest_length
    Fixed = 2,          // Rigid weld (breakable above break_force!)
    Hinge = 3,          // 1-DOF door / wheel hinge around local_axis_a
};

struct JointDesc {
    JointType type = JointType::BallSocket;
    BodyId body_a = kInvalidBody;
    BodyId body_b = kInvalidBody;
    Vec3 local_anchor_a{0.0f, 0.0f, 0.0f};
    Vec3 local_anchor_b{0.0f, 0.0f, 0.0f};
    Vec3 local_axis_a{0.0f, 1.0f, 0.0f};
    f32 rest_length = 0.0f;   // < 0 -> auto-computed from initial anchor distance
    f32 stiffness = 120.0f;   // DistanceSpring stiffness
    f32 damping = 12.0f;      // DistanceSpring damping
    f32 break_force = 0.0f;   // > 0 -> joint breaks when impulse/dt exceeds break_force!
};

struct Joint {
    JointId id = kInvalidJoint;
    JointDesc desc{};
    Quat initial_rel_rot{0.0f, 0.0f, 0.0f, 1.0f};
    bool broken = false;
};

// ---- Contact & Event Structures ----
struct ContactPoint {
    Vec3 world_point_a{};
    Vec3 world_point_b{};
    Vec3 normal{};           // Points from Body A -> Body B
    f32 penetration = 0.0f;  // Positive when overlapping
    f32 normal_impulse = 0.0f;
    f32 tangent_impulse[2]{0.0f, 0.0f};
    u32 feature_id = 0;      // Used to warm-start persistent contacts across frames
};

struct ContactManifold {
    BodyId body_a = kInvalidBody;
    BodyId body_b = kInvalidBody;
    Vec3 normal{0.0f, 1.0f, 0.0f};
    f32 friction = 0.5f;
    f32 restitution = 0.1f;
    std::array<ContactPoint, 4> points{};
    u32 count = 0;
    bool is_trigger = false;
};

enum class CollisionEventType : u8 {
    CollisionEnter = 0,
    CollisionStay = 1,
    CollisionExit = 2,
    TriggerEnter = 3,
    TriggerExit = 4,
};

// Jolt user data of bodies owned by the fracture system (JoltFractureBackend): this bit set, the
// FractureBodyHandle in the low bits. Ordinary bodies store their BodyId, which never sets this bit.
inline constexpr u64 kFractureBodyUserDataTag = 1ull << 63;

struct CollisionEvent {
    CollisionEventType type = CollisionEventType::CollisionEnter;
    BodyId body_a = kInvalidBody;   // kInvalidBody for fracture bodies (see fracture_body_a/b)
    BodyId body_b = kInvalidBody;
    u64 fracture_body_a = 0;        // FractureBodyHandle when body A belongs to the fracture system, else 0
    u64 fracture_body_b = 0;
    u64 user_tag_a = 0;
    u64 user_tag_b = 0;
    Vec3 point{};
    Vec3 normal{};
    f32 impact_impulse = 0.0f;
};

// ---- Scene Queries ----
struct RaycastHit {
    BodyId body = kInvalidBody;
    u64 user_tag = 0;
    Vec3 point{};
    Vec3 normal{};
    f32 distance = 0.0f;
    PhysicsMaterialPreset material = PhysicsMaterialPreset::Custom;
};

// ---- World Config & Live Telemetry ----
struct PhysicsWorldConfig {
    Vec3 gravity{0.0f, -9.81f, 0.0f};
    f32 fixed_dt = 1.0f / 60.0f;
    u32 max_substeps = 4;
    u32 velocity_iterations = 16;
    u32 position_iterations = 4;
    f32 sleep_linear_threshold = 0.10f;
    f32 sleep_angular_threshold = 0.12f; // source-compatible; Jolt uses one point-velocity threshold
    f32 sleep_time_threshold = 0.45f;
    f32 restitution_velocity_threshold = 1.0f;
    bool enable_warm_starting = true; // source-compatible; Jolt always warm-starts
    // Jolt world capacity. Applied once at construction: Jolt cannot resize an initialized world.
    u32 max_bodies = 8192;
    u32 max_body_pairs = 16384;
    u32 max_contact_constraints = 8192;
    usize temp_allocator_bytes = 32u * 1024u * 1024u;
    // Run Jolt's jobs on the stepping thread instead of the shared nova::jobs pool (NOVA_PHYSICS_THREADS=1
    // forces this too). Same input gives the same result either way; this exists to prove it and to debug.
    bool single_threaded = false;
};

struct PhysicsStats {
    u32 total_bodies = 0;
    u32 body_capacity = 0; // Jolt world capacity fixed at PhysicsWorld construction
    u32 dynamic_bodies = 0;
    u32 awake_bodies = 0;
    u32 sleeping_bodies = 0;
    u32 static_bodies = 0;
    u32 active_manifolds = 0;
    u32 active_contacts = 0;
    u32 active_joints = 0;
    u32 shape_cache_entries = 0; // distinct Jolt shapes built (shared by identical descriptors)
    u32 shape_cache_hits = 0;    // create_body calls that reused a cached shape
    u32 ccd_clamps = 0;
    f32 last_step_ms = 0.0f;
};

struct DebugContactVis {
    Vec3 point{};
    Vec3 normal{};
    f32 penetration = 0.0f;
};

// ---- Main Rigid Body Physics World (Facade powered by Jolt Physics v5.x!) ----
class PhysicsWorld {
public:
    explicit PhysicsWorld(const PhysicsWorldConfig& cfg = {}) noexcept;
    ~PhysicsWorld();
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;
    PhysicsWorld(PhysicsWorld&&) noexcept;
    PhysicsWorld& operator=(PhysicsWorld&&) noexcept;

    void clear() noexcept;
    void set_config(const PhysicsWorldConfig& cfg) noexcept;
    [[nodiscard]] const PhysicsWorldConfig& config() const noexcept { return cfg_; }
    [[nodiscard]] PhysicsWorldConfig& config() noexcept { return cfg_; }

    // Body Lifecycle. create_body returns kInvalidBody once PhysicsWorldConfig::max_bodies is reached.
    // RigidBody* returned by get_body() is invalidated by the next create_body/destroy_body (swap-remove).
    BodyId create_body(const RigidBodyDesc& desc);
    bool destroy_body(BodyId id);
    [[nodiscard]] RigidBody* get_body(BodyId id) noexcept;
    [[nodiscard]] const RigidBody* get_body(BodyId id) const noexcept;
    [[nodiscard]] const std::vector<RigidBody>& bodies() const noexcept { return bodies_; }

    // Forces, Impulses & Kinematic Moves
    void apply_force(BodyId id, const Vec3& force);
    void apply_force_at_point(BodyId id, const Vec3& force, const Vec3& world_point);
    void apply_impulse(BodyId id, const Vec3& impulse, const Vec3& world_point_offset = {});
    void apply_torque(BodyId id, const Vec3& torque);
    void set_body_transform(BodyId id, const Vec3& pos, const Quat& rot, bool reset_velocity = false);
    void move_kinematic(BodyId id, const Vec3& target_pos, const Quat& target_rot, f32 dt);
    void wake_all() noexcept;

    // Radial Explosion Blast (wakes sleeping bodies & blasts outward with upward lift!)
    // include_fracture_bodies = false: leave FractureBridge debris to FractureSystem::apply_explosion, which
    // gives it the physically computed blast momentum (pushing it here too would double it).
    u32 apply_explosion(const Vec3& center, f32 radius, f32 impulse_strength, f32 upward_lift = 0.35f,
                        bool include_fracture_bodies = true);

    // Joints / Constraints
    JointId create_joint(const JointDesc& desc);
    bool destroy_joint(JointId id);
    [[nodiscard]] const std::vector<Joint>& joints() const noexcept { return joints_; }

    // Virtual Character Controller (JPH::CharacterVirtual): capsule sweep with slope limit,
    // step-up, ground snap, wall sliding and the ability to push dynamic rigid bodies.
    // Positions are FEET positions. Call move_character once per fixed timestep (main thread).
    CharacterId create_character(const CharacterDesc& desc);
    bool destroy_character(CharacterId id);
    void set_character_position(CharacterId id, const Vec3& feet_position, bool reset_velocity = true);
    CharacterState move_character(CharacterId id, f32 dt, const CharacterInput& input);
    [[nodiscard]] CharacterState character_state(CharacterId id) const noexcept;
    [[nodiscard]] u32 character_count() const noexcept;
    [[nodiscard]] bool has_character(CharacterId id) const noexcept;
    // Gameplay-owned velocity (the controller integrates gravity, jumps and air control itself):
    // sweeps the capsule by velocity * dt, slides along walls, walks stairs up to step_height and sticks
    // to the floor going down slopes/steps (not while moving up). Collides with bodies in layer_mask;
    // triggers never block. The returned velocity is the velocity actually achieved (into-wall and
    // into-floor components removed); grounded is true only on walkable ground (not steep slopes).
    CharacterState move_character_velocity(CharacterId id, f32 dt, const Vec3& velocity, f32 gravity,
                                           u32 layer_mask = kLayerAll);
    // Resize the capsule (crouch / stand). Growing fails (returns false, shape kept) when it would
    // penetrate geometry, e.g. standing up under a low ceiling.
    bool set_character_height(CharacterId id, f32 total_height, u32 layer_mask = kLayerAll);

    // Simulation Stepping (Fixed Timestep Accumulator + Render Interpolation!)
    u32 step(f32 frame_dt);
    void step_fixed(f32 dt);
    [[nodiscard]] f32 interpolation_alpha() const noexcept {
        return cfg_.fixed_dt > 0.0f ? std::clamp(accumulator_ / cfg_.fixed_dt, 0.0f, 1.0f) : 1.0f;
    }
    void get_interpolated_transform(BodyId id, Vec3& out_pos, Quat& out_rot) const noexcept;

    // Scene Queries
    [[nodiscard]] std::optional<RaycastHit> raycast(const Vec3& origin, const Vec3& dir, f32 max_dist,
                                                    u32 layer_mask = kLayerAll, bool ignore_triggers = true) const;
    [[nodiscard]] std::vector<RaycastHit> raycast_all(const Vec3& origin, const Vec3& dir, f32 max_dist,
                                                      u32 layer_mask = kLayerAll, bool ignore_triggers = true) const;
    [[nodiscard]] std::optional<RaycastHit> sphere_cast(const Vec3& origin, f32 radius, const Vec3& dir, f32 max_dist,
                                                        u32 layer_mask = kLayerAll, bool ignore_triggers = true) const;
    // Push an upright capsule (feet position, radius, total height) out of every body in `layer_mask` using the
    // EXACT collision shapes (boxes, hulls, triangle meshes with doors / windows / arches). Contacts below
    // feet.y + step_up with an upward normal are reported in `stepped_y` (stairs / kerbs) instead of pushing
    // sideways. Returns true if the capsule was moved. A few iterations resolve corners and multiple contacts.
    bool resolve_capsule(Vec3& feet, f32 radius, f32 total_height, f32 step_up, f32& stepped_y,
                         u32 layer_mask = kLayerAll, u32 iterations = 4) const;
    [[nodiscard]] std::vector<BodyId> overlap_sphere(const Vec3& center, f32 radius,
                                                     u32 layer_mask = kLayerAll) const;

    // Collision / Trigger Events & Live Debug Data
    using EventCallback = std::function<void(const CollisionEvent&)>;
    using GroundHeightFn = std::function<f32(f32 x, f32 z)>;
    void set_event_callback(EventCallback cb) { event_cb_ = std::move(cb); }
    void set_ground_height_callback(GroundHeightFn fn);
    [[nodiscard]] const std::vector<CollisionEvent>& last_events() const noexcept { return events_; }
    [[nodiscard]] const std::vector<DebugContactVis>& debug_contacts() const noexcept { return debug_contacts_; }
    [[nodiscard]] const PhysicsStats& stats() const noexcept { return stats_; }

    // Creates a JoltFractureBackend bound directly to THIS PhysicsWorld's live Jolt BodyInterface
    // so FractureSystem clusters & shards collide seamlessly with all RigidBodies, Terrain & City BVHs!
    [[nodiscard]] std::unique_ptr<class FractureBodyBackend> create_fracture_backend();

    // Creates a JoltBuoyancy solver bound to THIS PhysicsWorld's live Jolt BodyInterface
    // + raw Jolt BodyID lookup so any rigid body floats with exact Archimedes hydrostatics & drag!
    [[nodiscard]] std::unique_ptr<class JoltBuoyancy> create_buoyancy();
    [[nodiscard]] std::unique_ptr<class ActiveRagdoll> create_active_ragdoll(const struct RagdollCreateDesc& desc);
    [[nodiscard]] u32 jolt_body_raw_id(BodyId id) const noexcept;

private:
    struct JoltBackend;
    std::unique_ptr<JoltBackend> jolt_;

    [[nodiscard]] int find_body_index(BodyId id) const noexcept;
    void sync_from_jolt() noexcept;
    void rebuild_heightfield();

    PhysicsWorldConfig cfg_{};
    BodyId next_body_id_ = 1u;
    JointId next_joint_id_ = 1u;
    f32 accumulator_ = 0.0f;

    std::vector<RigidBody> bodies_;
    std::unordered_map<BodyId, usize> id_to_index_;
    std::vector<Joint> joints_;
    std::vector<CollisionEvent> events_;
    std::vector<CollisionEvent> frame_events_; // accumulates events across all substeps of step()
    bool stepping_frame_ = false;
    std::vector<DebugContactVis> debug_contacts_;
    EventCallback event_cb_;
    GroundHeightFn ground_height_fn_;
    PhysicsStats stats_{};
};

} // namespace nova::physics
