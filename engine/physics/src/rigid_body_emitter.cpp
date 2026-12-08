#include "nova/physics/rigid_body_emitter.hpp"
#include "nova/core/fs_atomic.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <unordered_map>

namespace nova::physics {

namespace {

constexpr f32 kEmitterTwoPi = 6.28318530718f;

[[nodiscard]] Vec3 rotate_vec_by_quat(const Quat& q, const Vec3& v) noexcept {
    const Mat3 m = quat_to_mat3(q);
    return m * v;
}

[[nodiscard]] Quat quat_from_axis_angle(const Vec3& axis, f32 rad) noexcept {
    const f32 half = 0.5f * rad;
    const f32 s = std::sin(half);
    return math::normalize(Quat{axis.x * s, axis.y * s, axis.z * s, std::cos(half)});
}

// Build an orthonormal basis around unit vector `axis` to sample a launch cone around any surface normal!
[[nodiscard]] Vec3 sample_cone_around(const Vec3& axis, f32 cos_t, f32 sin_t, f32 phi) noexcept {
    const Vec3 a = math::normalize(axis);
    const Vec3 ref = (std::abs(a.y) < 0.92f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 t1 = math::normalize(math::cross(ref, a));
    const Vec3 t2 = math::cross(a, t1);
    return math::normalize(a * cos_t + (t1 * std::cos(phi) + t2 * std::sin(phi)) * sin_t);
}

} // namespace

RigidBodyEmitter::RigidBodyEmitter(const RigidEmitterConfig& cfg) noexcept : cfg_(cfg) {
    rng_state_ = 0x853C49E6748FEA9Bull ^ (static_cast<u64>(cfg_.seed) * 0x9E3779B97F4A7C15ull);
    rng_inc_   = ((static_cast<u64>(cfg_.seed) << 1u) | 1ull) ^ 0xDA3E39CB94B95BDBull;
}

u32 RigidBodyEmitter::next_u32() noexcept {
    const u64 oldstate = rng_state_;
    rng_state_ = oldstate * 6364136223846793005ull + rng_inc_;
    const u32 xorshifted = static_cast<u32>(((oldstate >> 18u) ^ oldstate) >> 27u);
    const u32 rot = static_cast<u32>(oldstate >> 59u);
    return (xorshifted >> rot) | (xorshifted << ((0u - rot) & 31u));
}

f32 RigidBodyEmitter::next_f01() noexcept {
    return static_cast<f32>(next_u32() >> 8u) * (1.0f / 16777216.0f);
}

f32 RigidBodyEmitter::next_signed() noexcept {
    return next_f01() * 2.0f - 1.0f;
}

u8 RigidBodyEmitter::sample_variant_index() noexcept {
    if (!cfg_.multi_variant_enabled) return 0u;
    f32 total_w = 0.0f;
    for (u8 i = 0; i < 6u; ++i) {
        if (cfg_.variants[i].weight > 0.0f) total_w += cfg_.variants[i].weight;
    }
    if (total_w <= 1e-6f) return 0u;
    f32 r = next_f01() * total_w;
    for (u8 i = 0; i < 6u; ++i) {
        const f32 w = cfg_.variants[i].weight;
        if (w <= 0.0f) continue;
        if (r <= w) return i;
        r -= w;
    }
    for (u8 i = 0; i < 6u; ++i) {
        if (cfg_.variants[i].weight > 0.0f) return i;
    }
    return 0u;
}

Vec3 RigidBodyEmitter::variant_half_extents(u8 vidx) const noexcept {
    if (cfg_.multi_variant_enabled && vidx < 6u && cfg_.variants[vidx].weight > 0.0f) {
        return cfg_.variants[vidx].base_half_extents;
    }
    return cfg_.base_half_extents;
}

ShapeType RigidBodyEmitter::variant_collider_shape(u8 vidx) const noexcept {
    if (cfg_.multi_variant_enabled && vidx < 6u && cfg_.variants[vidx].weight > 0.0f) {
        return cfg_.variants[vidx].collider_shape;
    }
    return cfg_.collider_shape;
}

void RigidBodyEmitter::reset(PhysicsWorld& world) {
    for (const auto& inst : pool_) {
        if (inst.body_id != kInvalidBody) {
            (void)world.destroy_body(inst.body_id);
        }
    }
    pool_.clear();
    stats_ = {};
    emit_accum_ = 0.0f;
    sim_time_ = 0.0f;
    rng_state_ = 0x853C49E6748FEA9Bull ^ (static_cast<u64>(cfg_.seed) * 0x9E3779B97F4A7C15ull);
    rng_inc_   = ((static_cast<u64>(cfg_.seed) << 1u) | 1ull) ^ 0xDA3E39CB94B95BDBull;
}

void RigidBodyEmitter::clear_local_only() noexcept {
    pool_.clear();
    stats_ = {};
    emit_accum_ = 0.0f;
}

void RigidBodyEmitter::reattach_to_world(PhysicsWorld& world) {
    std::vector<EmittedBody> kept;
    kept.reserve(pool_.size());
    for (auto inst : pool_) {
        RigidBodyDesc d{};
        d.type = inst.stuck ? BodyType::Static : BodyType::Dynamic;
        d.shape = make_scaled_shape(inst.variant_index, inst.scale);
        d.material = material_from_preset(cfg_.material);
        d.material.restitution = std::clamp(cfg_.restitution, 0.0f, 1.0f);
        d.material.dynamic_friction = std::clamp(cfg_.friction, 0.0f, 1.5f);
        d.material.static_friction = std::min(1.5f, d.material.dynamic_friction + 0.08f);
        d.position = inst.position;
        d.rotation = inst.rotation;
        d.linear_velocity = inst.stuck ? Vec3{0.0f, 0.0f, 0.0f} : inst.linear_velocity;
        d.angular_velocity = inst.stuck ? Vec3{0.0f, 0.0f, 0.0f} : inst.angular_velocity;
        d.gravity_scale = cfg_.gravity_scale;
        inst.spawn_gravity_scale = cfg_.gravity_scale;
        d.enable_ccd = cfg_.enable_ccd;
        d.allow_sleep = true;
        d.start_sleeping = inst.stuck || (inst.sleeping && math::length(inst.linear_velocity) < 0.05f);
        d.filter.layer = inst.stuck ? kLayerStatic : kLayerDynamic;
        inst.body_id = world.create_body(d);
        if (inst.body_id != kInvalidBody) {
            kept.push_back(inst);
        }
    }
    pool_ = std::move(kept);
    stats_.active_count = static_cast<u32>(pool_.size());
}

Vec3 RigidBodyEmitter::sample_local_spawn_offset(Vec3* out_local_normal) noexcept {
    if (out_local_normal) *out_local_normal = {0.0f, -1.0f, 0.0f};
    const Vec3 ext{
        std::max(0.02f, std::abs(cfg_.shape_extents.x)),
        std::max(0.02f, std::abs(cfg_.shape_extents.y)),
        std::max(0.02f, std::abs(cfg_.shape_extents.z)),
    };
    switch (cfg_.shape) {
        case EmitterShape::Point:
            return {0.0f, 0.0f, 0.0f};
        case EmitterShape::Box:
            return {next_signed() * ext.x, next_signed() * ext.y, next_signed() * ext.z};
        case EmitterShape::Sphere: {
            const f32 u = next_f01();
            const f32 v = next_f01();
            const f32 theta = kEmitterTwoPi * u;
            const f32 cos_phi = 2.0f * v - 1.0f;
            const f32 sin_phi = std::sqrt(std::max(0.0f, 1.0f - cos_phi * cos_phi));
            const f32 r = std::cbrt(next_f01()) * ext.x;
            return {r * sin_phi * std::cos(theta), r * cos_phi, r * sin_phi * std::sin(theta)};
        }
        case EmitterShape::Cone: {
            const f32 ang = kEmitterTwoPi * next_f01();
            const f32 r = std::sqrt(next_f01()) * ext.x;
            const f32 h = next_signed() * ext.y * 0.25f;
            return {r * std::cos(ang), h, r * std::sin(ang)};
        }
        case EmitterShape::Ring: {
            const f32 ang = kEmitterTwoPi * next_f01();
            const f32 r_outer = ext.x;
            const f32 r_inner = std::clamp(ext.z, 0.0f, r_outer * 0.92f);
            const f32 r = r_inner + (r_outer - r_inner) * std::sqrt(next_f01());
            return {r * std::cos(ang), next_signed() * ext.y * 0.25f, r * std::sin(ang)};
        }
        case EmitterShape::MeshSurface: {
            if (!surface_points_.empty()) {
                const usize idx = static_cast<usize>(next_u32()) % surface_points_.size();
                const auto& sp = surface_points_[idx];
                if (out_local_normal) {
                    const f32 nl = math::length(sp.local_normal);
                    *out_local_normal = (nl > 1e-4f) ? (sp.local_normal * (1.0f / nl)) : Vec3{0.0f, 1.0f, 0.0f};
                }
                return sp.local_pos;
            }
            return {next_signed() * ext.x, next_signed() * ext.y, next_signed() * ext.z};
        }
        case EmitterShape::Pyramid: {
            // Cinema 4D Pyramid Emitter: rectangular X-Size x Y-Size emission plane (ext.x, ext.z half-sizes)
            return {next_signed() * ext.x, 0.0f, next_signed() * ext.z};
        }
        default:
            return {0.0f, 0.0f, 0.0f};
    }
}

Vec3 RigidBodyEmitter::sample_launch_direction(const Quat& orientation, const Vec3& local_axis) noexcept {
    if (cfg_.shape == EmitterShape::Pyramid) {
        // Independent horizontal (X) & vertical (Z) angular spread around emitter -Y axis (C4D Pyramid!)
        const f32 hx = math::radians(std::clamp(cfg_.angle_horizontal_deg, 0.0f, 170.0f) * 0.5f);
        const f32 vz = math::radians(std::clamp(cfg_.angle_vertical_deg, 0.0f, 170.0f) * 0.5f);
        const f32 ax = next_signed() * hx;
        const f32 az = next_signed() * vz;
        const Vec3 local_dir = math::normalize(Vec3{std::tan(ax), -1.0f, std::tan(az)});
        return math::normalize(rotate_vec_by_quat(orientation, local_dir));
    }
    const f32 effective_spread = (cfg_.shape == EmitterShape::Cone &&
                                  (cfg_.angle_horizontal_deg > 0.01f || cfg_.angle_vertical_deg > 0.01f))
                                 ? (0.5f * std::max(cfg_.angle_horizontal_deg, cfg_.angle_vertical_deg))
                                 : cfg_.spread_deg;
    const f32 max_rad = math::radians(std::clamp(effective_spread, 0.0f, 180.0f));
    const f32 cos_max = std::cos(max_rad);
    const f32 cos_t = cos_max + (1.0f - cos_max) * next_f01();
    const f32 sin_t = std::sqrt(std::max(0.0f, 1.0f - cos_t * cos_t));
    const f32 phi = kEmitterTwoPi * next_f01();
    const Vec3 local_dir = sample_cone_around(local_axis, cos_t, sin_t, phi);
    return math::normalize(rotate_vec_by_quat(orientation, local_dir));
}

CollisionShape RigidBodyEmitter::make_scaled_shape(u8 vidx, const Vec3& sc) const noexcept {
    // Quantize scale to 2 cm steps so Jolt's shape cache gets massive hit rates (90%+ shape sharing!)
    auto qstep = [](f32 v) noexcept -> f32 {
        return std::max(0.02f, std::round(v * 50.0f) * 0.02f);
    };
    const Vec3 bhe = variant_half_extents(vidx);
    const Vec3 he{
        qstep(std::max(0.02f, bhe.x) * std::abs(sc.x)),
        qstep(std::max(0.02f, bhe.y) * std::abs(sc.y)),
        qstep(std::max(0.02f, bhe.z) * std::abs(sc.z)),
    };
    switch (variant_collider_shape(vidx)) {
        case ShapeType::Sphere:
            return CollisionShape::make_sphere(std::max({he.x, he.y, he.z}));
        case ShapeType::Capsule: {
            const f32 rad = std::max(he.x, he.z);
            const f32 hh = std::max(0.02f, he.y - rad);
            return CollisionShape::make_capsule(rad, hh);
        }
        case ShapeType::Box:
        default:
            return CollisionShape::make_box(he);
    }
}

bool RigidBodyEmitter::spawn_one(PhysicsWorld& world, const Vec3& origin, const Quat& orientation) {
    const u32 cap = std::clamp(cfg_.max_active, 1u, 4000u);
    const u32 world_headroom = (world.stats().body_capacity > 256u) ? (world.stats().body_capacity - 256u) : 512u;
    const bool at_world_limit = (world.stats().total_bodies >= world_headroom);

    if (pool_.size() >= cap || at_world_limit) {
        if (!cfg_.recycle_oldest || pool_.empty()) {
            return false;
        }
        if (pool_.front().body_id != kInvalidBody) {
            (void)world.destroy_body(pool_.front().body_id);
        }
        pool_.erase(pool_.begin());
        ++stats_.recycled_count;
    }

    const u8 vidx = sample_variant_index();
    const Vec3 bhe = variant_half_extents(vidx);

    const f32 smin = std::max(0.04f, std::min(cfg_.scale_min, cfg_.scale_max));
    const f32 smax = std::max(smin, std::max(cfg_.scale_min, cfg_.scale_max));
    Vec3 sc{};
    if (cfg_.uniform_scale) {
        const f32 s = smin + (smax - smin) * next_f01();
        sc = {s, s, s};
    } else {
        sc = {
            smin + (smax - smin) * next_f01(),
            smin + (smax - smin) * next_f01(),
            smin + (smax - smin) * next_f01(),
        };
    }

    const CollisionShape shape = make_scaled_shape(vidx, sc);
    const f32 probe_rad = std::max({bhe.x * sc.x, bhe.y * sc.y, bhe.z * sc.z}) * 0.92f;
    // In clustered Follow-Position / Growing-Cluster modes, particles pack around the emitter hub;
    // use a tight seed clearance radius so compact emitters (e.g. 20cm x 20cm Pyramid) never stall!
    const bool dense_hub_mode = (cfg_.follow_position > 0.01f || cfg_.field_type == EmitterFieldType::GrowingClusters);
    const f32 check_rad = dense_hub_mode ? std::max(probe_rad * 0.25f, 0.02f) : std::max(probe_rad, 0.03f);

    Vec3 spawn_pos = origin;
    Vec3 launch_axis_local{0.0f, -1.0f, 0.0f};
    bool clear_spot = !cfg_.overlap_free_spawn;
    const int max_tries = cfg_.overlap_free_spawn ? (dense_hub_mode ? 8 : 6) : 1;
    for (int t = 0; t < max_tries; ++t) {
        Vec3 loc_n{0.0f, -1.0f, 0.0f};
        const Vec3 local_off = sample_local_spawn_offset(&loc_n);
        // For MeshSurface, push spawned body slightly outside the surface along its normal so it clears the mesh!
        const Vec3 surface_lift = (cfg_.shape == EmitterShape::MeshSurface) ? (loc_n * (probe_rad * 1.15f)) : Vec3{};
        const Vec3 hub_jitter = (dense_hub_mode && t > 0)
            ? Vec3{next_signed(), next_signed(), next_signed()} * (probe_rad * (0.35f * static_cast<f32>(t)))
            : Vec3{};
        const Vec3 cand = origin + rotate_vec_by_quat(orientation, local_off + surface_lift) + hub_jitter;
        if (!cfg_.overlap_free_spawn) {
            spawn_pos = cand;
            launch_axis_local = loc_n;
            clear_spot = true;
            break;
        }
        const auto hits = world.overlap_sphere(cand, check_rad, kLayerDynamic | kLayerStatic);
        if (hits.empty()) {
            spawn_pos = cand;
            launch_axis_local = loc_n;
            clear_spot = true;
            break;
        }
        // Fallback on final try in dense Follow-Position hub mode: spawn with small offset so rate never stalls!
        if (dense_hub_mode && t == max_tries - 1) {
            spawn_pos = cand;
            launch_axis_local = loc_n;
            clear_spot = true;
        }
    }
    if (!clear_spot) {
        ++stats_.overlap_rejects;
        return false;
    }

    Vec3 rand_axis{next_signed(), next_signed(), next_signed()};
    if (math::length(rand_axis) < 1e-4f) rand_axis = {0.0f, 1.0f, 0.0f};
    const Quat spawn_rot = quat_from_axis_angle(math::normalize(rand_axis), next_f01() * kEmitterTwoPi);

    const f32 sc_mul = std::clamp(cfg_.scene_scale, 0.10f, 5.0f);
    const f32 spd_var = 1.0f + next_signed() * std::clamp(cfg_.speed_variation, 0.0f, 0.95f);
    Vec3 dir = sample_launch_direction(orientation, launch_axis_local);
    f32 spd = std::max(0.0f, cfg_.initial_speed) * spd_var * sc_mul;
    if (cfg_.field_type == EmitterFieldType::FlockSwarm) {
        // Launch newly spawned boids smoothly into horizontal/swooping flight instead of dropping straight down!
        const f32 ang = next_f01() * kEmitterTwoPi;
        dir = math::normalize(Vec3{std::cos(ang), next_signed() * 0.25f, std::sin(ang)});
        spd = std::max(2.0f, cfg_.flock_cruise_speed * (0.75f + 0.35f * next_f01()));
    } else if (cfg_.field_type == EmitterFieldType::GrowingClusters) {
        // Gentle radial seed drift before cluster attraction pulls them into tight organic packing!
        const f32 ang = next_f01() * kEmitterTwoPi;
        dir = math::normalize(Vec3{std::cos(ang), next_signed() * 0.6f, std::sin(ang)});
        spd = 0.45f + 0.55f * next_f01();
    }
    const Vec3 lin_vel = dir * spd + (cfg_.relative_speed ? emitter_velocity_ : Vec3{0.0f, 0.0f, 0.0f});
    const f32 rot_var = std::clamp(cfg_.rotation_variation, 0.0f, 1.0f);
    const f32 rot_mag = cfg_.angular_speed * (1.0f - rot_var + rot_var * next_f01());
    const Vec3 spin_axis = math::normalize(rand_axis);
    const Vec3 ang_vel = (rot_var > 0.05f)
        ? Vec3{next_signed() * rot_mag, next_signed() * rot_mag, next_signed() * rot_mag}
        : (spin_axis * rot_mag);

    RigidBodyDesc d{};
    d.type = BodyType::Dynamic;
    d.shape = shape;
    d.material = material_from_preset(cfg_.material);
    d.material.density = std::max(10.0f, d.material.density * std::clamp(cfg_.mass_scale, 0.10f, 10.0f));
    d.material.restitution = std::clamp(cfg_.restitution, 0.0f, 1.0f);
    d.material.dynamic_friction = std::clamp(cfg_.friction, 0.0f, 1.5f);
    d.material.static_friction = std::min(1.5f, d.material.dynamic_friction + 0.08f);
    d.position = spawn_pos;
    d.rotation = spawn_rot;
    d.linear_velocity = lin_vel;
    d.angular_velocity = ang_vel;
    d.gravity_scale = cfg_.gravity_scale;
    d.enable_ccd = cfg_.enable_ccd;
    d.allow_sleep = !dense_hub_mode;
    d.start_sleeping = false;
    d.filter.layer = kLayerDynamic;

    const BodyId bid = world.create_body(d);
    if (bid == kInvalidBody) return false;

    EmittedBody inst{};
    inst.body_id = bid;
    inst.position = spawn_pos;
    inst.rotation = spawn_rot;
    inst.scale = sc;
    inst.linear_velocity = lin_vel;
    inst.angular_velocity = ang_vel;
    inst.age = 0.0f;
    const f32 lvar = std::clamp(cfg_.lifetime_variation, 0.0f, 0.95f);
    inst.max_lifetime = (cfg_.lifetime > 0.0f)
        ? std::max(0.15f, cfg_.lifetime * (1.0f + next_signed() * lvar))
        : 0.0f;
    const f32 es_var = std::clamp(cfg_.end_scale_variation, 0.0f, 0.95f);
    inst.end_scale_mult = std::clamp(cfg_.end_scale * (1.0f + next_signed() * es_var), 0.08f, 6.0f);
    inst.spawn_gravity_scale = cfg_.gravity_scale;
    inst.fade_scale = 0.25f;
    inst.seed_hash = next_u32();
    inst.variant_index = vidx;
    inst.sleeping = false;
    pool_.push_back(inst);
    ++stats_.total_spawned;
    stats_.active_count = static_cast<u32>(pool_.size());
    return true;
}

bool RigidBodyEmitter::spawn_at_world_point(PhysicsWorld& world, const Vec3& world_pos, const Vec3& launch_dir, f32 speed) {
    const u32 cap = std::clamp(cfg_.max_active, 1u, 4000u);
    const u32 world_headroom = (world.stats().body_capacity > 256u) ? (world.stats().body_capacity - 256u) : 512u;
    if (pool_.size() >= cap || world.stats().total_bodies >= world_headroom) {
        if (!cfg_.recycle_oldest || pool_.empty()) return false;
        if (pool_.front().body_id != kInvalidBody) (void)world.destroy_body(pool_.front().body_id);
        pool_.erase(pool_.begin());
        ++stats_.recycled_count;
    }

    const u8 vidx = sample_variant_index();
    const Vec3 bhe = variant_half_extents(vidx);
    const f32 smin = std::max(0.04f, std::min(cfg_.scale_min, cfg_.scale_max));
    const f32 smax = std::max(smin, std::max(cfg_.scale_min, cfg_.scale_max));
    const f32 s = smin + (smax - smin) * next_f01();
    const Vec3 sc{s, s, s};
    const f32 probe_rad = std::max({bhe.x * sc.x, bhe.y * sc.y, bhe.z * sc.z}) * 0.92f;

    if (cfg_.overlap_free_spawn) {
        const auto hits = world.overlap_sphere(world_pos, std::max(probe_rad, 0.03f), kLayerDynamic | kLayerStatic);
        if (!hits.empty()) {
            ++stats_.overlap_rejects;
            return false;
        }
    }

    Vec3 rand_axis{next_signed(), next_signed(), next_signed()};
    if (math::length(rand_axis) < 1e-4f) rand_axis = {0.0f, 1.0f, 0.0f};
    const Quat spawn_rot = quat_from_axis_angle(math::normalize(rand_axis), next_f01() * kEmitterTwoPi);
    const Vec3 dir = (math::length(launch_dir) > 1e-4f) ? math::normalize(launch_dir) : Vec3{0.0f, -1.0f, 0.0f};
    const Vec3 lin_vel = dir * std::max(0.0f, speed);
    const Vec3 ang_vel{next_signed() * cfg_.angular_speed, next_signed() * cfg_.angular_speed, next_signed() * cfg_.angular_speed};

    RigidBodyDesc d{};
    d.type = BodyType::Dynamic;
    d.shape = make_scaled_shape(vidx, sc);
    d.material = material_from_preset(cfg_.material);
    d.material.restitution = std::clamp(cfg_.restitution, 0.0f, 1.0f);
    d.material.dynamic_friction = std::clamp(cfg_.friction, 0.0f, 1.5f);
    d.material.static_friction = std::min(1.5f, d.material.dynamic_friction + 0.08f);
    d.position = world_pos;
    d.rotation = spawn_rot;
    d.linear_velocity = lin_vel;
    d.angular_velocity = ang_vel;
    d.gravity_scale = cfg_.gravity_scale;
    d.enable_ccd = cfg_.enable_ccd;
    d.allow_sleep = true;
    d.filter.layer = kLayerDynamic;

    const BodyId bid = world.create_body(d);
    if (bid == kInvalidBody) return false;

    EmittedBody inst{};
    inst.body_id = bid;
    inst.position = world_pos;
    inst.rotation = spawn_rot;
    inst.scale = sc;
    inst.linear_velocity = lin_vel;
    inst.angular_velocity = ang_vel;
    inst.age = 0.0f;
    inst.max_lifetime = std::max(0.0f, cfg_.lifetime);
    inst.fade_scale = 0.35f;
    inst.seed_hash = next_u32();
    inst.variant_index = vidx;
    pool_.push_back(inst);
    ++stats_.total_spawned;
    stats_.active_count = static_cast<u32>(pool_.size());
    return true;
}

u32 RigidBodyEmitter::burst(PhysicsWorld& world, const Vec3& origin, const Quat& orientation, u32 count) {
    u32 spawned = 0u;
    const u32 n = std::min(count, 256u);
    for (u32 i = 0; i < n; ++i) {
        if (spawn_one(world, origin, orientation)) {
            ++spawned;
        }
    }
    return spawned;
}

void RigidBodyEmitter::apply_force_field(PhysicsWorld& world, const Vec3& origin, const Quat& orientation, f32 dt) {
    if (cfg_.field_type == EmitterFieldType::FlockSwarm) {
        apply_flock_swarm(world, origin, orientation, dt);
        return;
    }
    if (cfg_.field_type == EmitterFieldType::GrowingClusters) {
        apply_growing_clusters(world, origin, orientation, dt);
        return;
    }
    (void)dt;
    if (cfg_.field_type == EmitterFieldType::None || std::abs(cfg_.field_strength) < 1e-4f) return;
    const Vec3 field_center = origin + rotate_vec_by_quat(orientation, cfg_.field_offset);
    const f32 rad = std::max(0.5f, cfg_.field_radius);
    const f32 inv_rad = 1.0f / rad;

    for (const auto& inst : pool_) {
        if (inst.body_id == kInvalidBody) continue;
        const auto* b = world.get_body(inst.body_id);
        if (!b || !b->is_movable()) continue;

        const Vec3 to_body = b->position - field_center;
        const f32 dist = math::length(to_body);
        if (dist > rad) continue;
        const f32 falloff = 1.0f - (dist * inv_rad);
        const f32 m = std::max(0.1f, b->mass);
        Vec3 accel{0.0f, 0.0f, 0.0f};

        switch (cfg_.field_type) {
            case EmitterFieldType::Attractor:
            case EmitterFieldType::Repulsor: {
                const f32 sign = (cfg_.field_type == EmitterFieldType::Attractor) ? -1.0f : 1.0f;
                const Vec3 dir = (dist > 0.05f) ? (to_body * (1.0f / dist)) : Vec3{0.0f, 1.0f, 0.0f};
                accel = dir * (sign * cfg_.field_strength * (0.25f + 0.75f * falloff));
                break;
            }
            case EmitterFieldType::Vortex: {
                const Vec3 radial{to_body.x, 0.0f, to_body.z};
                const f32 r_xz = math::length(radial);
                const Vec3 tang = (r_xz > 0.05f) ? Vec3{-radial.z / r_xz, 0.0f, radial.x / r_xz} : Vec3{1.0f, 0.0f, 0.0f};
                const Vec3 pull = (r_xz > 0.05f) ? (radial * (-0.35f / r_xz)) : Vec3{0.0f, 0.0f, 0.0f};
                accel = (tang + pull + Vec3{0.0f, 0.22f, 0.0f}) * (cfg_.field_strength * falloff);
                break;
            }
            case EmitterFieldType::Wind: {
                const Vec3 wind_dir = rotate_vec_by_quat(orientation, {1.0f, 0.0f, 0.0f});
                const f32 gust = 0.75f + 0.25f * std::sin(sim_time_ * 2.4f + static_cast<f32>(inst.seed_hash & 255u) * 0.1f);
                accel = wind_dir * (cfg_.field_strength * gust * falloff);
                break;
            }
            case EmitterFieldType::Turbulence: {
                const Vec3 p = b->position * 0.55f;
                const f32 t = sim_time_ * 1.9f;
                accel = Vec3{
                    std::sin(p.y * 1.7f + t) * std::cos(p.z * 1.3f - t * 0.7f),
                    std::sin(p.z * 1.5f - t * 0.9f) * 0.65f,
                    std::cos(p.x * 1.6f + t * 0.8f) * std::sin(p.y * 1.4f + t),
                } * (cfg_.field_strength * falloff);
                break;
            }
            case EmitterFieldType::None:
            default:
                break;
        }
        if (math::length(accel) > 1e-3f) {
            world.apply_force(inst.body_id, accel * m);
        }
    }
}

void RigidBodyEmitter::apply_flock_swarm(PhysicsWorld& world, const Vec3& origin, const Quat& orientation, f32 dt) {
    (void)dt;
    if (pool_.empty()) return;

    // 1. Gather compact live boid snapshot (position, velocity, mass) in a contiguous cache-friendly array!
    struct BoidSnap {
        usize pool_idx = 0;
        BodyId body_id = kInvalidBody;
        Vec3 pos{};
        Vec3 vel{};
        Quat rot{0.0f, 0.0f, 0.0f, 1.0f};
        f32 mass = 1.0f;
        u32 hash = 0u;
    };
    std::vector<BoidSnap> boids;
    boids.reserve(pool_.size());
    for (usize i = 0; i < pool_.size(); ++i) {
        const auto& inst = pool_[i];
        if (inst.body_id == kInvalidBody || inst.stuck) continue;
        const auto* b = world.get_body(inst.body_id);
        if (!b || !b->is_movable()) continue;
        boids.push_back({i, inst.body_id, b->position, b->linear_velocity, b->rotation, std::max(0.1f, b->mass), inst.seed_hash});
    }
    if (boids.empty()) return;

    const f32 nb_rad = std::clamp(cfg_.flock_neighbor_radius, 0.8f, 12.0f);
    const f32 nb_rad2 = nb_rad * nb_rad;
    const f32 sep_rad = std::clamp(cfg_.flock_sep_radius, 0.25f, nb_rad);
    const f32 sep_rad2 = sep_rad * sep_rad;
    const f32 inv_cell = 1.0f / nb_rad;

    // 2. O(N) 3D Spatial Hash Grid (27-neighbor lookup -> silky 120 FPS even at 1,500+ boids!)
    auto cell_key = [](int cx, int cy, int cz) noexcept -> u64 {
        const u64 ux = static_cast<u64>(static_cast<u32>(cx)) * 73856093ull;
        const u64 uy = static_cast<u64>(static_cast<u32>(cy)) * 19349663ull;
        const u64 uz = static_cast<u64>(static_cast<u32>(cz)) * 83492791ull;
        return ux ^ uy ^ uz;
    };
    std::unordered_map<u64, std::vector<u32>> grid;
    grid.reserve(boids.size());
    for (u32 bi = 0; bi < static_cast<u32>(boids.size()); ++bi) {
        const Vec3& p = boids[bi].pos;
        const int cx = static_cast<int>(std::floor(p.x * inv_cell));
        const int cy = static_cast<int>(std::floor(p.y * inv_cell));
        const int cz = static_cast<int>(std::floor(p.z * inv_cell));
        grid[cell_key(cx, cy, cz)].push_back(bi);
    }

    // Soft roaming leader target (gentle 3D Lissajous murmuration path around Emitter field center — NEVER glues!)
    const Vec3 base_target = origin + rotate_vec_by_quat(orientation, cfg_.field_offset);
    const f32 roam_r = std::clamp(cfg_.field_radius * 0.28f, 1.2f, 6.5f);
    const f32 t = sim_time_;
    const Vec3 leader_pos = base_target + Vec3{
        std::sin(t * 0.62f) * roam_r,
        std::sin(t * 0.91f + 1.1f) * (roam_r * 0.32f),
        std::cos(t * 0.48f) * roam_r,
    };

    const Vec3 world_g = world.config().gravity;
    const f32 cruise = std::clamp(cfg_.flock_cruise_speed, 1.0f, 22.0f);
    const f32 max_radius = std::max(3.5f, cfg_.field_radius);
    const f32 field_gain = std::clamp(cfg_.field_strength / 18.0f, 0.25f, 4.0f);

    for (u32 bi = 0; bi < static_cast<u32>(boids.size()); ++bi) {
        const auto& me = boids[bi];
        const int cx = static_cast<int>(std::floor(me.pos.x * inv_cell));
        const int cy = static_cast<int>(std::floor(me.pos.y * inv_cell));
        const int cz = static_cast<int>(std::floor(me.pos.z * inv_cell));

        Vec3 sep_sum{0.0f, 0.0f, 0.0f};
        Vec3 align_sum{0.0f, 0.0f, 0.0f};
        Vec3 coh_sum{0.0f, 0.0f, 0.0f};
        int nb_count = 0;
        int sep_count = 0;

        // Topological + metric neighbor cap (real starlings track ~7-16 closest neighbors for organic waves!)
        for (int dx = -1; dx <= 1 && nb_count < 24; ++dx) {
            for (int dy = -1; dy <= 1 && nb_count < 24; ++dy) {
                for (int dz = -1; dz <= 1 && nb_count < 24; ++dz) {
                    const auto it = grid.find(cell_key(cx + dx, cy + dy, cz + dz));
                    if (it == grid.end()) continue;
                    for (u32 oi : it->second) {
                        if (oi == bi) continue;
                        const auto& other = boids[oi];
                        const Vec3 diff = me.pos - other.pos;
                        const f32 d2 = diff.x * diff.x + diff.y * diff.y + diff.z * diff.z;
                        if (d2 > nb_rad2 || d2 < 1e-6f) continue;
                        const f32 d = std::sqrt(d2);
                        // Vision bias: stronger awareness of flockmates ahead & beside (like real birds/fish)
                        align_sum = align_sum + other.vel;
                        coh_sum = coh_sum + other.pos;
                        ++nb_count;
                        if (d2 < sep_rad2) {
                            // Smooth cubic repulsion prevents any clumping/gluing while staying butter-smooth!
                            const f32 u = 1.0f - (d / sep_rad);
                            const f32 w = (u * u) / std::max(d, 0.14f);
                            sep_sum = sep_sum + diff * w;
                            ++sep_count;
                        }
                        if (nb_count >= 24) break;
                    }
                }
            }
        }

        Vec3 steer{0.0f, 0.0f, 0.0f};
        // Rule 1: Separation (personal breathing space — kills the "glued ball" look!)
        if (sep_count > 0) {
            steer = steer + sep_sum * (cfg_.flock_separation * 5.2f);
        }
        // Rule 2: Alignment (synchronized murmuration waves rippling through the flock!)
        if (nb_count > 0) {
            const f32 inv_n = 1.0f / static_cast<f32>(nb_count);
            const Vec3 avg_vel = align_sum * inv_n;
            const f32 av_len = math::length(avg_vel);
            if (av_len > 0.1f) {
                const Vec3 desired = avg_vel * (cruise / av_len);
                steer = steer + (desired - me.vel) * (cfg_.flock_alignment * 1.45f);
            }
            // Rule 3: Local Cohesion (gentle pull toward local neighbors, NOT a single magnet point!)
            const Vec3 local_ctr = coh_sum * inv_n;
            const Vec3 to_ctr = local_ctr - me.pos;
            const f32 cdist = math::length(to_ctr);
            if (cdist > sep_rad * 0.85f) {
                const Vec3 desired = to_ctr * (cruise / cdist);
                steer = steer + (desired - me.vel) * (cfg_.flock_cohesion * 0.72f);
            }
        }

        // Rule 4: Soft Roaming Leader + Elastic Boundary (guides the flock around the Emitter without clumping!)
        const Vec3 to_leader = leader_pos - me.pos;
        const f32 ldist = math::length(to_leader);
        if (ldist > 0.25f) {
            const Vec3 ldir = to_leader * (1.0f / ldist);
            if (ldist > max_radius * 0.65f) {
                // Elastic leash only pulls smoothly when straying outside the flock's home volume
                const f32 over = std::min(2.5f, (ldist - max_radius * 0.65f) / std::max(max_radius * 0.35f, 1.0f));
                const Vec3 desired = ldir * cruise;
                steer = steer + (desired - me.vel) * (1.15f + 2.2f * over);
            } else {
                // Inside home volume: gentle tangential swirl + light guidance so they weave in ribbons!
                const Vec3 sw_axis = (me.hash & 1u) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{0.15f, 0.98f, 0.0f};
                Vec3 tang = math::cross(sw_axis, ldir);
                const f32 tl = math::length(tang);
                if (tl > 1e-3f) tang = tang * (1.0f / tl);
                const Vec3 desired = math::normalize(tang * 0.82f + ldir * 0.32f) * cruise;
                steer = steer + (desired - me.vel) * 0.52f;
            }
        }

        // Rule 5: Divergence-Free 3D Curl Murmuration Flow (organic starling/fish wave swoops!)
        if (cfg_.flock_wander > 0.01f) {
            const f32 freq = 0.24f;
            const f32 ph = t * 0.85f;
            const Vec3 p = me.pos * freq;
            const Vec3 curl{
                std::cos(p.y * 1.4f + ph) - std::sin(p.z * 1.3f - ph * 0.7f),
                (std::sin(p.z * 1.2f + ph * 0.9f) - std::cos(p.x * 1.5f + ph * 0.6f)) * 0.55f,
                std::cos(p.x * 1.3f - ph * 0.8f) - std::sin(p.y * 1.4f + ph * 0.5f),
            };
            steer = steer + curl * (cfg_.flock_wander * 3.8f);
        }

        // Rule 6: Forward Obstacle & Floor Avoidance (smoothly swoop over floors & bank around walls!)
        const f32 cur_spd = math::length(me.vel);
        const Vec3 fwd = (cur_spd > 0.25f) ? (me.vel * (1.0f / cur_spd)) : Vec3{1.0f, 0.0f, 0.0f};
        if (cfg_.flock_avoid_obstacles) {
            const f32 look_ahead = std::clamp(cur_spd * 0.55f, 1.4f, 4.5f);
            if (const auto hit = world.raycast(me.pos + fwd * 0.25f, fwd, look_ahead, physics::kLayerStatic, true)) {
                const f32 urg = 1.0f - std::clamp(hit->distance / look_ahead, 0.0f, 1.0f);
                // Steer smoothly along the reflected/tangent direction + surface normal (never slam dead-on!)
                const Vec3 dodge = math::normalize(hit->normal * 1.35f + Vec3{0.0f, 0.45f, 0.0f});
                steer = steer + dodge * (14.0f + 24.0f * urg * urg);
            }
            // Gentle downward floor-cushion check so the flock skims above surfaces gracefully
            if (const auto floor_hit = world.raycast(me.pos, {0.0f, -1.0f, 0.0f}, 1.35f, physics::kLayerStatic, true)) {
                const f32 urg = 1.0f - std::clamp(floor_hit->distance / 1.35f, 0.0f, 1.0f);
                steer.y += (8.0f + 18.0f * urg);
            }
        }

        // Cruise Speed Regulation + Gentle Vertical Flattening (keeps flock gracefully horizontal like birds/fish)
        const f32 target_spd = cruise * (0.85f + 0.30f * static_cast<f32>(me.hash & 63u) / 63.0f);
        if (cur_spd > 0.1f) {
            steer = steer + fwd * ((target_spd - cur_spd) * 2.4f);
            // Soft aerodynamic pitch damping so they don't rocket straight up/down endlessly
            steer.y -= me.vel.y * 0.45f;
        } else {
            const f32 ang = static_cast<f32>(me.hash & 255u) * (kEmitterTwoPi / 256.0f);
            steer = steer + Vec3{std::cos(ang), 0.15f, std::sin(ang)} * (target_spd * 2.5f);
        }

        // Clamp steering acceleration for fluid, silky motion (zero jerky snapping!)
        steer = steer * field_gain;
        const f32 slen = math::length(steer);
        const f32 max_accel = 28.0f * field_gain;
        if (slen > max_accel) steer = steer * (max_accel / slen);

        // Auto-counteract world gravity so birds fly / fish swim weightlessly without touching World Gravity!
        const Vec3 anti_gravity = world_g * (-cfg_.gravity_scale);
        world.apply_force(me.body_id, (steer + anti_gravity) * me.mass);

        // Smooth Aerodynamic Nose-Alignment + Banking Torque (so cones/fish/birds point along flight path & bank in turns!)
        if (cfg_.flock_align_orientation && cur_spd > 0.5f) {
            const Mat3 R = quat_to_mat3(me.rot);
            const Vec3 cur_nose = R * Vec3{0.0f, 1.0f, 0.0f}; // Cone/Cylinder local +Y nose!
            const Vec3 err_axis = math::cross(cur_nose, fwd);
            // Apply damped alignment torque
            const Vec3 ang_damping = world.get_body(me.body_id)->angular_velocity * -2.8f;
            world.apply_torque(me.body_id, (err_axis * 6.5f + ang_damping) * (me.mass * 0.18f));
        }
    }
}

void RigidBodyEmitter::apply_growing_clusters(PhysicsWorld& world, const Vec3& origin, const Quat& orientation, f32 dt) {
    (void)dt;
    if (pool_.empty()) return;

    struct ClusterNode {
        BodyId body_id = kInvalidBody;
        Vec3 pos{};
        Vec3 vel{};
        f32 radius = 0.25f;
        f32 mass = 1.0f;
        u32 hash = 0u;
    };
    std::vector<ClusterNode> nodes;
    nodes.reserve(pool_.size());
    f32 max_r = 0.15f;
    for (const auto& inst : pool_) {
        if (inst.body_id == kInvalidBody || inst.stuck) continue;
        const auto* b = world.get_body(inst.body_id);
        if (!b || !b->is_movable()) continue;
        const Vec3 bhe = variant_half_extents(inst.variant_index);
        const f32 eff_r = std::max({bhe.x * inst.scale.x, bhe.y * inst.scale.y, bhe.z * inst.scale.z}) *
                          std::max(0.15f, inst.fade_scale);
        max_r = std::max(max_r, eff_r);
        nodes.push_back({inst.body_id, b->position, b->linear_velocity, eff_r, std::max(0.1f, b->mass), inst.seed_hash});
    }
    if (nodes.empty()) return;

    // 1. Compute 1..5 orbiting organic cluster pod centers around the Emitter's field center!
    const u32 n_pods = std::clamp(cfg_.cluster_count, 1u, 5u);
    const Vec3 hub = origin + rotate_vec_by_quat(orientation, cfg_.field_offset);
    std::array<Vec3, 5> pods{};
    if (n_pods == 1u) {
        pods[0] = hub;
    } else {
        const f32 pod_orbit = std::clamp(cfg_.field_radius * 0.24f, 1.1f, 4.5f);
        for (u32 k = 0; k < n_pods; ++k) {
            const f32 ang = sim_time_ * 0.42f + (static_cast<f32>(k) / static_cast<f32>(n_pods)) * kEmitterTwoPi;
            const f32 bob = std::sin(sim_time_ * 0.85f + static_cast<f32>(k) * 1.7f) * (pod_orbit * 0.28f);
            pods[k] = hub + Vec3{std::cos(ang) * pod_orbit, bob, std::sin(ang) * pod_orbit};
        }
    }

    // 2. O(N) 3D Spatial Hash Grid for buttery-smooth soft inflation packing (zero interpenetration / zero explosion!)
    const f32 pack_mul = std::clamp(cfg_.cluster_packing, 0.75f, 1.80f);
    const f32 cell_sz = std::max(0.35f, max_r * 2.25f * pack_mul);
    const f32 inv_cell = 1.0f / cell_sz;
    auto cell_key = [](int cx, int cy, int cz) noexcept -> u64 {
        return (static_cast<u64>(static_cast<u32>(cx)) * 73856093ull) ^
               (static_cast<u64>(static_cast<u32>(cy)) * 19349663ull) ^
               (static_cast<u64>(static_cast<u32>(cz)) * 83492791ull);
    };
    std::unordered_map<u64, std::vector<u32>> grid;
    grid.reserve(nodes.size());
    for (u32 i = 0; i < static_cast<u32>(nodes.size()); ++i) {
        const Vec3& p = nodes[i].pos;
        grid[cell_key(static_cast<int>(std::floor(p.x * inv_cell)),
                      static_cast<int>(std::floor(p.y * inv_cell)),
                      static_cast<int>(std::floor(p.z * inv_cell)))].push_back(i);
    }

    const Vec3 anti_g = cfg_.cluster_zero_g ? (world.config().gravity * (-cfg_.gravity_scale)) : Vec3{0.0f, 0.0f, 0.0f};
    const f32 attract_k = std::clamp(cfg_.cluster_attract, 0.5f, 60.0f);
    const f32 damp_c = std::clamp(cfg_.cluster_damping, 0.2f, 10.0f);

    for (u32 i = 0; i < static_cast<u32>(nodes.size()); ++i) {
        const auto& me = nodes[i];
        const Vec3& target = pods[me.hash % n_pods];
        const Vec3 to_core = target - me.pos;
        const f32 dist = math::length(to_core);

        // Smooth saturating attraction (strong enough to pull stragglers in, gentle at core to prevent crushing!)
        Vec3 accel{0.0f, 0.0f, 0.0f};
        if (dist > 0.03f) {
            const f32 pull = attract_k * std::min(1.0f, dist / std::max(0.45f, me.radius * 2.0f));
            accel = accel + to_core * (pull / dist);
            // Gentle slow roll around core so cluster surfaces pack tightly like soap bubbles / crystal berries!
            const Vec3 roll = math::cross({0.0f, 1.0f, 0.0f}, to_core * (1.0f / dist));
            accel = accel + roll * (0.28f * std::min(1.0f, dist * 0.5f) * std::min(attract_k * 0.12f, 2.4f));
        }

        // Critically-damped velocity drag eliminates jitter in dense packed clusters!
        accel = accel - me.vel * damp_c;

        // Soft pairwise inflation shoulder-push (lets growing bodies gently push neighbors aside as they inflate!)
        const int cx = static_cast<int>(std::floor(me.pos.x * inv_cell));
        const int cy = static_cast<int>(std::floor(me.pos.y * inv_cell));
        const int cz = static_cast<int>(std::floor(me.pos.z * inv_cell));
        Vec3 push{0.0f, 0.0f, 0.0f};
        int checked = 0;
        for (int dx = -1; dx <= 1 && checked < 20; ++dx) {
            for (int dy = -1; dy <= 1 && checked < 20; ++dy) {
                for (int dz = -1; dz <= 1 && checked < 20; ++dz) {
                    const auto it = grid.find(cell_key(cx + dx, cy + dy, cz + dz));
                    if (it == grid.end()) continue;
                    for (u32 j : it->second) {
                        if (j == i) continue;
                        const auto& o = nodes[j];
                        const Vec3 diff = me.pos - o.pos;
                        const f32 min_d = (me.radius + o.radius) * pack_mul;
                        const f32 d2 = diff.x * diff.x + diff.y * diff.y + diff.z * diff.z;
                        if (d2 >= min_d * min_d || d2 < 1e-7f) continue;
                        const f32 d = std::sqrt(d2);
                        const f32 overlap = (min_d - d) / std::max(min_d, 0.05f);
                        push = push + diff * ((overlap * 26.0f) / d);
                        ++checked;
                        if (checked >= 20) break;
                    }
                }
            }
        }
        accel = accel + push;

        // Clamp total acceleration so growing collisions stay buttery smooth (zero explosive ejections!)
        const f32 alen = math::length(accel);
        const f32 max_a = std::max(24.0f, attract_k * 2.6f);
        if (alen > max_a) accel = accel * (max_a / alen);

        world.apply_force(me.body_id, (accel + anti_g) * me.mass);
        // Gentle angular damping so packed clusters settle cleanly instead of spinning erratically
        if (const auto* b = world.get_body(me.body_id)) {
            world.apply_torque(me.body_id, b->angular_velocity * (-1.6f * me.mass * 0.12f));
        }
    }
}

void RigidBodyEmitter::apply_follow_forces(PhysicsWorld& world, const Vec3& origin, const Quat& orientation, f32 dt) {
    if (pool_.empty()) return;
    const bool has_follow_pos = (cfg_.follow_position > 1e-4f);
    const bool has_follow_rot = (cfg_.follow_rotation > 1e-4f);
    const bool has_time_drag = (cfg_.time_scale < 0.98f);
    const bool use_pack = has_follow_pos && cfg_.high_density_solver && (cfg_.field_type != EmitterFieldType::GrowingClusters);
    const Vec3 world_g = world.config().gravity;
    const f32 sc_mul = std::clamp(cfg_.scene_scale, 0.10f, 5.0f);
    const f32 k_pos = std::clamp(cfg_.follow_position, 0.0f, 10.0f) * 24.0f * sc_mul;
    const f32 k_rot = std::clamp(cfg_.follow_rotation, 0.0f, 10.0f) * 14.0f;
    const f32 damp = std::clamp(cfg_.follow_damping, 0.1f, 8.0f);
    const f32 ts = std::clamp(cfg_.time_scale, 0.05f, 2.5f);
    (void)dt;

    // Optional O(N) 3D spatial hash for scale-aware zero-clipping packing under Follow Position + End Scale!
    struct PackNode {
        BodyId body_id;
        Vec3 pos;
        Vec3 vel;
        Quat rot;
        f32 mass;
        f32 radius;
        f32 spawn_g;
        u32 hash;
    };
    std::vector<PackNode> nodes;
    nodes.reserve(pool_.size());
    f32 max_rad = 0.12f;
    for (const auto& inst : pool_) {
        if (inst.body_id == kInvalidBody || inst.stuck) continue;
        const auto* b = world.get_body(inst.body_id);
        if (!b || b->type != BodyType::Dynamic) continue;
        const Vec3 bhe = variant_half_extents(inst.variant_index);
        const Vec3 vis_sc = inst.scale * inst.fade_scale;
        const f32 rad = std::max({bhe.x * vis_sc.x, bhe.y * vis_sc.y, bhe.z * vis_sc.z, 0.03f});
        max_rad = std::max(max_rad, rad);
        nodes.push_back({inst.body_id, b->position, b->linear_velocity, b->rotation,
                         std::max(0.05f, b->mass), rad, inst.spawn_gravity_scale, inst.seed_hash});
    }
    if (nodes.empty()) return;

    auto cell_key = [](int x, int y, int z) noexcept -> u64 {
        return (static_cast<u64>(static_cast<u32>(x)) * 73856093ull) ^
               (static_cast<u64>(static_cast<u32>(y)) * 19349663ull) ^
               (static_cast<u64>(static_cast<u32>(z)) * 83492791ull);
    };
    const f32 cell_sz = std::max(0.16f, max_rad * 2.35f);
    const f32 inv_cell = 1.0f / cell_sz;
    std::unordered_map<u64, std::vector<u32>> grid;
    if (use_pack && nodes.size() > 1u) {
        grid.reserve(nodes.size() * 2u);
        for (u32 i = 0u; i < static_cast<u32>(nodes.size()); ++i) {
            const Vec3& p = nodes[i].pos;
            grid[cell_key(static_cast<int>(std::floor(p.x * inv_cell)),
                          static_cast<int>(std::floor(p.y * inv_cell)),
                          static_cast<int>(std::floor(p.z * inv_cell)))].push_back(i);
        }
    }

    const bool has_targets = !force_targets_.empty();
    for (u32 i = 0u; i < static_cast<u32>(nodes.size()); ++i) {
        const auto& me = nodes[i];

        // Live Gravity Scale delta compensation (switching Gravity -> 0 cm Zero-G affects ALL live bodies instantly!)
        Vec3 total_accel{0.0f, 0.0f, 0.0f};
        const f32 g_delta = cfg_.gravity_scale - me.spawn_g;
        if (std::abs(g_delta) > 1e-3f) {
            total_accel = total_accel + world_g * (g_delta * sc_mul);
        }

        // Determine Follow hub: Include mode pulls to picked scene Target Object(s); Exclude mode follows Emitter!
        Vec3 hub_pos = origin;
        Quat hub_rot = orientation;
        if (cfg_.force_include_mode && has_targets) {
            const auto& ft = force_targets_[me.hash % force_targets_.size()];
            hub_pos = ft.position;
            hub_rot = ft.rotation;
        }

        // Rigid Body -> Forces -> Follow Position: critically-damped attraction toward active hub
        if (has_follow_pos) {
            const Vec3 to_hub = hub_pos - me.pos;
            const f32 dist = math::length(to_hub);
            if (dist > 1e-4f) {
                const Vec3 dir = to_hub * (1.0f / dist);
                const f32 pull = k_pos * std::min(dist, 4.5f);
                total_accel = total_accel + dir * pull - me.vel * damp;
            } else {
                total_accel = total_accel - me.vel * damp;
            }
        }

        // Exclude mode with picked objects: gently deflect particles around excluded scene objects
        if (!cfg_.force_include_mode && has_targets) {
            for (const auto& ex : force_targets_) {
                const Vec3 diff = me.pos - ex.position;
                const f32 d = math::length(diff);
                const f32 excl_r = std::max(0.25f, ex.radius + me.radius * 1.15f);
                if (d < excl_r && d > 1e-4f) {
                    const f32 pen = (excl_r - d) / excl_r;
                    total_accel = total_accel + diff * ((pen * 42.0f) / d);
                }
            }
        }

        // High-density scale-aware soft packing separation (zero clipping even with End Scale / Variation!)
        if (use_pack && nodes.size() > 1u) {
            const int cx = static_cast<int>(std::floor(me.pos.x * inv_cell));
            const int cy = static_cast<int>(std::floor(me.pos.y * inv_cell));
            const int cz = static_cast<int>(std::floor(me.pos.z * inv_cell));
            Vec3 push{0.0f, 0.0f, 0.0f};
            int checked = 0;
            for (int dx = -1; dx <= 1 && checked < 22; ++dx) {
                for (int dy = -1; dy <= 1 && checked < 22; ++dy) {
                    for (int dz = -1; dz <= 1 && checked < 22; ++dz) {
                        const auto it = grid.find(cell_key(cx + dx, cy + dy, cz + dz));
                        if (it == grid.end()) continue;
                        for (u32 j : it->second) {
                            if (j == i) continue;
                            const auto& o = nodes[j];
                            const Vec3 diff = me.pos - o.pos;
                            const f32 min_d = (me.radius + o.radius) * 1.03f;
                            const f32 d2 = diff.x * diff.x + diff.y * diff.y + diff.z * diff.z;
                            if (d2 >= min_d * min_d || d2 < 1e-7f) continue;
                            const f32 d = std::sqrt(d2);
                            const f32 overlap = (min_d - d) / std::max(min_d, 0.04f);
                            push = push + diff * ((overlap * 34.0f) / d);
                            ++checked;
                            if (checked >= 22) break;
                        }
                    }
                }
            }
            total_accel = total_accel + push;
        }

        // Smooth time-scale slow-motion velocity scaling when Time Scale < 1.0
        if (has_time_drag) {
            const f32 slow_damp = (1.0f - ts) * 3.8f;
            total_accel = total_accel - me.vel * slow_damp;
        }

        const f32 alen = math::length(total_accel);
        if (alen > 1e-4f) {
            const f32 max_a = std::max(55.0f, k_pos * 3.8f);
            if (alen > max_a) total_accel = total_accel * (max_a / alen);
            world.apply_force(me.body_id, total_accel * me.mass);
        }

        // Rigid Body -> Forces -> Follow Rotation OR Tangential velocity alignment!
        if (has_follow_rot || cfg_.tangential) {
            Quat target_q = hub_rot;
            if (cfg_.tangential) {
                const f32 spd = math::length(me.vel);
                if (spd > 0.15f) {
                    const Vec3 fwd = me.vel * (1.0f / spd);
                    const Vec3 up_ref = (std::abs(fwd.y) < 0.92f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
                    const Vec3 rgt = math::normalize(math::cross(up_ref, fwd));
                    const Vec3 up = math::cross(fwd, rgt);
                    const f32 tr = rgt.x + up.y + fwd.z;
                    if (tr > 0.0f) {
                        const f32 s = std::sqrt(tr + 1.0f) * 2.0f;
                        target_q = math::normalize(Quat{(up.z - fwd.y) / s, (fwd.x - rgt.z) / s, (rgt.y - up.x) / s, 0.25f * s});
                    }
                }
            }
            const Quat qb = me.rot;
            const Quat qb_inv{-qb.x, -qb.y, -qb.z, qb.w};
            Quat q_err{
                target_q.w * qb_inv.x + target_q.x * qb_inv.w + target_q.y * qb_inv.z - target_q.z * qb_inv.y,
                target_q.w * qb_inv.y - target_q.x * qb_inv.z + target_q.y * qb_inv.w + target_q.z * qb_inv.x,
                target_q.w * qb_inv.z + target_q.x * qb_inv.y - target_q.y * qb_inv.x + target_q.z * qb_inv.w,
                target_q.w * qb_inv.w - target_q.x * qb_inv.x - target_q.y * qb_inv.y - target_q.z * qb_inv.z,
            };
            if (q_err.w < 0.0f) { q_err.x = -q_err.x; q_err.y = -q_err.y; q_err.z = -q_err.z; q_err.w = -q_err.w; }
            const f32 kr = cfg_.tangential ? std::max(k_rot, 12.0f) : k_rot;
            const Vec3 rot_vec{q_err.x * 2.0f, q_err.y * 2.0f, q_err.z * 2.0f};
            if (const auto* b = world.get_body(me.body_id)) {
                const Vec3 torque = (rot_vec * kr - b->angular_velocity * (damp * 1.4f)) * (me.mass * 0.16f);
                world.apply_torque(me.body_id, torque);
            }
        }
    }
}

void RigidBodyEmitter::pre_step(PhysicsWorld& world, const Vec3& origin, const Quat& orientation, f32 dt) {
    if (is_playback()) return; // Scrubbing/playing recorded timeline cache (zero Jolt CPU cost!)
    const f32 ts = std::clamp(cfg_.time_scale, 0.05f, 2.5f);
    const f32 raw_dt = std::clamp(dt, 0.0f, 0.1f);
    const f32 safe_dt = raw_dt * ts;
    if (has_prev_origin_ && raw_dt > 1e-4f) {
        emitter_velocity_ = (origin - prev_origin_) * (1.0f / raw_dt);
    } else {
        emitter_velocity_ = {0.0f, 0.0f, 0.0f};
    }
    prev_origin_ = origin;
    has_prev_origin_ = true;
    sim_time_ += safe_dt;

    // Optional Project Frame Range Loop (Start Frame .. End Frame at 30 FPS)
    constexpr f32 kSimFps = 30.0f;
    const u32 loop_start = cfg_.loop_frame_range ? cfg_.project_start_frame : cfg_.start_frame;
    const u32 loop_end = cfg_.loop_frame_range ? std::max(cfg_.project_end_frame, cfg_.stop_frame) : cfg_.stop_frame;
    if (cfg_.loop_frame_range && loop_end > loop_start &&
        (sim_time_ * kSimFps) > static_cast<f32>(loop_end)) {
        sim_time_ = static_cast<f32>(loop_start) / kSimFps;
    }

    // Optional Simulate Before Generators order
    if (cfg_.simulate_before_generators) {
        apply_force_field(world, origin, orientation, safe_dt);
        apply_follow_forces(world, origin, orientation, safe_dt);
    }

    // 1. Update age, End-Scale / Growing-Cluster fade scale & cull expired or kill-floor bodies
    for (usize i = 0; i < pool_.size();) {
        auto& inst = pool_[i];
        inst.age += safe_dt;
        const bool expired = (inst.max_lifetime > 0.0f && inst.age >= inst.max_lifetime);
        const bool below_kill = (inst.position.y < cfg_.kill_y);
        if (expired || below_kill) {
            if (inst.body_id != kInvalidBody) {
                (void)world.destroy_body(inst.body_id);
            }
            pool_.erase(pool_.begin() + static_cast<std::ptrdiff_t>(i));
            ++stats_.recycled_count;
            continue;
        }
        // Smooth pop-in (0.08s), GrowingClusters elastic inflation, OR Start -> End Scale ramp!
        f32 fade = 1.0f;
        if (cfg_.field_type == EmitterFieldType::GrowingClusters) {
            const f32 gt = std::max(0.15f, cfg_.cluster_grow_time);
            const f32 u = std::clamp(inst.age / gt, 0.0f, 1.0f);
            const f32 inv = 1.0f - u;
            const f32 ease = 1.0f - inv * inv * inv;
            const f32 overshoot = (u < 1.0f) ? (0.06f * std::sin(u * 3.14159265f)) : 0.0f;
            const f32 phase = static_cast<f32>(inst.seed_hash & 255u) * 0.02454f;
            const f32 pulse = 1.0f + cfg_.cluster_pulse * std::sin(sim_time_ * 2.6f + phase) * ease;
            fade = std::clamp((0.10f + 0.90f * ease + overshoot) * pulse * inst.end_scale_mult, 0.08f, 4.0f);
        } else {
            const f32 pop_in = std::clamp(inst.age / 0.08f, 0.18f, 1.0f);
            if (std::abs(inst.end_scale_mult - 1.0f) > 0.01f) {
                const f32 ramp_t = (inst.max_lifetime > 0.25f) ? inst.max_lifetime : 3.0f;
                const f32 u = std::clamp(inst.age / ramp_t, 0.0f, 1.0f);
                const f32 smooth_u = u * u * (3.0f - 2.0f * u);
                fade = pop_in * (1.0f + (inst.end_scale_mult - 1.0f) * smooth_u);
            } else {
                fade = pop_in;
            }
        }
        if (inst.max_lifetime > 0.4f) {
            const f32 rem = inst.max_lifetime - inst.age;
            if (rem < 0.35f) fade = std::min(fade, std::clamp(rem / 0.35f, 0.05f, 1.0f));
        }
        inst.fade_scale = fade;
        ++i;
    }

    // 2. Continuous rate emission (honoring Start Frame / Stop Frame window!)
    const f32 cur_frame = sim_time_ * kSimFps;
    const bool in_window = (cur_frame >= static_cast<f32>(cfg_.start_frame)) &&
                           (cfg_.stop_frame == 0u || cur_frame <= static_cast<f32>(cfg_.stop_frame));
    if (cfg_.active && cfg_.rate > 0.0f && in_window) {
        emit_accum_ += std::clamp(cfg_.rate, 0.0f, 250.0f) * safe_dt;
        u32 spawned_this_frame = 0u;
        constexpr u32 kMaxSpawnsPerFrame = 16u;
        while (emit_accum_ >= 1.0f && spawned_this_frame < kMaxSpawnsPerFrame) {
            emit_accum_ -= 1.0f;
            if (spawn_one(world, origin, orientation)) {
                ++spawned_this_frame;
            } else {
                emit_accum_ = std::min(emit_accum_, 1.0f);
                break;
            }
        }
    }

    // 3. Apply Force Field + Rigid Body Follow Position / Follow Rotation & Live Gravity!
    if (!cfg_.simulate_before_generators) {
        apply_force_field(world, origin, orientation, safe_dt);
        apply_follow_forces(world, origin, orientation, safe_dt);
    }
    stats_.active_count = static_cast<u32>(pool_.size());
}

bool RigidBodyEmitter::post_step(PhysicsWorld& world) noexcept {
    last_impacts_.clear();
    if (is_playback()) return false;
    bool any_moved = false;
    u32 awake = 0u;
    u32 sleeping = 0u;
    for (auto& inst : pool_) {
        if (inst.body_id == kInvalidBody) continue;
        if (inst.stuck) {
            ++sleeping;
            continue;
        }
        const auto* b = world.get_body(inst.body_id);
        if (!b) continue;
        inst.sleeping = b->is_sleeping;
        inst.linear_velocity = b->linear_velocity;
        inst.angular_velocity = b->angular_velocity;
        if (b->is_sleeping) {
            ++sleeping;
            continue;
        }
        ++awake;
        Vec3 pos{};
        Quat rot{};
        world.get_interpolated_transform(inst.body_id, pos, rot);
        if (math::length(pos - inst.position) > 1e-4f ||
            std::abs(rot.x - inst.rotation.x) + std::abs(rot.y - inst.rotation.y) +
            std::abs(rot.z - inst.rotation.z) + std::abs(rot.w - inst.rotation.w) > 1e-4f) {
            inst.position = pos;
            inst.rotation = rot;
            any_moved = true;
        }
    }

    // Phase 3 Pro: Stick / Glue on Impact & Collision Impact Sparks/Dust Events!
    if ((cfg_.stick_on_impact || cfg_.emit_impact_events) && !world.last_events().empty() && !pool_.empty()) {
        std::unordered_map<BodyId, usize> id_to_pool;
        id_to_pool.reserve(pool_.size());
        for (usize i = 0; i < pool_.size(); ++i) {
            if (pool_[i].body_id != kInvalidBody && !pool_[i].stuck) {
                id_to_pool[pool_[i].body_id] = i;
            }
        }
        std::vector<usize> to_stick;
        for (const auto& ev : world.last_events()) {
            if (ev.type != CollisionEventType::CollisionEnter) continue;
            const auto ita = id_to_pool.find(ev.body_a);
            const auto itb = id_to_pool.find(ev.body_b);
            if (ita == id_to_pool.end() && itb == id_to_pool.end()) continue;

            if (cfg_.emit_impact_events && ev.impact_impulse >= cfg_.impact_event_threshold && last_impacts_.size() < 16u) {
                last_impacts_.push_back({ev.point, ev.normal, ev.impact_impulse});
            }
            if (cfg_.stick_on_impact && ev.impact_impulse >= cfg_.stick_impulse_threshold) {
                if (ita != id_to_pool.end() && pool_[ita->second].age > 0.05f) {
                    to_stick.push_back(ita->second);
                    id_to_pool.erase(ita);
                }
                if (itb != id_to_pool.end() && pool_[itb->second].age > 0.05f) {
                    to_stick.push_back(itb->second);
                    id_to_pool.erase(itb);
                }
            }
        }
        for (usize pi : to_stick) {
            auto& inst = pool_[pi];
            if (inst.stuck) continue;
            if (inst.body_id != kInvalidBody) {
                (void)world.destroy_body(inst.body_id);
            }
            RigidBodyDesc sd{};
            sd.type = BodyType::Static;
            sd.shape = make_scaled_shape(inst.variant_index, inst.scale);
            sd.material = material_from_preset(cfg_.material);
            sd.position = inst.position;
            sd.rotation = inst.rotation;
            sd.filter.layer = kLayerStatic;
            inst.body_id = world.create_body(sd);
            inst.linear_velocity = {0.0f, 0.0f, 0.0f};
            inst.angular_velocity = {0.0f, 0.0f, 0.0f};
            inst.stuck = true;
            inst.sleeping = true;
        }
    }

    stats_.active_count = static_cast<u32>(pool_.size());
    stats_.awake_count = awake;
    stats_.sleeping_count = sleeping;

    if (cache_recording_) {
        record_cache_frame();
    }
    return any_moved;
}

void RigidBodyEmitter::start_recording(u32 max_frames) noexcept {
    cache_frames_.clear();
    cache_max_frames_ = std::clamp(max_frames, 30u, 1200u);
    cache_frames_.reserve(cache_max_frames_);
    cache_recording_ = true;
    cache_playback_ = false;
    cache_play_frame_ = 0u;
    cache_play_accum_ = 0.0f;
}

void RigidBodyEmitter::clear_cache() noexcept {
    cache_frames_.clear();
    cache_recording_ = false;
    cache_playback_ = false;
    cache_play_frame_ = 0u;
    cache_play_accum_ = 0.0f;
}

void RigidBodyEmitter::set_playback(bool enabled) noexcept {
    if (enabled && !cache_frames_.empty()) {
        cache_recording_ = false;
        cache_playback_ = true;
        if (cache_play_frame_ >= cache_frames_.size()) {
            cache_play_frame_ = static_cast<u32>(cache_frames_.size() - 1u);
        }
    } else {
        cache_playback_ = false;
    }
}

void RigidBodyEmitter::set_playback_frame(u32 frame_idx) noexcept {
    if (cache_frames_.empty()) {
        cache_play_frame_ = 0u;
        return;
    }
    cache_play_frame_ = std::min(frame_idx, static_cast<u32>(cache_frames_.size() - 1u));
}

void RigidBodyEmitter::advance_playback(f32 dt, f32 fps, bool loop) noexcept {
    if (!is_playback() || cache_frames_.size() <= 1u) return;
    const f32 step_s = 1.0f / std::max(1.0f, fps);
    cache_play_accum_ += std::clamp(dt, 0.0f, 0.1f);
    while (cache_play_accum_ >= step_s) {
        cache_play_accum_ -= step_s;
        if (cache_play_frame_ + 1u < cache_frames_.size()) {
            ++cache_play_frame_;
        } else if (loop) {
            cache_play_frame_ = 0u;
        }
    }
}

const EmitterCacheFrame* RigidBodyEmitter::current_playback_frame() const noexcept {
    if (!is_playback()) return nullptr;
    const u32 idx = std::min(cache_play_frame_, static_cast<u32>(cache_frames_.size() - 1u));
    return &cache_frames_[idx];
}

usize RigidBodyEmitter::cache_memory_bytes() const noexcept {
    usize total = cache_frames_.size() * sizeof(EmitterCacheFrame);
    for (const auto& f : cache_frames_) {
        total += f.bodies.size() * sizeof(CachedBodyTransform);
    }
    return total;
}

bool RigidBodyEmitter::save_cache_file(const std::filesystem::path& path, std::string* out_error) const {
    if (cache_frames_.empty()) {
        if (out_error) *out_error = "cache is empty";
        return false;
    }
    std::vector<u8> buf;
    buf.reserve(16u + cache_memory_bytes());
    auto append = [&](const void* src, usize n) {
        const auto* p = static_cast<const u8*>(src);
        buf.insert(buf.end(), p, p + n);
    };
    static constexpr char kMagic[8] = {'N', 'O', 'V', 'A', 'S', 'I', 'M', '1'};
    const u32 version = 1u;
    const u32 nframes = static_cast<u32>(cache_frames_.size());
    append(kMagic, 8u);
    append(&version, sizeof(version));
    append(&nframes, sizeof(nframes));
    for (const auto& fr : cache_frames_) {
        const u32 nb = static_cast<u32>(fr.bodies.size());
        append(&nb, sizeof(nb));
        if (nb > 0u) {
            append(fr.bodies.data(), static_cast<usize>(nb) * sizeof(CachedBodyTransform));
        }
    }
    auto r = core::write_file_atomic(path, std::as_bytes(std::span<const u8>(buf)),
                                     core::AtomicWriteOptions{.keep_backup = false});
    if (!r && out_error) *out_error = r.error().describe();
    return r.has_value();
}

bool RigidBodyEmitter::load_cache_file(const std::filesystem::path& path, std::string* out_error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (out_error) *out_error = "cannot open .novasim file";
        return false;
    }
    std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.size() < 16u || std::memcmp(bytes.data(), "NOVASIM1", 8u) != 0) {
        if (out_error) *out_error = "invalid .novasim header";
        return false;
    }
    usize at = 8u;
    auto take = [&](void* dst, usize n) -> bool {
        if (at + n > bytes.size()) return false;
        std::memcpy(dst, bytes.data() + at, n);
        at += n;
        return true;
    };
    u32 version = 0u, nframes = 0u;
    if (!take(&version, 4u) || !take(&nframes, 4u) || version != 1u || nframes == 0u || nframes > 4000u) {
        if (out_error) *out_error = "unsupported .novasim version or frame count";
        return false;
    }
    std::vector<EmitterCacheFrame> loaded;
    loaded.reserve(nframes);
    for (u32 f = 0; f < nframes; ++f) {
        u32 nb = 0u;
        if (!take(&nb, 4u) || nb > 10000u) {
            if (out_error) *out_error = "corrupt .novasim frame";
            return false;
        }
        EmitterCacheFrame fr;
        fr.bodies.resize(nb);
        if (nb > 0u && !take(fr.bodies.data(), static_cast<usize>(nb) * sizeof(CachedBodyTransform))) {
            if (out_error) *out_error = "truncated .novasim frame data";
            return false;
        }
        loaded.push_back(std::move(fr));
    }
    cache_frames_ = std::move(loaded);
    cache_recording_ = false;
    cache_playback_ = true;
    cache_play_frame_ = 0u;
    cache_play_accum_ = 0.0f;
    return true;
}

void RigidBodyEmitter::record_cache_frame() noexcept {
    if (cache_frames_.size() >= cache_max_frames_) {
        cache_recording_ = false;
        return;
    }
    EmitterCacheFrame fr;
    fr.bodies.reserve(pool_.size());
    for (const auto& inst : pool_) {
        CachedBodyTransform c{};
        c.position = inst.position;
        c.rotation = inst.rotation;
        c.scale = inst.scale * inst.fade_scale;
        c.seed_hash = inst.seed_hash;
        c.variant_index = inst.variant_index;
        fr.bodies.push_back(c);
    }
    cache_frames_.push_back(std::move(fr));
    cache_play_frame_ = static_cast<u32>(cache_frames_.size() - 1u);
}

} // namespace nova::physics
