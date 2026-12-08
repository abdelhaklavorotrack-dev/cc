#include "nova/physics/ocean.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace nova::physics {
namespace {

constexpr f64 kG = 9.81;
constexpr f64 kPi = std::numbers::pi;
constexpr f64 kTwoPi = 2.0 * std::numbers::pi;
using cd = std::complex<f64>;

// ---- RNG ------------------------------------------------------------------------------------
struct SplitMix64 {
    u64 s;
    u64 next() noexcept {
        u64 z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    f64 uniform() noexcept { return static_cast<f64>(next() >> 11) * (1.0 / 9007199254740992.0); }
};

// ---- Spectrum ---------------------------------------------------------------------------------
bool is_flat(const OceanParams& p) noexcept { return !(p.wind_speed > 1e-3f) || !(p.fetch_km > 1e-6f); }

f64 peak_omega(const OceanParams& p) noexcept {
    const f64 U = p.wind_speed, F = static_cast<f64>(p.fetch_km) * 1000.0;
    return 22.0 * std::cbrt(kG * kG / (U * F));
}

f64 jonswap_alpha(const OceanParams& p) noexcept {
    const f64 U = p.wind_speed, F = static_cast<f64>(p.fetch_km) * 1000.0;
    return 0.076 * std::pow(U * U / (F * kG), 0.22);
}

f64 donelan_banner_beta(f64 r) noexcept {
    if (r < 0.95) return 2.61 * std::pow(r, 1.3);
    if (r < 1.6) return 2.28 * std::pow(r, -1.3);
    return std::pow(10.0, -0.4 + 0.8393 * std::exp(-0.567 * std::log(r * r)));
}

f64 swell_exponent(f64 swell) noexcept { return 16.0 + 120.0 * swell; }

// Normalisation of cos(theta/2)^(2s) over [-pi, pi]: 2 sqrt(pi) Gamma(s+1/2) / Gamma(s+1).
f64 swell_norm(f64 s) noexcept {
    return 2.0 * std::sqrt(kPi) * std::exp(std::lgamma(s + 0.5) - std::lgamma(s + 1.0));
}

f64 wrap_pi(f64 a) noexcept {
    a = std::fmod(a + kPi, kTwoPi);
    if (a < 0) a += kTwoPi;
    return a - kPi;
}

f64 dispersion_slope(f64 k, f64 h, f64 w) noexcept { // d omega / d k
    const f64 x = std::min(k * h, 20.0);
    const f64 t = std::tanh(x);
    const f64 sech2 = 1.0 - t * t;
    return kG * (t + x * sech2) / (2.0 * w);
}

// ---- FFT --------------------------------------------------------------------------------------
// Twiddle table e^{-2 pi i j / M}, j < M/2, for the largest size requested so far.
thread_local std::vector<cd> g_twiddle;
thread_local u32 g_twiddle_n = 0;

void ensure_twiddles(u32 n) {
    if (n <= g_twiddle_n) return;
    g_twiddle.resize(n / 2);
    for (u32 j = 0; j < n / 2; ++j) {
        const f64 a = -kTwoPi * static_cast<f64>(j) / static_cast<f64>(n);
        g_twiddle[j] = cd(std::cos(a), std::sin(a));
    }
    g_twiddle_n = n;
}

bool pow2(u32 n) noexcept { return n >= 2 && (n & (n - 1)) == 0; }

// Scratch reused across updates (no allocation after the first call at a given size).
thread_local std::vector<cd> s_ht, s_hdt, s_z;
thread_local std::vector<f32> s_a, s_b;

} // namespace

void fft_1d(cd* data, u32 n, bool inverse) noexcept {
    if (!data || !pow2(n)) return;
    ensure_twiddles(n);
    for (u32 i = 1, j = 0; i < n; ++i) {
        u32 bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(data[i], data[j]);
    }
    const u32 base = g_twiddle_n;
    for (u32 len = 2; len <= n; len <<= 1) {
        const u32 half = len >> 1, step = base / len;
        for (u32 i = 0; i < n; i += len) {
            for (u32 j = 0; j < half; ++j) {
                cd w = g_twiddle[j * step];
                if (inverse) w = std::conj(w);
                const cd u = data[i + j];
                const cd v = data[i + j + half] * w;
                data[i + j] = u + v;
                data[i + j + half] = u - v;
            }
        }
    }
}

namespace {
void transpose(cd* d, u32 n) noexcept {
    constexpr u32 B = 16;
    for (u32 bi = 0; bi < n; bi += B)
        for (u32 bj = bi; bj < n; bj += B)
            for (u32 i = bi; i < std::min(bi + B, n); ++i)
                for (u32 j = std::max(bj, i + 1); j < std::min(bj + B, n); ++j) std::swap(d[i * n + j], d[j * n + i]);
}
} // namespace

void fft_2d(std::vector<cd>& data, u32 n, bool inverse) {
    if (!pow2(n) || data.size() != static_cast<usize>(n) * n) return;
    for (u32 r = 0; r < n; ++r) fft_1d(data.data() + static_cast<usize>(r) * n, n, inverse);
    transpose(data.data(), n);
    for (u32 r = 0; r < n; ++r) fft_1d(data.data() + static_cast<usize>(r) * n, n, inverse);
    transpose(data.data(), n);
}

// ---- Analytic helpers ----------------------------------------------------------------------------
f64 ocean_dispersion(f64 k, f64 depth_m) noexcept {
    if (k <= 0.0) return 0.0;
    return std::sqrt(kG * k * std::tanh(std::min(k * depth_m, 20.0)));
}

f64 ocean_frequency_spectrum(const OceanParams& p, f64 w) noexcept {
    if (is_flat(p) || w <= 0.0) return 0.0;
    const f64 wp = peak_omega(p), alpha = jonswap_alpha(p);
    const f64 sigma = (w <= wp) ? 0.07 : 0.09;
    const f64 d = (w - wp);
    const f64 r = std::exp(-d * d / (2.0 * sigma * sigma * wp * wp));
    const f64 ratio = wp / w;
    f64 s = alpha * kG * kG * std::pow(w, -5.0) * std::exp(-1.25 * ratio * ratio * ratio * ratio) *
            std::pow(static_cast<f64>(p.peak_enhancement), r);
    const f64 wh = w * std::sqrt(std::max(static_cast<f64>(p.depth_m), 1e-3) / kG);
    const f64 phi = wh <= 1.0 ? 0.5 * wh * wh : (wh <= 2.0 ? 1.0 - 0.5 * (2.0 - wh) * (2.0 - wh) : 1.0);
    const f64 a = p.amplitude_scale;
    return s * phi * a * a;
}

f64 ocean_directional_spreading(const OceanParams& p, f64 w, f64 theta) noexcept {
    theta = wrap_pi(theta);
    if (is_flat(p)) return 1.0 / kTwoPi;
    const f64 swell = std::clamp(static_cast<f64>(p.swell), 0.0, 1.0);
    const f64 beta = donelan_banner_beta(w / peak_omega(p));
    const f64 bt = beta * theta;
    const f64 ch = std::cosh(std::min(bt, 300.0));
    const f64 d_db = beta / (2.0 * std::tanh(beta * kPi)) / (ch * ch);
    if (swell <= 0.0) return d_db;
    const f64 s = swell_exponent(swell);
    const f64 c = std::cos(0.5 * theta);
    const f64 d_s = std::pow(std::max(c, 0.0), 2.0 * s) / swell_norm(s);
    return (1.0 - swell) * d_db + swell * d_s;
}

OceanSpectrumInfo ocean_spectrum_info(const OceanParams& p) noexcept {
    OceanSpectrumInfo info;
    if (is_flat(p)) return info;
    const f64 wp = peak_omega(p);
    info.peak_omega = static_cast<f32>(wp);
    info.alpha = static_cast<f32>(jonswap_alpha(p));
    const f64 lo = 0.01 * wp, hi = 20.0 * wp;
    constexpr int n = 20000; // even
    const f64 h = (hi - lo) / n;
    f64 sum = ocean_frequency_spectrum(p, lo) + ocean_frequency_spectrum(p, hi);
    for (int i = 1; i < n; ++i) sum += ocean_frequency_spectrum(p, lo + i * h) * ((i & 1) ? 4.0 : 2.0);
    const f64 m0 = sum * h / 3.0;
    info.significant_wave_height = static_cast<f32>(4.0 * std::sqrt(std::max(m0, 0.0)));
    f64 klo = 1e-8, khi = 1e5;
    for (int i = 0; i < 200; ++i) {
        const f64 mid = std::sqrt(klo * khi);
        (ocean_dispersion(mid, p.depth_m) < wp ? klo : khi) = mid;
    }
    info.peak_wavelength = static_cast<f32>(kTwoPi / std::sqrt(klo * khi));
    return info;
}

// ---- Simulation -----------------------------------------------------------------------------------
namespace {

u32 clamp_resolution(u32 r) noexcept {
    r = std::clamp(r, 16u, 512u);
    u32 p = 16;
    while (p * 2 <= r) p *= 2;
    return p;
}

struct Bilinear {
    usize i00, i10, i01, i11;
    f32 fx, fz;
};

Bilinear locate(f32 x, f32 z, f32 patch, u32 n) noexcept {
    const f64 inv = static_cast<f64>(n) / patch;
    const f64 u = static_cast<f64>(x) * inv, v = static_cast<f64>(z) * inv;
    const f64 fu = std::floor(u), fv = std::floor(v);
    const i64 iu = static_cast<i64>(fu), iv = static_cast<i64>(fv);
    const u32 mask = n - 1;
    const u32 x0 = static_cast<u32>(iu) & mask, x1 = (x0 + 1) & mask;
    const u32 z0 = static_cast<u32>(iv) & mask, z1 = (z0 + 1) & mask;
    return {static_cast<usize>(z0) * n + x0, static_cast<usize>(z0) * n + x1, static_cast<usize>(z1) * n + x0,
            static_cast<usize>(z1) * n + x1, static_cast<f32>(u - fu), static_cast<f32>(v - fv)};
}

template <class T, class Lerp>
T sample(const std::vector<T>& f, const Bilinear& b, Lerp lerp) noexcept {
    return lerp(lerp(f[b.i00], f[b.i10], b.fx), lerp(f[b.i01], f[b.i11], b.fx), b.fz);
}
f32 lerp_f(f32 a, f32 b, f32 t) noexcept { return a + (b - a) * t; }
math::Vec2 lerp_v2(const math::Vec2& a, const math::Vec2& b, f32 t) noexcept { return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}; }
math::Vec3 lerp_v3(const math::Vec3& a, const math::Vec3& b, f32 t) noexcept { return a + (b - a) * t; }

} // namespace

