#pragma once

// ============================================================================
// NOVA Disintegration FX — Real-Time 3D Logo & Mesh Dissolve Engine (C++)
//
// High-efficiency C++ particle/grain disintegration solver designed for 1,000 to
// 12,000+ instanced crystals/shards at 60-120 FPS with Hardware Ray Tracing:
//   - Packs grains tightly into ANY custom 3D text string ("NOVA", "SEGA", etc.)
//     OR onto the triangles/volume of ANY 3D scene mesh / imported .glb!
//   - Progressive Sweeping Effector Box (auto-sweep or interactive manual Gizmo):
//     grains stay 100% solid & frozen until the effector sweeps across them, then
//     break free with 3D divergence-free Curl Turbulence + Wind + Spin + Floor Bounce!
//   - Reverse Reassemble mode (swirling grains fly back to reform the solid logo!)
//   - Velocity Heatmap & Ice/Crystal/Gold/Ember Cinema material bucket outputs
//   - Volumetric mist/dust emission events for trailing clouds behind freed shards
// ============================================================================

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nova::physics {

using math::Vec3;
using math::Quat;

enum class DisintegrationLook : u8 {
    IceCrystal = 0,
    Heatmap = 1,
    RubyJewel = 2,
    PreciousGold = 3,
    MoltenEmber = 4,
    DesertSand = 5,
    VolcanicAsh = 6,
};

[[nodiscard]] inline const char* disintegration_look_name(DisintegrationLook l) noexcept {
    switch (l) {
        case DisintegrationLook::IceCrystal:   return "Ice Crystal";
        case DisintegrationLook::Heatmap:      return "Heatmap";
        case DisintegrationLook::RubyJewel:    return "Ruby Jewel";
        case DisintegrationLook::PreciousGold: return "Gold";
        case DisintegrationLook::MoltenEmber:  return "Ember";
        case DisintegrationLook::DesertSand:   return "Desert Sand";
        case DisintegrationLook::VolcanicAsh:  return "Volcanic Ash";
        default:                               return "Desert Sand";
    }
}

struct DisintegrationConfig {
    bool playing = true;
    bool auto_sweep = true;
    bool reverse_reassemble = false;
    bool sweep_left_to_right = false; // false = max->min (Right->Left / Top->Down), true = min->max
    u8 sweep_axis = 0u;               // 0 = X, 1 = Z (Front<->Back for Cars/Jets), 2 = Y (Top->Down for Characters!)

    f32 sweep_progress = 0.0f;        // 0..1 across logo bounds when auto_sweep is active
    f32 sweep_speed = 0.20f;          // full-sweep units per second
    f32 effector_width = 0.85f;       // half-width of the sweeping trigger box (meters)
    f32 edge_noise = 0.42f;           // organic ragged erosion edge (not a straight ruler cut!)

    Vec3 wind_dir{1.0f, 0.08f, 0.06f};
    f32 wind_strength = 4.2f;
    f32 curl_strength = 3.2f;
    f32 curl_freq = 1.15f;
    f32 gravity_y = -6.5f;            // -9.8 for realistic heavy desert sand, -0.35 for floaty ice dust
    f32 drag = 0.85f;
    f32 spin_speed = 5.5f;
    f32 floor_y = 0.01f;
    bool floor_bounce = true;
    bool granular_pileup = true;      // O(1) 2D heightfield sand-dune pileup with 32-deg angle of repose!
    f32 sand_repose_slope = 0.62f;    // tan(~32 deg) natural dry sand dune slope
    bool live_original_dissolve = false; // TRUE = keep real original Car/Jet/Character solid & clip it live in GPU shader!

    f32 grain_size = 0.016f;          // 0.005m (5mm ultra-fine sand) .. 0.080m (chunky shards)
    f32 fade_time = 0.0f;             // seconds after release before shrink-out (0 = persist on floor/dunes!)
    u32 target_grains = 22000u;       // 600 .. 45000 (rendered in 1 SINGLE GPU Mega-Mesh Draw Call!)
    u32 seed = 2026u;
    DisintegrationLook look = DisintegrationLook::DesertSand;
    bool operator==(const DisintegrationConfig&) const = default;
};

struct DisintegrationGrain {
    Vec3 rest_local{};                // Local position in the solid logo/mesh
    Vec3 position{};                  // Current world position
    Vec3 velocity{};                  // Current world velocity
    Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
    Vec3 spin_axis{0.0f, 1.0f, 0.0f};
    f32 spin_rate = 0.0f;
    f32 base_scale = 0.016f;
    f32 cur_scale = 0.016f;
    f32 noise_offset = 0.0f;          // Organic ragged-edge trigger offset
    f32 ao = 1.0f;                    // Baked interior/crevice micro-AO (0.55..1.0)
    f32 age = 0.0f;                   // Seconds since freed
    f32 speed_norm = 0.0f;            // 0..1 normalized velocity (drives Heatmap & Ice sheen!)
    u32 seed_hash = 0u;
    bool freed = false;
    bool settled = false;             // Resting in a floor sand dune pile
    bool dead = false;
};

struct DisintegrationMistSpawn {
    Vec3 position{};
    Vec3 velocity{};
    f32 radius = 0.14f;
};

struct DisintegrationStats {
    u32 total_grains = 0u;
    u32 frozen_grains = 0u;
    u32 freed_grains = 0u;
    u32 dead_grains = 0u;
};

class DisintegrationSystem {
public:
    explicit DisintegrationSystem(const DisintegrationConfig& cfg = {}) noexcept;

    [[nodiscard]] DisintegrationConfig& config() noexcept { return cfg_; }
    [[nodiscard]] const DisintegrationConfig& config() const noexcept { return cfg_; }
    [[nodiscard]] const std::vector<DisintegrationGrain>& grains() const noexcept { return grains_; }
    [[nodiscard]] const DisintegrationStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const std::vector<DisintegrationMistSpawn>& mist_spawns() const noexcept { return mist_spawns_; }

    // Local bounding box of the packed solid logo/mesh (used to drive the sweeping Effector Box!)
    [[nodiscard]] Vec3 local_bounds_min() const noexcept { return bmin_; }
    [[nodiscard]] Vec3 local_bounds_max() const noexcept { return bmax_; }

    // World center & half-extents of the current Sweeping Effector Box (for 3D wireframe rendering!)
    void compute_effector_box(const Vec3& origin, const Quat& orientation, const Vec3& scale,
                              Vec3& out_center, Vec3& out_half_extents) const noexcept;

    // World-space progressive dissolve plane {nx, ny, nz, offset} bit-identical to GPU shader nova_dissolve_dist()!
    // Points with dot(world_pos, plane.xyz) - plane.w + noise * edge_noise > 0 are dissolved!
    [[nodiscard]] math::Vec4 compute_dissolve_plane(const Vec3& origin, const Quat& orientation, const Vec3& scale) const noexcept;

    // Pack grains tightly into ANY 3D uppercase/digit text string (built-in font fallback).
    void build_from_text(std::string_view text, f32 letter_height = 1.45f, f32 depth = 0.28f);

    // Pack grains into a high-resolution rasterized 2D alpha mask (e.g. crisp TrueType typography!).
    // `mask` is row-major top-to-bottom (`width * height` bytes, 0..255).
    void build_from_mask(const u8* mask, u32 width, u32 height, f32 letter_height = 1.45f, f32 depth = 0.28f);

    // Pack grains directly onto the triangle surface of ANY scene Mesh / imported .glb!
    void build_from_triangles(const std::vector<Vec3>& positions, const std::vector<u32>& indices,
                              const Vec3& mesh_scale = {1.0f, 1.0f, 1.0f});

    // Update grain base scales cleanly without full rebuild when user drags Grain Size slider.
    void rescale_grains(f32 new_grain_size) noexcept;

    [[nodiscard]] u64 topology_version() const noexcept { return topology_version_; }
    [[nodiscard]] u64 visual_version() const noexcept { return visual_version_; }

    // Snap all grains back into their solid frozen rest pose and reset sweep progress.
    void reset_solid(const Vec3& origin, const Quat& orientation, const Vec3& scale) noexcept;

    // Trigger an immediate fresh sweep from start -> end.
    void trigger_sweep(const Vec3& origin, const Quat& orientation, const Vec3& scale) noexcept;

    // Advance the disintegration simulation (returns true if any grain moved this frame).
    bool step(f32 dt, const Vec3& origin, const Quat& orientation, const Vec3& scale,
              bool use_manual_effector = false, const Vec3& manual_effector_world = {}) noexcept;

private:
    static constexpr u32 kPileGridRes = 128u;
    static constexpr f32 kPileCellSize = 0.125f; // 16m x 16m high-res sand dune field around origin

    u32 next_u32() noexcept;
    f32 next_f01() noexcept;
    f32 next_signed() noexcept;
    void clear_pile_grid(const Vec3& origin) noexcept;
    void finalize_grains(const Vec3& origin, const Quat& orientation, const Vec3& scale) noexcept;

    DisintegrationConfig cfg_{};
    std::vector<DisintegrationGrain> grains_;
    std::vector<DisintegrationMistSpawn> mist_spawns_;
    std::vector<f32> pile_grid_;
    Vec3 pile_origin_{0.0f, 0.0f, 0.0f};
    DisintegrationStats stats_{};
    Vec3 bmin_{-2.0f, -0.7f, -0.2f};
    Vec3 bmax_{ 2.0f,  0.7f,  0.2f};
    u64 rng_state_ = 0x51A7F00D12345678ull;
    u64 rng_inc_   = 0x9E3779B97F4A7C15ull;
    u64 topology_version_ = 1u;
    u64 visual_version_ = 1u;
    f32 sim_time_ = 0.0f;
};

} // namespace nova::physics
