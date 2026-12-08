#include "nova/physics/shallow_water.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <numbers>
#include <vector>
using namespace nova; using namespace nova::physics;
static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)
using Wb = ShallowWaterBoundary;
constexpr f64 G = 9.81;

static ShallowWaterConfig base_cfg(u32 nx, u32 nz, f32 dx, f32 ox, f32 oz, Wb w, Wb e, Wb s, Wb n) {
  ShallowWaterConfig c; c.nx = nx; c.nz = nz; c.cell_size = dx; c.origin = {ox, oz};
  c.west = w; c.east = e; c.south = s; c.north = n; return c;
}
static f32 cx(const ShallowWaterSim& s, u32 i) { return s.origin().x + (static_cast<f32>(i) + 0.5f) * s.config().cell_size; }
static f32 cz(const ShallowWaterSim& s, u32 k) { return s.origin().y + (static_cast<f32>(k) + 0.5f) * s.config().cell_size; }

// Initial water mound/hole: a negative lid pressure at reset makes h = rest depth + elevation(x, z).
static void set_elevation(ShallowWaterSim& s, const std::function<f64(f64, f64)>& elev) {
  s.clear_pressure();
  for (u32 k = 0; k < s.nz(); ++k) for (u32 i = 0; i < s.nx(); ++i) s.add_pressure(i, k, static_cast<f32>(-elev(cx(s, i), cz(s, k))));
  s.reset_to_rest(); s.clear_pressure();
}
static bool all_finite_nonneg(const ShallowWaterSim& s) {
  for (f32 h : s.depth()) if (!(h >= 0.0f) || !std::isfinite(h)) return false;
  for (f32 m : s.momentum_x()) if (!std::isfinite(m)) return false;
  for (f32 m : s.momentum_z()) if (!std::isfinite(m)) return false;
  return true;
}
static void run(ShallowWaterSim& s, f64 T, f32 dt) { const int n = static_cast<int>(std::lround(T / dt)); for (int i = 0; i < n; ++i) s.step(dt); }
static f64 max_speed(const ShallowWaterSim& s) {
  f64 m = 0; const f32 th = s.config().dry_threshold;
  for (usize r = 0; r < s.depth().size(); ++r) if (s.depth()[r] >= th) {
    const f64 u = s.momentum_x()[r] / s.depth()[r], v = s.momentum_z()[r] / s.depth()[r]; m = std::max(m, std::sqrt(u*u + v*v)); }
  return m;
}
[[maybe_unused]] static f64 excess_energy_base(const ShallowWaterSim& s) { return s.total_energy(); }

// ---- 1. lake at rest -------------------------------------------------------------------------
static void test_lake_at_rest() {
  ShallowWaterConfig c = base_cfg(64, 64, 0.5f, 0, 0, Wb::Wall, Wb::Wall, Wb::Wall, Wb::Wall);
  ShallowWaterSim s(c);
  s.set_bathymetry([](f32 x, f32 z) {
    f32 b = -2.0f + 0.5f * std::sin(0.9f * x) * std::cos(0.7f * z);
    b += 2.6f * std::exp(-((x - 10.f) * (x - 10.f) + (z - 12.f) * (z - 12.f)) / 6.0f);   // island (dry top)
    b += 3.0f * std::exp(-((x - 22.f) * (x - 22.f) + (z - 20.f) * (z - 20.f)) / 10.0f);  // second island
    return b; });
  for (u32 k = 14; k < 22; ++k) for (u32 i = 30; i < 38; ++i) s.add_pressure(i, k, 0.3f);   // body footprint
  for (u32 k = 20; k < 26; ++k) for (u32 i = 18; i < 24; ++i) s.add_pressure(i, k, 0.3f);   // overlaps an island shore
  s.reset_to_rest();
  const f64 V0 = s.total_volume();
  CHECK(V0 > 0);
  u32 dry = 0; for (f32 h : s.depth()) if (h <= 0.0f) ++dry;
  for (int n = 0; n < 1000; ++n) s.step(1.0f / 60.0f);
  f64 dev = 0, mu = 0; f32 hmin = 1e9f;
  for (u32 k = 0; k < s.nz(); ++k) for (u32 i = 0; i < s.nx(); ++i) {
    const usize r = k * s.nx() + i; const f32 h = s.depth()[r]; hmin = std::min(hmin, h);
    if (h > 0.0f) dev = std::max(dev, std::abs(static_cast<f64>(h) + s.bathymetry()[r] + s.pressure()[r] - 0.0));
    mu = std::max(mu, static_cast<f64>(std::abs(s.momentum_x()[r])) + std::abs(s.momentum_z()[r])); }
  const f64 vel = max_speed(s), dV = std::abs(s.total_volume() - V0) / V0;
  std::printf("[1] lake at rest: dry cells=%u max|u|=%.3e m/s max|hu|=%.3e surface dev=%.3e m hmin=%.3g dV/V=%.3e\n", dry, vel, mu, dev, hmin, dV);
  CHECK(dry > 20); CHECK(vel < 1e-6); CHECK(dev < 1e-6); CHECK(hmin >= 0.0f); CHECK(dV < 1e-10);
  CHECK(std::abs(s.stats().boundary_inflow) < 1e-9);
}

