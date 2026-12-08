// Ocean tests need to inject a single spectral component and a foam value, so private members are
// opened for this translation unit only.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>
#define private public
#include "nova/physics/ocean.hpp"
#undef private
using namespace nova; using namespace nova::physics;
static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)
static constexpr double kPi = 3.14159265358979323846;
using cd = std::complex<double>;

static void test_fft() {
    std::mt19937_64 rng(1);
    std::uniform_real_distribution<double> u(-1, 1);
    for (unsigned n : {16u, 64u, 256u}) {
        std::vector<cd> x(n), y;
        for (auto& v : x) v = cd(u(rng), u(rng));
        y = x;
        fft_1d(y.data(), n, false);
        fft_1d(y.data(), n, true);
        double err = 0;
        for (unsigned i = 0; i < n; ++i) err = std::max(err, std::abs(y[i] - double(n) * x[i]));
        std::printf("fft roundtrip n=%u err=%.3e\n", n, err);
        CHECK(err < 1e-9);
    }
    std::vector<cd> x(16), y;
    for (auto& v : x) v = cd(u(rng), u(rng));
    y = x;
    fft_1d(y.data(), 16, false);
    double err = 0;
    for (int k = 0; k < 16; ++k) {
        cd s = 0;
        for (int j = 0; j < 16; ++j) s += x[j] * std::polar(1.0, -2 * kPi * k * j / 16);
        err = std::max(err, std::abs(s - y[k]));
    }
    std::printf("fft vs naive DFT err=%.3e\n", err);
    CHECK(err < 1e-9);
    // 2D roundtrip
    std::vector<cd> a(32 * 32), b;
    for (auto& v : a) v = cd(u(rng), u(rng));
    b = a;
    fft_2d(b, 32, false); fft_2d(b, 32, true);
    err = 0;
    for (size_t i = 0; i < a.size(); ++i) err = std::max(err, std::abs(b[i] - 1024.0 * a[i]));
    std::printf("fft2d roundtrip err=%.3e\n", err);
    CHECK(err < 1e-9);
    // non power of two: no-op
    std::vector<cd> c(12, cd(1, 2));
    fft_1d(c.data(), 12, false);
    CHECK(c[0] == cd(1, 2));
}

static void test_parseval() {
    OceanParams p; p.resolution = 128;
    OceanSimulation sim(p);
    const double t = 3.7;
    sim.update(t, 0.0f);
    for (u32 c = 0; c < kOceanCascades; ++c) {
        const auto& cs = sim.cascade(c);
        const u32 n = cs.resolution;
        double spec = 0, mean = 0;
        for (u32 iz = 0; iz < n; ++iz) for (u32 ix = 0; ix < n; ++ix) {
            const size_t i = (size_t)iz * n + ix;
            cd h0(cs.h0[i].real(), cs.h0[i].imag()), hm = 0;
            if (ix > 0 && iz > 0) { auto q = cs.h0[(size_t)(n - iz) * n + (n - ix)]; hm = cd(q.real(), -q.imag()); }
            const double ph = double(cs.omega[i]) * t;
            const cd ht = h0 * std::polar(1.0, -ph) + hm * std::polar(1.0, ph);
            spec += std::norm(ht);
        }
        for (auto& d : cs.displacement) mean += double(d.y) * d.y;
        mean /= double(n) * n;
        const double rel = std::abs(mean - spec) / std::max(spec, 1e-30);
        std::printf("parseval cascade %u: mean dy^2=%.6e sum|h~|^2=%.6e rel=%.2e\n", c, mean, spec, rel);
        CHECK(rel < 1e-6);
    }
}

static double dispersion_slope(double k, double h, double w) {
    const double x = std::min(k * h, 20.0), t = std::tanh(x);
    return 9.81 * (t + x * (1 - t * t)) / (2 * w);
}

