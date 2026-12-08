#include "nova/physics/flip.hpp"
#include "nova/physics/shallow_water.hpp"
#include "nova/physics/whitewater.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>

namespace nova::physics {

namespace {

inline f32 clampf(f32 x, f32 lo, f32 hi) noexcept {
    return std::max(lo, std::min(x, hi));
}

inline math::Vec3 cross3(math::Vec3 a, math::Vec3 b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline f32 dot3(math::Vec3 a, math::Vec3 b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline f32 len3(math::Vec3 a) noexcept {
    return std::sqrt(dot3(a, a));
}

inline math::Vec3 norm3(math::Vec3 a) noexcept {
    const f32 l = len3(a);
    return l > 1e-8f ? math::Vec3{a.x / l, a.y / l, a.z / l} : math::Vec3{0.0f, 1.0f, 0.0f};
}

inline f32 hash_u32(u32 x) noexcept {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return static_cast<f32>(x & 0x00FFFFFFu) / static_cast<f32>(0x01000000u);
}

// Trilinear interpolation on a 3D MAC face array with dimensions (sx, sy, sz).
f32 sample_mac(const std::vector<f32>& arr, u32 sx, u32 sy, u32 sz,
               f32 gx, f32 gy, f32 gz) noexcept {
    gx = clampf(gx, 0.0f, static_cast<f32>(sx - 1u) - 1e-5f);
    gy = clampf(gy, 0.0f, static_cast<f32>(sy - 1u) - 1e-5f);
    gz = clampf(gz, 0.0f, static_cast<f32>(sz - 1u) - 1e-5f);

    const u32 i0 = static_cast<u32>(gx);
    const u32 j0 = static_cast<u32>(gy);
    const u32 k0 = static_cast<u32>(gz);
    const u32 i1 = std::min(i0 + 1u, sx - 1u);
    const u32 j1 = std::min(j0 + 1u, sy - 1u);
    const u32 k1 = std::min(k0 + 1u, sz - 1u);

    const f32 fx = gx - static_cast<f32>(i0);
    const f32 fy = gy - static_cast<f32>(j0);
    const f32 fz = gz - static_cast<f32>(k0);

    auto at = [&](u32 i, u32 j, u32 k) -> f32 {
        return arr[(static_cast<usize>(k) * sy + j) * sx + i];
    };

    const f32 c00 = at(i0, j0, k0) * (1.0f - fx) + at(i1, j0, k0) * fx;
    const f32 c10 = at(i0, j1, k0) * (1.0f - fx) + at(i1, j1, k0) * fx;
    const f32 c01 = at(i0, j0, k1) * (1.0f - fx) + at(i1, j0, k1) * fx;
    const f32 c11 = at(i0, j1, k1) * (1.0f - fx) + at(i1, j1, k1) * fx;
    const f32 c0 = c00 * (1.0f - fy) + c10 * fy;
    const f32 c1 = c01 * (1.0f - fy) + c11 * fy;
    return c0 * (1.0f - fz) + c1 * fz;
}

f32 sample_mac_diff(const std::vector<f32>& cur, const std::vector<f32>& old,
                    u32 sx, u32 sy, u32 sz, f32 gx, f32 gy, f32 gz) noexcept {
    gx = clampf(gx, 0.0f, static_cast<f32>(sx - 1u) - 1e-5f);
    gy = clampf(gy, 0.0f, static_cast<f32>(sy - 1u) - 1e-5f);
    gz = clampf(gz, 0.0f, static_cast<f32>(sz - 1u) - 1e-5f);

    const u32 i0 = static_cast<u32>(gx);
    const u32 j0 = static_cast<u32>(gy);
    const u32 k0 = static_cast<u32>(gz);
    const u32 i1 = std::min(i0 + 1u, sx - 1u);
    const u32 j1 = std::min(j0 + 1u, sy - 1u);
    const u32 k1 = std::min(k0 + 1u, sz - 1u);

    const f32 fx = gx - static_cast<f32>(i0);
    const f32 fy = gy - static_cast<f32>(j0);
    const f32 fz = gz - static_cast<f32>(k0);

    auto at = [&](u32 i, u32 j, u32 k) -> f32 {
        const usize idx = (static_cast<usize>(k) * sy + j) * sx + i;
        return cur[idx] - old[idx];
    };

    const f32 c00 = at(i0, j0, k0) * (1.0f - fx) + at(i1, j0, k0) * fx;
    const f32 c10 = at(i0, j1, k0) * (1.0f - fx) + at(i1, j1, k0) * fx;
    const f32 c01 = at(i0, j0, k1) * (1.0f - fx) + at(i1, j0, k1) * fx;
    const f32 c11 = at(i0, j1, k1) * (1.0f - fx) + at(i1, j1, k1) * fx;
    const f32 c0 = c00 * (1.0f - fy) + c10 * fy;
    const f32 c1 = c01 * (1.0f - fy) + c11 * fy;
    return c0 * (1.0f - fz) + c1 * fz;
}

void splat_mac(std::vector<f32>& vel_sum, std::vector<f32>& w_sum,
               u32 sx, u32 sy, u32 sz, f32 gx, f32 gy, f32 gz, f32 val) noexcept {
    gx = clampf(gx, 0.0f, static_cast<f32>(sx - 1u) - 1e-5f);
    gy = clampf(gy, 0.0f, static_cast<f32>(sy - 1u) - 1e-5f);
    gz = clampf(gz, 0.0f, static_cast<f32>(sz - 1u) - 1e-5f);

    const u32 i0 = static_cast<u32>(gx);
    const u32 j0 = static_cast<u32>(gy);
    const u32 k0 = static_cast<u32>(gz);
    const u32 i1 = std::min(i0 + 1u, sx - 1u);
    const u32 j1 = std::min(j0 + 1u, sy - 1u);
    const u32 k1 = std::min(k0 + 1u, sz - 1u);

    const f32 fx = gx - static_cast<f32>(i0);
    const f32 fy = gy - static_cast<f32>(j0);
    const f32 fz = gz - static_cast<f32>(k0);

    const f32 wx[2] = {1.0f - fx, fx};
    const f32 wy[2] = {1.0f - fy, fy};
    const f32 wz[2] = {1.0f - fz, fz};
    const u32 ix[2] = {i0, i1};
    const u32 iy[2] = {j0, j1};
    const u32 iz[2] = {k0, k1};

    for (int dk = 0; dk < 2; ++dk) {
        for (int dj = 0; dj < 2; ++dj) {
            const f32 wjk = wy[dj] * wz[dk];
            const usize row = (static_cast<usize>(iz[dk]) * sy + iy[dj]) * sx;
            for (int di = 0; di < 2; ++di) {
                const f32 w = wx[di] * wjk;
                const usize idx = row + ix[di];
                vel_sum[idx] += w * val;
                w_sum[idx] += w;
            }
        }
    }
}

void splat_mac_apic(std::vector<f32>& vel_sum, std::vector<f32>& w_sum,
                    u32 sx, u32 sy, u32 sz, f32 gx, f32 gy, f32 gz,
                    f32 val, math::Vec3 c_row, f32 dx) noexcept {
    gx = clampf(gx, 0.0f, static_cast<f32>(sx - 1u) - 1e-5f);
    gy = clampf(gy, 0.0f, static_cast<f32>(sy - 1u) - 1e-5f);
    gz = clampf(gz, 0.0f, static_cast<f32>(sz - 1u) - 1e-5f);

    const u32 i0 = static_cast<u32>(gx);
    const u32 j0 = static_cast<u32>(gy);
    const u32 k0 = static_cast<u32>(gz);
    const u32 i1 = std::min(i0 + 1u, sx - 1u);
    const u32 j1 = std::min(j0 + 1u, sy - 1u);
    const u32 k1 = std::min(k0 + 1u, sz - 1u);

    const f32 fx = gx - static_cast<f32>(i0);
    const f32 fy = gy - static_cast<f32>(j0);
    const f32 fz = gz - static_cast<f32>(k0);

    const f32 wx[2] = {1.0f - fx, fx};
    const f32 wy[2] = {1.0f - fy, fy};
    const f32 wz[2] = {1.0f - fz, fz};
    const u32 ix[2] = {i0, i1};
    const u32 iy[2] = {j0, j1};
    const u32 iz[2] = {k0, k1};

    for (int dk = 0; dk < 2; ++dk) {
        const f32 dz_m = (static_cast<f32>(iz[dk]) - gz) * dx;
        for (int dj = 0; dj < 2; ++dj) {
            const f32 dy_m = (static_cast<f32>(iy[dj]) - gy) * dx;
            const f32 wjk = wy[dj] * wz[dk];
            const usize row = (static_cast<usize>(iz[dk]) * sy + iy[dj]) * sx;
            for (int di = 0; di < 2; ++di) {
                const f32 dx_m = (static_cast<f32>(ix[di]) - gx) * dx;
                const f32 w = wx[di] * wjk;
                const f32 v_aff = val + c_row.x * dx_m + c_row.y * dy_m + c_row.z * dz_m;
                const usize idx = row + ix[di];
                vel_sum[idx] += w * v_aff;
                w_sum[idx] += w;
            }
        }
    }
}

math::Vec3 gather_apic_c(const std::vector<f32>& arr, u32 sx, u32 sy, u32 sz,
                         f32 gx, f32 gy, f32 gz, f32 dx) noexcept {
    gx = clampf(gx, 0.0f, static_cast<f32>(sx - 1u) - 1e-5f);
    gy = clampf(gy, 0.0f, static_cast<f32>(sy - 1u) - 1e-5f);
    gz = clampf(gz, 0.0f, static_cast<f32>(sz - 1u) - 1e-5f);

    const u32 i0 = static_cast<u32>(gx);
    const u32 j0 = static_cast<u32>(gy);
    const u32 k0 = static_cast<u32>(gz);
    const u32 i1 = std::min(i0 + 1u, sx - 1u);
    const u32 j1 = std::min(j0 + 1u, sy - 1u);
    const u32 k1 = std::min(k0 + 1u, sz - 1u);

    const f32 fx = gx - static_cast<f32>(i0);
    const f32 fy = gy - static_cast<f32>(j0);
    const f32 fz = gz - static_cast<f32>(k0);

    const f32 wx[2] = {1.0f - fx, fx};
    const f32 wy[2] = {1.0f - fy, fy};
    const f32 wz[2] = {1.0f - fz, fz};
    const f32 dwx[2] = {-1.0f / dx, 1.0f / dx};
    const f32 dwy[2] = {-1.0f / dx, 1.0f / dx};
    const f32 dwz[2] = {-1.0f / dx, 1.0f / dx};
    const u32 ix[2] = {i0, i1};
    const u32 iy[2] = {j0, j1};
    const u32 iz[2] = {k0, k1};

    math::Vec3 c{0.0f, 0.0f, 0.0f};
    for (int dk = 0; dk < 2; ++dk) {
        for (int dj = 0; dj < 2; ++dj) {
            const usize row = (static_cast<usize>(iz[dk]) * sy + iy[dj]) * sx;
            for (int di = 0; di < 2; ++di) {
                const f32 v = arr[row + ix[di]];
                c.x += v * dwx[di] * wy[dj] * wz[dk];
                c.y += v * wx[di] * dwy[dj] * wz[dk];
                c.z += v * wx[di] * wy[dj] * dwz[dk];
            }
        }
    }
    return c;
}

} // namespace

// -------------------------------------------------------------------------------------------------
// FlipSolidBody
// -------------------------------------------------------------------------------------------------
f32 FlipSolidBody::signed_distance(math::Vec3 p) const noexcept {
    if (kind == FlipSolidKind::Sphere) {
        const math::Vec3 d{p.x - center.x, p.y - center.y, p.z - center.z};
        return len3(d) - half_extents.x;
    }
    if (kind == FlipSolidKind::Box) {
        const math::Vec3 q{
            std::abs(p.x - center.x) - half_extents.x,
            std::abs(p.y - center.y) - half_extents.y,
            std::abs(p.z - center.z) - half_extents.z,
        };
        const math::Vec3 o{std::max(q.x, 0.0f), std::max(q.y, 0.0f), std::max(q.z, 0.0f)};
        return len3(o) + std::min(std::max(q.x, std::max(q.y, q.z)), 0.0f);
    }
    if (planes.empty()) return 1e6f;
    f32 sd = -1e6f;
    for (const FlipSolidPlane& pl : planes) {
        sd = std::max(sd, dot3(pl.normal, p) - pl.d);
    }
    return sd;
}

math::Vec3 FlipSolidBody::velocity_at(math::Vec3 p) const noexcept {
    const math::Vec3 r{p.x - center.x, p.y - center.y, p.z - center.z};
    const math::Vec3 w_x_r = cross3(angular_vel, r);
    return {linear_vel.x + w_x_r.x, linear_vel.y + w_x_r.y, linear_vel.z + w_x_r.z};
}

// -------------------------------------------------------------------------------------------------
// FlipSim
// -------------------------------------------------------------------------------------------------
FlipSim::FlipSim(const FlipConfig& cfg) : cfg_(cfg) {
    cfg_.nx = std::max(cfg_.nx, 4u);
    cfg_.ny = std::max(cfg_.ny, 4u);
    cfg_.nz = std::max(cfg_.nz, 4u);
    cfg_.cell_size = std::max(cfg_.cell_size, 1e-4f);
    cfg_.density = std::max(cfg_.density, 1.0f);
    cfg_.particles_per_cell = std::max(cfg_.particles_per_cell, 1u);

    const usize n_cells = static_cast<usize>(cfg_.nx) * cfg_.ny * cfg_.nz;
    const usize nu = static_cast<usize>(cfg_.nx + 1u) * cfg_.ny * cfg_.nz;
    const usize nv = static_cast<usize>(cfg_.nx) * (cfg_.ny + 1u) * cfg_.nz;
    const usize nw = static_cast<usize>(cfg_.nx) * cfg_.ny * (cfg_.nz + 1u);

    u_.assign(nu, 0.0f);
    v_.assign(nv, 0.0f);
    w_.assign(nw, 0.0f);
    u_old_.assign(nu, 0.0f);
    v_old_.assign(nv, 0.0f);
    w_old_.assign(nw, 0.0f);
    u_weight_.assign(nu, 0.0f);
    v_weight_.assign(nv, 0.0f);
    w_weight_.assign(nw, 0.0f);
    u_valid_.assign(nu, 0u);
    v_valid_.assign(nv, 0u);
    w_valid_.assign(nw, 0u);

    cell_.assign(n_cells, FlipCellType::Air);
    cell_solid_idx_.assign(n_cells, -1);
    pressure_.assign(n_cells, 0.0f);
    rhs_.assign(n_cells, 0.0f);

    a_diag_.assign(n_cells, 0.0f);
    a_plus_x_.assign(n_cells, 0.0f);
    a_plus_y_.assign(n_cells, 0.0f);
    a_plus_z_.assign(n_cells, 0.0f);
    precon_.assign(n_cells, 0.0f);
    cg_r_.assign(n_cells, 0.0f);
    cg_z_.assign(n_cells, 0.0f);
    cg_s_.assign(n_cells, 0.0f);
    cg_q_.assign(n_cells, 0.0f);
}

void FlipSim::reset() {
    clear_particles();
    std::fill(u_.begin(), u_.end(), 0.0f);
    std::fill(v_.begin(), v_.end(), 0.0f);
    std::fill(w_.begin(), w_.end(), 0.0f);
    std::fill(pressure_.begin(), pressure_.end(), 0.0f);
    std::fill(cell_.begin(), cell_.end(), FlipCellType::Air);
    last_substeps_ = 0;
    last_cg_iters_ = 0;
    last_cg_residual_ = 0.0f;
}

void FlipSim::clear_particles() {
    particles_.clear();
}

void FlipSim::seed_box(math::Vec3 bmin, math::Vec3 bmax, math::Vec3 initial_vel, bool jitter) {
    const f32 dx = cfg_.cell_size;
    const f32 vol_cell = dx * dx * dx;
    const f32 vol_p = vol_cell / 8.0f;

    const u32 i0 = static_cast<u32>(std::max(0, static_cast<i32>(std::floor((bmin.x - cfg_.origin.x) / dx))));
    const u32 j0 = static_cast<u32>(std::max(0, static_cast<i32>(std::floor((bmin.y - cfg_.origin.y) / dx))));
    const u32 k0 = static_cast<u32>(std::max(0, static_cast<i32>(std::floor((bmin.z - cfg_.origin.z) / dx))));
    const u32 i1 = std::min(cfg_.nx, static_cast<u32>(std::max(0, static_cast<i32>(std::ceil((bmax.x - cfg_.origin.x) / dx)))));
    const u32 j1 = std::min(cfg_.ny, static_cast<u32>(std::max(0, static_cast<i32>(std::ceil((bmax.y - cfg_.origin.y) / dx)))));
    const u32 k1 = std::min(cfg_.nz, static_cast<u32>(std::max(0, static_cast<i32>(std::ceil((bmax.z - cfg_.origin.z) / dx)))));

    u32 seed = 0x13579BDFu;
    for (u32 k = k0; k < k1; ++k) {
        for (u32 j = j0; j < j1; ++j) {
            for (u32 i = i0; i < i1; ++i) {
                for (u32 sz = 0; sz < 2; ++sz) {
                    for (u32 sy = 0; sy < 2; ++sy) {
                        for (u32 sx = 0; sx < 2; ++sx) {
                            if (particles_.size() >= cfg_.max_particles) return;
                            const f32 jx = jitter ? (hash_u32(seed++) - 0.5f) * 0.25f : 0.0f;
                            const f32 jy = jitter ? (hash_u32(seed++) - 0.5f) * 0.25f : 0.0f;
                            const f32 jz = jitter ? (hash_u32(seed++) - 0.5f) * 0.25f : 0.0f;
                            const math::Vec3 p{
                                cfg_.origin.x + (static_cast<f32>(i) + 0.25f + 0.5f * static_cast<f32>(sx) + jx) * dx,
                                cfg_.origin.y + (static_cast<f32>(j) + 0.25f + 0.5f * static_cast<f32>(sy) + jy) * dx,
                                cfg_.origin.z + (static_cast<f32>(k) + 0.25f + 0.5f * static_cast<f32>(sz) + jz) * dx,
                            };
                            if (p.x < bmin.x || p.x > bmax.x || p.y < bmin.y || p.y > bmax.y || p.z < bmin.z || p.z > bmax.z) {
                                continue;
                            }
                            FlipParticle fp{};
                            fp.pos = p;
                            fp.vel = initial_vel;
                            fp.volume = vol_p;
                            particles_.push_back(fp);
                        }
                    }
                }
            }
        }
    }
}

f32 FlipSim::seed_from_shallow_water(const ShallowWaterSim& swe, f32 max_depth_below_surface) {
    const f32 dx = cfg_.cell_size;
    const f32 vol_p = (dx * dx * dx) / 8.0f;
    f64 total_vol = 0.0;

    for (u32 k = 0; k < cfg_.nz; ++k) {
        const f32 wz = cfg_.origin.z + (static_cast<f32>(k) + 0.5f) * dx;
        for (u32 i = 0; i < cfg_.nx; ++i) {
            const f32 wx = cfg_.origin.x + (static_cast<f32>(i) + 0.5f) * dx;
            if (!swe.contains(wx, wz)) continue;
            const f32 h = swe.water_depth_at(wx, wz);
            if (h <= 1e-4f) continue;
            const f32 surf_y = swe.surface_at(wx, wz);
            const f32 bot_y = std::max(cfg_.origin.y, surf_y - std::min(h, max_depth_below_surface));
            const math::Vec2 vel2 = swe.velocity_at(wx, wz);
            const f32 vy = swe.vertical_velocity_at(wx, wz);
            const math::Vec3 v3{vel2.x, vy, vel2.y};

            // Exact column volume in this (i, k) cell: (surf_y - bot_y) * dx^2
            const f32 col_h = std::max(0.0f, std::min(surf_y, cfg_.origin.y + static_cast<f32>(cfg_.ny) * dx) - bot_y);
            if (col_h <= 1e-5f) continue;
            const f32 col_vol = col_h * dx * dx;

            const u32 n_layers = std::max(1u, static_cast<u32>(std::round(col_h / (0.5f * dx))));
            const u32 count_col = n_layers * 4u; // 2x2 horizontally * n_layers vertically
            const f32 vp_exact = col_vol / static_cast<f32>(count_col);
            const f32 dy = col_h / static_cast<f32>(n_layers);

            for (u32 ly = 0; ly < n_layers; ++ly) {
                const f32 py = bot_y + (static_cast<f32>(ly) + 0.5f) * dy;
                for (u32 sz = 0; sz < 2; ++sz) {
                    for (u32 sx = 0; sx < 2; ++sx) {
                        if (particles_.size() >= cfg_.max_particles) return static_cast<f32>(total_vol);
                        FlipParticle fp{};
                        fp.pos = {
                            cfg_.origin.x + (static_cast<f32>(i) + 0.25f + 0.5f * static_cast<f32>(sx)) * dx,
                            py,
                            cfg_.origin.z + (static_cast<f32>(k) + 0.25f + 0.5f * static_cast<f32>(sz)) * dx,
                        };
                        fp.vel = v3;
                        fp.volume = vp_exact > 0.0f ? vp_exact : vol_p;
                        particles_.push_back(fp);
                        total_vol += fp.volume;
                    }
                }
            }
        }
    }
    return static_cast<f32>(total_vol);
}

f32 FlipSim::transfer_to_shallow_water(ShallowWaterSim& swe, bool clear_after) {
    const f32 swe_dx = swe.config().cell_size;
    const f32 swe_area = swe_dx * swe_dx;
    const math::Vec2 swe_orig = swe.origin();
    const u32 snx = swe.nx();
    const u32 snz = swe.nz();

    f64 total_vol = 0.0;
    for (const FlipParticle& p : particles_) {
        if (!(p.volume > 0.0f)) continue;
        const i32 si = static_cast<i32>(std::floor((p.pos.x - swe_orig.x) / swe_dx));
        const i32 sk = static_cast<i32>(std::floor((p.pos.z - swe_orig.y) / swe_dx));
        const u32 ci = static_cast<u32>(std::clamp(si, 0, static_cast<i32>(snx) - 1));
        const u32 ck = static_cast<u32>(std::clamp(sk, 0, static_cast<i32>(snz) - 1));
        const f32 dh = p.volume / swe_area;
        swe.add_volume_momentum(ci, ck, dh, dh * p.vel.x, dh * p.vel.z);
        total_vol += p.volume;
    }
    if (clear_after) clear_particles();
    return static_cast<f32>(total_vol);
}

u32 FlipSim::emit_whitewater(WhitewaterSim& ww, f32 dt, f32 sea_level) const {
    if (particles_.empty() || !(dt > 0.0f)) return 0;
    std::vector<WhitewaterSourceSample> samples;
    samples.reserve(std::min<usize>(particles_.size(), 2048));
    const usize stride = std::max<usize>(1, particles_.size() / 2048);
    for (usize idx = 0; idx < particles_.size(); idx += stride) {
        const FlipParticle& p = particles_[idx];
        const f32 speed2 = dot3(p.vel, p.vel);
        if (speed2 < 1.0f && p.pos.y <= sea_level + cfg_.cell_size) continue;
        WhitewaterSourceSample s{};
        s.position = p.pos;
        s.velocity = p.vel;
        s.normal = {0.0f, 1.0f, 0.0f};
        s.trapped_air = clampf((std::sqrt(speed2) - 1.0f) * 0.25f, 0.0f, 1.0f);
        s.wave_crest = clampf((p.pos.y - sea_level) / std::max(cfg_.cell_size * 4.0f, 0.2f), 0.0f, 1.0f);
        samples.push_back(s);
    }
    if (samples.empty()) return 0;
    return ww.emit(samples, dt);
}

void FlipSim::classify_cells(const std::vector<FlipSolidBody>& solids) {
    const f32 dx = cfg_.cell_size;
    std::fill(cell_.begin(), cell_.end(), FlipCellType::Air);
    std::fill(cell_solid_idx_.begin(), cell_solid_idx_.end(), -1);

    // 1. Mark dynamic solid bodies via cell-center SDF
    if (!solids.empty()) {
        for (u32 k = 0; k < cfg_.nz; ++k) {
            const f32 wz = cfg_.origin.z + (static_cast<f32>(k) + 0.5f) * dx;
            for (u32 j = 0; j < cfg_.ny; ++j) {
                const f32 wy = cfg_.origin.y + (static_cast<f32>(j) + 0.5f) * dx;
                for (u32 i = 0; i < cfg_.nx; ++i) {
                    const f32 wx = cfg_.origin.x + (static_cast<f32>(i) + 0.5f) * dx;
                    const math::Vec3 p{wx, wy, wz};
                    for (usize s = 0; s < solids.size(); ++s) {
                        if (solids[s].signed_distance(p) <= 0.0f) {
                            const u32 idx = cell_index(i, j, k);
                            cell_[idx] = FlipCellType::Solid;
                            cell_solid_idx_[idx] = static_cast<i32>(s);
                            break;
                        }
                    }
                }
            }
        }
    }

    // 2. Mark fluid cells from particle positions (never overwrite Solid cells)
    for (const FlipParticle& p : particles_) {
        const i32 i = std::clamp(static_cast<i32>(std::floor((p.pos.x - cfg_.origin.x) / dx)), 0, static_cast<i32>(cfg_.nx) - 1);
        const i32 j = std::clamp(static_cast<i32>(std::floor((p.pos.y - cfg_.origin.y) / dx)), 0, static_cast<i32>(cfg_.ny) - 1);
        const i32 k = std::clamp(static_cast<i32>(std::floor((p.pos.z - cfg_.origin.z) / dx)), 0, static_cast<i32>(cfg_.nz) - 1);
        const u32 idx = cell_index(static_cast<u32>(i), static_cast<u32>(j), static_cast<u32>(k));
        if (cell_[idx] != FlipCellType::Solid) {
            cell_[idx] = FlipCellType::Fluid;
        }
    }
}

void FlipSim::particles_to_grid() {
    std::fill(u_.begin(), u_.end(), 0.0f);
    std::fill(v_.begin(), v_.end(), 0.0f);
    std::fill(w_.begin(), w_.end(), 0.0f);
    std::fill(u_weight_.begin(), u_weight_.end(), 0.0f);
    std::fill(v_weight_.begin(), v_weight_.end(), 0.0f);
    std::fill(w_weight_.begin(), w_weight_.end(), 0.0f);
    std::fill(u_valid_.begin(), u_valid_.end(), static_cast<u8>(0));
    std::fill(v_valid_.begin(), v_valid_.end(), static_cast<u8>(0));
    std::fill(w_valid_.begin(), w_valid_.end(), static_cast<u8>(0));

    const f32 inv_dx = 1.0f / cfg_.cell_size;
    for (const FlipParticle& p : particles_) {
        const f32 gx = (p.pos.x - cfg_.origin.x) * inv_dx;
        const f32 gy = (p.pos.y - cfg_.origin.y) * inv_dx;
        const f32 gz = (p.pos.z - cfg_.origin.z) * inv_dx;
        if (cfg_.use_apic) {
            splat_mac_apic(u_, u_weight_, cfg_.nx + 1u, cfg_.ny, cfg_.nz, gx, gy - 0.5f, gz - 0.5f, p.vel.x, p.cx, cfg_.cell_size);
            splat_mac_apic(v_, v_weight_, cfg_.nx, cfg_.ny + 1u, cfg_.nz, gx - 0.5f, gy, gz - 0.5f, p.vel.y, p.cy, cfg_.cell_size);
            splat_mac_apic(w_, w_weight_, cfg_.nx, cfg_.ny, cfg_.nz + 1u, gx - 0.5f, gy - 0.5f, gz, p.vel.z, p.cz, cfg_.cell_size);
        } else {
            splat_mac(u_, u_weight_, cfg_.nx + 1u, cfg_.ny, cfg_.nz, gx, gy - 0.5f, gz - 0.5f, p.vel.x);
            splat_mac(v_, v_weight_, cfg_.nx, cfg_.ny + 1u, cfg_.nz, gx - 0.5f, gy, gz - 0.5f, p.vel.y);
            splat_mac(w_, w_weight_, cfg_.nx, cfg_.ny, cfg_.nz + 1u, gx - 0.5f, gy - 0.5f, gz, p.vel.z);
        }
    }

    for (usize i = 0; i < u_.size(); ++i) {
        if (u_weight_[i] > 1e-8f) {
            u_[i] /= u_weight_[i];
            u_valid_[i] = 1u;
        }
    }
    for (usize i = 0; i < v_.size(); ++i) {
        if (v_weight_[i] > 1e-8f) {
            v_[i] /= v_weight_[i];
            v_valid_[i] = 1u;
        }
    }
    for (usize i = 0; i < w_.size(); ++i) {
        if (w_weight_[i] > 1e-8f) {
            w_[i] /= w_weight_[i];
            w_valid_[i] = 1u;
        }
    }

    // Save pre-force / pre-projection grid velocities for FLIP delta (u_new - u_old)
    u_old_ = u_;
    v_old_ = v_;
    w_old_ = w_;
}

void FlipSim::apply_gravity(f32 dt) {
    const f32 dv = -cfg_.gravity * dt;
    for (u32 k = 0; k < cfg_.nz; ++k) {
        for (u32 j = 0; j <= cfg_.ny; ++j) {
            for (u32 i = 0; i < cfg_.nx; ++i) {
                const bool f_lo = (j > 0) && (cell_[cell_index(i, j - 1u, k)] == FlipCellType::Fluid);
                const bool f_hi = (j < cfg_.ny) && (cell_[cell_index(i, j, k)] == FlipCellType::Fluid);
                if (f_lo || f_hi) {
                    v_[v_index(i, j, k)] += dv;
                }
            }
        }
    }
}

void FlipSim::enforce_solid_boundaries(const std::vector<FlipSolidBody>& solids) {
    const f32 dx = cfg_.cell_size;

    // X faces
    for (u32 k = 0; k < cfg_.nz; ++k) {
        const f32 wz = cfg_.origin.z + (static_cast<f32>(k) + 0.5f) * dx;
        for (u32 j = 0; j < cfg_.ny; ++j) {
            const f32 wy = cfg_.origin.y + (static_cast<f32>(j) + 0.5f) * dx;
            for (u32 i = 0; i <= cfg_.nx; ++i) {
                if (!cfg_.open_sides && (i == 0 || i == cfg_.nx)) {
                    u_[u_index(i, j, k)] = 0.0f;
                    continue;
                }
                const i32 s_lo = (i > 0) ? cell_solid_idx_[cell_index(i - 1u, j, k)] : -1;
                const i32 s_hi = (i < cfg_.nx) ? cell_solid_idx_[cell_index(i, j, k)] : -1;
                const i32 s_idx = (s_lo >= 0) ? s_lo : s_hi;
                if (s_idx >= 0) {
                    const math::Vec3 fp{cfg_.origin.x + static_cast<f32>(i) * dx, wy, wz};
                    u_[u_index(i, j, k)] = solids[static_cast<usize>(s_idx)].velocity_at(fp).x;
                }
            }
        }
    }

    // Y faces
    for (u32 k = 0; k < cfg_.nz; ++k) {
        const f32 wz = cfg_.origin.z + (static_cast<f32>(k) + 0.5f) * dx;
        for (u32 j = 0; j <= cfg_.ny; ++j) {
            const f32 wy = cfg_.origin.y + static_cast<f32>(j) * dx;
            for (u32 i = 0; i < cfg_.nx; ++i) {
                if (j == 0 || (!cfg_.open_top && j == cfg_.ny)) {
                    v_[v_index(i, j, k)] = 0.0f;
                    continue;
                }
                const i32 s_lo = (j > 0) ? cell_solid_idx_[cell_index(i, j - 1u, k)] : -1;
                const i32 s_hi = (j < cfg_.ny) ? cell_solid_idx_[cell_index(i, j, k)] : -1;
                const i32 s_idx = (s_lo >= 0) ? s_lo : s_hi;
                if (s_idx >= 0) {
                    const math::Vec3 fp{cfg_.origin.x + (static_cast<f32>(i) + 0.5f) * dx, wy, wz};
                    v_[v_index(i, j, k)] = solids[static_cast<usize>(s_idx)].velocity_at(fp).y;
                }
            }
        }
    }

    // Z faces
    for (u32 k = 0; k <= cfg_.nz; ++k) {
        const f32 wz = cfg_.origin.z + static_cast<f32>(k) * dx;
        for (u32 j = 0; j < cfg_.ny; ++j) {
            const f32 wy = cfg_.origin.y + (static_cast<f32>(j) + 0.5f) * dx;
            for (u32 i = 0; i < cfg_.nx; ++i) {
                if (!cfg_.open_sides && (k == 0 || k == cfg_.nz)) {
                    w_[w_index(i, j, k)] = 0.0f;
                    continue;
                }
                const i32 s_lo = (k > 0) ? cell_solid_idx_[cell_index(i, j, k - 1u)] : -1;
                const i32 s_hi = (k < cfg_.nz) ? cell_solid_idx_[cell_index(i, j, k)] : -1;
                const i32 s_idx = (s_lo >= 0) ? s_lo : s_hi;
                if (s_idx >= 0) {
                    const math::Vec3 fp{cfg_.origin.x + (static_cast<f32>(i) + 0.5f) * dx, wy, wz};
                    w_[w_index(i, j, k)] = solids[static_cast<usize>(s_idx)].velocity_at(fp).z;
                }
            }
        }
    }
}

void FlipSim::solve_pressure_mic_pcg(f32 dt, const std::vector<FlipSolidBody>& solids,
                                     std::vector<FlipBodyForce>& out_forces) {
    const u32 nx = cfg_.nx, ny = cfg_.ny, nz = cfg_.nz;
    const f32 dx = cfg_.cell_size;
    const f32 scale = dt / (cfg_.density * dx * dx);
    const f32 inv_dx = 1.0f / dx;

    const usize n_cells = cell_.size();
    std::fill(pressure_.begin(), pressure_.end(), 0.0f);
    std::fill(rhs_.begin(), rhs_.end(), 0.0f);
    std::fill(a_diag_.begin(), a_diag_.end(), 0.0f);
    std::fill(a_plus_x_.begin(), a_plus_x_.end(), 0.0f);
    std::fill(a_plus_y_.begin(), a_plus_y_.end(), 0.0f);
    std::fill(a_plus_z_.begin(), a_plus_z_.end(), 0.0f);
    std::fill(precon_.begin(), precon_.end(), 0.0f);

    auto is_solid_boundary_x = [&](i32 i, u32 j, u32 k) -> bool {
        if (i < 0 || i >= static_cast<i32>(nx)) return !cfg_.open_sides;
        return cell_[cell_index(static_cast<u32>(i), j, k)] == FlipCellType::Solid;
    };
    auto is_solid_boundary_y = [&](u32 i, i32 j, u32 k) -> bool {
        if (j < 0) return true;
        if (j >= static_cast<i32>(ny)) return !cfg_.open_top;
        return cell_[cell_index(i, static_cast<u32>(j), k)] == FlipCellType::Solid;
    };
    auto is_solid_boundary_z = [&](u32 i, u32 j, i32 k) -> bool {
        if (k < 0 || k >= static_cast<i32>(nz)) return !cfg_.open_sides;
        return cell_[cell_index(i, j, static_cast<u32>(k))] == FlipCellType::Solid;
    };

    // 1. Assemble SPD Poisson matrix A and negative divergence RHS: A p = -div(u*)
    u32 fluid_count = 0;
    for (u32 k = 0; k < nz; ++k) {
        for (u32 j = 0; j < ny; ++j) {
            for (u32 i = 0; i < nx; ++i) {
                const u32 c = cell_index(i, j, k);
                if (cell_[c] != FlipCellType::Fluid) continue;
                ++fluid_count;

                const f32 div = (u_[u_index(i + 1u, j, k)] - u_[u_index(i, j, k)] +
                                 v_[v_index(i, j + 1u, k)] - v_[v_index(i, j, k)] +
                                 w_[w_index(i, j, k + 1u)] - w_[w_index(i, j, k)]) * inv_dx;
                rhs_[c] = -div;

                f32 diag = 0.0f;
                // -X
                if (!is_solid_boundary_x(static_cast<i32>(i) - 1, j, k)) diag += scale;
                // +X
                if (!is_solid_boundary_x(static_cast<i32>(i) + 1, j, k)) {
                    diag += scale;
                    if (i + 1u < nx && cell_[cell_index(i + 1u, j, k)] == FlipCellType::Fluid) {
                        a_plus_x_[c] = -scale;
                    }
                }
                // -Y
                if (!is_solid_boundary_y(i, static_cast<i32>(j) - 1, k)) diag += scale;
                // +Y
                if (!is_solid_boundary_y(i, static_cast<i32>(j) + 1, k)) {
                    diag += scale;
                    if (j + 1u < ny && cell_[cell_index(i, j + 1u, k)] == FlipCellType::Fluid) {
                        a_plus_y_[c] = -scale;
                    }
                }
                // -Z
                if (!is_solid_boundary_z(i, j, static_cast<i32>(k) - 1)) diag += scale;
                // +Z
                if (!is_solid_boundary_z(i, j, static_cast<i32>(k) + 1)) {
                    diag += scale;
                    if (k + 1u < nz && cell_[cell_index(i, j, k + 1u)] == FlipCellType::Fluid) {
                        a_plus_z_[c] = -scale;
                    }
                }
                a_diag_[c] = diag;
            }
        }
    }

    if (fluid_count == 0) {
        last_cg_iters_ = 0;
        last_cg_residual_ = 0.0f;
        return;
    }

    // 2. Build Modified Incomplete Cholesky MIC(0) preconditioner (Bridson 2015, Fig. 5.5)
    const f32 tau = cfg_.mic_tau;
    constexpr f32 sigma_safety = 0.25f;
    for (u32 k = 0; k < nz; ++k) {
        for (u32 j = 0; j < ny; ++j) {
            for (u32 i = 0; i < nx; ++i) {
                const u32 c = cell_index(i, j, k);
                if (cell_[c] != FlipCellType::Fluid || a_diag_[c] <= 0.0f) continue;

                f32 e = a_diag_[c];
                if (i > 0) {
                    const u32 cm = cell_index(i - 1u, j, k);
                    if (precon_[cm] > 0.0f) {
                        const f32 ax = a_plus_x_[cm] * precon_[cm];
                        e -= ax * ax;
                        e -= tau * (a_plus_x_[cm] * (a_plus_y_[cm] + a_plus_z_[cm]) * precon_[cm] * precon_[cm]);
                    }
                }
                if (j > 0) {
                    const u32 cm = cell_index(i, j - 1u, k);
                    if (precon_[cm] > 0.0f) {
                        const f32 ay = a_plus_y_[cm] * precon_[cm];
                        e -= ay * ay;
                        e -= tau * (a_plus_y_[cm] * (a_plus_x_[cm] + a_plus_z_[cm]) * precon_[cm] * precon_[cm]);
                    }
                }
                if (k > 0) {
                    const u32 cm = cell_index(i, j, k - 1u);
                    if (precon_[cm] > 0.0f) {
                        const f32 az = a_plus_z_[cm] * precon_[cm];
                        e -= az * az;
                        e -= tau * (a_plus_z_[cm] * (a_plus_x_[cm] + a_plus_y_[cm]) * precon_[cm] * precon_[cm]);
                    }
                }
                if (e < sigma_safety * a_diag_[c]) e = a_diag_[c];
                precon_[c] = 1.0f / std::sqrt(e);
            }
        }
    }

    auto apply_precon = [&](const std::vector<f32>& r, std::vector<f32>& z) {
        std::fill(cg_q_.begin(), cg_q_.end(), 0.0f);
        std::fill(z.begin(), z.end(), 0.0f);
        // Forward substitution: L q = r
        for (u32 k = 0; k < nz; ++k) {
            for (u32 j = 0; j < ny; ++j) {
                for (u32 i = 0; i < nx; ++i) {
                    const u32 c = cell_index(i, j, k);
                    if (precon_[c] == 0.0f) continue;
                    f32 t = r[c];
                    if (i > 0) { const u32 cm = cell_index(i - 1u, j, k); t -= a_plus_x_[cm] * precon_[cm] * cg_q_[cm]; }
                    if (j > 0) { const u32 cm = cell_index(i, j - 1u, k); t -= a_plus_y_[cm] * precon_[cm] * cg_q_[cm]; }
                    if (k > 0) { const u32 cm = cell_index(i, j, k - 1u); t -= a_plus_z_[cm] * precon_[cm] * cg_q_[cm]; }
                    cg_q_[c] = t * precon_[c];
                }
            }
        }
        // Backward substitution: L^T z = q
        for (i32 k = static_cast<i32>(nz) - 1; k >= 0; --k) {
            for (i32 j = static_cast<i32>(ny) - 1; j >= 0; --j) {
                for (i32 i = static_cast<i32>(nx) - 1; i >= 0; --i) {
                    const u32 c = cell_index(static_cast<u32>(i), static_cast<u32>(j), static_cast<u32>(k));
                    if (precon_[c] == 0.0f) continue;
                    f32 t = cg_q_[c];
                    if (i + 1 < static_cast<i32>(nx)) {
                        const u32 cp = cell_index(static_cast<u32>(i + 1), static_cast<u32>(j), static_cast<u32>(k));
                        t -= a_plus_x_[c] * precon_[c] * z[cp];
                    }
                    if (j + 1 < static_cast<i32>(ny)) {
                        const u32 cp = cell_index(static_cast<u32>(i), static_cast<u32>(j + 1), static_cast<u32>(k));
                        t -= a_plus_y_[c] * precon_[c] * z[cp];
                    }
                    if (k + 1 < static_cast<i32>(nz)) {
                        const u32 cp = cell_index(static_cast<u32>(i), static_cast<u32>(j), static_cast<u32>(k + 1));
                        t -= a_plus_z_[c] * precon_[c] * z[cp];
                    }
                    z[c] = t * precon_[c];
                }
            }
        }
    };

    auto apply_A = [&](const std::vector<f32>& x, std::vector<f32>& y) {
        std::fill(y.begin(), y.end(), 0.0f);
        for (u32 k = 0; k < nz; ++k) {
            for (u32 j = 0; j < ny; ++j) {
                for (u32 i = 0; i < nx; ++i) {
                    const u32 c = cell_index(i, j, k);
                    if (a_diag_[c] == 0.0f) continue;
                    f32 v = a_diag_[c] * x[c];
                    if (i > 0) v += a_plus_x_[cell_index(i - 1u, j, k)] * x[cell_index(i - 1u, j, k)];
                    if (i + 1u < nx) v += a_plus_x_[c] * x[cell_index(i + 1u, j, k)];
                    if (j > 0) v += a_plus_y_[cell_index(i, j - 1u, k)] * x[cell_index(i, j - 1u, k)];
                    if (j + 1u < ny) v += a_plus_y_[c] * x[cell_index(i, j + 1u, k)];
                    if (k > 0) v += a_plus_z_[cell_index(i, j, k - 1u)] * x[cell_index(i, j, k - 1u)];
                    if (k + 1u < nz) v += a_plus_z_[c] * x[cell_index(i, j, k + 1u)];
                    y[c] = v;
                }
            }
        }
    };

    // 3. PCG loop
    cg_r_ = rhs_;
    f32 max_r = 0.0f;
    for (usize i = 0; i < n_cells; ++i) max_r = std::max(max_r, std::abs(cg_r_[i]));
    last_cg_iters_ = 0;
    last_cg_residual_ = max_r;

    if (max_r > cfg_.cg_tolerance) {
        apply_precon(cg_r_, cg_z_);
        cg_s_ = cg_z_;
        f64 sigma = 0.0;
        for (usize i = 0; i < n_cells; ++i) sigma += static_cast<f64>(cg_z_[i]) * cg_r_[i];

        for (u32 iter = 0; iter < cfg_.max_cg_iters; ++iter) {
            last_cg_iters_ = iter + 1u;
            apply_A(cg_s_, cg_z_);
            f64 denom = 0.0;
            for (usize i = 0; i < n_cells; ++i) denom += static_cast<f64>(cg_z_[i]) * cg_s_[i];
            if (!(denom > 1e-30)) break;
            const f64 alpha = sigma / denom;

            max_r = 0.0f;
            for (usize i = 0; i < n_cells; ++i) {
                pressure_[i] += static_cast<f32>(alpha * cg_s_[i]);
                cg_r_[i] -= static_cast<f32>(alpha * cg_z_[i]);
                max_r = std::max(max_r, std::abs(cg_r_[i]));
            }
            last_cg_residual_ = max_r;
            if (max_r <= cfg_.cg_tolerance) break;

            apply_precon(cg_r_, cg_z_);
            f64 sigma_new = 0.0;
            for (usize i = 0; i < n_cells; ++i) sigma_new += static_cast<f64>(cg_z_[i]) * cg_r_[i];
            if (!(sigma_new > 1e-30)) break;
            const f64 beta = sigma_new / sigma;
            for (usize i = 0; i < n_cells; ++i) {
                cg_s_[i] = cg_z_[i] + static_cast<f32>(beta) * cg_s_[i];
            }
            sigma = sigma_new;
        }
    }

    // 4. Subtract pressure gradient from fluid faces: u^{n+1} = u* - (dt / (rho * dx)) * (p_hi - p_lo)
    const f32 grad_scale = dt / (cfg_.density * dx);
    const f32 face_area = dx * dx;

    // X faces
    for (u32 k = 0; k < nz; ++k) {
        const f32 wz = cfg_.origin.z + (static_cast<f32>(k) + 0.5f) * dx;
        for (u32 j = 0; j < ny; ++j) {
            const f32 wy = cfg_.origin.y + (static_cast<f32>(j) + 0.5f) * dx;
            for (u32 i = 1; i < nx; ++i) {
                const u32 c_lo = cell_index(i - 1u, j, k);
                const u32 c_hi = cell_index(i, j, k);
                const FlipCellType t_lo = cell_[c_lo];
                const FlipCellType t_hi = cell_[c_hi];
                if (t_lo == FlipCellType::Solid || t_hi == FlipCellType::Solid) {
                    // Two-way pressure force on solid body
                    if (t_lo == FlipCellType::Fluid && cell_solid_idx_[c_hi] >= 0) {
                        const usize si = static_cast<usize>(cell_solid_idx_[c_hi]);
                        const f32 f_n = pressure_[c_lo] * face_area; // pushes +X into solid
                        const math::Vec3 fp{cfg_.origin.x + static_cast<f32>(i) * dx, wy, wz};
                        const math::Vec3 df{f_n, 0.0f, 0.0f};
                        out_forces[si].force = {out_forces[si].force.x + df.x, out_forces[si].force.y + df.y, out_forces[si].force.z + df.z};
                        const math::Vec3 r{fp.x - solids[si].center.x, fp.y - solids[si].center.y, fp.z - solids[si].center.z};
                        const math::Vec3 dq = cross3(r, df);
                        out_forces[si].torque = {out_forces[si].torque.x + dq.x, out_forces[si].torque.y + dq.y, out_forces[si].torque.z + dq.z};
                    } else if (t_hi == FlipCellType::Fluid && cell_solid_idx_[c_lo] >= 0) {
                        const usize si = static_cast<usize>(cell_solid_idx_[c_lo]);
                        const f32 f_n = -pressure_[c_hi] * face_area; // pushes -X into solid
                        const math::Vec3 fp{cfg_.origin.x + static_cast<f32>(i) * dx, wy, wz};
                        const math::Vec3 df{f_n, 0.0f, 0.0f};
                        out_forces[si].force = {out_forces[si].force.x + df.x, out_forces[si].force.y + df.y, out_forces[si].force.z + df.z};
                        const math::Vec3 r{fp.x - solids[si].center.x, fp.y - solids[si].center.y, fp.z - solids[si].center.z};
                        const math::Vec3 dq = cross3(r, df);
                        out_forces[si].torque = {out_forces[si].torque.x + dq.x, out_forces[si].torque.y + dq.y, out_forces[si].torque.z + dq.z};
                    }
                    continue;
                }
                if (t_lo == FlipCellType::Fluid || t_hi == FlipCellType::Fluid) {
                    u_[u_index(i, j, k)] -= grad_scale * (pressure_[c_hi] - pressure_[c_lo]);
                    u_valid_[u_index(i, j, k)] = 1u;
                }
            }
        }
    }

    // Y faces
    for (u32 k = 0; k < nz; ++k) {
        const f32 wz = cfg_.origin.z + (static_cast<f32>(k) + 0.5f) * dx;
        for (u32 j = 1; j <= ny; ++j) {
            const f32 wy = cfg_.origin.y + static_cast<f32>(j) * dx;
            for (u32 i = 0; i < nx; ++i) {
                if (j == ny) {
                    if (cfg_.open_top && cell_[cell_index(i, ny - 1u, k)] == FlipCellType::Fluid) {
                        v_[v_index(i, ny, k)] -= grad_scale * (0.0f - pressure_[cell_index(i, ny - 1u, k)]);
                        v_valid_[v_index(i, ny, k)] = 1u;
                    }
                    continue;
                }
                const u32 c_lo = cell_index(i, j - 1u, k);
                const u32 c_hi = cell_index(i, j, k);
                const FlipCellType t_lo = cell_[c_lo];
                const FlipCellType t_hi = cell_[c_hi];
                if (t_lo == FlipCellType::Solid || t_hi == FlipCellType::Solid) {
                    if (t_lo == FlipCellType::Fluid && cell_solid_idx_[c_hi] >= 0) {
                        const usize si = static_cast<usize>(cell_solid_idx_[c_hi]);
                        const f32 f_n = pressure_[c_lo] * face_area; // pushes +Y (buoyancy/upward impact!)
                        const math::Vec3 fp{cfg_.origin.x + (static_cast<f32>(i) + 0.5f) * dx, wy, wz};
                        const math::Vec3 df{0.0f, f_n, 0.0f};
                        out_forces[si].force = {out_forces[si].force.x + df.x, out_forces[si].force.y + df.y, out_forces[si].force.z + df.z};
                        const math::Vec3 r{fp.x - solids[si].center.x, fp.y - solids[si].center.y, fp.z - solids[si].center.z};
                        const math::Vec3 dq = cross3(r, df);
                        out_forces[si].torque = {out_forces[si].torque.x + dq.x, out_forces[si].torque.y + dq.y, out_forces[si].torque.z + dq.z};
                    } else if (t_hi == FlipCellType::Fluid && cell_solid_idx_[c_lo] >= 0) {
                        const usize si = static_cast<usize>(cell_solid_idx_[c_lo]);
                        const f32 f_n = -pressure_[c_hi] * face_area; // pushes -Y
                        const math::Vec3 fp{cfg_.origin.x + (static_cast<f32>(i) + 0.5f) * dx, wy, wz};
                        const math::Vec3 df{0.0f, f_n, 0.0f};
                        out_forces[si].force = {out_forces[si].force.x + df.x, out_forces[si].force.y + df.y, out_forces[si].force.z + df.z};
                        const math::Vec3 r{fp.x - solids[si].center.x, fp.y - solids[si].center.y, fp.z - solids[si].center.z};
                        const math::Vec3 dq = cross3(r, df);
                        out_forces[si].torque = {out_forces[si].torque.x + dq.x, out_forces[si].torque.y + dq.y, out_forces[si].torque.z + dq.z};
                    }
                    continue;
                }
                if (t_lo == FlipCellType::Fluid || t_hi == FlipCellType::Fluid) {
                    v_[v_index(i, j, k)] -= grad_scale * (pressure_[c_hi] - pressure_[c_lo]);
                    v_valid_[v_index(i, j, k)] = 1u;
                }
            }
        }
    }

    // Z faces
    for (u32 k = 1; k < nz; ++k) {
        const f32 wz = cfg_.origin.z + static_cast<f32>(k) * dx;
        for (u32 j = 0; j < ny; ++j) {
            const f32 wy = cfg_.origin.y + (static_cast<f32>(j) + 0.5f) * dx;
            for (u32 i = 0; i < nx; ++i) {
                const u32 c_lo = cell_index(i, j, k - 1u);
                const u32 c_hi = cell_index(i, j, k);
                const FlipCellType t_lo = cell_[c_lo];
                const FlipCellType t_hi = cell_[c_hi];
                if (t_lo == FlipCellType::Solid || t_hi == FlipCellType::Solid) {
                    if (t_lo == FlipCellType::Fluid && cell_solid_idx_[c_hi] >= 0) {
                        const usize si = static_cast<usize>(cell_solid_idx_[c_hi]);
                        const f32 f_n = pressure_[c_lo] * face_area;
                        const math::Vec3 fp{cfg_.origin.x + (static_cast<f32>(i) + 0.5f) * dx, wy, wz};
                        const math::Vec3 df{0.0f, 0.0f, f_n};
                        out_forces[si].force = {out_forces[si].force.x + df.x, out_forces[si].force.y + df.y, out_forces[si].force.z + df.z};
                        const math::Vec3 r{fp.x - solids[si].center.x, fp.y - solids[si].center.y, fp.z - solids[si].center.z};
                        const math::Vec3 dq = cross3(r, df);
                        out_forces[si].torque = {out_forces[si].torque.x + dq.x, out_forces[si].torque.y + dq.y, out_forces[si].torque.z + dq.z};
                    } else if (t_hi == FlipCellType::Fluid && cell_solid_idx_[c_lo] >= 0) {
                        const usize si = static_cast<usize>(cell_solid_idx_[c_lo]);
                        const f32 f_n = -pressure_[c_hi] * face_area;
                        const math::Vec3 fp{cfg_.origin.x + (static_cast<f32>(i) + 0.5f) * dx, wy, wz};
                        const math::Vec3 df{0.0f, 0.0f, f_n};
                        out_forces[si].force = {out_forces[si].force.x + df.x, out_forces[si].force.y + df.y, out_forces[si].force.z + df.z};
                        const math::Vec3 r{fp.x - solids[si].center.x, fp.y - solids[si].center.y, fp.z - solids[si].center.z};
                        const math::Vec3 dq = cross3(r, df);
                        out_forces[si].torque = {out_forces[si].torque.x + dq.x, out_forces[si].torque.y + dq.y, out_forces[si].torque.z + dq.z};
                    }
                    continue;
                }
                if (t_lo == FlipCellType::Fluid || t_hi == FlipCellType::Fluid) {
                    w_[w_index(i, j, k)] -= grad_scale * (pressure_[c_hi] - pressure_[c_lo]);
                    w_valid_[w_index(i, j, k)] = 1u;
                }
            }
        }
    }
}

void FlipSim::extrapolate_velocities(u32 layers) {
    auto extrap = [&](std::vector<f32>& arr, std::vector<f32>& arr_old, std::vector<u8>& valid, u32 sx, u32 sy, u32 sz) {
        std::vector<f32> next = arr;
        std::vector<f32> next_old = arr_old;
        std::vector<u8> next_valid = valid;
        for (u32 layer = 0; layer < layers; ++layer) {
            for (u32 k = 0; k < sz; ++k) {
                for (u32 j = 0; j < sy; ++j) {
                    for (u32 i = 0; i < sx; ++i) {
                        const usize idx = (static_cast<usize>(k) * sy + j) * sx + i;
                        if (valid[idx]) continue;
                        f32 sum = 0.0f;
                        f32 sum_old = 0.0f;
                        u32 cnt = 0;
                        auto acc = [&](u32 ni, u32 nj, u32 nk) {
                            const usize nidx = (static_cast<usize>(nk) * sy + nj) * sx + ni;
                            if (valid[nidx]) { sum += arr[nidx]; sum_old += arr_old[nidx]; ++cnt; }
                        };
                        if (i > 0) acc(i - 1u, j, k);
                        if (i + 1u < sx) acc(i + 1u, j, k);
                        if (j > 0) acc(i, j - 1u, k);
                        if (j + 1u < sy) acc(i, j + 1u, k);
                        if (k > 0) acc(i, j, k - 1u);
                        if (k + 1u < sz) acc(i, j, k + 1u);
                        if (cnt > 0) {
                            next[idx] = sum / static_cast<f32>(cnt);
                            next_old[idx] = sum_old / static_cast<f32>(cnt);
                            next_valid[idx] = 1u;
                        }
                    }
                }
            }
            arr = next;
            arr_old = next_old;
            valid = next_valid;
        }
    };
    extrap(u_, u_old_, u_valid_, cfg_.nx + 1u, cfg_.ny, cfg_.nz);
    extrap(v_, v_old_, v_valid_, cfg_.nx, cfg_.ny + 1u, cfg_.nz);
    extrap(w_, w_old_, w_valid_, cfg_.nx, cfg_.ny, cfg_.nz + 1u);
}

f32 FlipSim::sample_u(math::Vec3 g) const noexcept {
    return sample_mac(u_, cfg_.nx + 1u, cfg_.ny, cfg_.nz, g.x, g.y - 0.5f, g.z - 0.5f);
}
f32 FlipSim::sample_v(math::Vec3 g) const noexcept {
    return sample_mac(v_, cfg_.nx, cfg_.ny + 1u, cfg_.nz, g.x - 0.5f, g.y, g.z - 0.5f);
}
f32 FlipSim::sample_w(math::Vec3 g) const noexcept {
    return sample_mac(w_, cfg_.nx, cfg_.ny, cfg_.nz + 1u, g.x - 0.5f, g.y - 0.5f, g.z);
}
f32 FlipSim::sample_du(math::Vec3 g) const noexcept {
    return sample_mac_diff(u_, u_old_, cfg_.nx + 1u, cfg_.ny, cfg_.nz, g.x, g.y - 0.5f, g.z - 0.5f);
}
f32 FlipSim::sample_dv(math::Vec3 g) const noexcept {
    return sample_mac_diff(v_, v_old_, cfg_.nx, cfg_.ny + 1u, cfg_.nz, g.x - 0.5f, g.y, g.z - 0.5f);
}
f32 FlipSim::sample_dw(math::Vec3 g) const noexcept {
    return sample_mac_diff(w_, w_old_, cfg_.nx, cfg_.ny, cfg_.nz + 1u, g.x - 0.5f, g.y - 0.5f, g.z);
}

math::Vec3 FlipSim::sample_grid_velocity(math::Vec3 world_pos) const noexcept {
    const f32 inv_dx = 1.0f / cfg_.cell_size;
    const math::Vec3 g{
        (world_pos.x - cfg_.origin.x) * inv_dx,
        (world_pos.y - cfg_.origin.y) * inv_dx,
        (world_pos.z - cfg_.origin.z) * inv_dx,
    };
    return {sample_u(g), sample_v(g), sample_w(g)};
}

void FlipSim::grid_to_particles_and_advect(f32 dt, const std::vector<FlipSolidBody>& solids) {
    const f32 dx = cfg_.cell_size;
    const f32 inv_dx = 1.0f / dx;
    const f32 alpha = cfg_.use_apic ? 0.0f : clampf(cfg_.flip_ratio, 0.0f, 1.0f);

    const f32 eps = 1e-3f * dx;
    const math::Vec3 lo{cfg_.origin.x + eps, cfg_.origin.y + eps, cfg_.origin.z + eps};
    const math::Vec3 hi{
        cfg_.origin.x + static_cast<f32>(cfg_.nx) * dx - eps,
        cfg_.origin.y + static_cast<f32>(cfg_.ny) * dx - eps,
        cfg_.origin.z + static_cast<f32>(cfg_.nz) * dx - eps,
    };

    for (FlipParticle& p : particles_) {
        const math::Vec3 g{
            (p.pos.x - cfg_.origin.x) * inv_dx,
            (p.pos.y - cfg_.origin.y) * inv_dx,
            (p.pos.z - cfg_.origin.z) * inv_dx,
        };
        const math::Vec3 v_pic{sample_u(g), sample_v(g), sample_w(g)};
        if (cfg_.use_apic) {
            p.vel = v_pic;
            p.cx = gather_apic_c(u_, cfg_.nx + 1u, cfg_.ny, cfg_.nz, g.x, g.y - 0.5f, g.z - 0.5f, dx);
            p.cy = gather_apic_c(v_, cfg_.nx, cfg_.ny + 1u, cfg_.nz, g.x - 0.5f, g.y, g.z - 0.5f, dx);
            p.cz = gather_apic_c(w_, cfg_.nx, cfg_.ny, cfg_.nz + 1u, g.x - 0.5f, g.y - 0.5f, g.z, dx);
        } else {
            const math::Vec3 dv{sample_du(g), sample_dv(g), sample_dw(g)};
            const math::Vec3 v_flip{p.vel.x + dv.x, p.vel.y + dv.y, p.vel.z + dv.z};
            p.vel = {
                alpha * v_flip.x + (1.0f - alpha) * v_pic.x,
                alpha * v_flip.y + (1.0f - alpha) * v_pic.y,
                alpha * v_flip.z + (1.0f - alpha) * v_pic.z,
            };
        }

        // RK2 midpoint advection using the divergence-free grid velocity field
        const math::Vec3 mid{
            p.pos.x + 0.5f * dt * v_pic.x,
            p.pos.y + 0.5f * dt * v_pic.y,
            p.pos.z + 0.5f * dt * v_pic.z,
        };
        const math::Vec3 v_mid = sample_grid_velocity(mid);
        p.pos.x += dt * v_mid.x;
        p.pos.y += dt * v_mid.y;
        p.pos.z += dt * v_mid.z;

        // Clamp against domain walls (no particle loss -> exact volume conservation)
        if (!cfg_.open_sides) {
            if (p.pos.x < lo.x) { p.pos.x = lo.x; if (p.vel.x < 0.0f) p.vel.x = 0.0f; }
            if (p.pos.x > hi.x) { p.pos.x = hi.x; if (p.vel.x > 0.0f) p.vel.x = 0.0f; }
            if (p.pos.z < lo.z) { p.pos.z = lo.z; if (p.vel.z < 0.0f) p.vel.z = 0.0f; }
            if (p.pos.z > hi.z) { p.pos.z = hi.z; if (p.vel.z > 0.0f) p.vel.z = 0.0f; }
        } else {
            p.pos.x = clampf(p.pos.x, lo.x, hi.x);
            p.pos.z = clampf(p.pos.z, lo.z, hi.z);
        }
        if (p.pos.y < lo.y) { p.pos.y = lo.y; if (p.vel.y < 0.0f) p.vel.y = 0.0f; }
        if (p.pos.y > hi.y) { p.pos.y = hi.y; if (p.vel.y > 0.0f) p.vel.y = 0.0f; }
    }

    if (!solids.empty()) {
        push_particles_out_of_solids(solids);
    }
}

void FlipSim::push_particles_out_of_solids(const std::vector<FlipSolidBody>& solids) {
    const f32 h = 0.02f * cfg_.cell_size;
    const f32 eps = 1e-3f * cfg_.cell_size;
    const math::Vec3 lo{cfg_.origin.x + eps, cfg_.origin.y + eps, cfg_.origin.z + eps};
    const math::Vec3 hi{
        cfg_.origin.x + static_cast<f32>(cfg_.nx) * cfg_.cell_size - eps,
        cfg_.origin.y + static_cast<f32>(cfg_.ny) * cfg_.cell_size - eps,
        cfg_.origin.z + static_cast<f32>(cfg_.nz) * cfg_.cell_size - eps,
    };

    for (FlipParticle& p : particles_) {
        for (const FlipSolidBody& s : solids) {
            const f32 sd = s.signed_distance(p.pos);
            if (sd < 0.0f) {
                const math::Vec3 grad{
                    s.signed_distance({p.pos.x + h, p.pos.y, p.pos.z}) - s.signed_distance({p.pos.x - h, p.pos.y, p.pos.z}),
                    s.signed_distance({p.pos.x, p.pos.y + h, p.pos.z}) - s.signed_distance({p.pos.x, p.pos.y - h, p.pos.z}),
                    s.signed_distance({p.pos.x, p.pos.y, p.pos.z + h}) - s.signed_distance({p.pos.x, p.pos.y, p.pos.z - h}),
                };
                const math::Vec3 n = norm3(grad);
                const f32 push = -sd + eps;
                p.pos.x = clampf(p.pos.x + n.x * push, lo.x, hi.x);
                p.pos.y = clampf(p.pos.y + n.y * push, lo.y, hi.y);
                p.pos.z = clampf(p.pos.z + n.z * push, lo.z, hi.z);

                const math::Vec3 vs = s.velocity_at(p.pos);
                const f32 rel_n = dot3({p.vel.x - vs.x, p.vel.y - vs.y, p.vel.z - vs.z}, n);
                if (rel_n < 0.0f) {
                    p.vel.x -= rel_n * n.x;
                    p.vel.y -= rel_n * n.y;
                    p.vel.z -= rel_n * n.z;
                }
            }
        }
    }
}

void FlipSim::substep(f32 dt, const std::vector<FlipSolidBody>& solids, std::vector<FlipBodyForce>& out_forces) {
    classify_cells(solids);
    particles_to_grid();
    apply_gravity(dt);
    enforce_solid_boundaries(solids);
    solve_pressure_mic_pcg(dt, solids, out_forces);
    enforce_solid_boundaries(solids);
    extrapolate_velocities(2);
    grid_to_particles_and_advect(dt, solids);
}

std::vector<FlipBodyForce> FlipSim::step(f32 dt, const std::vector<FlipSolidBody>& solids) {
    std::vector<FlipBodyForce> total_forces(solids.size());
    for (usize i = 0; i < solids.size(); ++i) total_forces[i].body_id = solids[i].id;

    if (particles_.empty() || !(dt > 0.0f)) {
        last_substeps_ = 0;
        last_cg_iters_ = 0;
        last_cg_residual_ = 0.0f;
        return total_forces;
    }

    f32 max_v = 0.0f;
    for (const FlipParticle& p : particles_) {
        max_v = std::max(max_v, len3(p.vel));
    }
    for (const FlipSolidBody& s : solids) {
        max_v = std::max(max_v, len3(s.linear_vel));
    }
    const f32 wave_v = std::sqrt(cfg_.gravity * cfg_.cell_size);
    const f32 v_cfl = std::max(max_v, wave_v);
    const f32 dt_cfl = cfg_.cfl * cfg_.cell_size / std::max(v_cfl, 1e-4f);
    const u32 n_sub = std::clamp(static_cast<u32>(std::ceil(dt / dt_cfl)), 1u, std::max(1u, cfg_.max_substeps));
    const f32 sub_dt = dt / static_cast<f32>(n_sub);
    last_substeps_ = n_sub;

    std::vector<FlipBodyForce> sub_forces(solids.size());
    for (u32 s = 0; s < n_sub; ++s) {
        for (usize i = 0; i < solids.size(); ++i) {
            sub_forces[i] = {solids[i].id, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}};
        }
        substep(sub_dt, solids, sub_forces);
        for (usize i = 0; i < solids.size(); ++i) {
            total_forces[i].force.x += sub_forces[i].force.x / static_cast<f32>(n_sub);
            total_forces[i].force.y += sub_forces[i].force.y / static_cast<f32>(n_sub);
            total_forces[i].force.z += sub_forces[i].force.z / static_cast<f32>(n_sub);
            total_forces[i].torque.x += sub_forces[i].torque.x / static_cast<f32>(n_sub);
            total_forces[i].torque.y += sub_forces[i].torque.y / static_cast<f32>(n_sub);
            total_forces[i].torque.z += sub_forces[i].torque.z / static_cast<f32>(n_sub);
        }
    }
    return total_forces;
}

FlipStats FlipSim::stats() const noexcept {
    FlipStats st{};
    st.particle_count = static_cast<u32>(particles_.size());
    st.last_substeps = last_substeps_;
    st.last_cg_iters = last_cg_iters_;
    st.last_cg_residual = last_cg_residual_;

    f64 vol = 0.0;
    f32 max_v = 0.0f;
    for (const FlipParticle& p : particles_) {
        vol += p.volume;
        max_v = std::max(max_v, len3(p.vel));
    }
    u32 fc = 0;
    for (FlipCellType t : cell_) {
        if (t == FlipCellType::Fluid) ++fc;
    }
    st.fluid_cells = fc;
    st.max_speed = max_v;
    st.total_volume = static_cast<f32>(vol);
    st.grid_volume = static_cast<f32>(fc) * cfg_.cell_size * cfg_.cell_size * cfg_.cell_size;
    return st;
}

// -------------------------------------------------------------------------------------------------
// Offline Cinematic Cache (deterministic binary snapshot per frame)
// -------------------------------------------------------------------------------------------------
namespace {
constexpr u32 kFlipCacheMagic = 0x50494C46u; // 'FLIP'
constexpr u32 kFlipCacheVersion = 1u;
} // namespace

bool FlipSim::save_frame_cache(const std::string& path) const {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    const u32 magic = kFlipCacheMagic;
    const u32 ver = kFlipCacheVersion;
    const u32 count = static_cast<u32>(particles_.size());
    out.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    out.write(reinterpret_cast<const char*>(&ver), sizeof(ver));
    out.write(reinterpret_cast<const char*>(&count), sizeof(count));
    for (const FlipParticle& p : particles_) {
        const f32 rec[7] = {p.pos.x, p.pos.y, p.pos.z, p.vel.x, p.vel.y, p.vel.z, p.volume};
        out.write(reinterpret_cast<const char*>(rec), sizeof(rec));
    }
    return static_cast<bool>(out);
}

bool FlipSim::load_frame_cache(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    u32 magic = 0, ver = 0, count = 0;
    in.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    in.read(reinterpret_cast<char*>(&ver), sizeof(ver));
    in.read(reinterpret_cast<char*>(&count), sizeof(count));
    if (!in || magic != kFlipCacheMagic || ver != kFlipCacheVersion || count > cfg_.max_particles) return false;
    particles_.resize(count);
    for (u32 i = 0; i < count; ++i) {
        f32 rec[7]{};
        in.read(reinterpret_cast<char*>(rec), sizeof(rec));
        if (!in) return false;
        particles_[i] = {};
        particles_[i].pos = {rec[0], rec[1], rec[2]};
        particles_[i].vel = {rec[3], rec[4], rec[5]};
        particles_[i].volume = rec[6];
    }
    return true;
}

// -------------------------------------------------------------------------------------------------
// Offline Marching Tetrahedra Surface Extraction (watertight iso-surface on particle density field)
// -------------------------------------------------------------------------------------------------
FlipSurfaceMesh FlipSim::extract_surface_mesh(f32 iso_radius_cells) const {
    FlipSurfaceMesh mesh{};
    if (particles_.empty()) return mesh;

    const u32 vx = cfg_.nx + 1u;
    const u32 vy = cfg_.ny + 1u;
    const u32 vz = cfg_.nz + 1u;
    const f32 dx = cfg_.cell_size;
    const f32 inv_dx = 1.0f / dx;
    const f32 r_m = std::max(0.25f, iso_radius_cells) * dx;
    const f32 r2 = r_m * r_m;

    // Build smooth metaball scalar field on grid vertices: phi > 0 inside fluid, phi < 0 outside
    std::vector<f32> phi(static_cast<usize>(vx) * vy * vz, -0.5f);
    auto vidx = [&](u32 i, u32 j, u32 k) -> usize { return (static_cast<usize>(k) * vy + j) * vx + i; };

    const i32 rad_i = std::max(1, static_cast<i32>(std::ceil(iso_radius_cells)));
    for (const FlipParticle& p : particles_) {
        const i32 ci = static_cast<i32>(std::floor((p.pos.x - cfg_.origin.x) * inv_dx));
        const i32 cj = static_cast<i32>(std::floor((p.pos.y - cfg_.origin.y) * inv_dx));
        const i32 ck = static_cast<i32>(std::floor((p.pos.z - cfg_.origin.z) * inv_dx));
        for (i32 dk = -rad_i; dk <= rad_i + 1; ++dk) {
            const i32 k = ck + dk;
            if (k < 0 || k >= static_cast<i32>(vz)) continue;
            const f32 dz = (cfg_.origin.z + static_cast<f32>(k) * dx) - p.pos.z;
            for (i32 dj = -rad_i; dj <= rad_i + 1; ++dj) {
                const i32 j = cj + dj;
                if (j < 0 || j >= static_cast<i32>(vy)) continue;
                const f32 dy = (cfg_.origin.y + static_cast<f32>(j) * dx) - p.pos.y;
                for (i32 di = -rad_i; di <= rad_i + 1; ++di) {
                    const i32 i = ci + di;
                    if (i < 0 || i >= static_cast<i32>(vx)) continue;
                    const f32 dx_v = (cfg_.origin.x + static_cast<f32>(i) * dx) - p.pos.x;
                    const f32 d2 = dx_v * dx_v + dy * dy + dz * dz;
                    if (d2 < r2) {
                        const f32 q = 1.0f - d2 / r2;
                        phi[vidx(static_cast<u32>(i), static_cast<u32>(j), static_cast<u32>(k))] += q * q * q;
                    }
                }
            }
        }
    }

    auto interp = [](math::Vec3 p0, math::Vec3 p1, f32 v0, f32 v1) -> math::Vec3 {
        const f32 denom = v1 - v0;
        const f32 t = std::abs(denom) > 1e-6f ? clampf(-v0 / denom, 0.0f, 1.0f) : 0.5f;
        return {p0.x + t * (p1.x - p0.x), p0.y + t * (p1.y - p0.y), p0.z + t * (p1.z - p0.z)};
    };

    auto emit_tri = [&](math::Vec3 a, math::Vec3 b, math::Vec3 c) {
        const math::Vec3 n = norm3(cross3({b.x - a.x, b.y - a.y, b.z - a.z}, {c.x - a.x, c.y - a.y, c.z - a.z}));
        const u32 base = static_cast<u32>(mesh.vertices.size());
        mesh.vertices.push_back(a);
        mesh.vertices.push_back(b);
        mesh.vertices.push_back(c);
        mesh.normals.push_back(n);
        mesh.normals.push_back(n);
        mesh.normals.push_back(n);
        mesh.indices.push_back(base);
        mesh.indices.push_back(base + 1u);
        mesh.indices.push_back(base + 2u);
    };

    auto march_tet = [&](const math::Vec3 tp[4], const f32 tv[4]) {
        int in_idx[4], out_idx[4];
        int nin = 0, nout = 0;
        for (int m = 0; m < 4; ++m) {
            if (tv[m] >= 0.0f) in_idx[nin++] = m;
            else out_idx[nout++] = m;
        }
        if (nin == 0 || nin == 4) return;
        if (nin == 1) {
            const int a = in_idx[0];
            const math::Vec3 p0 = interp(tp[a], tp[out_idx[0]], tv[a], tv[out_idx[0]]);
            const math::Vec3 p1 = interp(tp[a], tp[out_idx[1]], tv[a], tv[out_idx[1]]);
            const math::Vec3 p2 = interp(tp[a], tp[out_idx[2]], tv[a], tv[out_idx[2]]);
            emit_tri(p0, p1, p2);
        } else if (nin == 3) {
            const int a = out_idx[0];
            const math::Vec3 p0 = interp(tp[a], tp[in_idx[0]], tv[a], tv[in_idx[0]]);
            const math::Vec3 p1 = interp(tp[a], tp[in_idx[1]], tv[a], tv[in_idx[1]]);
            const math::Vec3 p2 = interp(tp[a], tp[in_idx[2]], tv[a], tv[in_idx[2]]);
            emit_tri(p0, p2, p1);
        } else { // nin == 2, nout == 2
            const int i0 = in_idx[0], i1 = in_idx[1];
            const int o0 = out_idx[0], o1 = out_idx[1];
            const math::Vec3 p00 = interp(tp[i0], tp[o0], tv[i0], tv[o0]);
            const math::Vec3 p01 = interp(tp[i0], tp[o1], tv[i0], tv[o1]);
            const math::Vec3 p10 = interp(tp[i1], tp[o0], tv[i1], tv[o0]);
            const math::Vec3 p11 = interp(tp[i1], tp[o1], tv[i1], tv[o1]);
            emit_tri(p00, p01, p11);
            emit_tri(p00, p11, p10);
        }
    };

    // Kuhn 6-tetrahedra cube decomposition (guaranteed consistent across shared faces)
    static constexpr int kTets[6][4] = {
        {0, 5, 1, 6}, {0, 1, 2, 6}, {0, 2, 3, 6},
        {0, 3, 7, 6}, {0, 7, 4, 6}, {0, 4, 5, 6},
    };
    static constexpr int kOff[8][3] = {
        {0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0},
        {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1},
    };

    for (u32 k = 0; k < cfg_.nz; ++k) {
        for (u32 j = 0; j < cfg_.ny; ++j) {
            for (u32 i = 0; i < cfg_.nx; ++i) {
                math::Vec3 cp[8];
                f32 cv[8];
                bool any_pos = false, any_neg = false;
                for (int c = 0; c < 8; ++c) {
                    const u32 ci = i + static_cast<u32>(kOff[c][0]);
                    const u32 cj = j + static_cast<u32>(kOff[c][1]);
                    const u32 ck = k + static_cast<u32>(kOff[c][2]);
                    cp[c] = {
                        cfg_.origin.x + static_cast<f32>(ci) * dx,
                        cfg_.origin.y + static_cast<f32>(cj) * dx,
                        cfg_.origin.z + static_cast<f32>(ck) * dx,
                    };
                    cv[c] = phi[vidx(ci, cj, ck)];
                    if (cv[c] >= 0.0f) any_pos = true; else any_neg = true;
                }
                if (!any_pos || !any_neg) continue;
                for (int t = 0; t < 6; ++t) {
                    const math::Vec3 tp[4] = {cp[kTets[t][0]], cp[kTets[t][1]], cp[kTets[t][2]], cp[kTets[t][3]]};
                    const f32 tv[4] = {cv[kTets[t][0]], cv[kTets[t][1]], cv[kTets[t][2]], cv[kTets[t][3]]};
                    march_tet(tp, tv);
                }
            }
        }
    }
    return mesh;
}

} // namespace nova::physics