OceanSimulation::OceanSimulation(const OceanParams& params) { set_params(params); }

void OceanSimulation::set_params(const OceanParams& in) {
    params_ = in;
    params_.resolution = clamp_resolution(in.resolution);
    params_.swell = std::clamp(in.swell, 0.0f, 1.0f);
    params_.choppiness = std::clamp(in.choppiness, 0.0f, 2.0f);
    for (f32& p : params_.patch_size) p = std::max(p, 0.01f);
    const u32 n = params_.resolution;
    const usize count = static_cast<usize>(n) * n;
    const bool flat = is_flat(params_);

    for (u32 c = 0; c < kOceanCascades; ++c) {
        OceanCascadeState& cs = cascades_[c];
        const f64 L = params_.patch_size[c];
        cs.patch_size = params_.patch_size[c];
        cs.resolution = n;
        cs.k_min = c == 0 ? 0.0f : static_cast<f32>(6.0 * kTwoPi / params_.patch_size[c]);
        cs.k_max = c + 1 < kOceanCascades ? static_cast<f32>(6.0 * kTwoPi / params_.patch_size[c + 1])
                                           : static_cast<f32>(kPi * n / L);
        cs.h0.assign(count, {});
        cs.omega.assign(count, 0.0f);
        cs.displacement.assign(count, {});
        cs.slope.assign(count, {});
        cs.jacobian.assign(count, 1.0f);
        cs.foam.assign(count, 0.0f);
        dheight_dt_[c].assign(count, 0.0f);

        SplitMix64 rng{params_.seed ^ static_cast<u64>(c)};
        rng.next();
        const f64 dk = kTwoPi / L;
        const f64 wind = static_cast<f64>(params_.wind_direction_deg) * kPi / 180.0;
        for (u32 iz = 0; iz < n; ++iz) {
            for (u32 ix = 0; ix < n; ++ix) {
                // Fixed raster-order draws, independent of the band mask.
                const f64 u1 = 1.0 - rng.uniform(), u2 = rng.uniform();
                const f64 rad = std::sqrt(-2.0 * std::log(u1));
                const f64 xr = rad * std::cos(kTwoPi * u2), xi = rad * std::sin(kTwoPi * u2);
                const f64 kx = dk * (static_cast<f64>(ix) - n / 2.0), kz = dk * (static_cast<f64>(iz) - n / 2.0);
                const f64 k = std::sqrt(kx * kx + kz * kz);
                if (k <= 0.0) continue;
                const usize idx = static_cast<usize>(iz) * n + ix;
                const f64 w = ocean_dispersion(k, params_.depth_m);
                cs.omega[idx] = static_cast<f32>(w);
                // Rows/columns at -N/2 have no -k partner; the band mask excludes them for the last
                // cascade, and they are dropped elsewhere to keep the field exactly real.
                if (flat || ix == 0 || iz == 0 || k < cs.k_min || k >= cs.k_max) continue;
                const f64 theta = std::atan2(kz, kx) - wind;
                const f64 s = ocean_frequency_spectrum(params_, w);
                const f64 d = ocean_directional_spreading(params_, w, theta);
                const f64 s2 = s * d * dispersion_slope(k, params_.depth_m, w) / k;
                // E|h~|^2 = S2 dk^2 (two independent travelling terms), so E|h0|^2 = S2 dk^2 / 2.
                const f64 amp = 0.5 * std::sqrt(s2) * dk;
                cs.h0[idx] = {static_cast<f32>(xr * amp), static_cast<f32>(xi * amp)};
            }
        }
    }
    time_ = 0.0;
}

