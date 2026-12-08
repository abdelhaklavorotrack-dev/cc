#pragma once

// ============================================================================
// NOVA Rigid Body Emitter Pro — High-Performance C++ / Jolt Physics Emitter
//
// Zero-Outliner-Bloat ring-buffer emitter managing up to thousands of live
// multi-threaded Jolt rigid bodies from a single scene entity:
//   - Multi-Mesh weighted variant pool (up to 6 shapes/meshes simultaneously)
//   - Shape-shared Jolt colliders (Box, Sphere, Capsule)
//   - Mesh Surface Emitter (launch along sampled triangles/normals of ANY mesh!)
//   - Overlap-free Poisson candidate spawning (zero spawn explosions)
//   - Deterministic PCG32 seeding for repeatable motion-graphics simulations
//   - Built-in MoGraph-style Force Fields (Attractor, Repulsor, Vortex, Wind, Turbulence)
//   - Ultra-compact in-memory Timeline Cache & instant scrubbing (32 B/body/frame)
//   - Direct cursor Physics Pour / Brush spawning (`spawn_at_world_point`)
//   - Seamless re-attach across PhysicsWorld rebuilds (live editing while simulating)
// ============================================================================

#include "nova/physics/rigid_body_world.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace nova::physics {

enum class EmitterShape : u8 {
    Point = 0,
    Box = 1,
    Sphere = 2,
    Cone = 3,
    Ring = 4,
    MeshSurface = 5,
    Pyramid = 6,
};

[[nodiscard]] inline const char* emitter_shape_name(EmitterShape s) noexcept {
    switch (s) {
        case EmitterShape::Point:       return "Point";
        case EmitterShape::Box:         return "Box";
        case EmitterShape::Sphere:      return "Sphere";
        case EmitterShape::Cone:        return "Cone";
        case EmitterShape::Ring:        return "Ring";
        case EmitterShape::MeshSurface: return "Surface";
        case EmitterShape::Pyramid:     return "Pyramid";
        default:                        return "Box";
    }
}

enum class EmitterFieldType : u8 {
    None = 0,
    Attractor = 1,
    Repulsor = 2,
    Vortex = 3,
    Wind = 4,
    Turbulence = 5,
    FlockSwarm = 6,
    GrowingClusters = 7,
};

[[nodiscard]] inline const char* emitter_field_name(EmitterFieldType f) noexcept {
    switch (f) {
        case EmitterFieldType::None:            return "None";
        case EmitterFieldType::Attractor:       return "Attractor";
        case EmitterFieldType::Repulsor:        return "Repulsor";
        case EmitterFieldType::Vortex:          return "Vortex";
        case EmitterFieldType::Wind:            return "Wind";
        case EmitterFieldType::Turbulence:      return "Turbulence";
        case EmitterFieldType::FlockSwarm:      return "Flock Swarm";
        case EmitterFieldType::GrowingClusters: return "Grow Clusters";
        default:                                return "None";
    }
}

struct EmitterVariantSpec {
    ShapeType collider_shape = ShapeType::Box;
    Vec3 base_half_extents{0.5f, 0.5f, 0.5f};
    f32 weight = 0.0f; // 0 = disabled, > 0 = relative spawn probability
    bool operator==(const EmitterVariantSpec&) const = default;
};

struct SurfaceSamplePoint {
    Vec3 local_pos{0.0f, 0.0f, 0.0f};
    Vec3 local_normal{0.0f, 1.0f, 0.0f};
};

// Compact 36-byte cached body state (1,000 bodies x 300 frames = ~10.8 MB in RAM!)
struct CachedBodyTransform {
    Vec3 position{0.0f, 0.0f, 0.0f};
    Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
    Vec3 scale{0.3f, 0.3f, 0.3f};
    u32 seed_hash = 0u;
    u8 variant_index = 0u;
    u8 pad[3]{};
};

struct EmitterCacheFrame {
    std::vector<CachedBodyTransform> bodies;
};

struct RigidEmitterConfig {
    bool active = true;
    EmitterShape shape = EmitterShape::Box;
    Vec3 shape_extents{0.65f, 0.20f, 0.65f}; // Half-extents (Box) or {radius, height, inner_radius}

    f32 rate = 24.0f;              // Continuous bodies per second (0..250)
    u32 burst_count = 32u;         // Bodies spawned by Burst Now
    u32 max_active = 600u;         // Ring-buffer cap (1..4000)
    bool recycle_oldest = true;    // Recycle oldest body smoothly when max_active is reached
    f32 lifetime = 0.0f;           // <= 0 -> infinite; > 0 -> seconds before shrink-out & recycle
    f32 kill_y = -60.0f;           // Auto-recycle bodies falling below this world Y

