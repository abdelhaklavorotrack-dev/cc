// Equivalence harness: runs the Slang kernels of shaders/shallow_water.slang compiled for the CPU
// (slangc -target cpp) against nova::physics::ShallowWaterSim, driven by the real dispatch plan from
// build_sw_frame_plan. Not part of the regular test run (needs slangc + the generated kernels).
//
// Commands (from the engine root; E = renderer/shaders):
//   mkdir -p /tmp/swe && cd /tmp/swe
//   for e in swBoundaryCS swFaceCS swMaxSpeedCS swControlCS swThetaCS swUpdateCS swDampingCS
//            swBreakingFoamCS swResetCS swPressureClearCS swShiftCS; do
//     /tmp/slang/bin/slangc $E/shallow_water.slang -target cpp -entry $e -stage compute -o $e.cpp
//     g++ -std=c++20 -O2 -fPIC -shared -I/tmp/slang/include $e.cpp -o $e.so
//   done
//   g++ -std=c++23 -O2 -Wall -Wextra -Icore/include -Imath/include -Iphysics/include -Irenderer/include
//       -I/tmp/slang/include renderer/tests/shallow_water_gpu_equivalence.cpp renderer/src/shallow_water_gpu.cpp
//       physics/src/shallow_water.cpp physics/src/ocean.cpp -ldl -o /tmp/swe/equiv
//   cd /tmp/swe && ./equiv
// Exit code 0 when all tolerances hold: |dh| < 1e-4 m, |d(hu)|,|d(hv)| < 1e-4, |dfoam| < 1e-3.

#include "nova/physics/shallow_water.hpp"
#include "nova/renderer/shallow_water_gpu.hpp"

#include "slang-cpp-prelude.h"

#include <dlfcn.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <span>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

using namespace nova;
using namespace nova::renderer;

namespace {

struct Tex : IRWTexture {
    uint32_t w, h, c;
    std::vector<float> d;
    Tex(uint32_t w_, uint32_t h_, uint32_t c_) : w(w_), h(h_), c(c_), d(size_t(w_) * h_ * c_, 0.f) {}
    TextureDimensions GetDimensions(int = -1) override { TextureDimensions t{}; t.width = w; t.height = h; return t; }
    void Load(const int32_t* v, void* out, size_t) override { std::memcpy(out, ref(uint32_t(v[0]), uint32_t(v[1])), c * 4); }
    void Sample(SamplerState, const float*, void*, size_t) override {}
    void SampleLevel(SamplerState, const float*, float, void*, size_t) override {}
    float* ref(uint32_t x, uint32_t y) { return &d[(size_t(y) * w + x) * c]; }
    void* refAt(const uint32_t* v) override { return ref(v[0], v[1]); }
};

using F4 = Vector<float, 4>;
template <class T> using Buf = RWStructuredBuffer<T>;
struct Globals {  // mirrors GlobalParams_0 emitted by slangc for shallow_water.slang
    ShallowWaterUniform* sim;
    Buf<F4> S0, S1, S2;
    Buf<float> BB, bed, pres, foam;
    Buf<F4> aux;
    Buf<float> nu, wet, theta;
    Buf<F4> faceX, faceZ;
    Buf<float> rowMax;
    Buf<F4> ctrl;
    Buf<Vector<float, 2>> inflow;
    Buf<F4> scratch;
    RWTexture2D<float> bathyTex;
    RWTexture2D<F4> surfaceTex, auxTex;
    SwPushConstants* pc;
};

using Kernel = void (*)(ComputeVaryingInput*, void*, void*);

Kernel load_kernel(const std::string& name) {
    void* h = dlopen(("./" + name + ".so").c_str(), RTLD_NOW);
    if (!h) { std::printf("dlopen %s: %s\n", name.c_str(), dlerror()); std::exit(2); }
    auto f = reinterpret_cast<Kernel>(dlsym(h, name.c_str()));
    if (!f) { std::printf("dlsym %s\n", name.c_str()); std::exit(2); }
    return f;
}

struct Gpu {
    physics::ShallowWaterConfig cfg;
    SwBathymetryTexture bt;
    u32 nx, nz;
    std::vector<F4> s0, s1, s2, aux, faceX, faceZ, ctrl, scratch;
    std::vector<float> bb, bed, pres, foam, nu, wet, theta, rowMax;
    std::vector<Vector<float, 2>> inflow;
    Tex bathy, surface, auxr;
    ShallowWaterUniform sim{};
    SwPushConstants pc{};
    Globals g{};
    Kernel kernels[11]{};

