#include "nova/renderer/flip_gpu.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>

using namespace nova;
using namespace nova::renderer;

int main() {
    std::printf("=== NOVA WP4 FLIP GPU Contract Tests ===\n");
    int fail = 0;
    auto check = [&](bool c, const char* name) {
        std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", name);
        if (!c) ++fail;
    };

    physics::FlipConfig cfg{};
    cfg.nx = 64;
    cfg.ny = 64;
    cfg.nz = 64;
    cfg.cell_size = 0.08f;
    cfg.max_particles = 131072;

    // 1. Idle plan -> 0 dispatches (0 ms GPU budget when idle)
    const FlipGpuPlan idle = build_flip_plan(cfg, 0, 1.0f / 60.0f);
    check(!idle.valid && idle.dispatches.empty(), "idle_zero_dispatches");

    // 2. Resource descriptors cover bindings 0..17 with non-zero byte sizes
    const auto res = flip_resources(cfg);
    bool res_ok = (res.size() == kFlipResourceCount && res[0].is_uniform && res[0].bytes == sizeof(FlipSimUniform));
    for (u32 i = 0; i < kFlipResourceCount; ++i) {
        if (res[i].binding != i || res[i].bytes == 0) res_ok = false;
    }
    check(res_ok, "resource_table_18_bindings");

    // 3. Active plan dispatches 6 + N_jacobi kernels in exact pipeline order
    physics::FlipSolidBody sph{};
    sph.kind = physics::FlipSolidKind::Sphere;
    sph.center = {1.0f, 2.0f, 3.0f};
    sph.half_extents = {0.4f, 0.4f, 0.4f};
    const FlipGpuPlan active = build_flip_plan(cfg, 16384, 1.0f / 60.0f, 20, &sph);
    check(active.valid && active.dispatches.size() == 26u &&
              active.dispatches.front().kernel == FlipKernel::ClearGrid &&
              active.dispatches.back().kernel == FlipKernel::G2pAdvect &&
              active.sim.flags[2] == 1u && std::abs(active.sim.sphere_solid[3] - 0.4f) < 1e-6f,
          "active_dispatch_plan_order");

    // 4. All 7 kernel entry names non-empty
    bool names_ok = true;
    for (u32 i = 0; i < 7u; ++i) {
        const char* e = flip_kernel_entry(static_cast<FlipKernel>(i));
        if (!e || std::strlen(e) == 0) names_ok = false;
    }
    check(names_ok, "kernel_entry_names");

    // 5. Particle pack / unpack bit-exact round-trip
    physics::FlipSim sim(cfg);
    sim.seed_box({0.0f, 0.0f, 0.0f}, {0.32f, 0.32f, 0.32f}, {1.25f, -0.5f, 0.75f}, false);
    const auto packed = pack_flip_particles(sim.particles());
    const auto unpacked = unpack_flip_particles(packed);
    bool rt_ok = (unpacked.size() == sim.particles().size() && !unpacked.empty());
    for (usize i = 0; i < unpacked.size() && rt_ok; ++i) {
        if (unpacked[i].pos.x != sim.particles()[i].pos.x ||
            unpacked[i].vel.y != sim.particles()[i].vel.y ||
            unpacked[i].volume != sim.particles()[i].volume) {
            rt_ok = false;
        }
    }
    check(rt_ok, "particle_pack_unpack_roundtrip");

    std::printf("%s\n", fail == 0 ? "ALL WP4 FLIP GPU TESTS PASSED" : "WP4 FLIP GPU TESTS FAILED");
    return fail == 0 ? 0 : 1;
}
