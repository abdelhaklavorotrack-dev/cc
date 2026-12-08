#pragma once
// NOVA Local FLIP — Host-side GPU contract & dispatch planner (WP4).
// Mirrors engine/renderer/shaders/flip.slang (7 compute kernels, bindings 0..17).

#include "nova/core/types.hpp"
#include "nova/physics/flip.hpp"

#include <array>
#include <span>
#include <vector>

namespace nova::renderer {

inline constexpr u32 kFlipResourceCount = 18u;
inline constexpr u32 kFlipBindSim       = 0u;
inline constexpr u32 kFlipBindParticles = 1u;

enum class FlipKernel : u32 {
    ClearGrid = 0,
    P2g = 1,
    GridForce = 2,
    Divergence = 3,
    PressureJacobi = 4,
    ApplyPressure = 5,
    G2pAdvect = 6,
};

struct alignas(16) FlipSimUniform {
    f32 origin_dx[4]{};    // xyz = origin (m), w = cell_size (m)
    f32 phys[4]{};         // x = gravity, y = density, z = flip_ratio, w = substep dt
    u32 dims[4]{};         // x = nx, y = ny, z = nz, w = particle_count
    u32 flags[4]{};        // x = open_top, y = open_sides, z = solid_count, w = 0
    f32 sphere_solid[4]{}; // xyz = primary solid sphere center, w = radius (<= 0 off)
};
static_assert(sizeof(FlipSimUniform) == 80);

struct alignas(16) FlipPushConstants {
    u32 stage = 0;
    u32 count = 0;
    u32 pad0 = 0;
    u32 pad1 = 0;
};
static_assert(sizeof(FlipPushConstants) == 16);

// Screen-space fluid rendering uniform (depth + thickness + bilateral smoothing parameters)
struct alignas(16) FlipRenderUniform {
    f32 particle_radius = 0.06f;      // world-space splat radius (m)
    f32 bilateral_sigma_depth = 0.15f;
    f32 bilateral_sigma_space = 3.0f;
    f32 absorption_scale = 1.4f;
    f32 enabled = 0.0f;
    f32 pad[3]{};
};
static_assert(sizeof(FlipRenderUniform) == 32);

struct alignas(16) GpuFlipParticle {
    f32 pos_vol[4]{};
    f32 vel_pad[4]{};
};
static_assert(sizeof(GpuFlipParticle) == 32);

struct FlipResourceDesc {
    u32 binding = 0;
    bool is_uniform = false;
    usize bytes = 0;
};

struct FlipDispatch {
    FlipKernel kernel = FlipKernel::ClearGrid;
    u32 groups[3]{1, 1, 1};
    FlipPushConstants push{};
    bool barrier_after = true;
};

struct FlipGpuPlan {
    FlipSimUniform sim{};
    std::vector<FlipDispatch> dispatches;
    bool valid = false;
};

[[nodiscard]] const char* flip_kernel_entry(FlipKernel k) noexcept;
[[nodiscard]] std::array<FlipResourceDesc, kFlipResourceCount> flip_resources(const physics::FlipConfig& cfg) noexcept;
[[nodiscard]] FlipGpuPlan build_flip_plan(const physics::FlipConfig& cfg, u32 particle_count, f32 dt,
                                          u32 jacobi_iters = 24,
                                          const physics::FlipSolidBody* primary_sphere = nullptr);
[[nodiscard]] std::vector<GpuFlipParticle> pack_flip_particles(std::span<const physics::FlipParticle> src);
[[nodiscard]] std::vector<physics::FlipParticle> unpack_flip_particles(std::span<const GpuFlipParticle> src);

} // namespace nova::renderer
