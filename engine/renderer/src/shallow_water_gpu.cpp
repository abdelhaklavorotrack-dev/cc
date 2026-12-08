#include "nova/renderer/shallow_water_gpu.hpp"

#include <algorithm>
#include <cmath>

namespace nova::renderer {

namespace {
u32 ceil_div(u32 a, u32 b) noexcept { return (a + b - 1) / b; }
u32 boundary_code(physics::ShallowWaterBoundary b) noexcept {
    switch (b) {
    case physics::ShallowWaterBoundary::Wall: return kSwBoundWall;
    case physics::ShallowWaterBoundary::Absorbing: return kSwBoundAbsorbing;
    case physics::ShallowWaterBoundary::Inflow: return kSwBoundInflow;
    }
    return kSwBoundAbsorbing;
}
} // namespace

u32 sw_format_bytes(SwFormat f) noexcept {
    switch (f) {
    case SwFormat::None: return 0;
    case SwFormat::R32F: return 4;
    case SwFormat::Rg32F: return 8;
    case SwFormat::Rgba32F: return 16;
    case SwFormat::Rgba16F: return 8;
    }
    return 0;
}

const char* sw_kernel_entry(SwKernel k) noexcept {
    switch (k) {
    case SwKernel::Boundary: return "swBoundaryCS";
    case SwKernel::Face: return "swFaceCS";
    case SwKernel::MaxSpeed: return "swMaxSpeedCS";
    case SwKernel::Control: return "swControlCS";
    case SwKernel::Theta: return "swThetaCS";
    case SwKernel::Update: return "swUpdateCS";
    case SwKernel::Damping: return "swDampingCS";
    case SwKernel::BreakingFoam: return "swBreakingFoamCS";
    case SwKernel::Reset: return "swResetCS";
    case SwKernel::PressureClear: return "swPressureClearCS";
    case SwKernel::Shift: return "swShiftCS";
    }
    return "";
}

u32 sw_inflow_slots(u32 nx, u32 nz) noexcept { return 4 * nz + 4 * (nx + 2 * kSwGhost); }

std::array<SwResourceDesc, kSwResourceCount> shallow_water_resources(u32 nx, u32 nz, u32 bw, u32 bh) noexcept {
    const u32 cells = nx * nz;
    const u32 padded = (nx + 2 * kSwGhost) * (nz + 2 * kSwGhost);
    constexpr u32 st = kSwUsageStorage, sm = kSwUsageSampled, up = kSwUsageTransferDst, rb = kSwUsageTransferSrc;
    const auto buf = [](const char* name, SwFormat f, u32 count, u32 usage, u32 bind) {
        return SwResourceDesc{name, SwResourceKind::StorageBuffer, f, count, 1, usage, bind, kSwNoWorldBinding,
                              count * sw_format_bytes(f)};
    };
    const auto img = [](const char* name, SwFormat f, u32 w, u32 h, u32 usage, u32 bind, u32 world) {
        return SwResourceDesc{name, SwResourceKind::StorageImage2D, f, w, h, usage, bind, world, w * h * sw_format_bytes(f)};
    };
    return {{
        SwResourceDesc{"sw_sim_uniform", SwResourceKind::UniformBuffer, SwFormat::None, 1, 1, up, kSwBindSim,
                       kSwNoWorldBinding, static_cast<u32>(sizeof(ShallowWaterUniform))},
        buf("sw_state0", SwFormat::Rgba32F, padded, st, kSwBindS0),
        buf("sw_state1", SwFormat::Rgba32F, padded, st, kSwBindS1),
        buf("sw_state2", SwFormat::Rgba32F, padded, st, kSwBindS2),
        buf("sw_bed_pressure", SwFormat::R32F, padded, st, kSwBindBB),
        buf("sw_bed", SwFormat::R32F, cells, st | up, kSwBindBed),
        buf("sw_pressure", SwFormat::R32F, cells, st | up, kSwBindPressure),
        buf("sw_foam", SwFormat::R32F, cells, st, kSwBindFoam),
        buf("sw_aux", SwFormat::Rgba32F, cells, st, kSwBindAux),
        buf("sw_eddy_viscosity", SwFormat::R32F, cells, st, kSwBindNu),
        buf("sw_wetness", SwFormat::R32F, cells, st, kSwBindWet),
        buf("sw_theta", SwFormat::R32F, cells, st, kSwBindTheta),
        buf("sw_face_x", SwFormat::Rgba32F, 2 * (nx + 1) * nz, st, kSwBindFaceX),
        buf("sw_face_z", SwFormat::Rgba32F, 2 * nx * (nz + 1), st, kSwBindFaceZ),
        buf("sw_row_max", SwFormat::R32F, nz, st, kSwBindRowMax),
        buf("sw_control", SwFormat::Rgba32F, 2, st | rb, kSwBindCtrl),
        buf("sw_inflow", SwFormat::Rg32F, sw_inflow_slots(nx, nz), st | up, kSwBindInflow),
        buf("sw_scratch", SwFormat::Rgba32F, cells, st, kSwBindScratch),
        img("sw_bathymetry", SwFormat::R32F, bw, bh, st | sm | up, kSwBindBathyTex, kWorldBindCoastalBathy),
        img("sw_surface", SwFormat::Rgba32F, nx, nz, st | sm, kSwBindSurfaceTex, kWorldBindSweSurface),
        img("sw_aux_render", SwFormat::Rgba16F, nx, nz, st | sm, kSwBindAuxTex, kWorldBindSweAux),
    }};
}

ShallowWaterUniform build_sw_uniform(const physics::ShallowWaterConfig& c, f64 time, f32 dt, u32 substeps,
                                     const SwBathymetryTexture& bathy, f32 wetness_decay) noexcept {
    ShallowWaterUniform u{};
    u.grid[0] = c.cell_size;
    u.grid[1] = 1.0f / c.cell_size;
    u.grid[2] = c.origin.x;
    u.grid[3] = c.origin.y;
    u.phys[0] = c.gravity;
    u.phys[1] = c.sea_level;
    u.phys[2] = c.dry_threshold;
    u.solver[0] = c.cfl;
    u.solver[1] = c.manning;
    u.solver[2] = c.breaking_onset;
    u.solver[3] = c.breaking_stop;
    u.foam[0] = c.foam_decay;
    u.foam[1] = c.foam_injection;
    u.foam[2] = static_cast<f32>(c.sponge_cells);
    u.foam[3] = wetness_decay;
    u.time[0] = dt;
    u.time[1] = static_cast<f32>(time);
    u.time[2] = dt > 0.0f ? 1.0f / dt : 0.0f;
    u.bathy[0] = bathy.origin_x;
    u.bathy[1] = bathy.origin_z;
    u.bathy[2] = bathy.texel;
    u.dims[0] = std::max(c.nx, 2u);
    u.dims[1] = std::max(c.nz, 2u);
    u.dims[2] = substeps;
    u.bounds[0] = boundary_code(c.west);
    u.bounds[1] = boundary_code(c.east);
    u.bounds[2] = boundary_code(c.south);
    u.bounds[3] = boundary_code(c.north);
    u.bathy_dims[0] = bathy.width;
    u.bathy_dims[1] = bathy.height;
    return u;
}

SwGpuPlan build_sw_frame_plan(const physics::ShallowWaterConfig& cfg, f64 time, f32 dt, u32 substeps,
                              const SwBathymetryTexture& bathy, f32 wetness_decay) {
    SwGpuPlan plan;
    if (!(dt > 0.0f) || cfg.nx < 2 || cfg.nz < 2) return plan;
    plan.valid = true;
    plan.substeps = std::clamp(substeps, kSwMinSubsteps, std::max(cfg.max_substeps, kSwMinSubsteps));
    plan.sim = build_sw_uniform(cfg, time, dt, plan.substeps, bathy, wetness_decay);

    const u32 nx = cfg.nx, nz = cfg.nz;
    const u32 gcx = ceil_div(nx, kSwTileSize), gcz = ceil_div(nz, kSwTileSize);
    const u32 gpx = ceil_div(nx + 2 * kSwGhost, kSwTileSize), gpz = ceil_div(nz + 2 * kSwGhost, kSwTileSize);
    const u32 gfx = ceil_div(nx + 1, kSwTileSize), gfz = ceil_div(nz + 1, kSwTileSize);
    const auto add = [&](SwKernel k, u32 x, u32 y, u32 mode = 0, u32 stage = 0) {
        plan.dispatches.push_back(SwDispatch{k, {x, y, 1}, SwPushConstants{mode, stage, 0, 0}, true});
    };

    add(SwKernel::Boundary, gpx, gpz, 0);          // BB = b + p over the padded grid
    add(SwKernel::BreakingFoam, gcx, gcz, 0);      // hysteresis / eddy viscosity from last frame's dEta/dt
    add(SwKernel::Control, 1, 1, 0);               // remaining = dt
    for (u32 s = 0; s < plan.substeps; ++s) {
        add(SwKernel::MaxSpeed, ceil_div(nz, 64), 1);
        add(SwKernel::Control, 1, 1, 1);           // finish previous sub-step, plan this one (dt_sub)
        for (u32 stage = 0; stage < 2; ++stage) {
            add(SwKernel::Boundary, gpx, gpz, 1, stage);
            add(SwKernel::Face, gfx, gfz, 0, stage);
            add(SwKernel::Theta, gcx, gcz, 0, stage);
            add(SwKernel::Update, gcx, gcz, 0, stage);
        }
        add(SwKernel::Damping, gcx, gcz);          // S2 -> S0: friction, eddy viscosity, sponge
    }
    add(SwKernel::BreakingFoam, gcx, gcz, 1);      // foam injection + advection into scratch
    add(SwKernel::BreakingFoam, gcx, gcz, 2);      // commit foam, dEta/dt, wetness, render textures
    return plan;
}

SwGpuPlan build_sw_reset_plan(const physics::ShallowWaterConfig& cfg, const SwBathymetryTexture& bathy) {
    SwGpuPlan plan;
    if (cfg.nx < 2 || cfg.nz < 2) return plan;
    plan.valid = true;
    plan.sim = build_sw_uniform(cfg, 0.0, 0.0f, 0, bathy);
    plan.dispatches.push_back(SwDispatch{SwKernel::Reset, {ceil_div(cfg.nx, kSwTileSize), ceil_div(cfg.nz, kSwTileSize), 1}, {}, true});
    return plan;
}

SwGpuPlan build_sw_pressure_clear_plan(const physics::ShallowWaterConfig& cfg) {
    SwGpuPlan plan;
    if (cfg.nx < 2 || cfg.nz < 2) return plan;
    plan.valid = true;
    plan.sim = build_sw_uniform(cfg, 0.0, 0.0f, 0, SwBathymetryTexture{});
    plan.dispatches.push_back(
        SwDispatch{SwKernel::PressureClear, {ceil_div(cfg.nx, kSwTileSize), ceil_div(cfg.nz, kSwTileSize), 1}, {}, true});
    return plan;
}

SwGpuPlan build_sw_shift_plan(const physics::ShallowWaterConfig& cfg, i32 sx, i32 sz, const SwBathymetryTexture& bathy) {
    SwGpuPlan plan;
    if (cfg.nx < 2 || cfg.nz < 2 || (sx == 0 && sz == 0)) return plan;
    plan.valid = true;
    physics::ShallowWaterConfig moved = cfg;
    moved.origin.x += static_cast<f32>(sx) * cfg.cell_size;
    moved.origin.y += static_cast<f32>(sz) * cfg.cell_size;
    plan.sim = build_sw_uniform(moved, 0.0, 0.0f, 0, bathy);
    const u32 gx = ceil_div(cfg.nx, kSwTileSize), gz = ceil_div(cfg.nz, kSwTileSize);
    for (u32 grp = 0; grp < 3; ++grp) {
        // per field group: gather into scratch (mode = grp), then scatter back (mode = grp + 3)
        for (u32 mode : {grp, grp + 3}) {
            plan.dispatches.push_back(SwDispatch{SwKernel::Shift, {gx, gz, 1}, SwPushConstants{mode, 0, sx, sz}, true});
        }
    }
    return plan;
}

u32 suggest_sw_substeps(u32 previous_used, u32 max_substeps) noexcept {
    return std::clamp(previous_used + 1, kSwMinSubsteps, std::max(max_substeps, kSwMinSubsteps));
}

std::vector<f32> pack_sw_bed(const physics::ShallowWaterConfig& cfg, const physics::BathymetryFn& fn) {
    std::vector<f32> bed(static_cast<usize>(cfg.nx) * cfg.nz, 0.0f);
    for (u32 k = 0; k < cfg.nz; ++k)
        for (u32 i = 0; i < cfg.nx; ++i) {
            const f32 x = cfg.origin.x + (static_cast<f32>(i) + 0.5f) * cfg.cell_size;
            const f32 z = cfg.origin.y + (static_cast<f32>(k) + 0.5f) * cfg.cell_size;
            bed[static_cast<usize>(k) * cfg.nx + i] = fn ? fn(x, z) : 0.0f;
        }
    return bed;
}

std::vector<f32> pack_sw_bathymetry_texture(const SwBathymetryTexture& t, const physics::BathymetryFn& fn) {
    std::vector<f32> out(static_cast<usize>(t.width) * t.height, 0.0f);
    for (u32 k = 0; k < t.height; ++k)
        for (u32 i = 0; i < t.width; ++i) {
            const f32 x = t.origin_x + (static_cast<f32>(i) + 0.5f) * t.texel;
            const f32 z = t.origin_z + (static_cast<f32>(k) + 0.5f) * t.texel;
            out[static_cast<usize>(k) * t.width + i] = fn ? fn(x, z) : 0.0f;
        }
    return out;
}

std::vector<f32> pack_sw_inflow(const physics::ShallowWaterConfig& cfg, f64 t0, f64 t1) {
    const u32 nx = cfg.nx, nz = cfg.nz;
    std::vector<f32> out(static_cast<usize>(sw_inflow_slots(nx, nz)) * 2, cfg.sea_level);
    const f32 dx = cfg.cell_size;
    const f32 ox = cfg.origin.x, oz = cfg.origin.y;
    const auto eval = [&](usize slot, f32 wx, f32 wz) {
        out[slot * 2] = cfg.inflow ? cfg.inflow(wx, wz, t0) : cfg.sea_level;
        out[slot * 2 + 1] = cfg.inflow ? cfg.inflow(wx, wz, t1) : cfg.sea_level;
    };
    const usize west = 0, east = static_cast<usize>(nz) * 2, south = static_cast<usize>(nz) * 4,
                north = static_cast<usize>(nz) * 4 + static_cast<usize>(nx + 4) * 2;
    // Positions as in ShallowWaterSim: ghost j (1..2) of an edge, cell centre along it.
    const auto fx = [](f64 v) { return static_cast<f32>(v); };
    for (u32 k = 0; k < nz; ++k) {
        const f64 wz = static_cast<f64>(oz) + (static_cast<f64>(k) + 0.5) * dx;
        for (u32 j = 1; j <= kSwGhost; ++j) {
            if (cfg.west == physics::ShallowWaterBoundary::Inflow)
                eval(west + static_cast<usize>(k) * 2 + (j - 1), fx(static_cast<f64>(ox) + (0.5 - j) * dx), fx(wz));
            if (cfg.east == physics::ShallowWaterBoundary::Inflow)
                eval(east + static_cast<usize>(k) * 2 + (j - 1), fx(static_cast<f64>(ox) + (static_cast<f64>(nx) - 1 + j + 0.5) * dx), fx(wz));
        }
    }
    for (i32 i = -static_cast<i32>(kSwGhost); i < static_cast<i32>(nx + kSwGhost); ++i) {
        const f64 wx = static_cast<f64>(ox) + (static_cast<f64>(i) + 0.5) * dx;
        for (u32 j = 1; j <= kSwGhost; ++j) {
            const usize a = static_cast<usize>(i + static_cast<i32>(kSwGhost)) * 2 + (j - 1);
            if (cfg.south == physics::ShallowWaterBoundary::Inflow)
                eval(south + a, fx(wx), fx(static_cast<f64>(oz) + (0.5 - j) * dx));
            if (cfg.north == physics::ShallowWaterBoundary::Inflow)
                eval(north + a, fx(wx), fx(static_cast<f64>(oz) + (static_cast<f64>(nz) - 1 + j + 0.5) * dx));
        }
    }
    return out;
}

CoastalRenderUniform build_coastal_uniform(const physics::ShallowWaterConfig& cfg, const SwBathymetryTexture& bathy,
                                           const physics::OceanParams* ocean, f32 sea_level, u32 blend_cells,
                                           f32 min_depth_taper, bool enabled) noexcept {
    CoastalRenderUniform u{};
    u.swe_rect[0] = cfg.origin.x;
    u.swe_rect[1] = cfg.origin.y;
    u.swe_rect[2] = 1.0f / (static_cast<f32>(cfg.nx) * cfg.cell_size);
    u.swe_rect[3] = 1.0f / (static_cast<f32>(cfg.nz) * cfg.cell_size);
    u.swe_cells[0] = static_cast<f32>(cfg.nx);
    u.swe_cells[1] = static_cast<f32>(cfg.nz);
    u.swe_cells[2] = cfg.cell_size;
    u.swe_cells[3] = static_cast<f32>(blend_cells);
    u.bathy_rect[0] = bathy.origin_x;
    u.bathy_rect[1] = bathy.origin_z;
    u.bathy_rect[2] = 1.0f / (static_cast<f32>(std::max(bathy.width, 1u)) * bathy.texel);
    u.bathy_rect[3] = 1.0f / (static_cast<f32>(std::max(bathy.height, 1u)) * bathy.texel);
    if (ocean) {
        // identical derivation to CoastalWater's constructor
        const physics::OceanSpectrumInfo info = physics::ocean_spectrum_info(*ocean);
        const f64 w = info.peak_omega;
        if (w > 0.0) {
            const f32 peak_k = static_cast<f32>(w * w / 9.81);
            u.ocean[0] = static_cast<f32>(w);
            u.ocean[1] = static_cast<f32>(0.5 * w / peak_k);
        }
        u.ocean[2] = info.significant_wave_height;
    }
    u.ocean[3] = min_depth_taper;
    u.look[0] = sea_level;
    u.look[1] = 0.55f;
    u.look[2] = 1.0f;
    u.look[3] = 1.0f;
    u.flags[0] = enabled ? 1u : 0u;
    return u;
}

} // namespace nova::renderer
