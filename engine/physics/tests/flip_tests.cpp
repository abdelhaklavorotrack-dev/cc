#include "nova/physics/flip.hpp"
#include "nova/physics/shallow_water.hpp"
#include "nova/physics/whitewater.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

using namespace nova;
using namespace nova::physics;

namespace {

int g_failures = 0;

void check(bool cond, const char* name, const char* detail = "") {
    if (!cond) {
        std::printf("  [FAIL] %s %s\n", name, detail);
        ++g_failures;
    } else {
        std::printf("  [PASS] %s %s\n", name, detail);
    }
}

// -------------------------------------------------------------------------------------------------
// Test 1: Hydrostatic tank at rest (WP4: no spurious velocities > 1e-3 m/s)
// -------------------------------------------------------------------------------------------------
void test_hydrostatic_rest() {
    std::printf("Test 1: Hydrostatic tank at rest\n");
    FlipConfig cfg{};
    cfg.nx = 8;
    cfg.ny = 10;
    cfg.nz = 8;
    cfg.cell_size = 0.1f;
    cfg.origin = {0.0f, 0.0f, 0.0f};
    cfg.gravity = 9.81f;
    cfg.density = 1000.0f;
    cfg.flip_ratio = 0.97f;
    cfg.open_top = true;
    cfg.open_sides = false;
    cfg.max_cg_iters = 120;
    cfg.cg_tolerance = 1e-7f;

    FlipSim sim(cfg);
    // Fill bottom 6 cell layers cleanly (H = 0.6 m)
    sim.seed_box({0.0f, 0.0f, 0.0f}, {0.8f, 0.6f, 0.8f}, {0.0f, 0.0f, 0.0f}, false);
    const f32 v0 = sim.stats().total_volume;

    for (int step = 0; step < 30; ++step) {
        (void)sim.step(1.0f / 60.0f);
    }
    const FlipStats st = sim.stats();
    const f32 p_bottom = sim.pressure(4, 0, 4);
    // Exact discrete hydrostatic pressure at bottom cell j=0 with K=6 fluid cells:
    // p(j=0) = rho * g * dx * K = 1000 * 9.81 * 0.1 * 6 = 5886 Pa
    const f32 p_expected = cfg.density * cfg.gravity * cfg.cell_size * 6.0f;
    const f32 p_rel = std::abs(p_bottom - p_expected) / p_expected;

    char buf[256];
    std::snprintf(buf, sizeof(buf), "(max_speed=%.3e m/s < 1e-3, p_bot=%.1f Pa vs exact %.1f Pa, rel=%.3e, vol=%.4f/%.4f)",
                  st.max_speed, p_bottom, p_expected, p_rel, st.total_volume, v0);
    check(st.max_speed < 1e-3f && p_rel < 1e-3f, "hydrostatic_rest", buf);
}

// -------------------------------------------------------------------------------------------------
// Test 2: Dam break — Martin & Moyce (1952) front position within 10% + volume loss < 1% after 3s
// -------------------------------------------------------------------------------------------------
void test_dam_break_martin_moyce() {
    std::printf("Test 2: Dam break (Martin & Moyce 1952)\n");
    // Square water column of width a = 0.5 m, height a = 0.5 m inside a 2.5 m x 1.0 m x 0.2 m tank
    const f32 a = 0.5f;
    FlipConfig cfg{};
    cfg.nx = 50; // 2.5 m
    cfg.ny = 20; // 1.0 m
    cfg.nz = 4;  // 0.2 m (quasi-2D channel)
    cfg.cell_size = 0.05f;
    cfg.origin = {0.0f, 0.0f, 0.0f};
    cfg.gravity = 9.81f;
    cfg.density = 1000.0f;
    cfg.flip_ratio = 0.97f;
    cfg.cfl = 0.6f;
    cfg.max_substeps = 8;
    cfg.max_cg_iters = 80;
    cfg.cg_tolerance = 1e-5f;

    FlipSim sim(cfg);
    sim.seed_box({0.0f, 0.0f, 0.0f}, {a, a, 0.2f}, {0.0f, 0.0f, 0.0f}, false);
    const f32 vol_init = sim.stats().total_volume;

    // Martin & Moyce (1952), Phil. Trans. R. Soc. Lond. A 244, Table 1 (aspect ratio n^2 = 1):
    // At t* = t * sqrt(g / a) = 1.50 -> Z* = x_front / a = 2.25 (experimental surge front).
    const f32 t_check = 1.50f * std::sqrt(a / cfg.gravity);
    const f32 dt = 1.0f / 60.0f;
    f32 t = 0.0f;
    f32 z_star_measured = 0.0f;
    bool captured_front = false;

    const u32 total_steps = 180; // 3.0 seconds
    for (u32 step = 0; step < total_steps; ++step) {
        f32 step_dt = dt;
        if (!captured_front && t + dt >= t_check) {
            // Land on exact t* = 1.50 before measuring Z*
            const f32 dt1 = t_check - t;
            if (dt1 > 1e-6f) (void)sim.step(dt1);
            t += dt1;
            captured_front = true;
            std::vector<f32> xs;
            xs.reserve(sim.particles().size());
            for (const FlipParticle& p : sim.particles()) xs.push_back(p.pos.x);
            std::sort(xs.begin(), xs.end());
            const f32 x_front = xs[static_cast<usize>(0.99 * static_cast<f64>(xs.size() - 1))];
            z_star_measured = x_front / a;
            step_dt = dt - dt1;
        }
        if (step_dt > 1e-6f) {
            (void)sim.step(step_dt);
            t += step_dt;
        }
    }

    const FlipStats st = sim.stats();
    const f32 vol_loss = std::abs(st.total_volume - vol_init) / vol_init;
    const f32 z_star_expected = 2.25f; // Martin & Moyce (1952) Table 1 at t* = 1.50
    const f32 z_rel = std::abs(z_star_measured - z_star_expected) / z_star_expected;

    bool all_finite = true;
    for (const FlipParticle& p : sim.particles()) {
        if (!std::isfinite(p.pos.x) || !std::isfinite(p.pos.y) || !std::isfinite(p.pos.z) ||
            !std::isfinite(p.vel.x) || !std::isfinite(p.vel.y) || !std::isfinite(p.vel.z)) {
            all_finite = false;
            break;
        }
    }

    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "(Z*=%.3f vs Martin&Moyce %.2f, rel=%.1f%% <= 10%%; vol_loss=%.4f%% < 1%% after 3.0s; finite=%d)",
                  z_star_measured, z_star_expected, z_rel * 100.0f, vol_loss * 100.0f, all_finite ? 1 : 0);
    check(all_finite && vol_loss < 0.01f && z_rel <= 0.10f, "dam_break_martin_moyce", buf);
}

