#pragma once

// NOVA Shallow Water — GPU contract for shaders/shallow_water.slang (solver) and
// shaders/modules/10_coastal_surface.slang (world-pass sampling). C++ owns the data and the ordered
// dispatch list; the host (world_renderer) owns Vulkan objects, descriptors, barriers and command
// buffers. Numerics are those of nova::physics::ShallowWaterSim (see the .slang header).
//
// Host per-frame sequence:
//   1. (once / on recenter) reset: build_sw_reset_plan; recenter: build_sw_shift_plan;
//      pressure from bodies: upload `p` (nx*nz f32) then continue; no body: sw pressure is kept.
//   2. upload pack_sw_inflow(...) if any boundary is Inflow (compute binding 16).
//   3. plan = build_sw_frame_plan(cfg, time, dt, substeps); upload plan.sim to compute binding 0;
//      for each d in plan.dispatches: push d.push; vkCmdDispatch(d.groups); if (d.barrier_after)
//      compute->compute buffer/image barrier. Finally compute -> fragment/vertex (sampled read of
//      surface/aux/bathymetry) and a compute -> transfer barrier for the 32 B control readback.
//   4. Next frame: read back control (binding 15, element 0 = (remaining, elapsed, dt, substeps),
//      element 1 = (max wave speed, ...)) and call suggest_sw_substeps(substeps_used) for N. With the
//      1-frame latency N is a budget only: sub-steps are chosen on the GPU from the CURRENT max
//      speed, extra sub-steps are exact no-ops, and positivity never depends on N (donor limiter).
//   5. Upload build_coastal_uniform(...) to world binding 39.

#include "nova/core/types.hpp"
#include "nova/physics/ocean.hpp"
#include "nova/physics/shallow_water.hpp"

#include <array>
#include <cstddef>
#include <vector>