    f32 initial_speed = 3.2f;      // Launch speed along emitter local -Y (or surface normal for MeshSurface)
    f32 speed_variation = 0.25f;   // 0..1 relative speed randomness
    f32 spread_deg = 22.0f;        // Launch cone half-angle in degrees
    f32 angular_speed = 4.0f;      // Max random initial spin (rad/s)

    f32 scale_min = 0.24f;
    f32 scale_max = 0.36f;
    bool uniform_scale = true;

    bool overlap_free_spawn = true;
    u32 seed = 1337u;

    ShapeType collider_shape = ShapeType::Box;
    Vec3 base_half_extents{0.5f, 0.5f, 0.5f}; // Unscaled local half-extents of single-mode source mesh
    bool multi_variant_enabled = false;
    std::array<EmitterVariantSpec, 6> variants{};

    PhysicsMaterialPreset material = PhysicsMaterialPreset::Wood;
    f32 restitution = 0.28f;
    f32 friction = 0.55f;
    f32 gravity_scale = 1.0f;
    bool enable_ccd = true;

    EmitterFieldType field_type = EmitterFieldType::None;
    f32 field_strength = 22.0f;
    f32 field_radius = 12.0f;
    Vec3 field_offset{0.0f, -2.5f, 0.0f}; // Relative to emitter world position

    // Phase 3 Pro: Stick / Glue on Impact & Collision Impact Event reporting (for HDR sparks/dust!)
    bool stick_on_impact = false;
    f32 stick_impulse_threshold = 0.6f; // Minimum impact impulse (N*s) to stick in place
    bool emit_impact_events = false;
    f32 impact_event_threshold = 2.5f;

    // Phase 4 Pro: Organic Boids Murmuration / Fish School Flocking (O(N) 3D Spatial Hash!)
    f32 flock_cohesion = 1.15f;
    f32 flock_alignment = 1.75f;
    f32 flock_separation = 2.65f;
    f32 flock_sep_radius = 1.10f;
    f32 flock_neighbor_radius = 3.40f;
    f32 flock_cruise_speed = 5.80f;
    f32 flock_wander = 1.45f;          // Divergence-free 3D curl murmuration wave
    bool flock_align_orientation = true; // Nose-first velocity alignment + aerodynamic banking
    bool flock_avoid_obstacles = true;   // Forward feeler raycast curves around walls & floors

    // Phase 5 Pro: Growing & Attracting Clusters (C4D/Houdini Organic Inflation + Tight Packing!)
    f32 cluster_grow_time = 0.90f;     // Seconds for each seed to inflate smoothly from 10% -> 100%
    f32 cluster_attract = 16.0f;       // Critically-damped pull toward cluster core(s)
    f32 cluster_damping = 2.8f;        // Anti-jitter viscous damping for silky tight packing
    f32 cluster_packing = 1.06f;       // Inter-body inflation cushion multiplier (1.0 = tight touch)
    f32 cluster_pulse = 0.08f;         // Subtle organic breathing pulse (0 = rigid size)
    u32 cluster_count = 1u;            // 1 = single hero core, 2..5 = orbiting merging cluster pods!
    bool cluster_zero_g = true;        // Weightless floating hero cluster (false = rolls on floor)

    // Phase 6 Pro: Kinetic Particle Emitter + Rigid Body Forces (Follow Position/Rotation, End Scale, Frame Window!)
    u32 start_frame = 0u;              // Start Emission frame (at 30 FPS timeline clock)
    u32 stop_frame = 0u;               // Stop Emission frame (0 = continuous infinite emission)
    f32 visibility = 1.0f;             // 0..1 viewport particle visibility ratio (1.0 = 100%)
    bool relative_speed = false;       // Inherit live Emitter entity velocity on spawn
    bool tangential = false;           // Align particle orientation dynamically along velocity vector
    f32 lifetime_variation = 0.0f;     // 0..1 relative lifetime randomness
    f32 rotation_variation = 1.0f;     // 0..1 relative spin randomness
    f32 end_scale = 1.0f;              // Scale multiplier reached over particle lifetime
    f32 end_scale_variation = 0.0f;    // 0..1 relative end scale randomness
    f32 angle_horizontal_deg = 0.0f;   // Emitter -> Angle Horizontal (Pyramid/Cone X spread, 0..180 deg)
    f32 angle_vertical_deg = 0.0f;     // Emitter -> Angle Vertical (Pyramid/Cone Z spread, 0..180 deg)
    f32 follow_position = 0.0f;        // Rigid Body -> Forces -> Follow Position (0..10)
    f32 follow_rotation = 0.0f;        // Rigid Body -> Forces -> Follow Rotation (0..10 angular spring alignment)
    f32 follow_damping = 1.4f;         // Viscous linear/angular damping for Follow forces stability
    f32 mass_scale = 1.0f;             // Rigid Body mass multiplier (0.1..10.0)
    bool force_include_mode = false;   // false = Exclude picked objects; true = Include (follow picked target objects!)
    f32 time_scale = 1.0f;             // Simulation -> Scene -> Time Scale (0.05..2.50)
    f32 scene_scale = 1.0f;            // Simulation -> Scene -> Scene Scale (1.0 = 100 cm)
    bool simulate_before_generators = false; // Pre-solve forces before spawn pass
    bool loop_frame_range = false;     // Project Frame Range loop toggle
    u32 project_start_frame = 0u;      // Project Frame Range Start Frame
    u32 project_end_frame = 300u;      // Project Frame Range End Frame
    bool high_density_solver = true;   // High-density non-clipping soft packing solver for clustered particles
    bool operator==(const RigidEmitterConfig&) const = default;
};