void OceanSimulation::update(f64 time_s, f32 dt) {
    time_ = time_s;
    const u32 n = params_.resolution;
    const usize count = static_cast<usize>(n) * n;
    const f64 lambda = params_.choppiness;
    s_ht.resize(count);
    s_hdt.resize(count);
    s_z.resize(count);
    s_a.resize(count);
    s_b.resize(count);
    ensure_twiddles(n);
    const u32 half = n / 2, mask = n - 1;

    for (u32 c = 0; c < kOceanCascades; ++c) {
        OceanCascadeState& cs = cascades_[c];
        const f64 dk = kTwoPi / cs.patch_size;
        // h~(k,t) = h0(k) e^{-i w t} + conj(h0(-k)) e^{+i w t}: the k-component travels along +k, so
        // wind_direction 0 moves waves towards +X as documented. Stored at FFT (wrapped) indices.
        for (u32 iz = 0; iz < n; ++iz) {
            for (u32 ix = 0; ix < n; ++ix) {
                const usize idx = static_cast<usize>(iz) * n + ix;
                const usize dst = static_cast<usize>((iz + half) & mask) * n + ((ix + half) & mask);
                const cd h = cd(cs.h0[idx].real(), cs.h0[idx].imag());
                cd hm = 0.0;
                if (ix > 0 && iz > 0) {
                    const std::complex<f32> q = cs.h0[static_cast<usize>(n - iz) * n + (n - ix)];
                    hm = cd(q.real(), -q.imag());
                }
                if (h == cd(0.0) && hm == cd(0.0)) {
                    s_ht[dst] = 0.0;
                    s_hdt[dst] = 0.0;
                    continue;
                }
                const f64 w = cs.omega[idx], ph = w * time_s;
                const cd e(std::cos(ph), std::sin(ph));
                const cd a = h * std::conj(e), b = hm * e;
                s_ht[dst] = a + b;
                s_hdt[dst] = cd(0.0, -w) * (a - b);
            }
        }

        auto kvec = [&](u32 ix, u32 iz, f64& kx, f64& kz, f64& k) {
            kx = dk * (static_cast<f64>(ix) - half);
            kz = dk * (static_cast<f64>(iz) - half);
            k = std::sqrt(kx * kx + kz * kz);
        };
        // Packs two real-field spectra A, B into one complex IFFT (z = a + i b) and stores via `out`.
        auto run = [&](auto&& spec, auto&& out) {
            for (u32 iz = 0; iz < n; ++iz) {
                for (u32 ix = 0; ix < n; ++ix) {
                    f64 kx, kz, k;
                    kvec(ix, iz, kx, kz, k);
                    const usize src = static_cast<usize>((iz + half) & mask) * n + ((ix + half) & mask);
                    s_z[src] = spec(src, kx, kz, k);
                }
            }
            fft_2d(s_z, n, true);
            for (usize i = 0; i < count; ++i) out(i, s_z[i].real(), s_z[i].imag());
        };
        const cd I(0.0, 1.0);
        const f64 kinv_guard = 1e-12;

        run([&](usize s, f64, f64, f64) { return s_ht[s] + I * s_hdt[s]; },
            [&](usize i, f64 re, f64 im) {
                cs.displacement[i].y = static_cast<f32>(re);
                dheight_dt_[c][i] = static_cast<f32>(im);
            });
        run([&](usize s, f64 kx, f64 kz, f64) { return I * (kx * s_ht[s]) + I * (I * (kz * s_ht[s])); },
            [&](usize i, f64 re, f64 im) { cs.slope[i] = {static_cast<f32>(re), static_cast<f32>(im)}; });

        if (lambda > 0.0) {
            // Displacement D = lambda * IFFT(i k^ h~)  =>  x' = x + D compresses crests
            // (single wave A cos(kx - wt): D.x = -lambda A sin(kx - wt)).
            run(
                [&](usize s, f64 kx, f64 kz, f64 k) {
                    if (k < kinv_guard) return cd(0.0);
                    return lambda * (I * (kx / k) * s_ht[s] + I * (I * (kz / k) * s_ht[s]));
                },
                [&](usize i, f64 re, f64 im) {
                    cs.displacement[i].x = static_cast<f32>(re);
                    cs.displacement[i].z = static_cast<f32>(im);
                });
            // Gradient of D: Dxx = -lambda IFFT(kx^2/k h~), Dzz likewise, Dxz = -lambda IFFT(kx kz/k h~).
            run(
                [&](usize s, f64 kx, f64 kz, f64 k) {
                    if (k < kinv_guard) return cd(0.0);
                    return -lambda * ((kx * kx / k) * s_ht[s] + I * ((kz * kz / k) * s_ht[s]));
                },
                [&](usize i, f64 re, f64 im) {
                    s_a[i] = static_cast<f32>(re);
                    s_b[i] = static_cast<f32>(im);
                });
            run(
                [&](usize s, f64 kx, f64 kz, f64 k) {
                    if (k < kinv_guard) return cd(0.0);
                    return -lambda * ((kx * kz / k) * s_ht[s]);
                },
                [&](usize i, f64 re, f64) {
                    const f64 j = (1.0 + s_a[i]) * (1.0 + s_b[i]) - static_cast<f64>(re) * re;
                    cs.jacobian[i] = static_cast<f32>(j);
                });
        } else {
            std::fill(cs.jacobian.begin(), cs.jacobian.end(), 1.0f);
            for (auto& d : cs.displacement) d.x = d.z = 0.0f;
        }

        // Foam is accumulated per cascade from that cascade's own Jacobian; foam_at() takes the max.
        if (dt > 0.0f) {
            const f32 decay = std::exp(-params_.foam_decay * dt);
            const f32 thr = std::max(params_.foam_threshold, 1e-6f);
            for (usize i = 0; i < count; ++i) {
                const f32 inj = std::clamp((thr - cs.jacobian[i]) / thr, 0.0f, 1.0f);
                cs.foam[i] = std::clamp(cs.foam[i] * decay + params_.foam_injection * inj * dt, 0.0f, 1.0f);
            }
        }
    }
}