// ---- 2. mass conservation with walls ---------------------------------------------------------
static void test_mass_conservation() {
  ShallowWaterConfig c = base_cfg(64, 64, 0.5f, 0, 0, Wb::Wall, Wb::Wall, Wb::Wall, Wb::Wall);
  ShallowWaterSim s(c);
  s.set_bathymetry([](f32 x, f32 z) { return -1.5f + 1.8f * std::sin(0.5f * x) * std::sin(0.4f * z) + 0.5f; });
  set_elevation(s, [](f64 x, f64 z) { return 2.5 * std::exp(-((x - 12) * (x - 12) + (z - 16) * (z - 16)) / 4.0); });
  const f64 V0 = s.total_volume(); f64 worst = 0; bool ok = true;
  for (int n = 0; n < 600; ++n) { s.step(1.0f / 60.0f); worst = std::max(worst, std::abs(s.total_volume() - V0) / V0); ok = ok && all_finite_nonneg(s); }
  std::printf("[2] mass conservation (walls, violent bump): max |V-V0|/V0 = %.3e, substeps/step(last)=%u max speed=%.2f\n", worst, s.stats().substeps, s.stats().max_wave_speed);
  CHECK(ok); CHECK(worst < 1e-9); CHECK(std::abs(s.stats().boundary_inflow) < 1e-9);
}

// ---- 3. boundary accounting ------------------------------------------------------------------
static void test_boundary_accounting() {
  { ShallowWaterConfig c = base_cfg(96, 96, 0.5f, 0, 0, Wb::Absorbing, Wb::Absorbing, Wb::Absorbing, Wb::Absorbing); c.manning = 0.0f;
    ShallowWaterSim s(c); s.set_bathymetry([](f32, f32) { return -2.0f; });
    set_elevation(s, [](f64 x, f64 z) { return 1.0 * std::exp(-((x - 24) * (x - 24) + (z - 24) * (z - 24)) / 8.0); });
    const f64 V0 = s.total_volume(); f64 worst = 0;
    for (int n = 0; n < 480; ++n) { s.step(1.0f / 60.0f); worst = std::max(worst, std::abs((s.total_volume() - V0) - s.stats().boundary_inflow) / V0); }
    std::printf("[3a] absorbing: V-V0=%.6f boundary_inflow=%.6f  max rel mismatch=%.3e\n", s.total_volume() - V0, s.stats().boundary_inflow, worst);
    CHECK(worst < 1e-6); CHECK(s.stats().boundary_inflow < -1.0); CHECK(all_finite_nonneg(s)); }
  { ShallowWaterConfig c = base_cfg(96, 48, 0.5f, 0, 0, Wb::Inflow, Wb::Absorbing, Wb::Wall, Wb::Wall);
    c.inflow = [](f32, f32, f64 t) { return static_cast<f32>(0.3 * std::sin(2.0 * std::numbers::pi * t / 3.0)); };
    ShallowWaterSim s(c); s.set_bathymetry([](f32, f32) { return -2.0f; }); s.reset_to_rest();
    const f64 V0 = s.total_volume(); f64 worst = 0, maxin = 0;
    for (int n = 0; n < 600; ++n) { s.step(1.0f / 60.0f); worst = std::max(worst, std::abs((s.total_volume() - V0) - s.stats().boundary_inflow) / V0);
      maxin = std::max(maxin, std::abs(s.stats().boundary_inflow)); }
    std::printf("[3b] inflow+absorbing: V-V0=%.6f boundary_inflow=%.6f max|inflow|=%.3f rel mismatch=%.3e\n", s.total_volume() - V0, s.stats().boundary_inflow, maxin, worst);
    CHECK(worst < 1e-6); CHECK(maxin > 0.1); CHECK(all_finite_nonneg(s)); }
}

