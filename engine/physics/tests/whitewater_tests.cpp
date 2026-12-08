#include "nova/physics/whitewater.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#define CHECK(cond, ...)                                                                                   \
    do {                                                                                                   \
        if (!(cond)) {                                                                                     \
            std::fprintf(stderr, "FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond);                          \
            std::fprintf(stderr, __VA_ARGS__);                                                             \
            std::fprintf(stderr, "\n");                                                                    \
            std::exit(1);                                                                                  \
        }                                                                                                  \
    } while (0)

using namespace nova;
using namespace nova::physics;

int main() {
    // 1) Zero emission on flat calm water (trapped_air = 0, wave_crest = 0, v = 0)
    {
        WhitewaterSim sim;
        std::vector<WhitewaterSourceSample> calm(64);
        for (usize i = 0; i < calm.size(); ++i) {
            calm[i].position = {static_cast<f32>(i), 0.0f, 0.0f};
            calm[i].velocity = {0.0f, 0.0f, 0.0f};
            calm[i].trapped_air = 0.0f;
            calm[i].wave_crest = 0.0f;
        }
        u32 total_emitted = 0;
        for (int f = 0; f < 120; ++f) total_emitted += sim.emit(calm, 1.0f / 60.0f);
        std::printf("[1] calm emission: %u (expect 0)\n", total_emitted);
        CHECK(total_emitted == 0u, "calm water emitted %u particles", total_emitted);
    }

    // 2) Spray trajectory vs exact analytic vertical projectile with quadratic air drag
    //    For vertical drop from rest (v0 = 0): v(t) = -v_t * tanh(g * t / v_t), v_t = sqrt(g / k_d)
    //    y(t) = y0 - (v_t^2 / g) * ln(cosh(g * t / v_t))
    {
        WhitewaterParams params{};
        params.capacity = 16;
        params.gravity = 9.81f;
        params.spray_drag = 0.25f;
        params.foam_band = 0.05f;
        WhitewaterSim sim(params);

        WhitewaterParticle p{};
        p.position = {0.0f, 50.0f, 0.0f};
        p.velocity = {0.0f, 0.0f, 0.0f};
        p.lifetime = 10.0f;
        p.kind = WhitewaterKind::Spray;
        sim.spawn(p);

        auto deep_water = [](f32, f32) { return WhitewaterSurfaceQueryResult{0.0f, {0.0f, 0.0f, 0.0f}}; };
        const f32 T = 1.5f;
        const int steps = 1500;
        const f32 dt = T / static_cast<f32>(steps);
        for (int i = 0; i < steps; ++i) sim.step(deep_water, dt);

        const f64 vt = std::sqrt(9.81 / 0.25);
        const f64 y_exact = 50.0 - (vt * vt / 9.81) * std::log(std::cosh(9.81 * T / vt));
        const f64 v_exact = -vt * std::tanh(9.81 * T / vt);
        const WhitewaterParticle& got = sim.particles()[0];
        const f64 rel_y = std::abs(got.position.y - y_exact) / std::abs(50.0 - y_exact);
        const f64 rel_v = std::abs(got.velocity.y - v_exact) / std::abs(v_exact);
        std::printf("[2] spray drag: y=%.5f exact=%.5f (rel=%.2e) | vy=%.5f exact=%.5f (rel=%.2e)\n",
                    got.position.y, y_exact, rel_y, got.velocity.y, v_exact, rel_v);
        CHECK(rel_y < 1e-3 && rel_v < 1e-3, "spray drag error too high");
    }

    // 3) Foam particle in uniform current moves at exact current velocity (< 1%)
    {
        WhitewaterParams params{};
        params.capacity = 16;
        params.foam_lifetime = 10.0f;
        WhitewaterSim sim(params);

        WhitewaterParticle p{};
        p.position = {0.0f, 0.0f, 0.0f};
        p.velocity = {2.5f, 0.0f, -1.2f};
        p.lifetime = 10.0f;
        p.kind = WhitewaterKind::Foam;
        sim.spawn(p);

        auto current = [](f32, f32) { return WhitewaterSurfaceQueryResult{0.0f, {2.5f, 0.0f, -1.2f}}; };
        for (int i = 0; i < 120; ++i) sim.step(current, 1.0f / 60.0f);

        const WhitewaterParticle& got = sim.particles()[0];
        const f32 ex = 2.5f * 2.0f;
        const f32 ez = -1.2f * 2.0f;
        const f32 err = std::hypot(got.position.x - ex, got.position.z - ez) / std::hypot(ex, ez);
        std::printf("[3] foam advection: pos=(%.4f, %.4f) expect=(%.4f, %.4f) rel=%.2e\n",
                    got.position.x, got.position.z, ex, ez, err);
        CHECK(err < 0.01f && got.kind == WhitewaterKind::Foam, "foam advection mismatch");
    }

    // 4) Bubble rises from -1.2 m, converts to Foam at surface, and deposits foam on death
    {
        WhitewaterParams params{};
        params.capacity = 16;
        params.bubble_buoyancy = 3.6f;
        params.bubble_drag = 3.0f;
        params.foam_lifetime = 0.5f;
        WhitewaterSim sim(params);

        WhitewaterParticle p{};
        p.position = {1.0f, -1.2f, 2.0f};
        p.velocity = {0.0f, 0.0f, 0.0f};
        p.lifetime = 5.0f;
        p.kind = WhitewaterKind::Bubble;
        sim.spawn(p);

        auto calm_surf = [](f32, f32) { return WhitewaterSurfaceQueryResult{0.0f, {0.0f, 0.0f, 0.0f}}; };
        bool converted_to_foam = false;
        u32 total_deposits = 0;
        for (int i = 0; i < 400; ++i) {
            sim.step(calm_surf, 1.0f / 60.0f);
            if (sim.particles()[0].active && sim.particles()[0].kind == WhitewaterKind::Foam) {
                converted_to_foam = true;
            }
            total_deposits += static_cast<u32>(sim.foam_deposits().size());
        }
        std::printf("[4] bubble -> foam: converted=%d deposits=%u\n", converted_to_foam ? 1 : 0, total_deposits);
        CHECK(converted_to_foam, "bubble did not rise and convert to foam");
        CHECK(total_deposits == 1u, "expected 1 foam deposit on foam death, got %u", total_deposits);
    }

    // 5) Storm stress test: 10,000 steps bounded by capacity, zero NaN/Inf
    {
        WhitewaterParams params{};
        params.capacity = 1024;
        WhitewaterSim sim(params);
        std::vector<WhitewaterSourceSample> storm(8);
        for (usize i = 0; i < storm.size(); ++i) {
            storm[i].position = {static_cast<f32>(i) * 2.0f, 0.2f, 0.0f};
            storm[i].velocity = {4.5f, 2.1f, 1.3f};
            storm[i].trapped_air = 0.85f;
            storm[i].wave_crest = 0.70f;
        }
        auto wave_surf = [](f32 x, f32) {
            return WhitewaterSurfaceQueryResult{0.35f * std::sin(x * 0.4f), {1.2f, 0.0f, 0.3f}};
        };
        for (int step = 0; step < 10000; ++step) {
            (void)sim.emit(storm, 1.0f / 60.0f);
            sim.step(wave_surf, 1.0f / 60.0f);
            CHECK(sim.stats().active_total <= params.capacity, "exceeded capacity");
        }
        for (const WhitewaterParticle& p : sim.particles()) {
            if (!p.active) continue;
            CHECK(std::isfinite(p.position.x) && std::isfinite(p.position.y) && std::isfinite(p.position.z), "NaN pos");
            CHECK(std::isfinite(p.velocity.x) && std::isfinite(p.velocity.y) && std::isfinite(p.velocity.z), "NaN vel");
        }
        std::printf("[5] storm 10k steps: active=%u (spray=%u foam=%u bubble=%u) cap=%u finite=1\n",
                    sim.stats().active_total, sim.stats().active_spray, sim.stats().active_foam,
                    sim.stats().active_bubble, params.capacity);
    }

    std::printf("ALL WHITEWATER TESTS PASSED\n");
    return 0;
}