struct EmitterImpactEvent {
    Vec3 position{0.0f, 0.0f, 0.0f};
    Vec3 normal{0.0f, 1.0f, 0.0f};
    f32 impulse = 0.0f;
};

struct EmittedBody {
    BodyId body_id = kInvalidBody;
    Vec3 position{0.0f, 0.0f, 0.0f};
    Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
    Vec3 scale{0.3f, 0.3f, 0.3f};
    Vec3 linear_velocity{0.0f, 0.0f, 0.0f};
    Vec3 angular_velocity{0.0f, 0.0f, 0.0f};
    f32 age = 0.0f;
    f32 max_lifetime = 0.0f;
    f32 fade_scale = 1.0f;
    f32 end_scale_mult = 1.0f;         // C4D per-particle target End Scale (with End Scale Variation)
    f32 spawn_gravity_scale = 1.0f;    // Tracks body's Jolt gravity_scale for live Zero-G switching!
    u32 seed_hash = 0u;
    u8 variant_index = 0u;
    bool sleeping = false;
    bool stuck = false; // Frozen onto impact surface (Stick / Glue on Impact!)
};

struct RigidEmitterStats {
    u32 active_count = 0u;
    u32 awake_count = 0u;
    u32 sleeping_count = 0u;
    u32 total_spawned = 0u;
    u32 recycled_count = 0u;
    u32 overlap_rejects = 0u;
};

class RigidBodyEmitter {
public:
    explicit RigidBodyEmitter(const RigidEmitterConfig& cfg = {}) noexcept;

    [[nodiscard]] RigidEmitterConfig& config() noexcept { return cfg_; }
    [[nodiscard]] const RigidEmitterConfig& config() const noexcept { return cfg_; }
    [[nodiscard]] const std::vector<EmittedBody>& instances() const noexcept { return pool_; }
    [[nodiscard]] const RigidEmitterStats& stats() const noexcept { return stats_; }
    [[nodiscard]] f32 current_frame(f32 fps = 30.0f) const noexcept { return sim_time_ * fps; }
    void restart_timeline() noexcept { sim_time_ = 0.0f; emit_accum_ = 0.0f; }

    // Mesh Surface Emitter sample points (local to Emitter or world-offset baked at bind time)
    void set_surface_points(std::vector<SurfaceSamplePoint> pts) noexcept { surface_points_ = std::move(pts); }
    [[nodiscard]] usize surface_point_count() const noexcept { return surface_points_.size(); }

    // Scene Force / Target objects linked via Forces -> Objects (Include = attract to targets, Exclude = deflect away)
    struct ForceTarget {
        Vec3 position{0.0f, 0.0f, 0.0f};
        Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
        f32 radius = 0.6f;
    };
    void set_force_targets(std::vector<ForceTarget> targets) noexcept { force_targets_ = std::move(targets); }
    [[nodiscard]] usize force_target_count() const noexcept { return force_targets_.size(); }

    // Destroy all Jolt bodies owned by this emitter and reset deterministic RNG & counters.
    void reset(PhysicsWorld& world);

    // Detach handles without calling destroy_body (used if PhysicsWorld is already cleared).
    void clear_local_only() noexcept;

    // Recreate all currently live emitted bodies inside a freshly rebuilt PhysicsWorld,
    // preserving their exact positions, orientations and velocities seamlessly!
    void reattach_to_world(PhysicsWorld& world);

    // Emit an immediate burst of `count` rigid bodies.
    u32 burst(PhysicsWorld& world, const Vec3& origin, const Quat& orientation, u32 count);

