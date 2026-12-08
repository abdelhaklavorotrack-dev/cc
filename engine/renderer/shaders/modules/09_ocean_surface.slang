// NOVA Ocean — main-pass sampling of the GPU spectral ocean (see ocean.slang / ocean_gpu.hpp).
// Included right after 01_common_sky.slang so the water helpers in 02/03 can branch on it.
// Everything is guarded by ocean_enabled(); when off the legacy Gerstner path runs untouched.
// Bindings 35-38 are a separate descriptor range from FrameData (which must not change layout).

struct OceanRenderParams {       // std140, 64 bytes (mirrors OceanRenderUniform in ocean_gpu.hpp)
    float4 inv_patch;            // xyz 1 / patch size per cascade (1/m), w still-water height (m)
    float4 cascade_weight;       // xyz per-cascade displacement/slope weight (host LOD), w significant wave height Hs (m)
    float4 foam_params;          // x foam fade start (m), y foam fade end (m), z reserved, w subsurface strength
    uint4 flags;                 // x ocean_enabled
};

[[vk::binding(35, 0)]] ConstantBuffer<OceanRenderParams> ocean_u;
[[vk::binding(36, 0)]] Sampler2DArray<float4> ocean_disp_tex;  // RGBA16F x3: dx, dy, dz, jacobian
[[vk::binding(37, 0)]] Sampler2DArray<float2> ocean_slope_tex; // RG16F   x3: dh/dx, dh/dz
[[vk::binding(38, 0)]] Sampler2DArray<float>  ocean_foam_tex;  // R32F    x3: accumulated foam

bool ocean_enabled() { return ocean_u.flags.x != 0u; }

float ocean_inv_patch(int c) { return c == 0 ? ocean_u.inv_patch.x : (c == 1 ? ocean_u.inv_patch.y : ocean_u.inv_patch.z); }
float ocean_weight(int c) { return c == 0 ? ocean_u.cascade_weight.x : (c == 1 ? ocean_u.cascade_weight.y : ocean_u.cascade_weight.z); }

// Fades fine cascades with distance so they do not alias (no mip chain assumed): full detail
// within ~6 patch sizes, gone beyond ~24.
float ocean_cascade_fade(int c, float dist) {
    const float patch_m = 1.0 / max(ocean_inv_patch(c), 1e-6);
    return 1.0 - smoothstep(patch_m * 6.0, patch_m * 24.0, dist);
}

// Displacement (dx, dy, dz) of the surface point whose rest position is p.xz, summed over cascades.
// Matches OceanSimulation::displacement_at_rest (bilinear, periodic). Usable in vertex shaders.
float3 ocean_displacement(float3 p) {
    float3 sum = float3(0.0, 0.0, 0.0);
    for (int c = 0; c < 3; ++c) {
        const float3 uv = float3(p.xz * ocean_inv_patch(c), float(c));
        sum += ocean_disp_tex.SampleLevel(uv, 0.0).xyz * ocean_weight(c);
    }
    return sum;
}

// Fast 1-step Lagrangian rest-position pullback: snaps fragment slopes & whitecap foam directly onto
// choppy displaced wave crests instead of letting them slide onto the backslope!
float2 ocean_rest_xz(float3 p) {
    const float3 uv0 = float3(p.xz * ocean_inv_patch(0), 0.0);
    const float2 d0 = clamp(ocean_disp_tex.SampleLevel(uv0, 0.0).xz * ocean_weight(0), float2(-3.5, -3.5), float2(3.5, 3.5));
    return p.xz - d0;
}

float2 ocean_slope(float3 p) {
    const float dist = length(frame.camera_pos.xyz - p);
    const float2 rxz = ocean_rest_xz(p);
    const float c_gain[3] = { 1.0, 0.88, 0.68 };
    float2 s = float2(0.0, 0.0);
    [unroll]
    for (int c = 0; c < 3; ++c) {
        const float fade = ocean_cascade_fade(c, dist);
        if (fade > 1e-3) {
            const float3 uv = float3(rxz * ocean_inv_patch(c), float(c));
            s += ocean_slope_tex.SampleLevel(uv, 0.0) * (ocean_weight(c) * fade * c_gain[c]);
        }
    }
    return s;
}

