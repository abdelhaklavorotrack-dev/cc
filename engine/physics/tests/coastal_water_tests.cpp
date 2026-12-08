// Coastal water: shoaling, hull/ray extents, rest state and wake of the shallow-water coupler.
#include "nova/physics/coastal_water.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace nova;
using namespace nova::physics;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

namespace {

BuoyancyHull box_hull(math::Vec3 h) {
    BuoyancyHull hull;
    for (int i = 0; i < 8; ++i)
        hull.vertices.push_back({(i & 1 ? h.x : -h.x), (i & 2 ? h.y : -h.y), (i & 4 ? h.z : -h.z)});
    // Outward CCW faces.
    const u32 f[12][3] = {{0, 2, 1}, {1, 2, 3}, {4, 5, 6}, {5, 7, 6}, {0, 1, 4}, {1, 5, 4},
                          {2, 6, 3}, {3, 6, 7}, {0, 4, 2}, {2, 4, 6}, {1, 3, 5}, {3, 7, 5}};
    for (auto& t : f) for (u32 v : t) hull.indices.push_back(v);
    return hull;
}

math::Vec3 rot(const math::Quat& q, const math::Vec3& v) {
    const math::Vec3 u{q.x, q.y, q.z};
    const math::Vec3 t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}

void test_shoaling() {
    OceanParams op;
    op.wind_speed = 3.0f;
    op.fetch_km = 10.0f;
    op.resolution = 64;
    op.amplitude_scale = 0.1f; // small waves: the breaking cap does not mask the linear-theory Ks curve
    OceanSimulation ocean(op);
    const OceanSpectrumInfo info = ocean_spectrum_info(op);
    const f64 w = info.peak_omega;
    const f64 k = w * w / 9.81;
    CoastalWater cw(&ocean, nullptr, [](f32, f32) { return -100.0f; }, CoastalWaterParams{0.0f, 8, 0.001f});
    std::printf("shoaling: peak omega %.3f rad/s, k %.4f 1/m, Hs %.3f m\n", w, k, info.significant_wave_height);
    CHECK(std::abs(cw.shoaling(200.0f) - 1.0f) < 0.01f);
    CHECK(std::abs(cw.shoaling(static_cast<f32>(3.0 / k)) - 1.0f) < 0.02f); // kd = 3
    f32 ks_min = 10.0f, kd_min = 0.0f;
    bool cap_ok = true;
    for (f32 kd = 0.3f; kd < 6.0f; kd += 0.02f) {
        const f32 d = static_cast<f32>(kd / k);
        const f32 s = cw.shoaling(d);
        if (s < ks_min) { ks_min = s; kd_min = kd; }
        if (s * info.significant_wave_height > 0.78f * d * 1.0001f) cap_ok = false;
    }
    const f32 ks12 = cw.shoaling(static_cast<f32>(1.2 / k)), ks01 = cw.shoaling(static_cast<f32>(0.1 / k));
    std::printf("  Ks(kd=1.2) %.4f, Ks(kd=0.1) %.4f, min Ks %.4f at kd %.2f, Ks(0)=%.1f Ks(-3)=%.1f\n", ks12, ks01, ks_min,
                kd_min, cw.shoaling(0.0f), cw.shoaling(-3.0f));
    CHECK(ks12 < 1.0f);
    CHECK(ks01 > 1.0f);
    CHECK(ks_min > 0.88f && ks_min < 0.94f);
    CHECK(cap_ok);
    CHECK(cw.shoaling(0.0f) == 0.0f && cw.shoaling(-3.0f) == 0.0f && cw.shoaling(0.0005f) == 0.0f);

    // McCowan cap with a big sea in shallow water.
    OceanParams big;
    big.resolution = 64;
    OceanSimulation bigsea(big);
    const OceanSpectrumInfo bi = ocean_spectrum_info(big);
    CoastalWater cb(&bigsea, nullptr, [](f32, f32) { return -100.0f; });
    bool ok = true;
    f32 worst = 0.0f;
    for (f32 d = 0.3f; d < 40.0f; d *= 1.1f) {
        const f32 ratio = cb.shoaling(d) * bi.significant_wave_height / d;
        worst = std::max(worst, ratio);
        if (ratio > 0.78f * 1.0001f) ok = false;
    }
    std::printf("  big sea Hs %.2f m: max shoaled H/d %.4f (cap 0.78)\n", bi.significant_wave_height, worst);
    CHECK(ok);
}

void test_extent() {
    const math::Vec3 half{1.0f, 0.5f, 0.75f};
    const BuoyancyHull hull = box_hull(half);
    const math::Quat q = math::axis_angle({1.0f, 2.0f, 3.0f}, 0.7f);
    const math::Vec3 pos{0.3f, -0.2f, 0.5f};
    const math::Quat inv{-q.x, -q.y, -q.z, q.w};
    f64 worst = 0.0;
    int hits = 0, misses = 0, bad = 0;
    for (int a = -20; a <= 20; ++a)
        for (int b = -20; b <= 20; ++b) {
            const f32 x = 0.13f * a, z = 0.11f * b;
            const math::Vec3 o = rot(inv, math::Vec3{x, 0, z} - pos), d = rot(inv, {0, 1, 0});
            f64 lo = -1e30, hi = 1e30;
            const f32 ho[3] = {half.x, half.y, half.z}, oo[3] = {o.x, o.y, o.z}, dd[3] = {d.x, d.y, d.z};
            for (int i = 0; i < 3; ++i) {
                if (std::abs(dd[i]) < 1e-9) { if (std::abs(oo[i]) > ho[i]) { lo = 1; hi = 0; } continue; }
                f64 t0 = (-ho[i] - oo[i]) / dd[i], t1 = (ho[i] - oo[i]) / dd[i];
                if (t0 > t1) std::swap(t0, t1);
                lo = std::max(lo, t0); hi = std::min(hi, t1);
            }
            const HullVerticalExtent e = hull_vertical_extent(hull, pos, q, x, z);
            if (lo > hi) { ++misses; if (e.hit) ++bad; continue; }
            ++hits;
            if (!e.hit) { ++bad; continue; }
            worst = std::max({worst, std::abs(e.bottom - lo), std::abs(e.top - hi)});
        }
    std::printf("hull_vertical_extent: %d hit rays, %d misses, %d mismatches, max error %.2e m\n", hits, misses, bad, worst);
    CHECK(hits > 100 && misses > 100);
    CHECK(bad == 0);
    CHECK(worst < 1e-5);
}

ShallowWaterConfig tank_config(u32 nx, u32 nz, f32 cell, ShallowWaterBoundary bc) {
    ShallowWaterConfig c;
    c.nx = nx; c.nz = nz; c.cell_size = cell;
    c.origin = {-0.5f * nx * cell, -0.5f * nz * cell};
    c.west = c.east = c.south = c.north = bc;
    return c;
}

void test_rest() {
    ShallowWaterSim swe(tank_config(80, 80, 0.25f, ShallowWaterBoundary::Wall));
    swe.set_bathymetry([](f32, f32) { return -2.0f; });
    swe.reset_to_rest();
    ShallowWaterBodyCoupler coupler(swe);
    const f32 draft = 500.0f / 1025.0f;
    auto& body = coupler.add_body(1, box_hull({0.5f, 0.5f, 0.5f}));
    body.state.position = {0.0f, -draft + 0.5f, 0.0f};
    body.state.center_of_mass = body.state.position;

    // Pre-load the equilibrium pressure footprint so the lake starts truly at rest under the body.
    for (u32 k = 0; k < 80; ++k)
        for (u32 i = 0; i < 80; ++i) {
            const auto e = hull_vertical_extent(body.hull, body.state.position, body.state.rotation,
                                                -10.0f + (i + 0.5f) * 0.25f, -10.0f + (k + 0.5f) * 0.25f);
            if (e.hit) swe.add_pressure(i, k, std::clamp(0.0f - e.bottom, 0.0f, e.top - e.bottom));
        }
    swe.reset_to_rest();
    const f64 v0 = swe.total_volume();
    f32 max_u = 0.0f;
    for (int s = 0; s < 300; ++s) { // 5 s at 60 Hz, body held fixed
        coupler.step(1.0f / 60.0f);
        for (u32 n = 0; n < swe.nx() * swe.nz(); ++n) {
            const f32 h = swe.depth()[n];
            if (h > 1e-3f) max_u = std::max(max_u, std::max(std::abs(swe.momentum_x()[n]), std::abs(swe.momentum_z()[n])) / h);
        }
    }
    const f64 v1 = swe.total_volume();
    const f32 weight = 500.0f * 9.81f;
    const f32 fy = body.last.force.y;
    std::printf("rest: displaced volume %.5f m^3 (expect %.5f), max |u| %.3e m/s, volume drift %.3e m^3 (%.2e rel), "
                "buoyancy %.2f N vs weight %.2f N (%.3f%%)\n",
                coupler.displaced_volume(), draft, max_u, v1 - v0, (v1 - v0) / v0, fy, weight, 100.0 * (fy - weight) / weight);
    CHECK(max_u < 1e-3f);
    CHECK(std::abs(v1 - v0) < 1e-6 * v0);
    CHECK(std::abs(fy - weight) < 0.01f * weight);
    CHECK(std::abs(coupler.displaced_volume() - draft) < 0.01);
}

void test_wake() {
    ShallowWaterSim swe(tank_config(240, 80, 0.25f, ShallowWaterBoundary::Absorbing));
    swe.set_bathymetry([](f32, f32) { return -2.0f; });
    swe.reset_to_rest();
    ShallowWaterBodyCoupler coupler(swe);
    const f32 draft = 500.0f / 1025.0f;
    auto& body = coupler.add_body(1, box_hull({0.5f, 0.5f, 0.5f}));
    const f32 dt = 1.0f / 60.0f;
    f32 bx = -20.0f, max_foam_near = 0.0f;
    for (int s = 0; s < 480; ++s) { // 8 s
        bx = -20.0f + 3.0f * s * dt;
        body.state.position = {bx, -draft + 0.5f, 0.0f};
        body.state.center_of_mass = body.state.position;
        body.state.linear_velocity = {3.0f, 0.0f, 0.0f};
        coupler.step(dt);
        for (f32 dxm = -3.0f; dxm <= 3.0f; dxm += 0.25f)
            for (f32 zm = -2.0f; zm <= 2.0f; zm += 0.25f)
                max_foam_near = std::max(max_foam_near, swe.foam_at(bx + dxm, zm));
    }
    auto variance = [&](f32 x0, f32 x1) {
        f64 s2 = 0; int n = 0;
        for (f32 x = x0; x < x1; x += 0.25f)
            for (f32 z = -3.0f; z <= 3.0f; z += 0.25f) { const f64 e = swe.pressure_surface_at(x, z); s2 += e * e; ++n; }
        return s2 / n;
    };
    const f64 down = variance(-27.0f, bx - 3.0f), up = variance(bx + 16.0f, bx + 24.0f);
    std::printf("wake: box at x=%.1f, variance downstream %.3e m^2, far upstream %.3e m^2 (ratio %.1fx), max foam near box %.3f\n",
                bx, down, up, down / std::max(up, 1e-30), max_foam_near);
    CHECK(down > 100.0 * std::max(up, 1e-12));
    CHECK(max_foam_near > 0.0f);
    CHECK(std::isfinite(swe.total_volume()));
}

} // namespace

int main() {
    test_shoaling();
    test_extent();
    test_rest();
    test_wake();
    std::printf(failures ? "coastal water tests: %d failures\n" : "coastal water tests: all passed\n", failures);
    return failures ? 1 : 0;
}