// Expected variance of the discretised, band-limited realisation: sum over texels of S2 dk^2.
static double expected_variance(const OceanParams& p, u32 res) {
    OceanSimulation sim(p);
    double tot = 0;
    for (u32 c = 0; c < kOceanCascades; ++c) {
        const auto& cs = sim.cascade(c);
        const double L = cs.patch_size, dk = 2 * kPi / L;
        const double wind = p.wind_direction_deg * kPi / 180;
        for (u32 iz = 1; iz < res; ++iz) for (u32 ix = 1; ix < res; ++ix) {
            const double kx = dk * (double(ix) - res / 2.0), kz = dk * (double(iz) - res / 2.0);
            const double k = std::sqrt(kx * kx + kz * kz);
            if (k <= 0 || k < cs.k_min || k >= cs.k_max) continue;
            const double w = ocean_dispersion(k, p.depth_m);
            const double s2 = ocean_frequency_spectrum(p, w) * ocean_directional_spreading(p, w, std::atan2(kz, kx) - wind) * dispersion_slope(k, p.depth_m, w) / k;
            tot += s2 * dk * dk;
        }
    }
    return tot;
}

static void test_statistics() {
    OceanParams p; p.resolution = 256;
    double hs = 0;
    for (u64 s = 1; s <= 8; ++s) {
        p.seed = s * 7919;
        OceanSimulation sim(p);
        sim.update(1.0, 0.0f);
        hs += 4 * std::sqrt(sim.height_variance());
    }
    hs /= 8;
    const double exp_hs = 4 * std::sqrt(expected_variance(p, 256));
    const OceanSpectrumInfo info = ocean_spectrum_info(p);
    std::printf("stats default: Hs realised(8 seeds)=%.3f expected covered=%.3f continuous info=%.3f peak_w=%.3f lambda_p=%.1f\n",
                hs, exp_hs, info.significant_wave_height, info.peak_omega, info.peak_wavelength);
    CHECK(std::abs(hs - exp_hs) < 0.15 * exp_hs);

    // Fully developed sea (Pierson-Moskowitz): fetch chosen so omega_p = 0.877 g/U, gamma = 1.
    OceanParams q; q.wind_speed = 10; q.peak_enhancement = 1.0f; q.depth_m = 1000; q.fetch_km = 161; q.resolution = 256;
    double hq = 0;
    for (u64 s = 1; s <= 8; ++s) {
        q.seed = s * 104729;
        OceanSimulation sim(q);
        sim.update(1.0, 0.0f);
        hq += 4 * std::sqrt(sim.height_variance());
    }
    hq /= 8;
    const double pm = 0.21 * 100 / 9.81;
    const double exp_q = 4 * std::sqrt(expected_variance(q, 256));
    std::printf("stats PM-like (U=10, fetch 161 km, gamma 1): Hs realised=%.3f expected covered=%.3f PM 0.21U^2/g=%.3f omega_p=%.3f (PM 0.877g/U=%.3f)\n",
                hq, exp_q, pm, ocean_spectrum_info(q).peak_omega, 0.877 * 9.81 / 10);
    CHECK(std::abs(hq - pm) < 0.20 * pm);
    CHECK(std::abs(hq - exp_q) < 0.15 * exp_q);
    OceanParams r; r.fetch_km = 3000; r.depth_m = 1000;
    std::printf("info: fetch 3000 km U=10 JONSWAP Hs=%.2f omega_p=%.3f (not PM: JONSWAP fetch law is beyond full development)\n",
                ocean_spectrum_info(r).significant_wave_height, ocean_spectrum_info(r).peak_omega);
    OceanParams flat; flat.wind_speed = 0;
    OceanSimulation fs(flat); fs.update(1, 0.1f);
    CHECK(fs.height_variance() == 0.0 && fs.height_at(3, 4) == 0.0f);
}