// Fragment/RT safe normal (explicit SampleLevel -> zero derivative glitches in RT/PT!)
float3 ocean_normal(float3 p) {
    const float2 s = ocean_slope(p);
    return normalize(float3(-s.x, 1.0, -s.y));
}

float ocean_hash21(float2 p) {
    p = frac(p * float2(0.1031, 0.1030));
    p += dot(p, p.yx + 33.33);
    return frac((p.x + p.y) * p.x);
}
float ocean_vnoise(float2 p) {
    const float2 i = floor(p), f = frac(p);
    const float2 u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(ocean_hash21(i), ocean_hash21(i + float2(1, 0)), u.x),
                lerp(ocean_hash21(i + float2(0, 1)), ocean_hash21(i + float2(1, 1)), u.x), u.y);
}

// Foam coverage [0, 1]: passes a smooth physical gradient from breaking crests & streaks into
// water_foam_eval_lace() so photographic lacy bubble webs stay delicate instead of saturating to blobs.
float ocean_foam(float3 p) {
    const float dist = length(frame.camera_pos.xyz - p);
    const float2 rxz = ocean_rest_xz(p);
    // Weight macro/mid cascades more than micro cascade so fine chop doesn't flood the ocean with foam blobs
    const float f0 = ocean_foam_tex.SampleLevel(float3(rxz * ocean_inv_patch(0), 0.0), 0.0) * ocean_weight(0);
    const float f1 = ocean_foam_tex.SampleLevel(float3(rxz * ocean_inv_patch(1), 1.0), 0.0) * ocean_weight(1);
    const float f2 = ocean_foam_tex.SampleLevel(float3(rxz * ocean_inv_patch(2), 2.0), 0.0) * ocean_weight(2);
    const float f = saturate(max(f0, max(f1 * 0.78, f2 * 0.42)));
    const float2 q = rxz + frame.camera_pos.w * float2(0.05, 0.03);
    const float n1 = 0.5 * (ocean_vnoise(nova_rot2(q, 0.9) * 0.55) + ocean_vnoise(nova_rot2(q, 2.3) * 1.15 + 5.0));
    // Preserve smooth gradient [0..0.88] with organic streak breakup (never clip wide areas to solid 1.0!)
    const float streak_mask = smoothstep(0.18, 0.78, f * 0.92 + (n1 - 0.5) * 0.42);
    const float soft_cov = saturate(smoothstep(0.08, 0.95, f) * (0.35 + 0.65 * streak_mask) * 0.88);
    const float far_t = smoothstep(ocean_u.foam_params.x, max(ocean_u.foam_params.y, ocean_u.foam_params.x + 1.0), dist);
    return saturate(lerp(soft_cov, saturate(f * 0.65), far_t));
}

// Light scattered through thin crests towards a viewer looking at the sun:
// strength ~ crest height / Hs * (view . -sun)^4.
float3 ocean_subsurface(float3 p) {
    const float3 v = normalize(frame.camera_pos.xyz - p);
    const float3 l = normalize(frame.sun_dir.xyz);
    const float crest = saturate(ocean_displacement(p).y / max(ocean_u.cascade_weight.w, 0.05));
    const float fwd = pow(saturate(dot(v, -l)), 4.0);
    // Physical crest transmittance through ~1.8m of the active water medium (turquoise in clear sea, opaque in muddy water).
    const float3 sigma_t = float3(0.340, 0.057, 0.012) + max(frame.water_deep.rgb, float3(0.0, 0.0, 0.0)) +
                           max(frame.water_shallow.rgb, float3(0.0, 0.0, 0.0));
    const float3 crest_tint = exp(-sigma_t * 1.8) * float3(0.18, 0.32, 0.36);
    return crest_tint * frame.sun_color.rgb * (ocean_u.foam_params.w * crest * fwd);
}
