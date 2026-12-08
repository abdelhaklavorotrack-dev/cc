#include "nova/renderer/ocean_gpu.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace nova::renderer {

u32 ocean_format_bytes(OceanFormat f) noexcept {
    switch (f) {
    case OceanFormat::Rg32F: return 8;
    case OceanFormat::R32F: return 4;
    case OceanFormat::Rgba16F: return 8;
    case OceanFormat::Rg16F: return 4;
    }
    return 0;
}

const char* ocean_kernel_entry(OceanKernel k) noexcept {
    switch (k) {
    case OceanKernel::FoamClear: return "oceanFoamClearCS";
    case OceanKernel::Evolve: return "oceanEvolveCS";
    case OceanKernel::FftRows:
    case OceanKernel::FftColumns: return "oceanFftCS";
    case OceanKernel::Assemble: return "oceanAssembleCS";
    }
    return "";
}

std::array<OceanResourceDesc, 6> ocean_resources(u32 n) noexcept {
    const auto make = [n](const char* name, OceanFormat f, u32 layers, u32 usage, u32 cbind, u32 wbind) {
        return OceanResourceDesc{name, f, n, n, layers, usage, cbind, wbind, n * n * layers * ocean_format_bytes(f)};
    };
    constexpr u32 st = kOceanUsageStorage, sm = kOceanUsageSampled, up = kOceanUsageTransferDst;
    return {{
        make("ocean_h0", OceanFormat::Rg32F, kOceanCascades, st | up, kOceanBindH0, kOceanNoWorldBinding),
        make("ocean_omega", OceanFormat::R32F, kOceanCascades, st | up, kOceanBindOmega, kOceanNoWorldBinding),
        make("ocean_spectrum", OceanFormat::Rg32F, kOceanSpectrumLayers, st, kOceanBindSpectrum, kOceanNoWorldBinding),
        make("ocean_displacement", OceanFormat::Rgba16F, kOceanCascades, st | sm, kOceanBindDisplacement,
             kWorldBindOceanDisplacement),
        make("ocean_slope", OceanFormat::Rg16F, kOceanCascades, st | sm, kOceanBindSlope, kWorldBindOceanSlope),
        make("ocean_foam", OceanFormat::R32F, kOceanCascades, st | sm, kOceanBindFoam, kWorldBindOceanFoam),
    }};
}

OceanGpuPlan build_ocean_plan(const physics::OceanParams& p, f64 time, f32 dt, bool clear_foam) noexcept {
    OceanGpuPlan plan;
    const u32 n = p.resolution;
    if (n < kOceanMinResolution || n > kOceanMaxResolution || !std::has_single_bit(n)) return plan;
    plan.valid = true;
    plan.resolution = n;
    const u32 log2n = static_cast<u32>(std::countr_zero(n));

    for (u32 c = 0; c < kOceanCascades; ++c) {
        plan.sim.patch_size[c] = p.patch_size[c];
        plan.render.inv_patch[c] = 1.0f / std::max(p.patch_size[c], 1e-3f);
        plan.render.cascade_weight[c] = 1.0f;
    }
    plan.sim.times[0] = static_cast<f32>(time);
    plan.sim.times[1] = std::max(dt, 0.0f);
    plan.sim.times[2] = std::clamp(p.choppiness, 0.0f, 2.0f);
    plan.sim.foam[0] = p.foam_threshold;
    plan.sim.foam[1] = p.foam_injection;
    plan.sim.foam[2] = p.foam_decay;
    plan.sim.dims[0] = n;
    plan.sim.dims[1] = log2n;

    plan.render.inv_patch[3] = p.base_height;
    // Cache Hs across frames: ocean_spectrum_info() runs a 20,000-step Simpson integral, which only
    // depends on (wind_speed, fetch_km, depth_m, peak_enhancement, amplitude_scale)!
    struct HsCache {
        bool valid = false;
        f32 wind = 0.0f, fetch = 0.0f, depth = 0.0f, gamma = 0.0f, amp = 0.0f, hs = 0.0f;
    };
    static thread_local HsCache s_hs_cache{};
    if (!s_hs_cache.valid || s_hs_cache.wind != p.wind_speed || s_hs_cache.fetch != p.fetch_km ||
        s_hs_cache.depth != p.depth_m || s_hs_cache.gamma != p.peak_enhancement ||
        s_hs_cache.amp != p.amplitude_scale) {
        s_hs_cache.wind = p.wind_speed;
        s_hs_cache.fetch = p.fetch_km;
        s_hs_cache.depth = p.depth_m;
        s_hs_cache.gamma = p.peak_enhancement;
        s_hs_cache.amp = p.amplitude_scale;
        s_hs_cache.hs = physics::ocean_spectrum_info(p).significant_wave_height;
        s_hs_cache.valid = true;
    }
    plan.render.cascade_weight[3] = s_hs_cache.hs;
    plan.render.foam_params[0] = 120.0f;
    plan.render.foam_params[1] = 600.0f;
    plan.render.foam_params[3] = 1.0f;
    plan.render.flags[0] = 1;

    const u32 g = (n + 7) / 8;
    const auto add = [&](OceanKernel k, u32 x, u32 y, u32 z, u32 dir) {
        plan.dispatches[plan.dispatch_count++] = OceanDispatch{k, {x, y, z}, OceanPushConstants{n, log2n, dir, 0}};
    };
    if (clear_foam) add(OceanKernel::FoamClear, g, g, kOceanCascades, 0);
    add(OceanKernel::Evolve, g, g, kOceanCascades, 0);
    add(OceanKernel::FftRows, n, 1, kOceanSpectrumLayers, 0);
    add(OceanKernel::FftColumns, n, 1, kOceanSpectrumLayers, 1);
    add(OceanKernel::Assemble, g, g, kOceanCascades, 0);

    plan.resources = ocean_resources(n);
    plan.resource_count = static_cast<u32>(plan.resources.size());
    return plan;
}

OceanSpectrumUpload pack_ocean_spectrum(const physics::OceanSimulation& sim) {
    OceanSpectrumUpload up;
    const u32 n = sim.params().resolution;
    up.resolution = n;
    const usize texels = static_cast<usize>(n) * n;
    up.h0.assign(texels * kOceanCascades * 2, 0.0f);
    up.omega.assign(texels * kOceanCascades, 0.0f);
    for (u32 c = 0; c < kOceanCascades; ++c) {
        const physics::OceanCascadeState& cs = sim.cascade(c);
        if (cs.h0.size() != texels || cs.omega.size() != texels) continue;
        for (usize i = 0; i < texels; ++i) {
            up.h0[(c * texels + i) * 2 + 0] = cs.h0[i].real();
            up.h0[(c * texels + i) * 2 + 1] = cs.h0[i].imag();
            up.omega[c * texels + i] = cs.omega[i];
        }
    }
    return up;
}

} // namespace nova::renderer