static void test_spreading_and_peak() {
    OceanParams p;
    for (double sw : {0.0, 0.3, 0.7, 1.0}) {
        p.swell = float(sw);
        for (double wr : {0.5, 0.9, 1.0, 1.3, 2.0, 4.0}) {
            const double wp = ocean_spectrum_info(p).peak_omega;
            const int n = 200000;
            double s = 0;
            for (int i = 0; i < n; ++i) s += ocean_directional_spreading(p, wr * wp, -kPi + (i + 0.5) * 2 * kPi / n);
            s *= 2 * kPi / n;
            if (std::abs(s - 1) >= 1e-3) std::printf("spreading swell=%.1f w/wp=%.1f integral=%.6f\n", sw, wr, s);
            CHECK(std::abs(s - 1) < 1e-3);
        }
    }
    p.swell = 0;
    const double wp = ocean_spectrum_info(p).peak_omega;
    double best = 0, bw = 0;
    for (double w = 0.3 * wp; w < 3 * wp; w += wp * 1e-4) {
        const double s = ocean_frequency_spectrum(p, w);
        if (s > best) { best = s; bw = w; }
    }
    std::printf("spreading integrates to 1 (<1e-3); JONSWAP argmax w=%.4f vs omega_p=%.4f\n", bw, wp);
    CHECK(std::abs(bw - wp) < 0.02 * wp);
}

static void test_dispersion() {
    double e = 0;
    for (double k : {0.01, 0.1, 1.0, 10.0}) e = std::max(e, std::abs(ocean_dispersion(k, 5000) - std::sqrt(9.81 * k)));
    std::printf("deep dispersion max err=%.3e\n", e);
    CHECK(e < 1e-6);
    const double h = 100, k = 1e-4;
    const double c = ocean_dispersion(k, h) / k, c0 = std::sqrt(9.81 * h);
    std::printf("shallow phase speed %.4f vs sqrt(gh) %.4f\n", c, c0);
    CHECK(std::abs(c - c0) < 0.01 * c0);
}

static void test_choppy_convention() {
    // Single travelling wave A cos(kx - wt) injected into cascade 0.
    OceanParams p; p.resolution = 64; p.choppiness = 1.0f;
    OceanSimulation sim(p);
    for (auto& cs : sim.cascades_) std::fill(cs.h0.begin(), cs.h0.end(), std::complex<float>{});
    auto& cs = sim.cascades_[0];
    const u32 n = 64; const double L = cs.patch_size, A = 2.0;
    const int m = 4; const double k = 2 * kPi * m / L;
    const double w = cs.omega[(size_t)(n / 2) * n + (n / 2 + m)];
    cs.h0[(size_t)(n / 2) * n + (n / 2 + m)] = {float(A / 2), 0.0f};
    sim.update(0.0, 0.0f);
    // crest at x=0 (texel 0), z=0
    const double J0 = cs.jacobian[0];
    std::printf("single wave: A=%.1f k=%.4f lambda=1 crest J=%.5f expected %.5f; dy(0)=%.4f\n", A, k, J0, 1 - A * k, double(cs.displacement[0].y));
    CHECK(std::abs(J0 - (1 - A * k)) < 1e-4);
    CHECK(std::abs(cs.displacement[0].y - A) < 1e-4);
    // Left of crest moves +x (towards it), right moves -x.
    CHECK(cs.displacement[n - 1].x > 0 && cs.displacement[1].x < 0);
    const double expect_dx = -A * std::sin(k * L / n);
    std::printf("D.x one texel right of crest=%.5f expected %.5f\n", double(cs.displacement[1].x), expect_dx);
    CHECK(std::abs(cs.displacement[1].x - expect_dx) < 1e-4);
    // Trough J = 1 + A k
    CHECK(std::abs(cs.jacobian[(size_t)(n / (2 * m))] - (1 + A * k)) < 1e-4);
    // Phase speed: crest at x = w t / k, moving towards +x.
    const double t = 2.3;
    sim.update(t, 0.0f);
    const double xc = std::fmod(w * t / k, L);
    const double xt = xc / L * n; // texel coordinate
    const int i0 = int(std::floor(xt));
    double best = -1e9; int bi = 0;
    for (u32 i = 0; i < n; ++i) if (cs.displacement[i].y > best) { best = cs.displacement[i].y; bi = int(i); }
    std::printf("phase: crest texel=%d predicted=%.2f (c=w/k=%.3f m/s)\n", bi, xt, w / k);
    CHECK(std::abs(bi - xt) <= 1.0 || std::abs(bi - i0) <= 1);
    sim.update(t + 1e-3, 0.0f); const double y1 = sim.cascades_[0].displacement[(size_t)(bi)].y;
    sim.update(t - 1e-3, 0.0f); const double y0 = sim.cascades_[0].displacement[(size_t)(bi)].y;
    sim.update(t, 0.0f);
    const double v_fd = (y1 - y0) / 2e-3, v_an = sim.dheight_dt_[0][(size_t)bi];
    std::printf("dy/dt at crest texel: finite diff %.5f analytic %.5f\n", v_fd, v_an);
    CHECK(std::abs(v_fd - v_an) < 1e-3);
}

