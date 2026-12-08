#include "nova/renderer/ocean_gpu.hpp"

#include <cstdio>
#include <cstdlib>
#include <string_view>

using namespace nova;
using namespace nova::renderer;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::exit(1); } } while (0)

int main() {
    physics::OceanParams p;
    p.resolution = 64;
    p.choppiness = 1.5f;

    // Order, group counts and push constants.
    auto plan = build_ocean_plan(p, 12.5, 0.016f, false);
    CHECK(plan.valid && plan.dispatch_count == 4);
    CHECK(plan.dispatches[0].kernel == OceanKernel::Evolve);
    CHECK(plan.dispatches[1].kernel == OceanKernel::FftRows && plan.dispatches[1].push.direction == 0);
    CHECK(plan.dispatches[2].kernel == OceanKernel::FftColumns && plan.dispatches[2].push.direction == 1);
    CHECK(plan.dispatches[3].kernel == OceanKernel::Assemble);
    CHECK(plan.dispatches[0].groups[0] == 8 && plan.dispatches[0].groups[1] == 8 && plan.dispatches[0].groups[2] == 3);
    CHECK(plan.dispatches[1].groups[0] == 64 && plan.dispatches[1].groups[1] == 1 && plan.dispatches[1].groups[2] == 12);
    CHECK(plan.dispatches[1].push.resolution == 64 && plan.dispatches[1].push.log2n == 6);
    CHECK(plan.sim.dims[0] == 64 && plan.sim.dims[1] == 6);
    CHECK(plan.sim.times[0] == 12.5f && plan.sim.times[1] == 0.016f && plan.sim.times[2] == 1.5f);
    CHECK(plan.sim.patch_size[0] == 250.0f && plan.render.flags[0] == 1);
    CHECK(plan.render.cascade_weight[3] > 0.0f);

    auto first = build_ocean_plan(p, 0.0, 0.0f, true);
    CHECK(first.dispatch_count == 5 && first.dispatches[0].kernel == OceanKernel::FoamClear);
    CHECK(first.dispatches[0].groups[2] == 3);

    // Resolution validation / scaling.
    p.resolution = 512;
    auto big = build_ocean_plan(p, 0.0, 0.0f);
    CHECK(big.valid && big.dispatches[1].push.log2n == 9 && big.dispatches[1].groups[0] == 512);
    p.resolution = 100;
    CHECK(!build_ocean_plan(p, 0.0, 0.0f).valid);
    p.resolution = 1024;
    CHECK(!build_ocean_plan(p, 0.0, 0.0f).valid);

    // Resource list.
    const auto res = ocean_resources(256);
    CHECK(res[0].layers == 3 && res[0].bytes == 256u * 256u * 3u * 8u);
    CHECK(res[2].layers == 12 && res[2].compute_binding == kOceanBindSpectrum);
    CHECK(res[3].format == OceanFormat::Rgba16F && res[3].world_binding == kWorldBindOceanDisplacement);
    CHECK((res[5].usage & kOceanUsageSampled) && res[5].world_binding == 38);
    CHECK(res[0].world_binding == kOceanNoWorldBinding);
    CHECK(std::string_view(ocean_kernel_entry(OceanKernel::FftColumns)) == "oceanFftCS");

    // Packing from the CPU simulation.
    p.resolution = 64;
    physics::OceanSimulation sim(p);
    const auto up = pack_ocean_spectrum(sim);
    const usize texels = 64 * 64;
    CHECK(up.h0.size() == texels * 3 * 2 && up.omega.size() == texels * 3);
    for (u32 c = 0; c < 3; ++c) {
        const auto& cs = sim.cascade(c);
        const usize i = 37 * 64 + 21;
        CHECK(up.h0[(c * texels + i) * 2] == cs.h0[i].real());
        CHECK(up.h0[(c * texels + i) * 2 + 1] == cs.h0[i].imag());
        CHECK(up.omega[c * texels + i] == cs.omega[i]);
    }
    bool nonzero = false;
    for (f32 v : up.h0) nonzero |= v != 0.0f;
    CHECK(nonzero);
    std::puts("ocean_gpu_tests: ok");
    return 0;
}