// -------------------------------------------------------------------------------------------------
// Test 3: Sphere dropped into water — splash, reaction force, settle, volume conserved < 1%
// -------------------------------------------------------------------------------------------------
void test_sphere_splash() {
    std::printf("Test 3: Sphere dropped into water\n");
    FlipConfig cfg{};
    cfg.nx = 16;
    cfg.ny = 16;
    cfg.nz = 16;
    cfg.cell_size = 0.1f;
    cfg.origin = {-0.8f, 0.0f, -0.8f};
    cfg.gravity = 9.81f;
    cfg.density = 1000.0f;
    cfg.flip_ratio = 0.97f;
    cfg.max_cg_iters = 60;
    cfg.cg_tolerance = 1e-5f;

    FlipSim sim(cfg);
    const f32 rest_y = 0.7f;
    sim.seed_box({-0.8f, 0.0f, -0.8f}, {0.8f, rest_y, 0.8f}, {0.0f, 0.0f, 0.0f}, false);
    const f32 vol_init = sim.stats().total_volume;

    FlipSolidBody sphere{};
    sphere.id = 42;
    sphere.kind = FlipSolidKind::Sphere;
    sphere.center = {0.0f, 1.05f, 0.0f};
    sphere.half_extents = {0.28f, 0.28f, 0.28f};
    sphere.linear_vel = {0.0f, -5.0f, 0.0f};

    WhitewaterParams wwp{};
    wwp.capacity = 4096;
    WhitewaterSim ww(wwp);

    const f32 dt = 1.0f / 60.0f;
    f32 peak_y = rest_y;
    f32 max_upward_force = 0.0f;
    u32 ww_emitted = 0;

    for (int step = 0; step < 90; ++step) {
        // Simple kinematic descent to floor, then rest
        if (sphere.center.y > 0.25f) {
            sphere.center.y = std::max(0.25f, sphere.center.y + sphere.linear_vel.y * dt);
        } else {
            sphere.linear_vel = {0.0f, 0.0f, 0.0f};
        }
        const auto forces = sim.step(dt, {sphere});
        if (!forces.empty()) {
            max_upward_force = std::max(max_upward_force, forces[0].force.y);
        }
        ww_emitted += sim.emit_whitewater(ww, dt, rest_y);
        for (const FlipParticle& p : sim.particles()) {
            peak_y = std::max(peak_y, p.pos.y);
        }
    }

    const FlipStats st = sim.stats();
    const f32 vol_loss = std::abs(st.total_volume - vol_init) / vol_init;
    const f32 splash_rise = peak_y - rest_y;

    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "(splash_rise=%.3f m > 0.05, max_Fy=%.1f N > 0, ww_emitted=%u, vol_loss=%.4f%% < 1%%)",
                  splash_rise, max_upward_force, ww_emitted, vol_loss * 100.0f);
    check(splash_rise > 0.05f && max_upward_force > 10.0f && vol_loss < 0.01f, "sphere_splash", buf);
}

