#include "nova/physics/coastal_water.hpp"

#include <algorithm>
#include <cmath>

namespace nova::physics {

namespace {

constexpr f64 kG = 9.81;

f64 smoothstep(f64 a, f64 b, f64 x) {
    const f64 t = std::clamp((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

// Wavenumber from w^2 = g k tanh(k d), Newton from a shallow/deep-aware start.
f64 solve_wavenumber(f64 omega, f64 depth) {
    const f64 k_deep = omega * omega / kG;
    f64 k = k_deep / std::sqrt(std::tanh(k_deep * depth));
    for (int it = 0; it < 12; ++it) {
        const f64 th = std::tanh(k * depth);
        const f64 f = kG * k * th - omega * omega;
        const f64 sech2 = 1.0 - th * th;
        const f64 df = kG * (th + k * depth * sech2);
        const f64 kn = k - f / df;
        k = kn > 0.0 ? kn : 0.5 * k;
    }
    return k;
}

f64 group_speed(f64 omega, f64 k, f64 depth) {
    const f64 x = 2.0 * k * depth;
    const f64 ratio = x > 40.0 ? 0.0 : x / std::sinh(x);
    return 0.5 * omega / k * (1.0 + ratio);
}

math::Vec3 rotate_by(const math::Quat& q, const math::Vec3& v) {
    const math::Vec3 u{q.x, q.y, q.z};
    const math::Vec3 t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}

math::Quat conjugate(const math::Quat& q) { return {-q.x, -q.y, -q.z, q.w}; }

} // namespace

CoastalWater::CoastalWater(const OceanSimulation* ocean, const ShallowWaterSim* swe, BathymetryFn bathymetry,
                           CoastalWaterParams params)
    : ocean_(ocean), swe_(swe), bathymetry_(std::move(bathymetry)), params_(params) {
    if (ocean_) {
        const OceanSpectrumInfo info = ocean_spectrum_info(ocean_->params());
        const f64 w = info.peak_omega;
        if (w > 0.0) {
            peak_k_ = static_cast<f32>(w * w / kG);
            deep_group_speed_ = static_cast<f32>(0.5 * w / peak_k_);
        }
        significant_height_ = info.significant_wave_height;
    }
}

f32 CoastalWater::shoaling(f32 depth_m) const noexcept {
    if (depth_m <= params_.min_depth_taper || peak_k_ <= 0.0f) return 0.0f;
    const f64 d = depth_m;
    const f64 w = ocean_ ? static_cast<f64>(ocean_spectrum_info(ocean_->params()).peak_omega) : 0.0;
    if (w <= 0.0) return 0.0f;
    const f64 k = solve_wavenumber(w, d);
    const f64 cg = group_speed(w, k, d);
    f64 ks = std::sqrt(static_cast<f64>(deep_group_speed_) / cg);
    if (significant_height_ > 0.0f) ks = std::min(ks, 0.78 * d / significant_height_);
    const f64 taper = smoothstep(params_.min_depth_taper, 4.0 * params_.min_depth_taper, d);
    return static_cast<f32>(ks * taper);
}

WaterSurfaceSample CoastalWater::sample(f32 x, f32 z) const {
    const f32 depth = params_.sea_level - (bathymetry_ ? bathymetry_(x, z) : -1000.0f);
    WaterSurfaceSample s{params_.sea_level, 0.0f};
    if (ocean_) {
        const f32 ks = shoaling(depth);
        if (ks > 0.0f) {
            s.height += (ocean_->height_at(x, z) - ocean_->params().base_height) * ks;
            s.vertical_velocity += ocean_->vertical_velocity_at(x, z) * ks;
        }
    }
    if (swe_ && swe_->contains(x, z)) {
        const math::Vec2 o = swe_->origin();
        const f32 dx = swe_->config().cell_size;
        const f32 fx = (x - o.x) / dx, fz = (z - o.y) / dx;
        const f32 edge = std::min(std::min(fx, static_cast<f32>(swe_->nx()) - fx), std::min(fz, static_cast<f32>(swe_->nz()) - fz));
        const f32 w = params_.blend_cells == 0
                          ? 1.0f
                          : static_cast<f32>(smoothstep(0.0, static_cast<f64>(params_.blend_cells), edge));
        if (w > 0.0f) {
            s.height += w * (swe_->pressure_surface_at(x, z) - params_.sea_level);
            s.vertical_velocity += w * swe_->vertical_velocity_at(x, z);
        }
    }
    return s;
}

WaterSurfaceQuery CoastalWater::query() const {
    return [this](f32 x, f32 z) { return sample(x, z); };
}

f32 CoastalWater::foam_at(f32 x, f32 z) const noexcept {
    f32 foam = 0.0f;
    if (ocean_) {
        const f32 depth = params_.sea_level - (bathymetry_ ? bathymetry_(x, z) : -1000.0f);
        foam = ocean_->foam_at(x, z) * shoaling(depth);
    }
    if (swe_ && swe_->contains(x, z)) foam = std::max(foam, swe_->foam_at(x, z));
    return foam;
}

HullVerticalExtent hull_vertical_extent(const BuoyancyHull& hull, const math::Vec3& position, const math::Quat& rotation,
                                        f32 x, f32 z) noexcept {
    // World vertical line P(t) = (x, t, z) in body space: o + t d. World y equals t.
    const math::Quat inv = conjugate(rotation);
    const math::Vec3 o = rotate_by(inv, math::Vec3{x, 0.0f, z} - position);
    const math::Vec3 d = rotate_by(inv, math::Vec3{0.0f, 1.0f, 0.0f});
    constexpr f32 kEps = 1e-6f;
    f32 lo = 0.0f, hi = 0.0f;
    u32 hits = 0;
    for (usize t = 0; t + 2 < hull.indices.size(); t += 3) {
        const math::Vec3& a = hull.vertices[hull.indices[t]];
        const math::Vec3& b = hull.vertices[hull.indices[t + 1]];
        const math::Vec3& c = hull.vertices[hull.indices[t + 2]];
        const math::Vec3 e1 = b - a, e2 = c - a;
        const math::Vec3 pv = cross(d, e2);
        const f32 det = dot(e1, pv);
        if (std::abs(det) < 1e-9f) continue;
        const f32 inv_det = 1.0f / det;
        const math::Vec3 tv = o - a;
        const f32 u = dot(tv, pv) * inv_det;
        if (u < -kEps || u > 1.0f + kEps) continue;
        const math::Vec3 qv = cross(tv, e1);
        const f32 v = dot(d, qv) * inv_det;
        if (v < -kEps || u + v > 1.0f + kEps) continue;
        const f32 ty = dot(e2, qv) * inv_det;
        if (hits == 0) lo = hi = ty;
        else { lo = std::min(lo, ty); hi = std::max(hi, ty); }
        ++hits;
    }
    HullVerticalExtent r;
    if (hits >= 2) { r.hit = true; r.bottom = lo; r.top = hi; }
    return r;
}

ShallowWaterBodyCoupler::ShallowWaterBodyCoupler(ShallowWaterSim& swe, BuoyancyParams params)
    : swe_(&swe), solver_(params) {}

ShallowWaterBodyCoupler::Body& ShallowWaterBodyCoupler::add_body(u64 id, BuoyancyHull hull) {
    bodies_.push_back(Body{id, std::move(hull), {}, {}});
    return bodies_.back();
}

void ShallowWaterBodyCoupler::remove_body(u64 id) {
    std::erase_if(bodies_, [id](const Body& b) { return b.id == id; });
    solver_.forget(id);
}

ShallowWaterBodyCoupler::Body* ShallowWaterBodyCoupler::body(u64 id) noexcept {
    for (Body& b : bodies_) if (b.id == id) return &b;
    return nullptr;
}

f64 ShallowWaterBodyCoupler::displaced_volume() const noexcept {
    f64 sum = 0.0;
    for (f32 p : swe_->pressure()) sum += p;
    const f64 dx = swe_->config().cell_size;
    return sum * dx * dx;
}

void ShallowWaterBodyCoupler::step(f32 dt) {
    ShallowWaterSim& swe = *swe_;
    const i32 nx = static_cast<i32>(swe.nx()), nz = static_cast<i32>(swe.nz());
    const f32 dx = swe.config().cell_size;
    const math::Vec2 org = swe.origin();

    // Pressure surface (h + b + p) before clearing: bodies displace water down to *this* level, so
    // a body that rides a wave pushes exactly the water that is below it. At rest the pressure
    // surface is flat even under a body (p cancels the lowered h), giving exact Archimedes.
    std::vector<f32> prev(static_cast<usize>(nx) * nz);
    for (i32 k = 0; k < nz; ++k)
        for (i32 i = 0; i < nx; ++i)
            prev[static_cast<usize>(k) * nx + i] =
                swe.pressure_surface_at(org.x + (static_cast<f32>(i) + 0.5f) * dx, org.y + (static_cast<f32>(k) + 0.5f) * dx);

    const std::vector<f32> p_old(swe.pressure().begin(), swe.pressure().end());
    swe.clear_pressure();

    struct Cell { bool hit; f32 bottom, top; };
    std::vector<Cell> cells;
    for (Body& b : bodies_) {
        // World AABB of the hull.
        math::Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
        for (const math::Vec3& v : b.hull.vertices) {
            const math::Vec3 w = b.state.position + rotate_by(b.state.rotation, v);
            lo = {std::min(lo.x, w.x), std::min(lo.y, w.y), std::min(lo.z, w.z)};
            hi = {std::max(hi.x, w.x), std::max(hi.y, w.y), std::max(hi.z, w.z)};
        }
        if (b.hull.vertices.empty()) continue;
        // One extra ring of cells so waterline detection can see empty neighbours.
        const i32 i0 = std::max(static_cast<i32>(std::floor((lo.x - org.x) / dx)) - 1, 0);
        const i32 i1 = std::min(static_cast<i32>(std::floor((hi.x - org.x) / dx)) + 1, nx - 1);
        const i32 k0 = std::max(static_cast<i32>(std::floor((lo.z - org.y) / dx)) - 1, 0);
        const i32 k1 = std::min(static_cast<i32>(std::floor((hi.z - org.y) / dx)) + 1, nz - 1);
        if (i1 < i0 || k1 < k0) continue;
        const i32 w = i1 - i0 + 1, hgt = k1 - k0 + 1;
        cells.assign(static_cast<usize>(w) * hgt, Cell{false, 0, 0});
        std::vector<f32> head(cells.size(), 0.0f);
        for (i32 k = k0; k <= k1; ++k)
            for (i32 i = i0; i <= i1; ++i) {
                const HullVerticalExtent e = hull_vertical_extent(b.hull, b.state.position, b.state.rotation,
                                                                  org.x + (static_cast<f32>(i) + 0.5f) * dx, org.y + (static_cast<f32>(k) + 0.5f) * dx);
                if (e.hit) cells[static_cast<usize>(k - k0) * w + (i - i0)] = {true, e.bottom, e.top};
            }
        const auto is_hit = [&](i32 ii, i32 kk) {
            return ii >= i0 && ii <= i1 && kk >= k0 && kk <= k1 && cells[static_cast<usize>(kk - k0) * w + (ii - i0)].hit;
        };

        const auto on_ring = [&](i32 i, i32 k) {
            if (is_hit(i, k)) return false;
            for (i32 dk = -1; dk <= 1; ++dk)
                for (i32 di = -1; di <= 1; ++di) if ((di || dk) && is_hit(i + di, k + dk)) return true;
            return false;
        };
        // Reference surface: plane fit through the pressure surface of the cells touching the footprint
        // (outside the hull, so free of this body's own p). Using the cell's own previous pressure
        // surface instead makes p integrate the water-level error each step (p' = p + (h + b - bottom))
        // and the body/lid loop grows without bound; the ring fit has no such memory.
        f64 n_ring = 0, sx = 0, sz = 0, ss = 0;
        for (i32 k = k0; k <= k1; ++k)
            for (i32 i = i0; i <= i1; ++i) {
                if (!on_ring(i, k)) continue;
                sx += org.x + (static_cast<f32>(i) + 0.5f) * dx; sz += org.y + (static_cast<f32>(k) + 0.5f) * dx; ss += prev[static_cast<usize>(k) * nx + i];
                n_ring += 1;
            }
        f64 mx = 0, mz = 0, ms = 0, slope_x = 0, slope_z = 0;
        const bool have_ring = n_ring > 0;
        if (have_ring) {
            mx = sx / n_ring; mz = sz / n_ring; ms = ss / n_ring;
            f64 xx = 0, zz = 0, xz = 0, xs = 0, zs = 0;
            for (i32 k = k0; k <= k1; ++k)
                for (i32 i = i0; i <= i1; ++i) {
                    if (!on_ring(i, k)) continue;
                    const f64 ex = org.x + (static_cast<f32>(i) + 0.5f) * dx - mx, ez = org.y + (static_cast<f32>(k) + 0.5f) * dx - mz;
                    const f64 es = prev[static_cast<usize>(k) * nx + i] - ms;
                    xx += ex * ex; zz += ez * ez; xz += ex * ez; xs += ex * es; zs += ez * es;
                }
            const f64 det = xx * zz - xz * xz;
            if (det > 1e-6 * std::max(xx * zz, 1e-12)) {
                slope_x = (xs * zz - zs * xz) / det;
                slope_z = (zs * xx - xs * xz) / det;
            }
        }
        for (i32 k = k0; k <= k1; ++k)
            for (i32 i = i0; i <= i1; ++i) {
                const usize li = static_cast<usize>(k - k0) * w + (i - i0);
                const Cell& c = cells[li];
                if (!c.hit) continue;
                const f32 surface_eff = have_ring
                    ? static_cast<f32>(ms + slope_x * (org.x + (static_cast<f32>(i) + 0.5f) * dx - mx) + slope_z * (org.y + (static_cast<f32>(k) + 0.5f) * dx - mz))
                    : prev[static_cast<usize>(k) * nx + i];
                const f32 p = std::clamp(surface_eff - c.bottom, 0.0f, c.top - c.bottom);
                head[li] = p;
                if (p > 0.0f) swe.add_pressure(static_cast<u32>(i), static_cast<u32>(k), p);
            }
        // Foam on footprint-edge cells where the hull cuts the surface and moves relative to the water.
        for (i32 k = k0; k <= k1; ++k)
            for (i32 i = i0; i <= i1; ++i) {
                const usize li = static_cast<usize>(k - k0) * w + (i - i0);
                const Cell& c = cells[li];
                const f32 p = head[li];
                if (!c.hit || !(p > 0.0f && p < c.top - c.bottom)) continue;
                const auto empty = [&](i32 ii, i32 kk) {
                    return ii < i0 || ii > i1 || kk < k0 || kk > k1 || !cells[static_cast<usize>(kk - k0) * w + (ii - i0)].hit;
                };
                if (!(empty(i - 1, k) || empty(i + 1, k) || empty(i, k - 1) || empty(i, k + 1))) continue;
                const f32 wx = org.x + (static_cast<f32>(i) + 0.5f) * dx, wz = org.y + (static_cast<f32>(k) + 0.5f) * dx;
                const math::Vec2 u = swe.velocity_at(wx, wz);
                const f32 rx = b.state.linear_velocity.x - u.x, rz = b.state.linear_velocity.z - u.y;
                const f32 speed = std::sqrt(rx * rx + rz * rz);
                if (speed <= 0.5f) continue;
                swe.add_foam(static_cast<u32>(i), static_cast<u32>(k), 0.5f * speed * dt);
            }
    }

    swe.step(dt);

    // Buoyancy surface = free surface (h + b) + the pressure head of the PREVIOUS step. p follows
    // the hull pose instantly, so using the current p would make the surface jump with the body
    // (doubling the hydrostatic stiffness and cancelling the drag's relative velocity), which is
    // an unstable explicit added-mass loop. With the one-step lag the surface is still exactly
    // flat at rest under a body, but only the water (not the pose-driven p) reacts instantly.
    const ShallowWaterSim* sw = &swe;

    const WaterSurfaceQuery query = [&](f32 x, f32 z) {
        return WaterSurfaceSample{sw->pressure_surface_at(x, z), sw->vertical_velocity_at(x, z)};
    };
    for (Body& b : bodies_) b.last = solver_.compute(b.hull, b.state, query, dt, b.id);
}

} // namespace nova::physics