    Gpu(const physics::ShallowWaterConfig& c, const SwBathymetryTexture& b)
        : cfg(c), bt(b), nx(c.nx), nz(c.nz), bathy(b.width, b.height, 1), surface(c.nx, c.nz, 4), auxr(c.nx, c.nz, 4) {
        const usize cells = usize(nx) * nz, padded = usize(nx + 4) * (nz + 4);
        s0.assign(padded, F4{}); s1 = s2 = s0; bb.assign(padded, 0.f);
        aux.assign(cells, F4{}); scratch = aux;
        bed.assign(cells, 0.f); pres = foam = nu = wet = theta = bed;
        rowMax.assign(nz, 0.f);
        faceX.assign(2 * usize(nx + 1) * nz, F4{}); faceZ.assign(2 * usize(nx) * (nz + 1), F4{});
        ctrl.assign(2, F4{});
        inflow.assign(sw_inflow_slots(nx, nz), Vector<float, 2>{});
        const auto mk = [](auto& v) { return RWStructuredBuffer<std::remove_reference_t<decltype(v[0])>>{v.data(), v.size()}; };
        g.sim = &sim; g.S0 = mk(s0); g.S1 = mk(s1); g.S2 = mk(s2); g.BB = mk(bb); g.bed = mk(bed); g.pres = mk(pres);
        g.foam = mk(foam); g.aux = mk(aux); g.nu = mk(nu); g.wet = mk(wet); g.theta = mk(theta); g.faceX = mk(faceX);
        g.faceZ = mk(faceZ); g.rowMax = mk(rowMax); g.ctrl = mk(ctrl); g.inflow = mk(inflow); g.scratch = mk(scratch);
        g.bathyTex = RWTexture2D<float>{&bathy};
        g.surfaceTex = RWTexture2D<F4>{&surface};
        g.auxTex = RWTexture2D<F4>{&auxr};
        g.pc = &pc;
        const SwKernel order[] = {SwKernel::Boundary, SwKernel::Face, SwKernel::MaxSpeed, SwKernel::Control,
                                  SwKernel::Theta, SwKernel::Update, SwKernel::Damping, SwKernel::BreakingFoam,
                                  SwKernel::Reset, SwKernel::PressureClear, SwKernel::Shift};
        for (SwKernel k : order) kernels[static_cast<u32>(k)] = load_kernel(sw_kernel_entry(k));
    }

