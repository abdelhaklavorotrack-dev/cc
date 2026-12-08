// ============================================================================
// NOVA shared analytic water waves -- ONE definition for every renderer.
//
//   WorldRenderer raster / Hybrid RT / Real-Time PT  (02_main_pbr.slang, 03_ssao_water_raster.slang)
//   NextGenRenderer path tracer                      (nextgen_renderer.slang)
//   CPU queries: buoyancy, underwater camera         (src/water.cpp mirrors the SAME tables)
//
// Pure functions: no bindings, no frame constants. Change a table here -> change kWave* in water.cpp too.
// The GPU FFT ocean (09_ocean_surface.slang) replaces the macro swell when it is enabled; it is not here.
// ============================================================================
#pragma once

static const float kNovaWaveGravity = 9.81;
static const float kNovaWaveTwoPi = 6.28318530718;

// 6 physically-dispersed directional trochoidal Gerstner waves (natural swell fan + cross-sea).
static const float kNovaWaveOffsets[6] = {-0.14,  0.21, -0.38,  0.44, -0.58,  0.29}; // radians from the wind
static const float kNovaWaveWeights[6] = { 0.36,  0.24,  0.16,  0.11,  0.08,  0.05}; // share of wave_height
static const float kNovaWaveScales[6]  = { 1.00,  0.67,  0.43,  0.27,  0.17,  0.11}; // share of wavelength

// height (m, 0..20), wavelength (m), chop (0..1.5), wind (radians), t (s). Returns the world offset of the
// surface point that rests at xz. Per-wave steepness is clamped (a*k <= 0.42) so crests never loop.
float3 nova_wave_displacement(float2 xz, float height, float wavelength, float chop, float wind, float t)
{
    const float h = clamp(height, 0.0, 20.0);
    if (h <= 0.0)
        return float3(0.0, 0.0, 0.0);
    const float wl = max(wavelength, 0.5);
    const float c = clamp(chop, 0.0, 1.5);
    float3 disp = float3(0.0, 0.0, 0.0);
    [unroll]
    for (int i = 0; i < 6; ++i)
    {
        float sa, ca;
        sincos(wind + kNovaWaveOffsets[i], sa, ca);
        const float2 dir = float2(ca, sa);
        const float k = kNovaWaveTwoPi / max(0.5, wl * kNovaWaveScales[i]);
        const float a = min(h * kNovaWaveWeights[i], 0.42 / k);
        const float q_amp = min(c * a, 0.24 / k);
        const float phase = k * dot(dir, xz) - sqrt(kNovaWaveGravity * k) * t + float(i) * 1.13;
        float sp, cp;
        sincos(phase, sp, cp);
        disp.xz += dir * (q_amp * cp);
        disp.y += a * sp;
    }
    return disp;
}

// Unit normal of the same swell (trochoidal crest compression sharpens peaks, widens troughs).
float3 nova_wave_normal(float2 xz, float height, float wavelength, float chop, float wind, float t)
{
    const float h = clamp(height, 0.0, 20.0);
    if (h <= 0.0)
        return float3(0.0, 1.0, 0.0);
    const float wl = max(wavelength, 0.5);
    const float c = clamp(chop, 0.0, 1.5);
    float dx = 0.0;
    float dz = 0.0;
    float ny_compress = 0.0;
    [unroll]
    for (int i = 0; i < 6; ++i)
    {
        float sa, ca;
        sincos(wind + kNovaWaveOffsets[i], sa, ca);
        const float2 dir = float2(ca, sa);
        const float k = kNovaWaveTwoPi / max(0.5, wl * kNovaWaveScales[i]);
        const float a = min(h * kNovaWaveWeights[i], 0.42 / k);
        const float q_amp = min(c * a, 0.24 / k);
        const float phase = k * dot(dir, xz) - sqrt(kNovaWaveGravity * k) * t + float(i) * 1.13;
        float sp, cp;
        sincos(phase, sp, cp);
        const float slope = a * k * cp;
        dx += slope * dir.x;
        dz += slope * dir.y;
        ny_compress += q_amp * k * sp;
    }
    const float ny = max(1.0 - ny_compress * 0.72, 0.35);
    return normalize(float3(-dx, ny, -dz));
}

// Wind-aligned capillary wavelets on top of the swell (all travel forward inside a +-28 deg fan, so the
// surface never "boils"). Returns the slope (d height / dx, d height / dz) to ADD to the swell slope;
// fades out between 14 m and 62 m from the camera. Independent of height, so a calm pool still ripples.
float2 nova_capillary_slope(float2 xz, float height, float wavelength, float chop, float wind, float t, float cam_dist)
{
    const float micro_fade = 1.0 - smoothstep(14.0, 62.0, cam_dist);
    if (micro_fade <= 1e-3)
        return float2(0.0, 0.0);
    float ws, wc;
    sincos(wind, ws, wc);
    const float2 dir[4] = { float2(0.985, 0.174), float2(0.927, -0.375), float2(0.883, 0.469), float2(0.966, -0.259) };
    const float freq[4]  = { 2.8,  4.9,  8.7, 15.2 };
    const float speed[4] = { 5.24, 6.93, 9.24, 12.21 }; // deep-water dispersion omega = sqrt(g * k)
    const float amp[4]   = { 0.068, 0.052, 0.036, 0.022 };
    const float2 warp = float2(sin(xz.y * 0.95 - t * 0.48) * 0.22, cos(xz.x * 1.05 - t * 0.52) * 0.22);
    const float2 q = xz + warp;
    const float steep = saturate(height / max(wavelength, 0.5) * 8.0);
    const float gain = lerp(0.28, 0.95, saturate(chop)) * lerp(0.65, 1.15, steep) * micro_fade;
    float2 slope = float2(0.0, 0.0);
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const float2 di = float2(wc * dir[i].x - ws * dir[i].y, ws * dir[i].x + wc * dir[i].y);
        const float ph = dot(q, di) * freq[i] - t * speed[i] * 0.45 + float(i) * 1.73;
        float s, c;
        sincos(ph, s, c);
        slope += di * (amp[i] * gain * (c + 0.28 * (c * c - s * s)));
    }
    return slope;
}
