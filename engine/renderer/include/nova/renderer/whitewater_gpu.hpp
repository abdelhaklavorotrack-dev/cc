#pragma once

// NOVA Whitewater — GPU contract for shaders/whitewater.slang (WP3).
// Mirrors WhitewaterSim (physics/include/nova/physics/whitewater.hpp).

#include "nova/core/types.hpp"
#include "nova/physics/whitewater.hpp"

#include <cstddef>

namespace nova::renderer {

inline constexpr u32 kWhitewaterGroupSize = 64;
inline constexpr u32 kWhitewaterDefaultCapacity = 262144; // 256k particles

inline constexpr u32 kWwBindUniform   = 0;
inline constexpr u32 kWwBindParticles = 1;
inline constexpr u32 kWwBindSources   = 2;
inline constexpr u32 kWwBindCursor    = 3;

struct alignas(16) WhitewaterGpuUniform {
    f32 phys[4];   // x gravity, y foam_band, z spray_drag, w bubble_buoyancy
    f32 rates[4];  // x bubble_drag, y foam_advect_rate, z dt, w sea_level
    f32 emit_p[4]; // x ta_min, y ta_max, z wc_min, w wc_max
    f32 emit_k[4]; // x ke_min, y ke_max, z k_ta, w k_wc
    f32 life[4];   // x spray_life, y foam_life, z bubble_life, w time
    u32 dims[4];   // x capacity, y source_count, z frame_seed, w pad
};
static_assert(sizeof(WhitewaterGpuUniform) == 96);

struct alignas(16) WhitewaterGpuParticleLayout {
    f32 pos_rad[4];
    f32 vel_age[4];
    f32 meta[4];
};
static_assert(sizeof(WhitewaterGpuParticleLayout) == 48);

struct WhitewaterGpuPlan {
    bool valid = false;
    WhitewaterGpuUniform uniform{};
    u32 emit_groups = 0;
    u32 step_groups = 0;
};

[[nodiscard]] WhitewaterGpuPlan build_whitewater_plan(const physics::WhitewaterParams& params,
                                                      u32 source_count, f32 dt, f32 sea_level,
                                                      f32 time_s, u32 frame_seed) noexcept;

} // namespace nova::renderer