void OceanSimulation::update_buoyancy_only(f64 time_s) {
    time_ = time_s;
    const u32 n = params_.resolution;
    const usize count = static_cast<usize>(n) * n;
    const f64 lambda = params_.choppiness;
    s_ht.resize(count);
    s_hdt.resize(count);
    s_z.resize(count);
    ensure_twiddles(n);
    const u32 half = n / 2, mask = n - 1;
    const cd I(0.0, 1.0);
    const f64 kinv_guard = 1e-12;

    for (u32 c = 0; c < kOceanCascades; ++c) {
        OceanCascadeState& cs = cascades_[c];
        const f64 dk = kTwoPi / cs.patch_size;
        for (u32 iz = 0; iz < n; ++iz) {
            for (u32 ix = 0; ix < n; ++ix) {
                const usize idx = static_cast<usize>(iz) * n + ix;
                const usize dst = static_cast<usize>((iz + half) & mask) * n + ((ix + half) & mask);
                const cd h = cd(cs.h0[idx].real(), cs.h0[idx].imag());
                cd hm = 0.0;
                if (ix > 0 && iz > 0) {
                    const std::complex<f32> q = cs.h0[static_cast<usize>(n - iz) * n + (n - ix)];
                    hm = cd(q.real(), -q.imag());
                }
                if (h == cd(0.0) && hm == cd(0.0)) {
                    s_ht[dst] = 0.0;
                    s_hdt[dst] = 0.0;
                    continue;
                }
                const f64 w = cs.omega[idx], ph = w * time_s;
                const cd e(std::cos(ph), std::sin(ph));
                const cd a = h * std::conj(e), b = hm * e;
                s_ht[dst] = a + b;
                s_hdt[dst] = cd(0.0, -w) * (a - b);
            }
        }

        // Only 2 IFFTs needed for height_at() + vertical_velocity_at(): (h, dh/dt) and (Dx, Dz)
        for (usize i = 0; i < count; ++i) s_z[i] = s_ht[i] + I * s_hdt[i];
        fft_2d(s_z, n, true);
        for (usize i = 0; i < count; ++i) {
            cs.displacement[i].y = static_cast<f32>(s_z[i].real());
            dheight_dt_[c][i] = static_cast<f32>(s_z[i].imag());
        }
        if (lambda > 0.0) {
            for (u32 iz = 0; iz < n; ++iz) {
                const f64 kz = dk * (static_cast<f64>(iz) - half);
                for (u32 ix = 0; ix < n; ++ix) {
                    const f64 kx = dk * (static_cast<f64>(ix) - half);
                    const f64 k = std::sqrt(kx * kx + kz * kz);
                    const usize src = static_cast<usize>((iz + half) & mask) * n + ((ix + half) & mask);
                    s_z[src] = (k < kinv_guard) ? cd(0.0)
                                                : lambda * (I * (kx / k) * s_ht[src] + I * (I * (kz / k) * s_ht[src]));
                }
            }
            fft_2d(s_z, n, true);
            for (usize i = 0; i < count; ++i) {
                cs.displacement[i].x = static_cast<f32>(s_z[i].real());
                cs.displacement[i].z = static_cast<f32>(s_z[i].imag());
            }
        } else {
            for (auto& d : cs.displacement) d.x = d.z = 0.0f;
        }
    }
}