static void test_full_field_jacobian() {
    OceanParams p; p.resolution = 128; p.choppiness = 1.0f;
    OceanSimulation sim(p);
    sim.update(5.0, 0.0f);
    for (u32 c = 0; c < kOceanCascades; ++c) {
        const auto& cs = sim.cascade(c);
        double mj = 0, my = 0, n = double(cs.jacobian.size());
        for (size_t i = 0; i < cs.jacobian.size(); ++i) { mj += cs.jacobian[i]; my += cs.displacement[i].y; }
        mj /= n; my /= n;
        double cov = 0, vj = 0, vy = 0;
        for (size_t i = 0; i < cs.jacobian.size(); ++i) {
            const double a = cs.jacobian[i] - mj, b = cs.displacement[i].y - my;
            cov += a * b; vj += a * a; vy += b * b;
        }
        const double corr = cov / std::sqrt(vj * vy);
        std::printf("cascade %u: mean J=%.5f corr(J,dy)=%.3f\n", c, mj, corr);
        CHECK(std::abs(mj - 1) < 1e-3);
        CHECK(corr < -0.3);
    }
}

static void test_height_at() {
    OceanParams p; p.resolution = 128; p.base_height = 1.5f;
    OceanSimulation sim(p);
    sim.update(2.0, 0.0f);
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> u(0, 250);
    double worst = 0;
    for (int i = 0; i < 500; ++i) {
        const float x = u(rng), z = u(rng);
        const math::Vec3 d = sim.displacement_at_rest(x, z);
        const float h = sim.height_at(x + d.x, z + d.z);
        worst = std::max(worst, (double)std::abs(h - (p.base_height + d.y)));
    }
    std::printf("height_at consistency worst error=%.5f m\n", worst);
    CHECK(worst < 0.01);
    const math::Vec3 nrm = sim.normal_at(10, 10);
    CHECK(nrm.y > 0.5f && std::abs(math::length(nrm) - 1) < 1e-5);
}

