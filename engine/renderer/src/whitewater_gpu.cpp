#include "nova/renderer/whitewater_gpu.hpp"

namespace nova::renderer {

WhitewaterGpuPlan build_whitewater_plan(const physics::WhitewaterParams& params, u32 source_count,
                                        f32 dt, f32 sea_level, f32 time_s, u32 frame_seed) noexcept {
    WhitewaterGpuPlan plan{};
    if (params.capacity == 0u || dt <= 0.0f) return plan;

    plan.valid = true;
    plan.uniform.phys[0] = params.gravity;
    plan.uniform.phys[1] = params.foam_band;
    plan.uniform.phys[2] = params.spray_drag;
    plan.uniform.phys[3] = params.bubble_buoyancy;

    plan.uniform.rates[0] = params.bubble_drag;
    plan.uniform.rates[1] = params.foam_advect_rate;
    plan.uniform.rates[2] = dt;
    plan.uniform.rates[3] = sea_level;

    plan.uniform.emit_p[0] = params.ta_min;
    plan.uniform.emit_p[1] = params.ta_max;
    plan.uniform.emit_p[2] = params.wc_min;
    plan.uniform.emit_p[3] = params.wc_max;

    plan.uniform.emit_k[0] = params.ke_min;
    plan.uniform.emit_k[1] = params.ke_max;
    plan.uniform.emit_k[2] = params.k_ta;
    plan.uniform.emit_k[3] = params.k_wc;

    plan.uniform.life[0] = params.spray_lifetime;
    plan.uniform.life[1] = params.foam_lifetime;
    plan.uniform.life[2] = params.bubble_lifetime;
    plan.uniform.life[3] = time_s;

    plan.uniform.dims[0] = params.capacity;
    plan.uniform.dims[1] = source_count;
    plan.uniform.dims[2] = frame_seed;
    plan.uniform.dims[3] = 0u;

    plan.emit_groups = (source_count + kWhitewaterGroupSize - 1u) / kWhitewaterGroupSize;
    plan.step_groups = (params.capacity + kWhitewaterGroupSize - 1u) / kWhitewaterGroupSize;
    return plan;
}

} // namespace nova::renderer