    void run(const SwGpuPlan& plan) {
        sim = plan.sim;
        for (const SwDispatch& d : plan.dispatches) {
            pc = d.push;
            ComputeVaryingInput vi{};
            vi.startGroupID = {0, 0, 0};
            vi.endGroupID = {d.groups[0], d.groups[1], d.groups[2]};
            kernels[static_cast<u32>(d.kernel)](&vi, nullptr, &g);
        }
    }
    void upload_bed(const std::vector<f32>& b) { std::copy(b.begin(), b.end(), bed.begin()); }
    void upload_bathy(const std::vector<f32>& b) { std::copy(b.begin(), b.end(), bathy.d.begin()); }
    void upload_pressure(std::span<const f32> p) { std::copy(p.begin(), p.end(), pres.begin()); }
    f32 H(u32 i, u32 k) const { return s0[usize(k + 2) * (nx + 4) + i + 2].x; }
    f32 MX(u32 i, u32 k) const { return s0[usize(k + 2) * (nx + 4) + i + 2].y; }
    f32 MZ(u32 i, u32 k) const { return s0[usize(k + 2) * (nx + 4) + i + 2].z; }
};

struct Errors { double h = 0, mx = 0, mz = 0, foam = 0, maxh = 0, maxmom = 0, maxfoam = 0, brk = 0; };

void compare(const Gpu& gpu, const physics::ShallowWaterSim& cpu, Errors& e) {
    for (u32 k = 0; k < gpu.nz; ++k)
        for (u32 i = 0; i < gpu.nx; ++i) {
            const usize r = usize(k) * gpu.nx + i;
            e.h = std::max(e.h, double(std::fabs(gpu.H(i, k) - cpu.depth()[r])));
            e.mx = std::max(e.mx, double(std::fabs(gpu.MX(i, k) - cpu.momentum_x()[r])));
            e.mz = std::max(e.mz, double(std::fabs(gpu.MZ(i, k) - cpu.momentum_z()[r])));
            e.foam = std::max(e.foam, double(std::fabs(gpu.foam[r] - cpu.foam()[r])));
            e.maxh = std::max(e.maxh, double(cpu.depth()[r]));
            e.maxmom = std::max({e.maxmom, double(std::fabs(cpu.momentum_x()[r])), double(std::fabs(cpu.momentum_z()[r]))});
            e.maxfoam = std::max(e.maxfoam, double(cpu.foam()[r]));
            e.brk = std::max(e.brk, double(cpu.breaking()[r]));
        }
}

struct Scenario {
    const char* name;
    physics::ShallowWaterConfig cfg;
    physics::BathymetryFn bed;
    f32 frame_dt;
    u32 frames;
    // pressure head field (per cell) applied during the first `release_frame` frames, then cleared
    std::function<f32(u32, u32)> pressure;
    u32 release_frame;
    i32 shift_x = 0, shift_z = 0;   // recenter by whole cells after the run, then 10 more frames
};

bool run_scenario(Scenario sc, bool gating = true) {
    physics::ShallowWaterConfig cfg = sc.cfg;
    physics::ShallowWaterSim cpu(cfg);
    cpu.set_bathymetry(sc.bed);
    cpu.clear_pressure();
    if (sc.pressure)
        for (u32 k = 0; k < cfg.nz; ++k)
            for (u32 i = 0; i < cfg.nx; ++i)
                if (const f32 p = sc.pressure(i, k); p != 0.0f) cpu.add_pressure(i, k, p);
    cpu.reset_to_rest();

    SwBathymetryTexture bt;
    bt.texel = cfg.cell_size;   // texture covers the grid plus a 16 cell margin (room for recentering)
    bt.origin_x = cfg.origin.x - 16.0f * bt.texel; bt.origin_z = cfg.origin.y - 16.0f * bt.texel;
    bt.width = cfg.nx + 32; bt.height = cfg.nz + 32;
    Gpu gpu(cfg, bt);
    gpu.upload_bed(pack_sw_bed(cfg, sc.bed));
    gpu.upload_bathy(pack_sw_bathymetry_texture(bt, sc.bed));
    gpu.upload_pressure(cpu.pressure());
    gpu.run(build_sw_reset_plan(cfg, bt));

    Errors worst;
    double t = 0.0;
    u32 substep_mismatch = 0;
    u32 used = cfg.max_substeps;
    f32 max_speed_err = 0.0f;
    for (u32 f = 0; f < sc.frames; ++f) {
        if (f == sc.release_frame && sc.pressure) {
            cpu.clear_pressure();
            gpu.run(build_sw_pressure_clear_plan(cfg));
        }
        if (cfg.west == physics::ShallowWaterBoundary::Inflow || cfg.east == physics::ShallowWaterBoundary::Inflow ||
            cfg.south == physics::ShallowWaterBoundary::Inflow || cfg.north == physics::ShallowWaterBoundary::Inflow) {
            const auto inf = pack_sw_inflow(cfg, t, t + sc.frame_dt);
            for (usize s = 0; s < gpu.inflow.size(); ++s) gpu.inflow[s] = Vector<float, 2>{inf[2 * s], inf[2 * s + 1]};
        }
        cpu.step(sc.frame_dt);
        gpu.run(build_sw_frame_plan(cfg, t, sc.frame_dt, std::min(used + 2, cfg.max_substeps), bt));
        t += sc.frame_dt;
        used = cpu.stats().substeps;
        if (static_cast<u32>(gpu.ctrl[0].w) != cpu.stats().substeps) ++substep_mismatch;
        max_speed_err = std::max(max_speed_err, std::fabs(gpu.ctrl[1].x - cpu.stats().max_wave_speed));
        Errors e;
        compare(gpu, cpu, e);
        worst.h = std::max(worst.h, e.h); worst.mx = std::max(worst.mx, e.mx); worst.mz = std::max(worst.mz, e.mz);
        worst.foam = std::max(worst.foam, e.foam);
        worst.maxh = std::max(worst.maxh, e.maxh); worst.maxmom = std::max(worst.maxmom, e.maxmom);
        worst.maxfoam = std::max(worst.maxfoam, e.maxfoam); worst.brk = std::max(worst.brk, e.brk);
    }
    double tex_err = 0.0;
    for (u32 k = 0; k < cfg.nz; ++k)
        for (u32 i = 0; i < cfg.nx; ++i) {
            const usize r = usize(k) * cfg.nx + i;
            const double w = double(cpu.depth()[r]) + cpu.bathymetry()[r] + cpu.pressure()[r] - cfg.sea_level;
            tex_err = std::max(tex_err, std::fabs(gpu.surface.d[r * 4] - w));
            tex_err = std::max(tex_err, double(std::fabs(gpu.surface.d[r * 4 + 3] - cpu.foam()[r])));
        }
    double shift_err = 0.0;
    if (sc.shift_x || sc.shift_z) {
        const i32 sxs = sc.shift_x, szs = sc.shift_z;
        const f32 wx = cfg.origin.x + (static_cast<f32>(cfg.nx / 2 + sxs) + 0.5f) * cfg.cell_size;
        const f32 wz = cfg.origin.y + (static_cast<f32>(cfg.nz / 2 + szs) + 0.5f) * cfg.cell_size;
        cpu.recenter(wx, wz);
        gpu.run(build_sw_shift_plan(cfg, sxs, szs, bt));
        cfg.origin = cpu.origin();
        Errors e;
        compare(gpu, cpu, e);
        shift_err = std::max({e.h, e.mx, e.mz, e.foam});
        for (usize r = 0; r < gpu.bed.size(); ++r) shift_err = std::max(shift_err, double(std::fabs(gpu.bed[r] - cpu.bathymetry()[r])));
        for (u32 f = 0; f < 10; ++f) {   // keep simulating on the shifted grid
            cpu.step(sc.frame_dt);
            gpu.run(build_sw_frame_plan(cfg, t, sc.frame_dt, std::min(used + 2, cfg.max_substeps), bt));
            t += sc.frame_dt;
            used = cpu.stats().substeps;
            Errors e2;
            compare(gpu, cpu, e2);
            shift_err = std::max({shift_err, e2.h, e2.mx, e2.mz, e2.foam});
        }
    }
    const bool ok = tex_err < 1e-4 && shift_err < 1e-4 && worst.h < 1e-4 && std::max(worst.mx, worst.mz) < 1e-4 && worst.foam < 1e-3;
    std::printf("%-34s frames=%u  max|dh|=%.3e m  max|dhu|=%.3e  max|dhv|=%.3e  max|dfoam|=%.3e  [max h %.3f, max |mom| %.3f, "
                "max foam %.3f, max breaking %.3f]  substep-count mismatches=%u  max|dSmax|=%.2e  render-tex err=%.2e  recenter err=%.2e  %s\n",
                sc.name, sc.frames, worst.h, worst.mx, worst.mz, worst.foam, worst.maxh, worst.maxmom, worst.maxfoam,
                worst.brk, substep_mismatch, double(max_speed_err), tex_err, shift_err, ok ? "PASS" : (gating ? "FAIL" : "info (stress, not gating)"));
    return ok || !gating;
}

} // namespace