// ---- 4. dam breaks ---------------------------------------------------------------------------
static void test_dam_break() {
  // Stoker: wet bed
  const f64 hl = 1.0, hr = 0.1, t = 1.0;
  const f64 cl = std::sqrt(G * hl);
  auto f = [&](f64 hm) { return 2.0 * (cl - std::sqrt(G * hm)) - (hm - hr) * std::sqrt(G * (hm + hr) / (2.0 * hm * hr)); };
  f64 hm = 0.5 * (hl + hr);
  for (int it = 0; it < 100; ++it) { const f64 e = 1e-7, d = (f(hm + e) - f(hm - e)) / (2 * e); hm -= f(hm) / d; }
  const f64 cm = std::sqrt(G * hm), um = 2.0 * (cl - cm), S = hm * um / (hm - hr);
  auto exact = [&](f64 x) { const f64 xi = x / t;
    if (xi < -cl) return hl;
    if (xi < um - cm) { const f64 a = 2.0 * cl - xi; return a * a / (9.0 * G); }
    if (xi < S) return hm;
    return hr; };
  { ShallowWaterConfig c = base_cfg(300, 4, 0.1f, -15.0f, 0.0f, Wb::Wall, Wb::Wall, Wb::Wall, Wb::Wall); c.manning = 0.0f;
    ShallowWaterSim s(c); s.set_bathymetry([](f32, f32) { return 0.0f; });
    set_elevation(s, [&](f64 x, f64) { return x < 0 ? hl : hr; });
    run(s, t, 0.01f);
    f64 num = 0, den = 0; for (u32 i = 0; i < 300; ++i) { const f64 xe = cx(s, i); num += std::abs(s.depth()[2 * 300 + i] - exact(xe)); den += exact(xe); }
    const f64 L1 = num / den;
    std::printf("[4a] Stoker dam break (hl=1, hr=0.1) t=1: h_m=%.4f shock S=%.3f  L1 rel error = %.2f%%  substeps=%u\n", hm, S, 100 * L1, s.stats().substeps);
    CHECK(L1 < 0.03); CHECK(all_finite_nonneg(s)); }
  { ShallowWaterConfig c = base_cfg(400, 4, 0.1f, -20.0f, 0.0f, Wb::Wall, Wb::Wall, Wb::Wall, Wb::Wall); c.manning = 0.0f;
    ShallowWaterSim s(c); s.set_bathymetry([](f32, f32) { return 0.0f; });
    set_elevation(s, [&](f64 x, f64) { return x < 0 ? 1.0 : 0.0; });
    const f64 T = 2.0; run(s, T, 0.01f);
    auto crossing = [&](f32 thr) { f64 xc = -1e9; for (u32 i = 399; i > 0; --i) { const f64 a = s.depth()[2 * 400 + i - 1], b = s.depth()[2 * 400 + i];
        if (a > thr && b <= thr) { xc = cx(s, i - 1) + 0.1 * (a - thr) / (a - b); break; } } return xc; };
    const f64 xf = 2.0 * std::sqrt(G * 1.0) * T, thr = 0.02;
    const f64 front = crossing(static_cast<f32>(thr)), xex = T * (2.0 * std::sqrt(G) - std::sqrt(9.0 * G * thr)), tip = crossing(1e-3f);
    std::printf("[4b] dry-bed dam break (Ritter): 2 sqrt(g h) t=%.3f m (zero-depth tip); h=2%% h_l crossing: numeric %.3f vs exact %.3f (%.2f%% of tip position); numeric h>1e-3 tip=%.3f m (%.1f%% behind)\n",
                xf, front, xex, 100 * std::abs(front - xex) / xf, tip, 100 * (xf - tip) / xf);
    CHECK(std::abs(front - xex) < 0.05 * xf); CHECK(all_finite_nonneg(s)); }
}

