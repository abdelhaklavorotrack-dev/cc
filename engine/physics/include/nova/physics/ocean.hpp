#pragma once

// NOVA Ocean — spectral (Tessendorf) ocean simulation, CPU reference + physics queries.
//
// One spectrum, two consumers:
//   - The GPU (renderer/ocean_gpu.hpp + shaders/ocean.slang) receives the SAME initial spectrum
//     h0(k) produced here (uploaded once per parameter change) and only evolves it in time, so the
//     waves the player sees and the waves boats float on are identical.
//   - Physics (buoyancy.hpp) queries height/normal/velocity on the CPU through this class.
//
// Spectrum: JONSWAP (Hasselmann 1973) with fetch-limited peak and alpha, TMA finite-depth
// attenuation (Kitaigorodskii 1975), Donelan-Banner directional spreading (blended towards a
// narrow cos^2s swell lobe by OceanParams::swell). Dispersion: w^2 = g k tanh(k h).
// Time evolution: h~(k,t) = h0(k) e^{-i w t} + conj(h0(-k)) e^{+i w t}, so waves travel along +k
// (wind direction 0 -> +X). Inverse FFT uses e^{+i k x}.
// Choppy displacement (Tessendorf 2001): x' = x + D, D = lambda * Re IFFT(i k/|k| h~), which
// compresses crests: for a single wave of amplitude A the Jacobian at the crest is exactly
// 1 - lambda*A*k. Jacobian terms: Dxx = -lambda IFFT(kx^2/k h~), Dzz likewise,
// Dxz = -lambda IFFT(kx kz/k h~), J = (1+Dxx)(1+Dzz) - Dxz^2.
// Amplitudes: h0 = (xi_r + i xi_i)/sqrt(2) * sqrt(S2(k) dk^2 / 2), so E|h~|^2 = S2 dk^2 and the
// realised height variance equals the spectrum's (Parseval). The n = -N/2 row/column is zero.
// Foam: per texel f <- f * exp(-decay*dt) + injection * saturate((threshold - J)/threshold) * dt
// accumulated over time, clamped to [0, 1].
//
// Cascades split the wavenumber range without overlap: cascade i holds |k| in
// [b_{i-1}, b_i) with b_i = 6 * 2*pi / patch_size_{i+1} (b_{-1} = 0, last cascade to Nyquist).
//
// Units: metres, seconds, radians. +Y up, waves on the XZ plane around base_height.

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <array>
#include <complex>
#include <vector>

namespace nova::physics {

inline constexpr u32 kOceanCascades = 3;

struct OceanParams {
    f32 wind_speed = 10.0f;          // m/s at 10 m height
    f32 wind_direction_deg = 0.0f;   // 0 = waves travel towards +X, 90 = towards +Z
    f32 fetch_km = 300.0f;           // distance over which the wind has blown
    f32 depth_m = 200.0f;            // water depth (finite-depth dispersion + TMA)
    f32 swell = 0.0f;                // [0, 1]: 0 = wind sea spreading, 1 = narrow long-crested swell
    f32 peak_enhancement = 3.3f;     // JONSWAP gamma
    f32 choppiness = 1.0f;           // lambda, [0, 2]
    f32 amplitude_scale = 1.0f;      // artistic multiplier on height (1 = physical)
    f32 base_height = 0.0f;          // still-water level, m
    u64 seed = 0x0CEA2ull;
    std::array<f32, kOceanCascades> patch_size{250.0f, 37.0f, 5.3f}; // m, descending
    u32 resolution = 256;            // FFT size per cascade (power of two, 16..512)