namespace nova::renderer {

inline constexpr u32 kSwTileSize = 8;
inline constexpr u32 kSwGhost = 2;
inline constexpr u32 kSwMinSubsteps = 1;

// ---- descriptor bindings --------------------------------------------------------------------------
// shallow_water.slang compute set 0 (own pipeline layout)
inline constexpr u32 kSwBindSim = 0;       // uniform ShallowWaterUniform
inline constexpr u32 kSwBindS0 = 1;        // storage buffer float4 [(nx+4)*(nz+4)]
inline constexpr u32 kSwBindS1 = 2;
inline constexpr u32 kSwBindS2 = 3;
inline constexpr u32 kSwBindBB = 4;        // float [(nx+4)*(nz+4)]  b + p
inline constexpr u32 kSwBindBed = 5;       // float [nx*nz]          host upload
inline constexpr u32 kSwBindPressure = 6;  // float [nx*nz]          host upload
inline constexpr u32 kSwBindFoam = 7;      // float [nx*nz]
inline constexpr u32 kSwBindAux = 8;       // float4 [nx*nz] breaking, dEta/dt, eta_prev, is_breaking
inline constexpr u32 kSwBindNu = 9;        // float [nx*nz]
inline constexpr u32 kSwBindWet = 10;      // float [nx*nz]
inline constexpr u32 kSwBindTheta = 11;    // float [nx*nz]
inline constexpr u32 kSwBindFaceX = 12;    // float4 [2*(nx+1)*nz]
inline constexpr u32 kSwBindFaceZ = 13;    // float4 [2*nx*(nz+1)]
inline constexpr u32 kSwBindRowMax = 14;   // float [nz]
inline constexpr u32 kSwBindCtrl = 15;     // float4 [2]  (host readback, 1-frame latency)
inline constexpr u32 kSwBindInflow = 16;   // float2 [4*nz + 4*(nx+4)]  eta at frame start / end
inline constexpr u32 kSwBindScratch = 17;  // float4 [nx*nz]
inline constexpr u32 kSwBindBathyTex = 18; // storage r32f 2D  (host upload, also sampled by the world pass)
inline constexpr u32 kSwBindSurfaceTex = 19; // storage rgba32f 2D (w - sea, u, v, foam)
inline constexpr u32 kSwBindAuxTex = 20;     // storage rgba16f 2D (breaking, wetness, h, -)
// world.slang (set 0, vertex + fragment): free range above 09's 35..38
inline constexpr u32 kWorldBindCoastalUniform = 39; // uniform CoastalRenderParams
inline constexpr u32 kWorldBindSweSurface = 40;     // combined image sampler, same image as compute 19
inline constexpr u32 kWorldBindSweAux = 41;         // same image as compute 20
inline constexpr u32 kWorldBindCoastalBathy = 42;   // same image as compute 18
inline constexpr u32 kWorldBindWaterFoamAtlas = 52; // seamless 4-channel photographic sea foam atlas (R=crest, G=lace, B=micro, A=ao)
inline constexpr u32 kSwNoWorldBinding = 0xFFFFFFFFu;

// ---- uniforms (std140, mirror the Slang structs) -----------------------------------------------------
struct alignas(16) ShallowWaterUniform {
    f32 grid[4];       // x cell size, y 1/cell size, z origin x, w origin z
    f32 phys[4];       // x gravity, y sea level, z dry threshold
    f32 solver[4];     // x cfl, y manning, z breaking onset, w breaking stop
    f32 foam[4];       // x decay, y injection, z sponge cells, w wetness decay (1/s)
    f32 time[4];       // x dt, y time at frame start, z 1/dt
    f32 bathy[4];      // x bathymetry texture origin x, y origin z, z texel size
    u32 dims[4];       // x nx, y nz, z sub-steps dispatched
    u32 bounds[4];     // west, east, south, north (SwBoundary)
    u32 bathy_dims[4]; // x width, y height
};
static_assert(sizeof(ShallowWaterUniform) == 144);
static_assert(offsetof(ShallowWaterUniform, phys) == 16 && offsetof(ShallowWaterUniform, solver) == 32 &&
              offsetof(ShallowWaterUniform, foam) == 48 && offsetof(ShallowWaterUniform, time) == 64 &&
              offsetof(ShallowWaterUniform, bathy) == 80 && offsetof(ShallowWaterUniform, dims) == 96 &&
              offsetof(ShallowWaterUniform, bounds) == 112 && offsetof(ShallowWaterUniform, bathy_dims) == 128);

struct SwPushConstants {  // 16 bytes, compute stage
    u32 mode = 0;
    u32 stage = 0;
    i32 shift_x = 0;
    i32 shift_z = 0;
};
static_assert(sizeof(SwPushConstants) == 16 && offsetof(SwPushConstants, shift_x) == 8);

// std140, 96 bytes: world-pass uniform of modules/10_coastal_surface.slang
struct alignas(16) CoastalRenderUniform {
    f32 swe_rect[4];    // x grid origin x, y origin z, z 1/(nx*dx), w 1/(nz*dx)
    f32 swe_cells[4];   // x nx, y nz, z cell size, w blend cells
    f32 bathy_rect[4];  // x bathymetry origin x, y origin z, z 1/(width*texel), w 1/(height*texel)
    f32 ocean[4];       // x peak omega (rad/s), y deep group speed (m/s), z significant height Hs (m), w min depth taper (m)
    f32 look[4];        // x sea level, y wet-sand darkening strength, z shore foam strength, w swe foam strength
    u32 flags[4];       // x coastal_enabled (0 = untouched legacy / plain ocean path)
};
static_assert(sizeof(CoastalRenderUniform) == 96);
static_assert(offsetof(CoastalRenderUniform, bathy_rect) == 32 && offsetof(CoastalRenderUniform, ocean) == 48 &&
              offsetof(CoastalRenderUniform, look) == 64 && offsetof(CoastalRenderUniform, flags) == 80);

// ---- resources the host must create -------------------------------------------------------------------
enum class SwResourceKind : u32 { UniformBuffer, StorageBuffer, StorageImage2D };
enum class SwFormat : u32 { None, R32F, Rg32F, Rgba32F, Rgba16F };
enum SwUsage : u32 {
    kSwUsageStorage = 1,
    kSwUsageSampled = 2,       // sampled in the world pass (linear, clamp)
    kSwUsageTransferDst = 4,   // host upload
    kSwUsageTransferSrc = 8,   // host readback
};

struct SwResourceDesc {
    const char* name;
    SwResourceKind kind;
    SwFormat format;           // images; buffers: element format for documentation
    u32 width, height;         // images; buffers: height == 1, width == element count
    u32 usage;
    u32 compute_binding;
    u32 world_binding;         // kSwNoWorldBinding if not sampled by the world pass
    u32 bytes;
};
inline constexpr u32 kSwResourceCount = 21;

[[nodiscard]] u32 sw_format_bytes(SwFormat f) noexcept;

// Resources for an nx*nz grid and a bathymetry texture of bathy_w*bathy_h texels (binding order).
[[nodiscard]] std::array<SwResourceDesc, kSwResourceCount> shallow_water_resources(u32 nx, u32 nz, u32 bathy_w,
                                                                                  u32 bathy_h) noexcept;

// ---- dispatch plan -----------------------------------------------------------------------------------
enum class SwKernel : u32 {
    Boundary, Face, MaxSpeed, Control, Theta, Update, Damping, BreakingFoam, Reset, PressureClear, Shift
};
[[nodiscard]] const char* sw_kernel_entry(SwKernel k) noexcept; // Slang entry point name

struct SwDispatch {
    SwKernel kernel;
    u32 groups[3];
    SwPushConstants push;
    bool barrier_after = true; // compute->compute barrier before the next dispatch
};

struct SwGpuPlan {
    bool valid = false;
    ShallowWaterUniform sim{};
    std::vector<SwDispatch> dispatches;
    u32 substeps = 0;           // sub-steps encoded in the list
};

// Boundary type codes shared with the shader.
inline constexpr u32 kSwBoundWall = 0, kSwBoundAbsorbing = 1, kSwBoundInflow = 2;

// Uniform for a grid + (optional) bathymetry texture description.
struct SwBathymetryTexture {
    f32 origin_x = 0.0f, origin_z = 0.0f; // world position of the texture's lower corner
    f32 texel = 1.0f;                      // metres per texel
    u32 width = 1, height = 1;
};
[[nodiscard]] ShallowWaterUniform build_sw_uniform(const physics::ShallowWaterConfig& cfg, f64 time, f32 dt,
                                                   u32 substeps, const SwBathymetryTexture& bathy,
                                                   f32 wetness_decay = 0.1f) noexcept;

// Frame plan with `substeps` fixed sub-steps (clamped to [1, cfg.max_substeps]). Invalid if dt <= 0
// or the grid is smaller than 2 x 2.
[[nodiscard]] SwGpuPlan build_sw_frame_plan(const physics::ShallowWaterConfig& cfg, f64 time, f32 dt, u32 substeps,
                                            const SwBathymetryTexture& bathy, f32 wetness_decay = 0.1f);
// Lake at rest from the uploaded bed / pressure (CPU reset_to_rest()).
[[nodiscard]] SwGpuPlan build_sw_reset_plan(const physics::ShallowWaterConfig& cfg, const SwBathymetryTexture& bathy);
// p = 0 everywhere (CPU clear_pressure()); the host then uploads body pressure heads.
[[nodiscard]] SwGpuPlan build_sw_pressure_clear_plan(const physics::ShallowWaterConfig& cfg);
// Recentre by (sx, sz) whole cells: cfg is the OLD config; the plan's uniform already carries the new
// origin (the host must adopt it: cfg.origin += (sx, sz) * cell_size). Dispatch list = 6 gather/scatter passes.
[[nodiscard]] SwGpuPlan build_sw_shift_plan(const physics::ShallowWaterConfig& cfg, i32 sx, i32 sz,
                                            const SwBathymetryTexture& bathy);

// Next frame's sub-step budget from the previous frame's executed count (ctrl[0].w): +1 margin.
[[nodiscard]] u32 suggest_sw_substeps(u32 previous_used, u32 max_substeps) noexcept;

// ---- uploads -------------------------------------------------------------------------------------------
// Bed at cell centres (row-major [k][i]) exactly like ShallowWaterSim::set_bathymetry.
[[nodiscard]] std::vector<f32> pack_sw_bed(const physics::ShallowWaterConfig& cfg, const physics::BathymetryFn& fn);
// Bathymetry texture texels sampled at texel centres.
[[nodiscard]] std::vector<f32> pack_sw_bathymetry_texture(const SwBathymetryTexture& tex, const physics::BathymetryFn& fn);
// Inflow targets at frame start and end for every ghost cell (2 floats each: eta(t0), eta(t1)); layout:
// West [k][j-1], East [k][j-1], South [i+2][j-1], North [i+2][j-1] (see inflow_index in the shader).
// Edges that are not Inflow are filled with sea level.
[[nodiscard]] std::vector<f32> pack_sw_inflow(const physics::ShallowWaterConfig& cfg, f64 t0, f64 t1);
[[nodiscard]] u32 sw_inflow_slots(u32 nx, u32 nz) noexcept; // float2 count

// World-pass uniform for 10_coastal_surface.slang. `ocean` null -> shoaling disabled (peak omega 0).
[[nodiscard]] CoastalRenderUniform build_coastal_uniform(const physics::ShallowWaterConfig& cfg,
                                                         const SwBathymetryTexture& bathy,
                                                         const physics::OceanParams* ocean, f32 sea_level,
                                                         u32 blend_cells = 8, f32 min_depth_taper = 0.05f,
                                                         bool enabled = true) noexcept;

} // namespace nova::renderer