    // Physics Pour / Brush: spawn 1 rigid body directly at a painted world point + launch direction!
    bool spawn_at_world_point(PhysicsWorld& world, const Vec3& world_pos, const Vec3& launch_dir, f32 speed = 1.2f);

    // Run BEFORE PhysicsWorld::step(): spawns continuous bodies, applies Force Fields, culls expired/killed.
    void pre_step(PhysicsWorld& world, const Vec3& origin, const Quat& orientation, f32 dt);

    // Run AFTER PhysicsWorld::step(): pulls interpolated transforms & sleep flags from Jolt (+ stick/impacts + cache).
    // Returns true if any emitted body moved visibly this frame.
    bool post_step(PhysicsWorld& world) noexcept;

    [[nodiscard]] const std::vector<EmitterImpactEvent>& last_impacts() const noexcept { return last_impacts_; }

    // ---- Ultra-Compact Timeline Cache & Instant Scrubbing + Binary .novasim Disk I/O ----
    void start_recording(u32 max_frames = 360u) noexcept;
    void stop_recording() noexcept { cache_recording_ = false; }
    void clear_cache() noexcept;
    void set_playback(bool enabled) noexcept;
    void set_playback_frame(u32 frame_idx) noexcept;
    void advance_playback(f32 dt, f32 fps = 60.0f, bool loop = true) noexcept;
    [[nodiscard]] bool save_cache_file(const std::filesystem::path& path, std::string* out_error = nullptr) const;
    [[nodiscard]] bool load_cache_file(const std::filesystem::path& path, std::string* out_error = nullptr);
    [[nodiscard]] bool is_recording() const noexcept { return cache_recording_; }
    [[nodiscard]] bool is_playback() const noexcept { return cache_playback_ && !cache_frames_.empty(); }
    [[nodiscard]] u32 cached_frame_count() const noexcept { return static_cast<u32>(cache_frames_.size()); }
    [[nodiscard]] u32 playback_frame() const noexcept { return cache_play_frame_; }
    [[nodiscard]] u32 max_cache_frames() const noexcept { return cache_max_frames_; }
    [[nodiscard]] const EmitterCacheFrame* current_playback_frame() const noexcept;
    [[nodiscard]] usize cache_memory_bytes() const noexcept;

private:
    u32 next_u32() noexcept;
    f32 next_f01() noexcept;
    f32 next_signed() noexcept;

    [[nodiscard]] u8 sample_variant_index() noexcept;
    [[nodiscard]] Vec3 variant_half_extents(u8 vidx) const noexcept;
    [[nodiscard]] ShapeType variant_collider_shape(u8 vidx) const noexcept;
    [[nodiscard]] Vec3 sample_local_spawn_offset(Vec3* out_local_normal = nullptr) noexcept;
    [[nodiscard]] Vec3 sample_launch_direction(const Quat& orientation, const Vec3& local_axis) noexcept;
    [[nodiscard]] CollisionShape make_scaled_shape(u8 vidx, const Vec3& sc) const noexcept;
    bool spawn_one(PhysicsWorld& world, const Vec3& origin, const Quat& orientation);
    void apply_force_field(PhysicsWorld& world, const Vec3& origin, const Quat& orientation, f32 dt);
    void apply_flock_swarm(PhysicsWorld& world, const Vec3& origin, const Quat& orientation, f32 dt);
    void apply_growing_clusters(PhysicsWorld& world, const Vec3& origin, const Quat& orientation, f32 dt);
    void apply_follow_forces(PhysicsWorld& world, const Vec3& origin, const Quat& orientation, f32 dt);
    void record_cache_frame() noexcept;

    RigidEmitterConfig cfg_{};
    std::vector<EmittedBody> pool_;
    std::vector<SurfaceSamplePoint> surface_points_;
    std::vector<ForceTarget> force_targets_;
    RigidEmitterStats stats_{};
    u64 rng_state_ = 0x853C49E6748FEA9Bull;
    u64 rng_inc_   = 0xDA3E39CB94B95BDBull;
    f32 emit_accum_ = 0.0f;
    f32 sim_time_ = 0.0f;
    Vec3 prev_origin_{0.0f, 0.0f, 0.0f};
    Vec3 emitter_velocity_{0.0f, 0.0f, 0.0f};
    bool has_prev_origin_ = false;

    // Compact timeline cache & collision impact feedback
    std::vector<EmitterImpactEvent> last_impacts_;
    std::vector<EmitterCacheFrame> cache_frames_;
    bool cache_recording_ = false;
    bool cache_playback_ = false;
    u32 cache_play_frame_ = 0u;
    u32 cache_max_frames_ = 360u;
    f32 cache_play_accum_ = 0.0f;
};

} // namespace nova::physics
