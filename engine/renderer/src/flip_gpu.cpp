#include "nova/renderer/flip_gpu.hpp"

#include <algorithm>

namespace nova::renderer {

const char* flip_kernel_entry(FlipKernel k) noexcept {
    switch (k) {
    case FlipKernel::ClearGrid:      return "flipClearGridCS";
    case FlipKernel::P2g:            return "flipP2gCS";
    case FlipKernel::GridForce:      return "flipGridForceCS";
    case FlipKernel::Divergence:     return "flipDivergenceCS";
    case FlipKernel::PressureJacobi: return "flipPressureJacobiCS";
    case FlipKernel::ApplyPressure:  return "flipApplyPressureCS";
    case FlipKernel::G2pAdvect:      return "flipG2pAdvectCS";
    }
    return "flipClearGridCS";
}

std::array<FlipResourceDesc, kFlipResourceCount> flip_resources(const physics::FlipConfig& cfg) noexcept {
    const u32 nx = std::max(cfg.nx, 4u);
    const u32 ny = std::max(cfg.ny, 4u);
    const u32 nz = std::max(cfg.nz, 4u);
    const usize n_cells = static_cast<usize>(nx) * ny * nz;
    const usize nu = static_cast<usize>(nx + 1u) * ny * nz;
    const usize nv = static_cast<usize>(nx) * (ny + 1u) * nz;
    const usize nw = static_cast<usize>(nx) * ny * (nz + 1u);
    const usize np = std::max<usize>(cfg.max_particles, 64u);

    return {{
        {0u,  true,  sizeof(FlipSimUniform)},
        {1u,  false, np * sizeof(GpuFlipParticle)},
        {2u,  false, nu * sizeof(i32)},
        {3u,  false, nv * sizeof(i32)},
        {4u,  false, nw * sizeof(i32)},
        {5u,  false, nu * sizeof(u32)},
        {6u,  false, nv * sizeof(u32)},
        {7u,  false, nw * sizeof(u32)},
        {8u,  false, nu * sizeof(f32)},
        {9u,  false, nv * sizeof(f32)},
        {10u, false, nw * sizeof(f32)},
        {11u, false, nu * sizeof(f32)},
        {12u, false, nv * sizeof(f32)},
        {13u, false, nw * sizeof(f32)},
        {14u, false, n_cells * sizeof(u32)},
        {15u, false, n_cells * sizeof(f32)},
        {16u, false, n_cells * sizeof(f32)},
        {17u, false, n_cells * sizeof(f32)},
    }};
}

FlipGpuPlan build_flip_plan(const physics::FlipConfig& cfg, u32 particle_count, f32 dt,
                            u32 jacobi_iters, const physics::FlipSolidBody* primary_sphere) {
    FlipGpuPlan plan{};
    if (particle_count == 0 || !(dt > 0.0f) || cfg.nx < 4u || cfg.ny < 4u || cfg.nz < 4u) {
        return plan; // 0 dispatches when idle!
    }
    const u32 pc = std::min(particle_count, cfg.max_particles);
    plan.sim.origin_dx[0] = cfg.origin.x;
    plan.sim.origin_dx[1] = cfg.origin.y;
    plan.sim.origin_dx[2] = cfg.origin.z;
    plan.sim.origin_dx[3] = cfg.cell_size;
    plan.sim.phys[0] = cfg.gravity;
    plan.sim.phys[1] = cfg.density;
    plan.sim.phys[2] = cfg.flip_ratio;
    plan.sim.phys[3] = dt;
    plan.sim.dims[0] = cfg.nx;
    plan.sim.dims[1] = cfg.ny;
    plan.sim.dims[2] = cfg.nz;
    plan.sim.dims[3] = pc;
    plan.sim.flags[0] = cfg.open_top ? 1u : 0u;
    plan.sim.flags[1] = cfg.open_sides ? 1u : 0u;
    plan.sim.flags[2] = (primary_sphere && primary_sphere->kind == physics::FlipSolidKind::Sphere) ? 1u : 0u;
    plan.sim.flags[3] = 0u;
    if (primary_sphere && primary_sphere->kind == physics::FlipSolidKind::Sphere) {
        plan.sim.sphere_solid[0] = primary_sphere->center.x;
        plan.sim.sphere_solid[1] = primary_sphere->center.y;
        plan.sim.sphere_solid[2] = primary_sphere->center.z;
        plan.sim.sphere_solid[3] = primary_sphere->half_extents.x;
    } else {
        plan.sim.sphere_solid[3] = 0.0f;
    }

    const u32 gx_f = (cfg.nx + 1u + 3u) / 4u;
    const u32 gy_f = (cfg.ny + 1u + 3u) / 4u;
    const u32 gz_f = (cfg.nz + 1u + 3u) / 4u;
    const u32 gx_c = (cfg.nx + 3u) / 4u;
    const u32 gy_c = (cfg.ny + 3u) / 4u;
    const u32 gz_c = (cfg.nz + 3u) / 4u;
    const u32 gp = (pc + 63u) / 64u;

    const u32 n_jac = std::clamp(jacobi_iters, 2u, 128u);
    plan.dispatches.reserve(6u + n_jac);
    plan.dispatches.push_back({FlipKernel::ClearGrid,     {gx_f, gy_f, gz_f}, {0u, pc, 0u, 0u}, true});
    plan.dispatches.push_back({FlipKernel::P2g,           {gp, 1u, 1u},       {0u, pc, 0u, 0u}, true});
    plan.dispatches.push_back({FlipKernel::GridForce,     {gx_f, gy_f, gz_f}, {0u, pc, 0u, 0u}, true});
    plan.dispatches.push_back({FlipKernel::Divergence,    {gx_c, gy_c, gz_c}, {0u, pc, 0u, 0u}, true});
    for (u32 it = 0; it < n_jac; ++it) {
        plan.dispatches.push_back({FlipKernel::PressureJacobi, {gx_c, gy_c, gz_c}, {it & 1u, pc, 0u, 0u}, true});
    }
    const u32 final_p_stage = (n_jac & 1u); // odd iters -> p1 holds result (stage 1), even -> p0 (stage 0)
    plan.dispatches.push_back({FlipKernel::ApplyPressure, {gx_f, gy_f, gz_f}, {final_p_stage, pc, 0u, 0u}, true});
    plan.dispatches.push_back({FlipKernel::G2pAdvect,     {gp, 1u, 1u},       {0u, pc, 0u, 0u}, true});
    plan.valid = true;
    return plan;
}

std::vector<GpuFlipParticle> pack_flip_particles(std::span<const physics::FlipParticle> src) {
    std::vector<GpuFlipParticle> out(src.size());
    for (usize i = 0; i < src.size(); ++i) {
        out[i].pos_vol[0] = src[i].pos.x;
        out[i].pos_vol[1] = src[i].pos.y;
        out[i].pos_vol[2] = src[i].pos.z;
        out[i].pos_vol[3] = src[i].volume;
        out[i].vel_pad[0] = src[i].vel.x;
        out[i].vel_pad[1] = src[i].vel.y;
        out[i].vel_pad[2] = src[i].vel.z;
        out[i].vel_pad[3] = 0.0f;
    }
    return out;
}

std::vector<physics::FlipParticle> unpack_flip_particles(std::span<const GpuFlipParticle> src) {
    std::vector<physics::FlipParticle> out(src.size());
    for (usize i = 0; i < src.size(); ++i) {
        out[i].pos = {src[i].pos_vol[0], src[i].pos_vol[1], src[i].pos_vol[2]};
        out[i].volume = src[i].pos_vol[3];
        out[i].vel = {src[i].vel_pad[0], src[i].vel_pad[1], src[i].vel_pad[2]};
    }
    return out;
}

} // namespace nova::renderer