    f32 foam_threshold = 0.90f;      // Jacobian below which foam is injected (calibrated: whitecap
                                     // coverage tracks Monahan W = 3.84e-6 U^3.41 within ~2x)
    f32 foam_injection = 3.0f;       // 1/s at J = 0
    f32 foam_decay = 0.35f;          // 1/s exponential decay
};

// Analytic spectrum helpers (exposed for tests and tooling).
struct OceanSpectrumInfo {
    f32 peak_omega = 0.0f;           // rad/s
    f32 alpha = 0.0f;                // JONSWAP Phillips constant
    f32 significant_wave_height = 0.0f; // Hs = 4 * sqrt(m0) of the continuous spectrum, m
    f32 peak_wavelength = 0.0f;      // m
};
[[nodiscard]] OceanSpectrumInfo ocean_spectrum_info(const OceanParams& params) noexcept;
// One-sided frequency spectrum S(w) [m^2 s] including TMA depth attenuation and amplitude_scale^2.
[[nodiscard]] f64 ocean_frequency_spectrum(const OceanParams& params, f64 omega) noexcept;
// Directional spreading D(w, theta) relative to the wind direction; integrates to 1 over theta.
[[nodiscard]] f64 ocean_directional_spreading(const OceanParams& params, f64 omega, f64 theta) noexcept;
[[nodiscard]] f64 ocean_dispersion(f64 k, f64 depth_m) noexcept; // omega(k)

struct OceanCascadeState {
    f32 patch_size = 0.0f;
    f32 k_min = 0.0f;                // inclusive
    f32 k_max = 0.0f;                // exclusive (Nyquist for the last cascade)
    u32 resolution = 0;
    // Initial spectrum, row-major [z][x], index (n + N/2, m + N/2) holds k = 2*pi*(n, m)/L.
    std::vector<std::complex<f32>> h0;
    std::vector<f32> omega;          // dispersion per texel
    // Spatial fields after update(), row-major [z][x], texel = patch_size / resolution metres.
    std::vector<math::Vec3> displacement; // (dx, dy, dz)
    std::vector<math::Vec2> slope;        // (dh/dx, dh/dz) of the displaced surface's height field
    std::vector<f32> jacobian;            // det of the horizontal displacement map
    std::vector<f32> foam;                // [0, 1], accumulated
};

class OceanSimulation {
public:
    explicit OceanSimulation(const OceanParams& params = OceanParams{});

    // Regenerates h0 (deterministic for the seed); keeps foam cleared.
    void set_params(const OceanParams& params);
    [[nodiscard]] const OceanParams& params() const noexcept { return params_; }

    // Evolves the spectrum to `time_s` and runs the inverse FFTs on the CPU (reference + physics).
    // `dt` advances the foam accumulation (0 = no foam update).
    void update(f64 time_s, f32 dt);
    // Fast buoyancy-only CPU evolution: skips slope, Jacobian & foam FFTs (~2.5x fewer FFTs).
    void update_buoyancy_only(f64 time_s);
    [[nodiscard]] f64 time() const noexcept { return time_; }

    [[nodiscard]] const OceanCascadeState& cascade(u32 i) const noexcept { return cascades_[i]; }

    // ---- Queries (world space, all cascades summed, bilinear + periodic) -----------------------
    // Displacement of the Lagrangian surface point whose rest position is (x, z).
    [[nodiscard]] math::Vec3 displacement_at_rest(f32 x, f32 z) const noexcept;
    // Height of the displaced surface directly above/below world (x, z): inverts the horizontal
    // displacement by fixed-point iteration (converges for choppiness * steepness < 1).
    [[nodiscard]] f32 height_at(f32 x, f32 z) const noexcept;
    [[nodiscard]] math::Vec3 normal_at(f32 x, f32 z) const noexcept;
    // Vertical surface velocity at world (x, z) from the analytic time derivative, m/s.
    [[nodiscard]] f32 vertical_velocity_at(f32 x, f32 z) const noexcept;
    [[nodiscard]] f32 foam_at(f32 x, f32 z) const noexcept;

    // Height variance of the current realisation summed over cascades (spatial mean of dy^2).
    [[nodiscard]] f64 height_variance() const noexcept;

private:
    OceanParams params_{};
    std::array<OceanCascadeState, kOceanCascades> cascades_{};
    std::vector<f32> dheight_dt_[kOceanCascades];
    f64 time_ = 0.0;
};

// In-place complex FFT (radix-2, size power of two). inverse = true computes
// x[n] = sum_k X[k] e^{+2*pi*i*k*n/N} (no 1/N scaling).
void fft_1d(std::complex<f64>* data, u32 n, bool inverse) noexcept;
void fft_2d(std::vector<std::complex<f64>>& data, u32 n, bool inverse); // row-major n x n

} // namespace nova::physics