int main() {
    bool ok = true;
    {   // (a) dam break 64 x 16, walls, 1 s. p = -1 m on the left half makes it 1 m higher; releasing p at t=0 starts the break.
        Scenario s{};
        s.name = "dam break 64x16, 1 s";
        s.cfg.nx = 64; s.cfg.nz = 16; s.cfg.cell_size = 0.5f; s.cfg.origin = {0.0f, 0.0f};
        s.cfg.sea_level = 1.0f;
        s.cfg.west = s.cfg.east = s.cfg.south = s.cfg.north = physics::ShallowWaterBoundary::Wall;
        s.bed = [](f32, f32) { return 0.0f; };
        s.frame_dt = 1.0f / 30.0f; s.frames = 30;
        s.pressure = [](u32 i, u32) { return i < 32 ? -1.0f : 0.0f; };
        s.release_frame = 0;
        ok &= run_scenario(s);
    }
    {   // (b) lake at rest over a bump + sloping shore with a pressure patch over 1 m of water, released after 0.3 s
        Scenario s{};
        s.name = "bathymetry + pressure patch";
        s.cfg.nx = 48; s.cfg.nz = 48; s.cfg.cell_size = 0.5f; s.cfg.origin = {-12.0f, -12.0f};
        s.cfg.sea_level = 0.0f;
        s.bed = [](f32 x, f32 z) {
            const f32 bump = 0.8f * std::exp(-((x + 3.0f) * (x + 3.0f) + z * z) / 6.0f);
            return -2.0f + 0.12f * (x + 12.0f) + bump;   // beach rises through sea level near x = 4.7
        };
        s.frame_dt = 1.0f / 30.0f; s.frames = 30;
        s.pressure = [](u32 i, u32 k) {
            const f32 dx = f32(i) - 12.0f, dz = f32(k) - 24.0f;
            return dx * dx + dz * dz < 16.0f ? 0.35f : 0.0f;
        };
        s.release_frame = 9;
        s.shift_x = 3; s.shift_z = -2;
        ok &= run_scenario(s);
        s.name = "stress: patch over dry hole refill";
        s.pressure = [](u32 i, u32 k) {
            const f32 dx = f32(i) - 20.0f, dz = f32(k) - 24.0f;
            return dx * dx + dz * dz < 16.0f ? 0.35f : 0.0f;
        };
        run_scenario(s, false);
    }
    {   // (c) wave maker on the west edge shoaling and breaking on a slope; east wall
        Scenario s{};
        s.name = "inflow + slope breaking, 5 s";
        s.cfg.nx = 128; s.cfg.nz = 12; s.cfg.cell_size = 0.5f; s.cfg.origin = {0.0f, 0.0f};
        s.cfg.sea_level = 0.0f;
        s.cfg.west = physics::ShallowWaterBoundary::Inflow;
        s.cfg.east = physics::ShallowWaterBoundary::Wall;
        s.cfg.south = s.cfg.north = physics::ShallowWaterBoundary::Wall;
        s.cfg.sponge_cells = 0;
        s.cfg.inflow = [](f32, f32, f64 t) { return 0.6f * std::sin(static_cast<f32>(2.0 * std::numbers::pi * t / 3.0)); };
        s.bed = [](f32 x, f32) { return x < 20.0f ? -3.0f : -3.0f + 3.4f * (x - 20.0f) / 44.0f; };
        s.frame_dt = 1.0f / 120.0f; s.frames = 600;
        s.release_frame = 0;
        ok &= run_scenario(s);
    }
    std::printf("shallow_water_gpu_equivalence: %s\n", ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}
