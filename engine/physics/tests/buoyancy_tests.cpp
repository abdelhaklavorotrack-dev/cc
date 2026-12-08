// Buoyancy unit tests (no Jolt): Archimedes, centre of buoyancy, equilibrium, metacentric
// stability, drag dissipation, trivial cases.
#include "nova/physics/buoyancy.hpp"
#include "nova/physics/mass_properties.hpp"

#include <cmath>
#include <cstdio>
#include <random>

using namespace nova;
using namespace nova::physics;
using math::Vec3;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

namespace {
constexpr f32 kPi = 3.14159265358979f;
constexpr f64 kRho = 1000.0, kG = 9.81;

BuoyancyHull box_hull(f32 hx, f32 hy, f32 hz) {
    BuoyancyHull h;
    for (int i = 0; i < 8; ++i)
        h.vertices.push_back({(i & 1) ? hx : -hx, (i & 2) ? hy : -hy, (i & 4) ? hz : -hz});
    const u32 q[6][4] = {{1, 3, 7, 5}, {0, 4, 6, 2}, {2, 6, 7, 3}, {0, 1, 5, 4}, {4, 5, 7, 6}, {0, 2, 3, 1}};
    for (auto& f : q) {
        h.indices.insert(h.indices.end(), {f[0], f[1], f[2], f[0], f[2], f[3]});
    }
    return h;
}

BuoyancyParams params() {
    BuoyancyParams p;
    p.water_density = static_cast<f32>(kRho);
    p.gravity = static_cast<f32>(kG);
    return p;
}

BuoyancyBodyState state_at(Vec3 pos, Vec3 axis = {1, 0, 0}, f32 angle = 0.0f) {
    BuoyancyBodyState s;
    s.position = pos;
    s.center_of_mass = pos;
    s.rotation = angle != 0.0f ? math::axis_angle(axis, angle) : math::Quat{};
    return s;
}

bool near_rel(f64 a, f64 b, f64 tol) { return std::fabs(a - b) <= tol * std::max(1e-9, std::fabs(b)); }
} // namespace

