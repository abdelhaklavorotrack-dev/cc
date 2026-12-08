#include "nova/renderer/shallow_water_gpu.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string_view>

using namespace nova;
using namespace nova::renderer;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::exit(1); } } while (0)

int main() {
    physics::ShallowWaterConfig cfg;
    cfg.nx = 64;
    cfg.nz = 20;
    cfg.max_substeps = 8;
    cfg.west = physics::ShallowWaterBoundary::Inflow;
    cfg.east = physics::ShallowWaterBoundary::Wall;
    SwBathymetryTexture bt{-40.0f, -40.0f, 0.5f, 200, 160};

    // Frame plan: 3 prologue dispatches, 11 per sub-step, 2 epilogue; barrier everywhere.
    auto plan = build_sw_frame_plan(cfg, 3.0, 1.0f / 60.0f, 3, bt);
    CHECK(plan.valid && plan.substeps == 3 && plan.dispatches.size() == 3 + 11 * 3 + 2);
    CHECK(plan.dispatches[0].kernel == SwKernel::Boundary && plan.dispatches[0].push.mode == 0);
    CHECK(plan.dispatches[1].kernel == SwKernel::BreakingFoam && plan.dispatches[1].push.mode == 0);
    CHECK(plan.dispatches[2].kernel == SwKernel::Control && plan.dispatches[2].push.mode == 0);
    const SwKernel step_order[11] = {SwKernel::MaxSpeed, SwKernel::Control, SwKernel::Boundary, SwKernel::Face,
                                     SwKernel::Theta, SwKernel::Update, SwKernel::Boundary, SwKernel::Face,
                                     SwKernel::Theta, SwKernel::Update, SwKernel::Damping};
    for (u32 s = 0; s < 3; ++s)
        for (u32 i = 0; i < 11; ++i) CHECK(plan.dispatches[3 + 11 * s + i].kernel == step_order[i]);
    const auto& st0_update = plan.dispatches[3 + 5];
    const auto& st1_face = plan.dispatches[3 + 7];
    CHECK(st0_update.push.stage == 0 && st1_face.push.stage == 1 && plan.dispatches[3 + 9].push.stage == 1);
    CHECK(plan.dispatches[3 + 1].push.mode == 1 && plan.dispatches[3 + 2].push.mode == 1);
    CHECK(plan.dispatches[plan.dispatches.size() - 2].kernel == SwKernel::BreakingFoam &&
          plan.dispatches[plan.dispatches.size() - 2].push.mode == 1);
    CHECK(plan.dispatches.back().push.mode == 2);
    for (const auto& d : plan.dispatches) CHECK(d.barrier_after);
    // group counts: padded 68x24 -> 9x3, faces 65x21 -> 9x3, cells 64x20 -> 8x3, rows 20 -> 1
    CHECK(plan.dispatches[0].groups[0] == 9 && plan.dispatches[0].groups[1] == 3);
    CHECK(st1_face.groups[0] == 9 && st1_face.groups[1] == 3 && st0_update.groups[0] == 8 && st0_update.groups[1] == 3);
    CHECK(plan.dispatches[3].kernel == SwKernel::MaxSpeed && plan.dispatches[3].groups[0] == 1);

    // Uniform contents.
    CHECK(plan.sim.dims[0] == 64 && plan.sim.dims[1] == 20 && plan.sim.dims[2] == 3);
    CHECK(plan.sim.bounds[0] == kSwBoundInflow && plan.sim.bounds[1] == kSwBoundWall && plan.sim.bounds[2] == kSwBoundAbsorbing);
    CHECK(plan.sim.grid[0] == 0.5f && plan.sim.grid[1] == 2.0f && plan.sim.grid[2] == -64.0f);
    CHECK(plan.sim.time[0] == 1.0f / 60.0f && std::fabs(plan.sim.time[2] - 60.0f) < 1e-3f && plan.sim.time[1] == 3.0f);
    CHECK(plan.sim.solver[0] == cfg.cfl && plan.sim.foam[2] == 8.0f && plan.sim.bathy_dims[0] == 200);

    // Budget clamp / validation.
    CHECK(build_sw_frame_plan(cfg, 0.0, 0.016f, 100, bt).substeps == 8);
    CHECK(build_sw_frame_plan(cfg, 0.0, 0.016f, 0, bt).substeps == 1);
    CHECK(!build_sw_frame_plan(cfg, 0.0, 0.0f, 2, bt).valid);
    CHECK(suggest_sw_substeps(3, 8) == 4 && suggest_sw_substeps(8, 8) == 8 && suggest_sw_substeps(0, 8) == 1);

    // Setup plans.
    const auto reset = build_sw_reset_plan(cfg, bt);
    CHECK(reset.valid && reset.dispatches.size() == 1 && reset.dispatches[0].kernel == SwKernel::Reset);
    const auto clear = build_sw_pressure_clear_plan(cfg);
    CHECK(clear.valid && clear.dispatches[0].kernel == SwKernel::PressureClear);
    const auto shift = build_sw_shift_plan(cfg, 3, -2, bt);
    CHECK(shift.valid && shift.dispatches.size() == 6 && shift.sim.grid[2] == -64.0f + 1.5f && shift.sim.grid[3] == -64.0f - 1.0f);
    const u32 modes[6] = {0, 3, 1, 4, 2, 5};
    for (u32 i = 0; i < 6; ++i) CHECK(shift.dispatches[i].push.mode == modes[i] && shift.dispatches[i].push.shift_x == 3);
    CHECK(!build_sw_shift_plan(cfg, 0, 0, bt).valid);

    // Resources / bindings.
    const auto res = shallow_water_resources(64, 20, 200, 160);
    CHECK(res[kSwBindS0].bytes == 68u * 24u * 16u && res[kSwBindS0].compute_binding == kSwBindS0);
    CHECK(res[kSwBindFaceX].width == 2u * 65u * 20u && res[kSwBindFaceZ].width == 2u * 64u * 21u);
    CHECK(res[kSwBindBathyTex].kind == SwResourceKind::StorageImage2D && res[kSwBindBathyTex].world_binding == 42 &&
          res[kSwBindBathyTex].bytes == 200u * 160u * 4u);
    CHECK(res[kSwBindSurfaceTex].format == SwFormat::Rgba32F && res[kSwBindSurfaceTex].world_binding == kWorldBindSweSurface);
    CHECK(res[kSwBindAuxTex].format == SwFormat::Rgba16F && res[kSwBindAuxTex].world_binding == 41);
    CHECK(res[kSwBindInflow].width == sw_inflow_slots(64, 20) && sw_inflow_slots(64, 20) == 4 * 20 + 4 * 68);
    CHECK((res[kSwBindCtrl].usage & kSwUsageTransferSrc) && res[kSwBindCtrl].bytes == 32);
    for (u32 i = 0; i < kSwResourceCount; ++i) CHECK(res[i].compute_binding == i);
    CHECK(res[kSwBindBed].world_binding == kSwNoWorldBinding);
    CHECK(kWorldBindCoastalUniform == 39 && kWorldBindCoastalBathy == 42);
    CHECK(std::string_view(sw_kernel_entry(SwKernel::Face)) == "swFaceCS" &&
          std::string_view(sw_kernel_entry(SwKernel::BreakingFoam)) == "swBreakingFoamCS");

    // Packing.
    const auto bed = pack_sw_bed(cfg, [](f32 x, f32 z) { return 0.5f * x - z; });
    CHECK(bed.size() == 64u * 20u);
    CHECK(std::fabs(bed[5 * 64 + 7] - (0.5f * (-64.0f + 7.5f * 0.5f) - (-64.0f + 5.5f * 0.5f))) < 1e-4f);
    const auto tex = pack_sw_bathymetry_texture(bt, [](f32 x, f32) { return x; });
    CHECK(tex.size() == 200u * 160u && std::fabs(tex[3] - (-40.0f + 3.5f * 0.5f)) < 1e-5f);

    cfg.inflow = [](f32 x, f32 z, f64 t) { return static_cast<f32>(0.1 * t) + 0.001f * x + 0.0001f * z; };
    const auto inf = pack_sw_inflow(cfg, 2.0, 2.5);
    CHECK(inf.size() == sw_inflow_slots(64, 20) * 2);
    // west edge, k = 4, ghost j = 2: x = ox + (0.5 - 2) dx, z = oz + 4.5 dx
    const f32 wx = -64.0f + (0.5f - 2.0f) * 0.5f, wz = -64.0f + 4.5f * 0.5f;
    const usize slot = 4 * 2 + 1;
    CHECK(std::fabs(inf[slot * 2] - (0.2f + 0.001f * wx + 0.0001f * wz)) < 1e-5f);
    CHECK(std::fabs(inf[slot * 2 + 1] - (0.25f + 0.001f * wx + 0.0001f * wz)) < 1e-5f);
    CHECK(inf[(20 * 2) * 2] == cfg.sea_level);   // east edge is a wall: sea level fill

    // Coastal uniform.
    physics::OceanParams op;
    const auto cu = build_coastal_uniform(cfg, bt, &op, 0.25f, 6, 0.05f, true);
    CHECK(cu.flags[0] == 1 && cu.look[0] == 0.25f && cu.swe_cells[3] == 6.0f && cu.swe_cells[0] == 64.0f);
    CHECK(cu.ocean[0] > 0.0f && cu.ocean[1] > 0.0f && cu.ocean[2] > 0.0f && cu.ocean[3] == 0.05f);
    CHECK(std::fabs(cu.swe_rect[2] - 1.0f / 32.0f) < 1e-7f && std::fabs(cu.bathy_rect[2] - 1.0f / 100.0f) < 1e-7f);
    const auto off = build_coastal_uniform(cfg, bt, nullptr, 0.0f, 8, 0.05f, false);
    CHECK(off.flags[0] == 0 && off.ocean[0] == 0.0f);

    std::puts("shallow_water_gpu_tests: ok");
    return 0;
}