static void test_foam() {
    OceanParams p; p.resolution = 64; p.choppiness = 0.0f;
    OceanSimulation s0(p);
    for (int i = 0; i < 60; ++i) s0.update(i / 30.0, 1 / 30.0f);
    float mx = 0; for (auto& c : s0.cascades_) for (float f : c.foam) mx = std::max(mx, f);
    CHECK(mx == 0.0f);
    OceanParams q; q.wind_speed = 25; q.choppiness = 1.5f; q.resolution = 128;
    OceanSimulation s1(q);
    float mean = 0, fmax = 0;
    for (int i = 0; i < 150; ++i) s1.update(i / 30.0, 1 / 30.0f);
    size_t cnt = 0;
    for (auto& c : s1.cascades_) for (float f : c.foam) { mean += f; fmax = std::max(fmax, f); ++cnt; }
    mean /= cnt;
    std::printf("foam (wind 25, chop 1.5, 5 s): mean=%.4f max=%.3f\n", mean, fmax);
    CHECK(fmax > 0.05f);
    // Decay law: lambda=0 => J=1 => no injection.
    OceanParams d; d.resolution = 32; d.choppiness = 0.0f;
    OceanSimulation s2(d);
    s2.cascades_[0].foam[7] = 0.8f;
    s2.update(0.0, 0.5f);
    const float want = 0.8f * std::exp(-d.foam_decay * 0.5f);
    std::printf("foam decay: %.6f expected %.6f\n", s2.cascades_[0].foam[7], want);
    CHECK(std::abs(s2.cascades_[0].foam[7] - want) < 1e-6f);
}

static void test_determinism() {
    OceanParams p; p.resolution = 64;
    OceanSimulation a(p), b(p);
    a.update(1.25, 0.1f); b.update(1.25, 0.1f);
    bool same = true;
    for (u32 c = 0; c < kOceanCascades; ++c) {
        same &= std::memcmp(a.cascade(c).h0.data(), b.cascade(c).h0.data(), a.cascade(c).h0.size() * sizeof(std::complex<float>)) == 0;
        same &= std::memcmp(a.cascade(c).displacement.data(), b.cascade(c).displacement.data(), a.cascade(c).displacement.size() * sizeof(math::Vec3)) == 0;
        same &= std::memcmp(a.cascade(c).foam.data(), b.cascade(c).foam.data(), a.cascade(c).foam.size() * sizeof(f32)) == 0;
    }
    CHECK(same);
    OceanParams q = p; q.seed = p.seed + 1;
    OceanSimulation c(q); c.update(1.25, 0.1f);
    CHECK(std::memcmp(a.cascade(0).h0.data(), c.cascade(0).h0.data(), a.cascade(0).h0.size() * sizeof(std::complex<float>)) != 0);
    std::printf("determinism: same seed bytewise identical=%d\n", (int)same);
}

static void test_tiling() {
    OceanParams p; p.resolution = 64; p.patch_size = {64.0f, 32.0f, 16.0f};
    OceanSimulation sim(p);
    sim.update(1.0, 0.0f);
    double worst = 0;
    std::mt19937 rng(9);
    std::uniform_real_distribution<float> u(0, 64);
    for (int i = 0; i < 200; ++i) {
        const float x = u(rng), z = u(rng);
        const math::Vec3 a = sim.displacement_at_rest(x, z), b = sim.displacement_at_rest(x + 64, z - 64);
        worst = std::max({worst, (double)std::abs(a.x - b.x), (double)std::abs(a.y - b.y), (double)std::abs(a.z - b.z)});
    }
    std::printf("tiling worst diff=%.3e\n", worst);
    CHECK(worst < 1e-4);
}

static void test_timing() {
    for (u32 res : {64u, 256u}) {
        OceanParams p; p.resolution = res;
        OceanSimulation sim(p);
        sim.update(0.0, 0.0f);
        const auto t0 = std::chrono::steady_clock::now();
        const int reps = 5;
        for (int i = 1; i <= reps; ++i) sim.update(i * 0.1, 0.1f);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / reps;
        std::printf("update time, 3 cascades @ %u: %.2f ms\n", res, ms);
    }
}

int main() {
    test_fft();
    test_parseval();
    test_statistics();
    test_spreading_and_peak();
    test_dispersion();
    test_choppy_convention();
    test_full_field_jacobian();
    test_height_at();
    test_foam();
    test_determinism();
    test_tiling();
    test_timing();
    if (failures) { std::printf("%d FAILURES\n", failures); return 1; }
    std::printf("ALL OCEAN TESTS PASSED\n");
    return 0;
}
