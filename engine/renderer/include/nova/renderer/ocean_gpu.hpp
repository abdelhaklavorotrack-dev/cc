#pragma once

// NOVA Ocean — GPU contract for shaders/ocean.slang and shaders/modules/09_ocean_surface.slang.
// C++ owns the data and the ordered dispatch list; the host (world_renderer) owns Vulkan objects,
// descriptors, barriers and command buffers. The spectrum itself is generated on the CPU by
// nova::physics::OceanSimulation and uploaded once per parameter change (pack_ocean_spectrum);
// each frame the GPU only evolves it (build_ocean_plan).
//
// Host per-frame sequence:
//   plan = build_ocean_plan(params, time, dt, first_frame_or_params_changed);
//   upload plan.sim to the sim UBO (compute binding 0), plan.render to the world UBO (world binding 35);
//   for each d in plan.dispatches: push d.push; vkCmdDispatch(d.groups); compute->compute barrier.
//   Finally barrier compute -> vertex/fragment sampled read of displacement/slope/foam.

#include "nova/core/types.hpp"
#include "nova/physics/ocean.hpp"

#include <array>
#include <cstddef>
#include <vector>

namespace nova::renderer {

inline constexpr u32 kOceanCascades = physics::kOceanCascades;
inline constexpr u32 kOceanSpectrumLayers = kOceanCascades * 4;
inline constexpr u32 kOceanMinResolution = 16;
inline constexpr u32 kOceanMaxResolution = 512;
inline constexpr u32 kOceanMaxDispatches = 5;

// ---- descriptor bindings --------------------------------------------------------------------
// ocean.slang compute set 0 (own pipeline layouts)
inline constexpr u32 kOceanBindSim = 0;          // uniform OceanSimParams
inline constexpr u32 kOceanBindH0 = 1;           // storage rg32f   x3
inline constexpr u32 kOceanBindOmega = 2;        // storage r32f    x3
inline constexpr u32 kOceanBindSpectrum = 3;     // storage rg32f   x12
inline constexpr u32 kOceanBindDisplacement = 4; // storage rgba16f x3
inline constexpr u32 kOceanBindSlope = 5;        // storage rg16f   x3
inline constexpr u32 kOceanBindFoam = 6;         // storage r32f    x3
// world.slang (descriptor set 0, vertex + fragment): free range above 01_common_sky's 0..34
inline constexpr u32 kWorldBindOceanUniform = 35;      // uniform OceanRenderParams
inline constexpr u32 kWorldBindOceanDisplacement = 36; // combined image sampler, 2D array, same image as compute 4
inline constexpr u32 kWorldBindOceanSlope = 37;        // same image as compute 5
inline constexpr u32 kWorldBindOceanFoam = 38;         // same image as compute 6

// ---- uniforms (std140, mirror the Slang structs) -----------------------------------------------
struct alignas(16) OceanSimUniform {
    f32 patch_size[4];     // xyz metres, w unused
    f32 times[4];          // x time s, y dt s, z choppiness, w unused
    f32 foam[4];           // x threshold, y injection 1/s, z decay 1/s, w unused
    u32 dims[4];           // x resolution, y log2(resolution)
};
static_assert(sizeof(OceanSimUniform) == 64);
static_assert(offsetof(OceanSimUniform, times) == 16 && offsetof(OceanSimUniform, foam) == 32 &&
              offsetof(OceanSimUniform, dims) == 48);

struct alignas(16) OceanRenderUniform {
    f32 inv_patch[4];      // xyz 1/patch size, w still-water height (m)
    f32 cascade_weight[4]; // xyz per-cascade weight (1 = full), w significant wave height Hs (m)
    f32 foam_params[4];    // x fade start m, y fade end m, z reserved, w subsurface strength
    u32 flags[4];          // x ocean_enabled (0 = legacy Gerstner path)
};
static_assert(sizeof(OceanRenderUniform) == 64);
static_assert(offsetof(OceanRenderUniform, cascade_weight) == 16 && offsetof(OceanRenderUniform, foam_params) == 32 &&
              offsetof(OceanRenderUniform, flags) == 48);

struct OceanPushConstants {   // 16 bytes, compute stage
    u32 resolution = 0;
    u32 log2n = 0;
    u32 direction = 0;        // FFT: 0 rows (along x), 1 columns (along z)
    u32 pad = 0;
};
static_assert(sizeof(OceanPushConstants) == 16 && offsetof(OceanPushConstants, direction) == 8);

// ---- resources the host must create ---------------------------------------------------------
enum class OceanFormat : u32 { Rg32F, R32F, Rgba16F, Rg16F };
enum OceanUsage : u32 {
    kOceanUsageStorage = 1,
    kOceanUsageSampled = 2,       // sampled in the world pass (linear, repeat; mips optional)
    kOceanUsageTransferDst = 4,   // filled by host upload
};

struct OceanResourceDesc {
    const char* name;
    OceanFormat format;
    u32 width, height, layers;    // VK_IMAGE_TYPE_2D, array of `layers` (view type 2D_ARRAY)
    u32 usage;
    u32 compute_binding;
    u32 world_binding;            // 0xFFFFFFFF if not sampled by the world pass
    u32 bytes;
};
inline constexpr u32 kOceanNoWorldBinding = 0xFFFFFFFFu;

[[nodiscard]] u32 ocean_format_bytes(OceanFormat f) noexcept;

// ---- dispatch plan ----------------------------------------------------------------------------
enum class OceanKernel : u32 { FoamClear, Evolve, FftRows, FftColumns, Assemble };
[[nodiscard]] const char* ocean_kernel_entry(OceanKernel k) noexcept; // Slang entry point name

struct OceanDispatch {
    OceanKernel kernel;
    u32 groups[3];
    OceanPushConstants push;
};

struct OceanGpuPlan {
    bool valid = false;
    u32 resolution = 0;
    OceanSimUniform sim{};
    OceanRenderUniform render{};
    std::array<OceanDispatch, kOceanMaxDispatches> dispatches{};
    u32 dispatch_count = 0;       // a compute-to-compute barrier is required between consecutive dispatches
    std::array<OceanResourceDesc, 6> resources{};
    u32 resource_count = 0;
};

// Resources for a given FFT size (h0, omega, spectrum, displacement, slope, foam).
[[nodiscard]] std::array<OceanResourceDesc, 6> ocean_resources(u32 resolution) noexcept;

// Plan for one frame. `clear_foam` prepends FoamClear (first frame, after set_params / resize).
// Invalid (valid == false, no dispatches) if the resolution is not a power of two in [16, 512].
[[nodiscard]] OceanGpuPlan build_ocean_plan(const physics::OceanParams& params, f64 time, f32 dt,
                                            bool clear_foam = false) noexcept;

// Flat float arrays ready for upload (layer-major, then row-major [z][x] exactly like the CPU).
struct OceanSpectrumUpload {
    u32 resolution = 0;
    std::vector<f32> h0;          // N*N*3 texels * 2 floats (re, im)  -> compute binding 1
    std::vector<f32> omega;       // N*N*3 floats                      -> compute binding 2
};
[[nodiscard]] OceanSpectrumUpload pack_ocean_spectrum(const physics::OceanSimulation& sim);

} // namespace nova::renderer