// ---- 5. linear wave speed --------------------------------------------------------------------
// Peak of a quadratic fit through the maximum of row `k` between cells i0..i1.
static f64 peak_x(const ShallowWaterSim& s, u32 k, u32 i0, u32 i1, f64 base, f64* amp) {
  const u32 nx = s.nx(); u32 bi = i0; f64 best = -1e9;
  for (u32 i = i0; i < i1; ++i) { const f64 e = s.depth()[k * nx + i] - base; if (e > best) { best = e; bi = i; } }
  const f64 a = s.depth()[k * nx + bi - 1] - base, d = s.depth()[k * nx + bi + 1] - base;
  *amp = best; return cx(s, bi) + 0.5 * (a - d) / (a - 2 * best + d) * s.config().cell_size;
}
static void test_wave_speed() {
  const f64 c0 = std::sqrt(G * 2.0), T = 4.0;
  { // 1D: a small Gaussian splits into two pulses travelling at sqrt(g h)
    ShallowWaterConfig c = base_cfg(400, 4, 0.25f, -50.0f, 0.0f, Wb::Absorbing, Wb::Absorbing, Wb::Wall, Wb::Wall); c.manning = 0.0f;
    ShallowWaterSim s(c); s.set_bathymetry([](f32, f32) { return -2.0f; });
    set_elevation(s, [](f64 x, f64) { return 0.01 * std::exp(-x * x / (2.0 * 1.5 * 1.5)); });
    run(s, T, 1.0f / 60.0f); f64 amp; const f64 xp = peak_x(s, 2, 200, 395, 2.0, &amp);
    std::printf("[5a] 1D bump: peak at %.3f m, c t = %.3f m, error %.2f%% (amp %.5f)\n", xp, c0 * T, 100 * std::abs(xp - c0 * T) / (c0 * T), amp);
    CHECK(std::abs(xp - c0 * T) < 0.03 * c0 * T); }
  { // 2D: compare the ring against the exact linear solution eta = a s^2 Int exp(-k^2 s^2 / 2) J0(k r) cos(c k t) k dk
    const f64 amp0 = 0.01, sg = 2.0;
    ShallowWaterConfig c = base_cfg(400, 400, 0.25f, -50.0f, -50.0f, Wb::Absorbing, Wb::Absorbing, Wb::Absorbing, Wb::Absorbing); c.manning = 0.0f;
    ShallowWaterSim s(c); s.set_bathymetry([](f32, f32) { return -2.0f; });
    set_elevation(s, [&](f64 x, f64 z) { return amp0 * std::exp(-(x * x + z * z) / (2.0 * sg * sg)); });
    run(s, T, 1.0f / 60.0f);
    auto exact = [&](f64 r) { f64 sum = 0; const f64 dk = 0.004; for (f64 k = 0.5 * dk; k < 8.0 / sg; k += dk) sum += std::exp(-k * k * sg * sg / 2) * std::cyl_bessel_j(0.0, k * r) * std::cos(c0 * k * T) * k;
      return amp0 * sg * sg * sum * dk; };
    // numeric: average of the two rows straddling z = 0, sampled at cell centres along +x
    std::vector<f64> rr, nn, ee;
    for (u32 i = 200; i < 380; ++i) { const f64 r = cx(s, i); if (r < 8.0 || r > 28.0) continue;
      rr.push_back(r); nn.push_back(0.5 * (s.depth()[199 * 400 + i] + s.depth()[200 * 400 + i]) - 2.0); ee.push_back(exact(r)); }
    f64 num = 0, den = 0, pn = -1, pe = -1, rn = 0, re = 0;
    for (usize i = 0; i < rr.size(); ++i) { num += (nn[i] - ee[i]) * (nn[i] - ee[i]); den += ee[i] * ee[i];
      if (nn[i] > pn) { pn = nn[i]; rn = rr[i]; } if (ee[i] > pe) { pe = ee[i]; re = rr[i]; } }
    const f64 l2 = std::sqrt(num / den), expect = c0 * T;
    std::printf("[5b] 2D ring vs exact linear solution: peak r numeric=%.2f exact=%.2f (c t=%.2f; far-field peak leads c t by ~0.6 sigma), L2 error=%.1f%%, peak amp %.5f vs %.5f\n",
                rn, re, expect, 100 * l2, pn, pe);
    CHECK(std::abs(rn - re) < 0.03 * expect); CHECK(l2 < 0.15); }
}