int main() {
    const f32 dt = 1.0f / 60.0f;

    // 1. Fully submerged 2x1x4 box.
    {
        BuoyancySolver solver(params());
        const BuoyancyHull h = box_hull(1.0f, 0.5f, 2.0f);
        const BuoyancyResult r = solver.compute(h, state_at({0.3f, -5.0f, 0.1f}, {1, 1, 0}, 0.4f), flat_water(0.0f), dt);
        const f64 expect = kRho * kG * 8.0;
        std::printf("[1] fully submerged: F.y=%.3f expect %.3f  V=%.5f  |torque|=%.5f  wetted=%.4f (total 28)\n",
                    r.buoyancy_force.y, expect, r.submerged_volume, math::length(r.torque), r.wetted_area);
        CHECK(near_rel(r.buoyancy_force.y, expect, 1e-4));
        CHECK(near_rel(r.submerged_volume, 8.0, 1e-4));
        CHECK(std::fabs(r.torque.x) + std::fabs(r.torque.y) + std::fabs(r.torque.z) < 0.5);
        CHECK(near_rel(r.wetted_area, 28.0, 1e-4));
        CHECK(r.submerged_triangles == 12);
    }

    // 2. Half-submerged axis-aligned box: centroid at the true centroid.
    {
        BuoyancySolver solver(params());
        const BuoyancyHull h = box_hull(1.0f, 0.5f, 2.0f);
        const BuoyancyResult r = solver.compute(h, state_at({0.5f, 0.0f, -0.3f}), flat_water(0.0f), dt);
        std::printf("[2] half submerged: V=%.5f (4)  B=(%.5f, %.5f, %.5f) expect (0.5, -0.25, -0.3)  F.y=%.2f (%.2f)\n",
                    r.submerged_volume, r.center_of_buoyancy.x, r.center_of_buoyancy.y, r.center_of_buoyancy.z,
                    r.buoyancy_force.y, kRho * kG * 4.0);
        CHECK(near_rel(r.submerged_volume, 4.0, 1e-4));
        CHECK(near_rel(r.buoyancy_force.y, kRho * kG * 4.0, 1e-4));
        CHECK(std::fabs(r.center_of_buoyancy.x - 0.5f) < 1e-4);
        CHECK(std::fabs(r.center_of_buoyancy.y + 0.25f) < 1e-4);
        CHECK(std::fabs(r.center_of_buoyancy.z + 0.3f) < 1e-4);
    }

    // 3. Rolled box vs. independent voxel integration.
    {
        BuoyancySolver solver(params());
        const BuoyancyHull h = box_hull(1.0f, 0.5f, 2.0f);
        const BuoyancyBodyState st = state_at({0.0f, 0.1f, 0.0f}, {1, 0, 0}, 30.0f * kPi / 180.0f);
        const BuoyancyResult r = solver.compute(h, st, flat_water(0.0f), dt);
        const math::Mat4 rot = math::to_mat4(st.rotation);
        constexpr int N = 160;
        f64 vol = 0, cx = 0, cy = 0, cz = 0;
        const f64 cell = (2.0 * 1.0 / N) * (1.0 / N) * (4.0 / N);
        for (int i = 0; i < N; ++i)
            for (int j = 0; j < N; ++j)
                for (int k = 0; k < N; ++k) {
                    const Vec3 lp{-1.0f + (i + 0.5f) * 2.0f / N, -0.5f + (j + 0.5f) * 1.0f / N, -2.0f + (k + 0.5f) * 4.0f / N};
                    const Vec3 w = math::transform_point(rot, lp) + st.position;
                    if (w.y < 0.0f) { vol += cell; cx += w.x * cell; cy += w.y * cell; cz += w.z * cell; }
                }
        cx /= vol; cy /= vol; cz /= vol;
        std::printf("[3] rolled 30deg: V=%.5f ref %.5f | B=(%.4f,%.4f,%.4f) ref (%.4f,%.4f,%.4f) | F.y/(rho g)=%.5f\n",
                    r.submerged_volume, vol, r.center_of_buoyancy.x, r.center_of_buoyancy.y, r.center_of_buoyancy.z, cx, cy,
                    cz, r.buoyancy_force.y / (kRho * kG));
        CHECK(near_rel(r.submerged_volume, vol, 0.01));
        CHECK(near_rel(r.buoyancy_force.y / (kRho * kG), r.submerged_volume, 1e-4));
        CHECK(std::fabs(r.center_of_buoyancy.x - cx) < 0.01);
        CHECK(std::fabs(r.center_of_buoyancy.y - cy) < 0.01);
        CHECK(std::fabs(r.center_of_buoyancy.z - cz) < 0.01);
        // Cross-check against exact mass properties of the box (sanity of helper).
        const BuoyancyHull full = box_hull(1.0f, 0.5f, 2.0f);
        const MassProperties mp = compute_mass_properties(full.vertices, full.indices);
        CHECK(near_rel(mp.volume, 8.0, 1e-5));
    }

    // 4. Hydrostatic equilibrium, 1x1x1 box density 500 at half draft.
    {
        BuoyancySolver solver(params());
        const BuoyancyHull h = box_hull(0.5f, 0.5f, 0.5f);
        const MassProperties mp = compute_mass_properties(h.vertices, h.indices);
        const f64 weight = mp.mass(500.0) * kG;
        const BuoyancyResult r = solver.compute(h, state_at({0, 0, 0}), flat_water(0.0f), dt);
        std::printf("[4] equilibrium: buoyancy %.4f N, weight %.4f N, net %.6f N\n", r.buoyancy_force.y, weight,
                    r.buoyancy_force.y - weight);
        CHECK(near_rel(r.buoyancy_force.y, weight, 1e-4));
    }

    // 5. Metacentric stability (emergent).
    {
        struct Case { const char* name; f32 hx, hy, hz; f64 density; bool stable; };
        const Case cases[] = {{"plank 4x0.4x2", 2.0f, 0.2f, 1.0f, 600.0, true}, {"column 0.4x4x0.4", 0.2f, 2.0f, 0.2f, 600.0, false}};
        for (const Case& c : cases) {
            BuoyancySolver solver(params());
            const BuoyancyHull h = box_hull(c.hx, c.hy, c.hz);
            const f64 vbox = 8.0 * c.hx * c.hy * c.hz;
            const f64 mass = vbox * c.density;
            const f32 tilt = 10.0f * kPi / 180.0f;
            // Find the heave at which displacement equals weight (isolates the righting couple).
            f32 lo = -2.0f * c.hy, hi = 2.0f * c.hy;
            for (int it = 0; it < 50; ++it) {
                const f32 mid = 0.5f * (lo + hi);
                const BuoyancyResult r = solver.compute(h, state_at({0, mid, 0}, {1, 0, 0}, tilt), flat_water(0.0f), dt);
                if (r.buoyancy_force.y > mass * kG) lo = mid; else hi = mid; // higher body -> less buoyancy
            }
            const BuoyancyResult r = solver.compute(h, state_at({0, 0.5f * (lo + hi), 0}, {1, 0, 0}, tilt), flat_water(0.0f), dt);
            const f64 draft = c.density / kRho * 2.0 * c.hy;
            const f64 kb = draft / 2.0, kg = c.hy;
            const f64 bm = (c.hx > c.hz ? (2.0 * c.hx) * std::pow(2.0 * c.hz, 3) / 12.0 : std::pow(2.0 * c.hx, 4) / 12.0) /
                           (8.0 * c.hx * c.hy * c.hz * c.density / kRho);
            const f64 gm = kb + bm - kg;
            const f64 analytic = -kRho * kG * (mass / c.density) * (c.density / kRho) * gm * std::sin(tilt);
            std::printf("[5] %s: GM=%.4f (%s)  torque.x=%.2f  wall-sided analytic %.2f  (%s)\n", c.name, gm,
                        gm > 0 ? "stable" : "unstable", r.torque.x, analytic,
                        r.torque.x < 0 ? "restoring" : "capsizing");
            CHECK((gm > 0) == c.stable);
            CHECK((r.torque.x < 0) == c.stable);
            CHECK(r.torque.x * analytic > 0);
            CHECK(near_rel(r.torque.x, analytic, 0.2));
        }
    }

    // 6. Drag is dissipative.
    {
        std::mt19937 rng(1234);
        std::uniform_real_distribution<f32> u(-4.0f, 4.0f);
        BuoyancyParams p = params();
        p.pressure_drag_linear = 50; p.pressure_drag_quadratic = 80; p.suction_drag_linear = 30; p.suction_drag_quadratic = 40;
        const BuoyancyHull h = box_hull(1.0f, 0.5f, 2.0f);
        f64 worst = -1e30; int bad = 0;
        for (int i = 0; i < 2000; ++i) {
            BuoyancySolver solver(p);
            BuoyancyBodyState st = state_at({u(rng) * 0.1f, u(rng) * 0.1f, 0}, {u(rng), u(rng), u(rng) + 0.01f}, u(rng) * 0.3f);
            const BuoyancyResult rest = solver.compute(h, st, flat_water(0.0f), dt, 7);
            st.linear_velocity = {u(rng), u(rng), u(rng)};
            st.angular_velocity = {u(rng), u(rng), u(rng)};
            const BuoyancyResult mv = solver.compute(h, st, flat_water(0.0f), dt, 7);
            const Vec3 fd = mv.force - rest.force, td = mv.torque - rest.torque;
            const f64 power = math::dot(fd, st.linear_velocity) + math::dot(td, st.angular_velocity);
            const f64 scale = math::length(fd) * math::length(st.linear_velocity) + math::length(td) * math::length(st.angular_velocity);
            worst = std::max(worst, power / std::max(1.0, scale));
            if (power > 1e-3 * scale + 1e-2) ++bad;
        }
        std::printf("[6] dissipation: 2000 random states, violations=%d, worst power/scale=%.3e\n", bad, worst);
        CHECK(bad == 0);
    }

    // 7. Out of water / fully below.
    {
        BuoyancySolver solver(params());
        const BuoyancyHull h = box_hull(1.0f, 0.5f, 2.0f);
        BuoyancyBodyState st = state_at({0, 5, 0});
        st.linear_velocity = {1, -2, 3};
        const BuoyancyResult a = solver.compute(h, st, flat_water(0.0f), dt);
        std::printf("[7] out of water: F=(%g,%g,%g) V=%g wetted=%g tris=%u\n", a.force.x, a.force.y, a.force.z,
                    a.submerged_volume, a.wetted_area, a.submerged_triangles);
        CHECK(a.force == Vec3{} && a.torque == Vec3{} && a.submerged_volume == 0.0f && a.wetted_area == 0.0f &&
              a.submerged_triangles == 0);
        const BuoyancyResult b = solver.compute(h, state_at({0, -9, 0}), flat_water(0.0f), dt);
        CHECK(near_rel(b.wetted_area, 28.0, 1e-5));
        // Non-flat surface sanity: tilted wave plane keeps finite results.
        const BuoyancyResult w = solver.compute(h, state_at({0, 0, 0}), [](f32 x, f32) { return WaterSurfaceSample{0.2f * x, 0.1f}; }, dt);
        CHECK(std::isfinite(w.force.y) && w.submerged_volume > 0.0f);
        std::printf("    sloped water: V=%.4f F.y=%.1f\n", w.submerged_volume, w.buoyancy_force.y);
    }

    std::printf(failures == 0 ? "ALL BUOYANCY TESTS PASSED\n" : "BUOYANCY TESTS FAILED (%d)\n", failures);
    return failures == 0 ? 0 : 1;
}