math::Vec3 OceanSimulation::displacement_at_rest(f32 x, f32 z) const noexcept {
    math::Vec3 sum{};
    for (const auto& cs : cascades_) {
        if (cs.displacement.empty()) continue;
        sum += sample(cs.displacement, locate(x, z, cs.patch_size, cs.resolution), lerp_v3);
    }
    return sum;
}

namespace {
struct Pt {
    f32 x, z;
};
} // namespace

f32 OceanSimulation::height_at(f32 x, f32 z) const noexcept {
    Pt p{x, z};
    for (int i = 0; i < 6; ++i) {
        const math::Vec3 d = displacement_at_rest(p.x, p.z);
        p = {x - d.x, z - d.z};
    }
    return params_.base_height + displacement_at_rest(p.x, p.z).y;
}

math::Vec3 OceanSimulation::normal_at(f32 x, f32 z) const noexcept {
    Pt p{x, z};
    for (int i = 0; i < 6; ++i) {
        const math::Vec3 d = displacement_at_rest(p.x, p.z);
        p = {x - d.x, z - d.z};
    }
    math::Vec2 s{};
    for (const auto& cs : cascades_) {
        if (cs.slope.empty()) continue;
        const math::Vec2 v = sample(cs.slope, locate(p.x, p.z, cs.patch_size, cs.resolution), lerp_v2);
        s.x += v.x;
        s.y += v.y;
    }
    return math::normalize(math::Vec3{-s.x, 1.0f, -s.y});
}