// ---- 6. run-up on a 1:20 beach ---------------------------------------------------------------
static void test_runup() {
  ShallowWaterConfig c = base_cfg(240, 6, 0.5f, 0.0f, 0.0f, Wb::Inflow, Wb::Wall, Wb::Wall, Wb::Wall);
  c.inflow = [](f32, f32, f64 t) { const f64 ramp = std::min(1.0, t / 8.0); return static_cast<f32>(ramp * 0.5 * std::sin(2.0 * std::numbers::pi * t / 8.0)); };
  ShallowWaterSim s(c);
  s.set_bathymetry([](f32 x, f32) { return x < 30.0f ? -3.0f : -3.0f + (x - 30.0f) / 20.0f; });
  s.reset_to_rest();
  f64 smin = 1e9, smax = -1e9, maxbrk = 0, foam_shore = 0, deep_brk = 0, foam_deep = 0; bool ok = true; f64 V0 = s.total_volume();
  const int N = 90 * 30;
  for (int n = 0; n < N; ++n) {
    s.step(1.0f / 30.0f); ok = ok && all_finite_nonneg(s);
    if (n % 5) continue;
    f64 shore = 0; for (u32 i = 0; i < 240; ++i) if (s.depth()[3 * 240 + i] > 0.01f) shore = cx(s, i);
    if (s.time() > 30) { smin = std::min(smin, shore); smax = std::max(smax, shore); }
    maxbrk = std::max<f64>(maxbrk, s.stats().breaking_cells);
    for (u32 k = 0; k < 6; ++k) for (u32 i = 0; i < 240; ++i) { const usize r = k * 240 + i;
      if (cx(s, i) < 30.0f) { deep_brk += s.breaking()[r]; foam_deep += s.foam()[r]; } else if (cx(s, i) > 60.0f) foam_shore += s.foam()[r]; }
  }
  f64 foam_max = 0; for (f32 f : s.foam()) foam_max = std::max<f64>(foam_max, f);
  std::printf("[6] run-up: shoreline range [%.2f, %.2f] m (excursion %.2f), max breaking fraction=%.3f, foam near shore (sum over samples)=%.2f, max foam=%.3f, deep-cell breaking sum=%.3g foam=%.3g, dV-inflow=%.3e\n",
              smin, smax, smax - smin, maxbrk, foam_shore, foam_max, deep_brk, foam_deep, (s.total_volume() - V0 - s.stats().boundary_inflow) / V0);
  CHECK(ok); CHECK(smax - smin > 0.5); CHECK(maxbrk > 0.0); CHECK(foam_shore > 0.0); CHECK(deep_brk == 0.0);
  CHECK(std::abs(s.total_volume() - V0 - s.stats().boundary_inflow) / V0 < 1e-6);
}

// ---- 7. absorbing boundary reflection --------------------------------------------------------
static void test_absorbing_reflection() {
  ShallowWaterConfig c = base_cfg(400, 4, 0.5f, 0.0f, 0.0f, Wb::Absorbing, Wb::Absorbing, Wb::Wall, Wb::Wall); c.manning = 0.0f;
  ShallowWaterSim s(c); s.set_bathymetry([](f32, f32) { return -2.0f; });
  const f64 Erest = (s.reset_to_rest(), s.total_energy());
  set_elevation(s, [](f64 x, f64) { return 0.05 * std::exp(-(x - 100.0) * (x - 100.0) / (2.0 * 3.0 * 3.0)); });
  run(s, 12.0, 1.0f / 60.0f); const f64 Einc = s.total_energy() - Erest;
  run(s, 28.0, 1.0f / 60.0f); const f64 Erefl = s.total_energy() - Erest;
  const f64 R = std::sqrt(std::max(0.0, Erefl) / Einc);
  std::printf("[7] absorbing: incident excess energy=%.5f, residual after exit=%.3e -> reflection coefficient R=%.3f%% (energy ratio %.3e)\n", Einc, Erefl, 100 * R, Erefl / Einc);
  CHECK(Einc > 0); CHECK(R < 0.05);
}

