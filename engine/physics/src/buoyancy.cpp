// NOVA Buoyancy — see buoyancy.hpp for the method. Internals run in double precision.
//
// Contract resolutions:
//  - submerged_volume / center_of_buoyancy are the geometric volume and centroid of the clipped hull
//    closed with the waterline cap (equal to buoyancy_force.y / (rho g) for flat water).
//  - Hydrostatic torque is exact for the linear pressure field on each triangle (centroid force plus
//    the pressure-gradient moment), so metacentric behaviour is not polluted by quadrature error.
//  - Slamming: p = C_slam * 0.5 * rho * v_n^2 * g, g = min(1, newly wetted area / wetted area) for
//    triangles moving into the water, clamped to max_slam_pressure; always dissipative.
#include "nova/physics/buoyancy.hpp"

#include <algorithm>
#include <cmath>

namespace nova::physics {
namespace {

struct D3 {
    double x = 0, y = 0, z = 0;
};
constexpr D3 operator+(D3 a, D3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
constexpr D3 operator-(D3 a, D3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
constexpr D3 operator*(D3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
constexpr double dot(D3 a, D3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
constexpr D3 cross(D3 a, D3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
D3 to_d(const math::Vec3& v) { return {v.x, v.y, v.z}; }
math::Vec3 to_f(D3 v) {
    return {static_cast<f32>(v.x), static_cast<f32>(v.y), static_cast<f32>(v.z)};
}

struct CV {
    D3 p;
    double d = 0;  // depth (>0 submerged)
    double sv = 0; // surface vertical velocity
};
struct SubTri {
    CV v[3];
    D3 n;
    double area = 0;
};
struct Seg {
    D3 a, b;
};

// thread_local scratch: keeps compute() allocation-free after warm-up without touching the header.
thread_local std::vector<SubTri> g_tris;
thread_local std::vector<Seg> g_caps;

CV lerp_cv(const CV& a, const CV& b, double t) {
    return {a.p + (b.p - a.p) * t, 0.0, a.sv + (b.sv - a.sv) * t};
}

void add_tri(const CV& a, const CV& b, const CV& c, D3 n) {
    const D3 cr = cross(b.p - a.p, c.p - a.p);
    const double area = 0.5 * std::sqrt(dot(cr, cr));
    if (area < 1e-14) return;
    g_tris.push_back({{a, b, c}, n, area});
}

} // namespace

WaterSurfaceQuery flat_water(f32 height) {
    return [height](f32, f32) { return WaterSurfaceSample{height, 0.0f}; };
}

void BuoyancySolver::forget(u64 slot) {
    auto it = std::lower_bound(previous_wetted_.begin(), previous_wetted_.end(), slot,
                               [](const auto& e, u64 s) { return e.first < s; });
    if (it != previous_wetted_.end() && it->first == slot) previous_wetted_.erase(it);
}

BuoyancyResult BuoyancySolver::compute(const BuoyancyHull& hull, const BuoyancyBodyState& state,
                                       const WaterSurfaceQuery& water, f32 dt, u64 slot) {
    BuoyancyResult out;
    const usize nv = hull.vertices.size();
    const usize nt = hull.indices.size() / 3;
    if (nv == 0 || nt == 0 || !water) return out;

    const f64 rho = params_.water_density;
    const f64 grav = params_.gravity;
    const D3 com = to_d(state.center_of_mass);

    // 1. World vertices and water samples.
    const math::Mat4 rot = math::to_mat4(state.rotation);
    world_scratch_.resize(nv);
    depth_scratch_.resize(nv);
    surface_velocity_scratch_.resize(nv);
    for (usize i = 0; i < nv; ++i) {
        const math::Vec3 w = math::transform_point(rot, hull.vertices[i]) + state.position;
        world_scratch_[i] = w;
        const WaterSurfaceSample s = water(w.x, w.z);
        depth_scratch_[i] = s.height - w.y;
        surface_velocity_scratch_[i] = s.vertical_velocity;
    }

    // 2. Clip triangles to the submerged region.
    g_tris.clear();
    g_caps.clear();
    f64 total_area_wet = 0.0;
    for (usize t = 0; t < nt; ++t) {
        const u32 i0 = hull.indices[3 * t], i1 = hull.indices[3 * t + 1], i2 = hull.indices[3 * t + 2];
        if (i0 >= nv || i1 >= nv || i2 >= nv) continue;
        const u32 idx[3] = {i0, i1, i2};
        CV in[3];
        for (int k = 0; k < 3; ++k)
            in[k] = {to_d(world_scratch_[idx[k]]), depth_scratch_[idx[k]], surface_velocity_scratch_[idx[k]]};
        D3 n = cross(in[1].p - in[0].p, in[2].p - in[0].p);
        const f64 len = std::sqrt(dot(n, n));
        if (len < 1e-14) continue;
        n = n * (1.0 / len);
        if (in[0].d <= 0 && in[1].d <= 0 && in[2].d <= 0) continue;

        // Sutherland-Hodgman against depth > 0.
        CV poly[4];
        int cnt = 0;
        int entry_at = -1, exit_at = -1;
        for (int k = 0; k < 3; ++k) {
            const CV& a = in[k];
            const CV& b = in[(k + 1) % 3];
            const bool ia = a.d > 0, ib = b.d > 0;
            if (ia) poly[cnt++] = a;
            if (ia != ib) {
                CV x = lerp_cv(a, b, a.d / (a.d - b.d));
                x.d = 0.0;
                if (ia) exit_at = cnt; else entry_at = cnt;
                poly[cnt++] = x;
            }
        }
        if (cnt < 3) continue;
        add_tri(poly[0], poly[1], poly[2], n);
        if (cnt == 4) add_tri(poly[0], poly[2], poly[3], n);
        if (exit_at >= 0 && entry_at >= 0) g_caps.push_back({poly[exit_at].p, poly[entry_at].p});
    }

    // 3. Geometry of the closed submerged volume: clipped hull + waterline cap.
    f64 vol = 0.0;
    D3 vol_c{};
    const auto accumulate = [&](D3 a, D3 b, D3 c) {
        const f64 v = dot(a - com, cross(b - com, c - com)) / 6.0;
        vol += v;
        vol_c = vol_c + (a + b + c + com) * (0.25 * v); // tetra (com,a,b,c) centroid
    };
    for (const SubTri& s : g_tris) {
        accumulate(s.v[0].p, s.v[1].p, s.v[2].p);
        total_area_wet += s.area;
    }
    if (!g_caps.empty()) {
        D3 mid{};
        for (const Seg& s : g_caps) mid = mid + s.a + s.b;
        mid = mid * (0.5 / static_cast<f64>(g_caps.size()));
        for (const Seg& s : g_caps) accumulate(mid, s.b, s.a); // outward (up) cap winding
    }

    out.submerged_triangles = static_cast<u32>(g_tris.size());
    out.wetted_area = static_cast<f32>(total_area_wet);
    if (g_tris.empty()) {
        forget(slot);
        return out;
    }
    if (vol > 1e-12) {
        out.submerged_volume = static_cast<f32>(vol);
        out.center_of_buoyancy = to_f(vol_c * (1.0 / vol));
    }

    // Slamming state: fraction of the wetted area that is new this step.
    f64 prev_wet = total_area_wet;
    {
        auto it = std::lower_bound(previous_wetted_.begin(), previous_wetted_.end(), slot,
                                   [](const auto& e, u64 s) { return e.first < s; });
        if (it != previous_wetted_.end() && it->first == slot) {
            prev_wet = it->second;
            it->second = static_cast<f32>(total_area_wet);
        } else {
            previous_wetted_.insert(it, {slot, static_cast<f32>(total_area_wet)});
        }
    }
    const f64 grown = dt > 0.0f ? std::max(0.0, total_area_wet - prev_wet) : 0.0;
    const f64 slam_fraction = total_area_wet > 1e-12 ? std::min(1.0, grown / total_area_wet) : 0.0;

    // 4. Forces.
    D3 f_hydro{}, f_total{}, t_total{};
    const D3 v_com = to_d(state.linear_velocity);
    const D3 w_ang = to_d(state.angular_velocity);
    const f64 cpd1 = params_.pressure_drag_linear, cpd2 = params_.pressure_drag_quadratic;
    const f64 csd1 = params_.suction_drag_linear, csd2 = params_.suction_drag_quadratic;

    for (const SubTri& s : g_tris) {
        const D3 c = (s.v[0].p + s.v[1].p + s.v[2].p) * (1.0 / 3.0);
        const f64 d_c = (s.v[0].d + s.v[1].d + s.v[2].d) / 3.0;
        const f64 sv_c = (s.v[0].sv + s.v[1].sv + s.v[2].sv) / 3.0;
        const f64 A = s.area;

        // Hydrostatic: centroid force plus moment of the in-plane pressure gradient.
        const D3 f_h = s.n * (-rho * grav * d_c * A);
        D3 torque = cross(c - com, f_h);
        {
            const D3 e1 = s.v[1].p - s.v[0].p, e2 = s.v[2].p - s.v[0].p;
            const D3 N = cross(e1, e2);
            const f64 inv = 1.0 / dot(N, N);
            const D3 gp = (cross(e2, N) * (s.v[1].d - s.v[0].d) + cross(N, e1) * (s.v[2].d - s.v[0].d)) * inv;
            D3 m{};
            for (const CV& cv : s.v) {
                const D3 w = cv.p - c;
                m = m + w * dot(w, gp);
            }
            torque = torque - cross(m, s.n) * (rho * grav * A / 12.0);
        }
        f_hydro = f_hydro + f_h;
        D3 f = f_h;

        // Hydrodynamic terms.
        const D3 r = c - com;
        D3 v_rel = v_com + cross(w_ang, r);
        v_rel.y -= sv_c;
        const f64 speed = std::sqrt(dot(v_rel, v_rel));
        if (speed > 1e-6) {
            const f64 v_n = dot(v_rel, s.n);
            const f64 cos_t = v_n / speed;
            D3 fd{};
            if (v_n > 0.0)
                fd = fd - s.n * ((cpd1 * speed + cpd2 * speed * speed) * A * cos_t);
            else
                fd = fd - s.n * ((csd1 * speed + csd2 * speed * speed) * A * cos_t); // cos_t < 0: along +n

            const D3 v_t = v_rel - s.n * v_n;
            const f64 vt_len = std::sqrt(dot(v_t, v_t));
            if (vt_len > 1e-9) {
                const f64 re = std::max(1.0e5, speed * params_.reference_length / params_.kinematic_viscosity);
                const f64 lg = std::log10(re) - 2.0;
                const f64 cf = 0.075 / (lg * lg);
                fd = fd - v_t * (0.5 * rho * cf * A * vt_len);
            }
            if (params_.slamming_coefficient > 0.0f && v_n > 0.0 && slam_fraction > 0.0) {
                const f64 p = std::min<f64>(params_.slamming_coefficient * 0.5 * rho * v_n * v_n * slam_fraction,
                                            params_.max_slam_pressure);
                fd = fd - s.n * (p * A);
            }
            f = f + fd;
            torque = torque + cross(r, fd);
        }
        f_total = f_total + f;
        t_total = t_total + torque;
    }

    out.force = to_f(f_total);
    out.torque = to_f(t_total);
    out.buoyancy_force = to_f(f_hydro);
    return out;
}

} // namespace nova::physics