f32 OceanSimulation::vertical_velocity_at(f32 x, f32 z) const noexcept {
    Pt p{x, z};
    for (int i = 0; i < 6; ++i) {
        const math::Vec3 d = displacement_at_rest(p.x, p.z);
        p = {x - d.x, z - d.z};
    }
    f32 v = 0.0f;
    for (u32 c = 0; c < kOceanCascades; ++c) {
        if (dheight_dt_[c].empty()) continue;
        v += sample(dheight_dt_[c], locate(p.x, p.z, cascades_[c].patch_size, cascades_[c].resolution), lerp_f);
    }
    return v;
}

f32 OceanSimulation::foam_at(f32 x, f32 z) const noexcept {
    f32 m = 0.0f;
    for (const auto& cs : cascades_) {
        if (cs.foam.empty()) continue;
        m = std::max(m, sample(cs.foam, locate(x, z, cs.patch_size, cs.resolution), lerp_f));
    }
    return m;
}

f64 OceanSimulation::height_variance() const noexcept {
    f64 total = 0.0;
    for (const auto& cs : cascades_) {
        if (cs.displacement.empty()) continue;
        f64 s = 0.0;
        for (const auto& d : cs.displacement) s += static_cast<f64>(d.y) * d.y;
        total += s / static_cast<f64>(cs.displacement.size());
    }
    return total;
}

} // namespace nova::physics