// ---- 8. friction and energy ------------------------------------------------------------------
static void test_friction_energy() {
  { ShallowWaterConfig c = base_cfg(128, 128, 0.5f, 0, 0, Wb::Wall, Wb::Wall, Wb::Wall, Wb::Wall); c.manning = 0.05f;
    ShallowWaterSim s(c); s.set_bathymetry([](f32, f32) { return -2.0f; }); s.reset_to_rest();
    f32* hu = const_cast<f32*>(s.momentum_x().data());   // the sim's own storage; step() re-syncs external edits
    for (usize r = 0; r < s.depth().size(); ++r) hu[r] = 2.0f * s.depth()[r];
    const usize mid = 64 * 128 + 64; f64 prev = s.momentum_x()[mid] / s.depth()[mid], u0 = prev; bool mono = true;
    for (int n = 0; n < 30; ++n) { s.step(1.0f / 60.0f); const f64 u = s.momentum_x()[mid] / s.depth()[mid]; mono = mono && u < prev && u > 0; prev = u; }
    // analytic: du/dt = -g n^2 u^2 / h^(4/3)
    const f64 k = G * 0.05 * 0.05 / std::pow(2.0, 4.0 / 3.0), ua = 1.0 / (1.0 / u0 + k * 0.5);
    std::printf("[8a] Manning: u 1.000 -> %.5f after 0.5 s (analytic %.5f), monotone=%d\n", prev / u0, ua / u0, mono ? 1 : 0);
    CHECK(mono); CHECK(std::abs(prev - ua) < 0.01 * u0); }
  { ShallowWaterConfig c = base_cfg(256, 256, 0.25f, 0, 0, Wb::Wall, Wb::Wall, Wb::Wall, Wb::Wall); c.manning = 0.0f;
    ShallowWaterSim s(c); s.set_bathymetry([](f32, f32) { return -2.0f; }); s.reset_to_rest(); const f64 E0r = s.total_energy();
    set_elevation(s, [](f64 x, f64 z) { return 0.02 * std::exp(-((x - 32) * (x - 32) + (z - 32) * (z - 32)) / (2 * 4.0 * 4.0)); });
    const f64 E0 = s.total_energy() - E0r; run(s, 2.0, 1.0f / 60.0f); const f64 E1 = s.total_energy() - E0r;
    std::printf("[8b] energy (walls, manning 0, small waves): excess E0=%.5f E(2 s)=%.5f change=%.3f%%\n", E0, E1, 100 * (E1 - E0) / E0);
    CHECK(std::abs(E1 - E0) < 0.01 * E0); }
}

// ---- 9. recenter -----------------------------------------------------------------------------
static void test_recenter() {
  ShallowWaterConfig c = base_cfg(64, 64, 0.5f, 0, 0, Wb::Wall, Wb::Wall, Wb::Wall, Wb::Wall);
  ShallowWaterSim s(c);
  auto bed = [](f32 x, f32 z) { return -2.0f + 0.4f * std::sin(0.8f * x + 0.3f * z); };
  s.set_bathymetry(bed); s.reset_to_rest(); run(s, 1.0, 1.0f / 60.0f);
  const f64 V0 = s.total_volume(); const f32 ox0 = s.origin().x;
  // independent expected volume change: new columns minus removed columns (first 10 columns)
  f64 removed = 0; for (u32 k = 0; k < 64; ++k) for (u32 i = 0; i < 10; ++i) removed += s.depth()[k * 64 + i];
  s.recenter(ox0 + 21.25f, 16.25f);
  f64 added = 0; for (u32 k = 0; k < 64; ++k) for (u32 i = 54; i < 64; ++i) added += std::max(0.0f, 0.0f - bed(cx(s, i), cz(s, k)));
  const f64 dx2 = 0.25, expect = (added - removed) * dx2, got = s.recentered_volume();
  run(s, 2.0, 1.0f / 60.0f);
  f64 dev = 0; for (usize r = 0; r < s.depth().size(); ++r) dev = std::max(dev, std::abs(static_cast<f64>(s.depth()[r]) + s.bathymetry()[r]));
  std::printf("[9] recenter +10 cells: origin %.2f -> %.2f, recentered_volume=%.6f expected %.6f, V change=%.6f, rest dev=%.2e max|u|=%.2e\n",
              ox0, s.origin().x, got, expect, s.total_volume() - V0, dev, max_speed(s));
  CHECK(std::abs(s.origin().x - (ox0 + 5.0f)) < 1e-6f); CHECK(std::abs(got - expect) < 1e-9 * std::max(1.0, V0));
  CHECK(std::abs((s.total_volume() - V0) - got) < 1e-9 * V0); CHECK(dev < 1e-6); CHECK(max_speed(s) < 1e-6);
  CHECK(s.contains(ox0 + 21.25f, 16.25f));
}