// -------------------------------------------------------------------------------------------------
// Test 4: FLIP <-> SWE handoff conserves volume < 0.5%
// -------------------------------------------------------------------------------------------------
void test_flip_swe_handoff() {
    std::printf("Test 4: FLIP <-> SWE conservative volume handoff\n");
    ShallowWaterConfig swc{};
    swc.nx = 32;
    swc.nz = 32;
    swc.cell_size = 0.25f;
    swc.origin = {-4.0f, -4.0f};
    swc.sea_level = 1.0f;
    ShallowWaterSim swe(swc);
    swe.set_bathymetry([](f32, f32) { return 0.0f; }); // uniform 1.0 m depth
    swe.reset_to_rest();

    const f64 swe_vol_before = swe.total_volume();

    FlipConfig fcfg{};
    fcfg.nx = 16;
    fcfg.ny = 16;
    fcfg.nz = 16;
    fcfg.cell_size = 0.125f; // 2m x 2m x 2m local splash patch inside the 8m x 8m SWE domain
    fcfg.origin = {-1.0f, 0.0f, -1.0f};

    FlipSim flip(fcfg);
    const f32 seeded_vol = flip.seed_from_shallow_water(swe, 1.0f);
    // Expected volume inside 2m x 2m footprint at 1.0 m depth = 4.0 m^3
    const f32 expected_seeded = 4.0f;
    const f32 seed_err = std::abs(seeded_vol - expected_seeded) / expected_seeded;

    // Step FLIP a few frames, then transfer back into an empty SWE grid of the same geometry
    for (int s = 0; s < 5; ++s) (void)flip.step(1.0f / 60.0f);

    ShallowWaterSim swe_dst(swc);
    swe_dst.set_bathymetry([](f32, f32) { return 1.0f; }); // dry initially (h = 0)
    swe_dst.reset_to_rest();
    const f32 transferred_vol = flip.transfer_to_shallow_water(swe_dst, true);
    const f64 dst_vol = swe_dst.total_volume();
    const f64 handoff_err = std::abs(dst_vol - static_cast<f64>(seeded_vol)) / static_cast<f64>(seeded_vol);

    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "(seeded=%.4f vs %.4f m^3 [err=%.3f%%], transferred=%.4f, swe_dst=%.4f m^3 [err=%.4f%% < 0.5%%], swe0=%.1f)",
                  seeded_vol, expected_seeded, seed_err * 100.0f, transferred_vol, dst_vol, handoff_err * 100.0f, swe_vol_before);
    check(seed_err < 0.005f && handoff_err < 0.005 && flip.particles().empty(), "flip_swe_handoff", buf);
}

// -------------------------------------------------------------------------------------------------
// Test 5: Offline cinematic cache round-trip + Marching Tetrahedra surface extraction
// -------------------------------------------------------------------------------------------------
void test_cinematic_cache_and_mesh() {
    std::printf("Test 5: Offline cinematic cache & surface mesh\n");
    FlipConfig cfg{};
    cfg.nx = 8;
    cfg.ny = 8;
    cfg.nz = 8;
    cfg.cell_size = 0.1f;
    FlipSim sim(cfg);
    sim.seed_box({0.2f, 0.2f, 0.2f}, {0.6f, 0.6f, 0.6f}, {0.5f, -0.2f, 0.1f}, false);
    const auto mesh = sim.extract_surface_mesh(0.75f);

    const std::string cache_path = (std::filesystem::temp_directory_path() / "nova_flip_test_frame.bin").string();
    const bool saved = sim.save_frame_cache(cache_path);
    FlipSim sim2(cfg);
    const bool loaded = sim2.load_frame_cache(cache_path);
    std::error_code ec;
    std::filesystem::remove(cache_path, ec);

    bool exact_match = saved && loaded && sim2.particles().size() == sim.particles().size();
    if (exact_match) {
        for (usize i = 0; i < sim.particles().size(); ++i) {
            if (sim.particles()[i].pos.x != sim2.particles()[i].pos.x ||
                sim.particles()[i].vel.y != sim2.particles()[i].vel.y ||
                sim.particles()[i].volume != sim2.particles()[i].volume) {
                exact_match = false;
                break;
            }
        }
    }

    char buf[256];
    std::snprintf(buf, sizeof(buf), "(mesh tris=%zu, cache_exact=%d)", mesh.indices.size() / 3u, exact_match ? 1 : 0);
    check(exact_match && mesh.indices.size() >= 36, "cinematic_cache_and_mesh", buf);
}

} // namespace

int main() {
    std::printf("=== NOVA WP4 Local FLIP Physics Verification ===\n");
    test_hydrostatic_rest();
    test_dam_break_martin_moyce();
    test_sphere_splash();
    test_flip_swe_handoff();
    test_cinematic_cache_and_mesh();
    if (g_failures == 0) {
        std::printf("ALL WP4 FLIP TESTS PASSED\n");
        return 0;
    }
    std::printf("WP4 FLIP TESTS FAILED (%d failures)\n", g_failures);
    return 1;
}