// ---- 10. determinism -------------------------------------------------------------------------
static void test_determinism() {
  auto make = [] {
    ShallowWaterConfig c = base_cfg(64, 48, 0.5f, 0, 0, Wb::Inflow, Wb::Absorbing, Wb::Wall, Wb::Absorbing);
    c.inflow = [](f32, f32, f64 t) { return static_cast<f32>(0.4 * std::sin(t * 1.3)); };
    ShallowWaterSim s(c); s.set_bathymetry([](f32 x, f32 z) { return -2.0f + 0.07f * x + 0.2f * std::sin(z); });
    set_elevation(s, [](f64 x, f64 z) { return 1.0 * std::exp(-((x - 12) * (x - 12) + (z - 10) * (z - 10)) / 6.0); });
    s.add_foam(3, 3, 1.0f);
    for (int n = 0; n < 150; ++n) s.step(1.0f / 60.0f);
    return s; };
  ShallowWaterSim a = make(), b = make();
  auto same = [](std::span<const f32> x, std::span<const f32> y) { return x.size() == y.size() && std::memcmp(x.data(), y.data(), x.size() * 4) == 0; };
  const bool ok = same(a.depth(), b.depth()) && same(a.momentum_x(), b.momentum_x()) && same(a.momentum_z(), b.momentum_z()) && same(a.foam(), b.foam()) && same(a.breaking(), b.breaking());
  std::printf("[10] determinism: bytewise identical = %d\n", ok ? 1 : 0);
  CHECK(ok);
}

// ---- performance -----------------------------------------------------------------------------
static void test_performance() {
  ShallowWaterSim s; // 256x256 defaults
  s.set_bathymetry([](f32 x, f32 z) { return -4.0f + 3.0f * std::exp(-((x - 20) * (x - 20) + (z + 10) * (z + 10)) / 200.0f); });
  set_elevation(s, [](f64 x, f64 z) { return 0.6 * std::exp(-((x + 15) * (x + 15) + z * z) / 20.0) + 0.3 * std::sin(0.8 * x) * std::exp(-z * z / 400.0); });
  for (int n = 0; n < 30; ++n) s.step(1.0f / 60.0f);
  double best = 1e9, sum = 0; const int N = 60;
  for (int n = 0; n < N; ++n) { const auto t0 = std::chrono::steady_clock::now(); s.step(1.0f / 60.0f);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); best = std::min(best, ms); sum += ms; }
  std::printf("[perf] 256x256, 1/60 s step: mean %.2f ms, best %.2f ms, substeps=%u, max speed=%.2f m/s\n", sum / N, best, s.stats().substeps, s.stats().max_wave_speed);
  CHECK(all_finite_nonneg(s));
#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_UNDEFINED__) && !defined(__SANITIZE_THREAD__)
  if (std::getenv("NOVA_PERF_ASSERTS")) CHECK(sum / N < 15.0); // wall-clock budget, opt-in
#endif
}

int main() {
  test_lake_at_rest(); test_mass_conservation(); test_boundary_accounting(); test_dam_break(); test_wave_speed();
  test_runup(); test_absorbing_reflection(); test_friction_energy(); test_recenter(); test_determinism(); test_performance();
  if (failures) { std::printf("%d FAILURES\n", failures); return 1; }
  std::printf("all shallow water tests passed\n");
  return 0;
}
