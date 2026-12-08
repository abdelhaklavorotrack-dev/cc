// ------------------------------------------------------------------ post: bloom (quarter resolution)

float3 sample_karis(float2 uv, float exposure) {
    float3 s = max(post_src.SampleLevel(uv, 0.0).rgb, 0.0); // scene-referred raw HDR
    float  l = dot(s, float3(0.2126, 0.7152, 0.0722));
    // Threshold above sunlit white diffuse (~3-4) so only true HDR emissives / glints bloom (zero grey sky wash!):
    float knee = clamp(l - 4.0, 0.0, 2.0);
    float w = max(knee * knee * 0.25, l - 6.0) / max(l, 1e-4);
    float3 b = min(s * w, 64.0) * exposure;
    return b / (1.0 + dot(b, float3(0.2126, 0.7152, 0.0722)) * 0.08);
}

[shader("fragment")]
float4 bloomDownFS(FullscreenOut input) : SV_Target {
    // 13-tap dual-filter downsample (Jimenez, Call of Duty AW) eliminates boxy quarter-res block artifacts
    const float2 px = frame.screen.xy;
    const float2 uv = input.uv;
    const float exp_val = frame.camera_forward.w;

    float3 a = sample_karis(uv + float2(-2.0, -2.0) * px, exp_val);
    float3 b = sample_karis(uv + float2( 0.0, -2.0) * px, exp_val);
    float3 c = sample_karis(uv + float2( 2.0, -2.0) * px, exp_val);
    float3 d = sample_karis(uv + float2(-1.0, -1.0) * px, exp_val);
    float3 e = sample_karis(uv + float2( 1.0, -1.0) * px, exp_val);
    float3 f = sample_karis(uv + float2(-2.0,  0.0) * px, exp_val);
    float3 g = sample_karis(uv,                           exp_val);
    float3 h = sample_karis(uv + float2( 2.0,  0.0) * px, exp_val);
    float3 i = sample_karis(uv + float2(-1.0,  1.0) * px, exp_val);
    float3 j = sample_karis(uv + float2( 1.0,  1.0) * px, exp_val);
    float3 k = sample_karis(uv + float2(-2.0,  2.0) * px, exp_val);
    float3 l = sample_karis(uv + float2( 0.0,  2.0) * px, exp_val);
    float3 m = sample_karis(uv + float2( 2.0,  2.0) * px, exp_val);

    float3 res = (d + e + i + j) * (0.5 / 4.0);
    res += (a + b + g + f) * (0.125 / 4.0);
    res += (b + c + h + g) * (0.125 / 4.0);
    res += (f + g + l + k) * (0.125 / 4.0);
    res += (g + h + m + l) * (0.125 / 4.0);
    return float4(res, 1.0);
}

// Smooth 13-tap Gaussian blur using bilinear hardware offsets (1.0 quarter-res texel step = 4.0 * frame.screen.xy)
float3 blur13(float2 uv, float2 texel_step) {
    const float offsets[6] = {1.4117647, 3.2941176, 5.1764706, 7.0588235, 8.9411765, 10.8235294};
    const float weights[6] = {0.1964826, 0.1229491, 0.0585506, 0.0211641, 0.0058064, 0.0012106};
    float3 c = post_src.SampleLevel(uv, 0.0).rgb * 0.1876732;
    for (int i = 0; i < 6; ++i) {
        float2 o = texel_step * offsets[i];
        c += post_src.SampleLevel(uv + o, 0.0).rgb * weights[i];
        c += post_src.SampleLevel(uv - o, 0.0).rgb * weights[i];
    }
    return c;
}

[shader("fragment")]
float4 bloomBlurHFS(FullscreenOut input) : SV_Target {
    return float4(blur13(input.uv, float2(frame.screen.x * 4.0, 0.0)), 1.0);
}

[shader("fragment")]
float4 bloomBlurVFS(FullscreenOut input) : SV_Target {
    return float4(blur13(input.uv, float2(0.0, frame.screen.y * 4.0)), 1.0);
}

// ------------------------------------------------------------------ post: AgX filmic tonemap, FXAA, CAS sharpen

// Row-normalized AgX Filmic Tonemapping (Troy Sobotka): superior highlight roll-off without ACES yellow/magenta skew,
// and strictly achromatic-preserving (neutral grey maps to identical neutral grey).
float3 agx_default_contrast(float3 x) {
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return + 15.5     * x4 * x2
           - 40.14    * x4 * x
           + 31.96    * x4
           - 6.868    * x2 * x
           + 0.4298   * x2
           + 0.1191   * x
           - 0.00232;
}

float3 srgb_eotf(float3 c) {
    return select(c <= 0.04045, c / 12.92, pow(max((c + 0.055) / 1.055, 0.0), 2.4));
}

float3 srgb_oetf(float3 c) {
    c = max(c, 0.0);
    return select(c <= 0.0031308, c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055);
}

float3 agx_tonemap_look(float3 val, bool nova_look) {
    // Exact row-normalized AgX inset matrix (row sums == 1.0, strictly achromatic-preserving)
    const float3x3 agx_inset = float3x3(
        0.84236416, 0.07842290, 0.07921294,
        0.04232981, 0.87850114, 0.07916906,
        0.04237768, 0.07843735, 0.87918497
    );
    // Exact inverse outset matrix (row sums == 1.0)
    const float3x3 agx_outset = float3x3(
        1.19704227, -0.09801725, -0.09902501,
       -0.05290407,  1.15186052, -0.09895645,
       -0.05297886, -0.09803982,  1.15101868
    );
    const float min_ev = -12.47393;
    const float max_ev = 4.02607; // Pure Troy Sobotka AgX dynamic range without artificial highlight/saturation tweaks

    float3 v_in = max(val, 1e-6);

    float3 v = mul(agx_inset, v_in);
    v = clamp(log2(v), min_ev, max_ev);
    v = (v - min_ev) / (max_ev - min_ev);
    v = agx_default_contrast(v);
    if (nova_look) {
        // NOVA Look: pivot-anchored filmic contrast in AgX display space (keeps 18% middle grey at 0.50,
        // prevents pow(1.22) shadow crushing & -0.5 EV darkening, and preserves rich crimson/warm sandstone!).
        const float3 slope = float3(1.010, 1.000, 0.985);
        v = saturate(v * slope);
        const float3 s_curve = v * v * (3.0 - 2.0 * v);
        v = lerp(v, s_curve, 0.18);
        const float l = dot(v, float3(0.2126, 0.7152, 0.0722));
        const float sat_w = lerp(1.12, 1.24, smoothstep(0.06, 0.35, l));
        v = max(l + sat_w * (v - l), 0.0);
    }
    v = mul(agx_outset, v);
    // Decode display-encoded AgX to Linear RGB via exact sRGB EOTF for the hardware sRGB swapchain.
    v = srgb_eotf(saturate(v));
    return saturate(v);
}
float3 agx_tonemap(float3 val) { return agx_tonemap_look(val, false); }

float3 aces_tonemap(float3 x) {
    // True Unreal Engine 5 / Stephen Hill RRT+ODT 3x3 ACES Filmic (exact row sums == 1.0 -> 100% achromatic-preserving!)
    // Calibrated 1.15 pre-exposure preserves rich highlights and deep shadows without crushing blacks or skewing beige to yellow.
    const float3x3 aces_in = float3x3(
        0.59719, 0.35458, 0.04823,
        0.07600, 0.90834, 0.01566,
        0.02840, 0.13383, 0.83777
    );
    const float3x3 aces_out = float3x3(
         1.60475, -0.53108, -0.07367,
        -0.10208,  1.10813, -0.00605,
        -0.00327, -0.07276,  1.07603
    );
    float3 v = mul(aces_in, max(x, 0.0));
    float3 a = v * (v + 0.0245786) - 0.000090537;
    float3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
    v = a / max(b, 1e-6);
    return saturate(mul(aces_out, v));
}

float3 neutral_tonemap(float3 color) {
    // Khronos PBR Neutral tone mapper (strictly hue-preserving)
    const float start_comp = 0.8 - 0.04;
    const float desat = 0.15;
    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    color -= offset;
    float peak = max(color.r, max(color.g, color.b));
    if (peak < start_comp) return saturate(color);
    const float d = 1.0 - start_comp;
    float new_peak = 1.0 - d * d / (peak + d - start_comp);
    color *= new_peak / max(peak, 1e-5);
    float g = 1.0 - 1.0 / (desat * (peak - new_peak) + 1.0);
    return saturate(lerp(color, new_peak.xxx, g));
}

// ------------------------------------------------------------------ auto exposure (eye adaptation)
[[vk::binding(49, 0)]] Sampler2D<float4> ae_state; // adapted exposure state read by postFS
[[vk::binding(50, 0)]] Sampler2D<float4> ae_prev;  // previous state read by aeAdaptFS
[[vk::binding(53, 0)]] Sampler2D<float4> dof_tex;  // half-res 3-pass cinematic bokeh DOF result read by postFS
// Scene key measured over a wide 16x9 centre-weighted grid, in log2 luminance with outliers clamped
// (sun disc, glints) so no single texel can swing the whole frame's exposure.
float measure_scene_log_lum() {
    const float base_exp = max(frame.camera_forward.w, 1e-4);
    float log_sum = 0.0;
    float w_sum = 0.0;
    [unroll]
    for (int iy = 0; iy < 9; ++iy) {
        const float vy = (float(iy) + 0.5) / 9.0;
        [unroll]
        for (int ix = 0; ix < 16; ++ix) {
            const float vx = (float(ix) + 0.5) / 16.0;
            const float dx = vx - 0.5;
            const float dy = vy - 0.5;
            const float w = exp(-(dx * dx + dy * dy) * 3.0);
            const float3 s = max(hdr_scene.SampleLevel(float2(vx, vy), 0.0).rgb * base_exp, 0.0);
            const float lum = dot(s, float3(0.2126, 0.7152, 0.0722));
            log_sum += clamp(log2(max(lum, 1e-5)), -12.0, 3.0) * w;
            w_sum += w;
        }
    }
    return log_sum / max(w_sum, 1e-4);
}

// 1x1 RGBA32F ping-pong: r = adapted log2 luminance, g = time of the update (s), b = 12345 (valid tag).
// Previous value arrives in ae_prev. Exponential adaptation in log space, frame-rate independent:
// the image darkens towards a brighter scene faster than it brightens towards a darker one (like UE / the eye).
[shader("fragment")]
float4 aeAdaptFS(FullscreenOut input) : SV_Target {
    const float cur = measure_scene_log_lum();
    const float t = frame.camera_pos.w;
    const float4 prev = ae_prev.Load(int3(0, 0, 0));
    if (abs(prev.b - 12345.0) > 0.5 || !(abs(prev.r) < 64.0)) {
        return float4(cur, t, 12345.0, 0.0);
    }
    float dt = t - prev.g;
    if (!(dt > 0.0) || dt > 0.25) dt = 1.0 / 60.0; // paused clock / first frame after a hitch
    const float rate = (cur > prev.r) ? 2.2 : 1.1;    // 1/s
    const float a = 1.0 - exp(-dt * rate);
    return float4(lerp(prev.r, cur, a), t, 12345.0, 0.0);
}

float compute_auto_exposure_gain() {
    const float ae_str = unpack_u8_quad(frame.water_shallow.w).x;
    if (ae_str <= 0.005) {
        return 1.0;
    }
    // Temporally adapted scene key (aeAdaptFS, bound as ae_state). Measuring per frame without adaptation made the
    // whole image pulse for a frame whenever a few metering texels changed (TAA jitter, glints, sun disc).
    const float4 ae = ae_state.Load(int3(0, 0, 0));
    const float log_lum = (abs(ae.b - 12345.0) <= 0.5) ? ae.r : measure_scene_log_lum();
    const float avg_lum = exp2(log_lum);
    const float target_key = 0.175;
    const float desired_gain = clamp(target_key / max(avg_lum, 1e-5), 1.0 / 16.0, 16.0); // +/-4 EV like UE5
    return lerp(1.0, desired_gain, ae_str);
}

// True CIE D-illuminant + Bradford LMS Chromatic Adaptation White Balance (DaVinci / ARRI / UE5 standard).
// temp in [-1..+1]: 0 = 6500K D65 (exact identity), +1 = ~3600K warm tungsten, -1 = ~11700K cool twilight.
// tint in [-1..+1]: -1 = green, +1 = magenta. Preserves CIE photopic luminance Y = 1.0 (zero exposure drift!).
float3 cinema_white_balance(float3 hdr, float temp, float tint) {
    if (abs(temp) <= 0.003 && abs(tint) <= 0.003) {
        return hdr;
    }
    const float T = clamp(6500.0 * exp2(-temp * 0.85), 2500.0, 14000.0);
    const float invT = 1000.0 / T;
    const float x = (T <= 7000.0)
        ? ((((-4.6070 * invT + 2.9678) * invT) + 0.09911) * invT + 0.244063)
        : ((((-2.0064 * invT + 1.9018) * invT) + 0.24748) * invT + 0.237040);
    const float y = max(-3.000 * x * x + 2.870 * x - 0.275 - tint * 0.032, 0.15);

    const float3 xyz_t = float3(x / y, 1.0, (1.0 - x - y) / y);
    // Exact D65 reference from same locus at T = 6500K so temp=0, tint=0 is strictly identity
    const float inv65 = 1000.0 / 6500.0;
    const float x0 = ((((-4.6070 * inv65 + 2.9678) * inv65) + 0.09911) * inv65 + 0.244063);
    const float y0 = -3.000 * x0 * x0 + 2.870 * x0 - 0.275;
    const float3 xyz_0 = float3(x0 / y0, 1.0, (1.0 - x0 - y0) / y0);

    const float3x3 rgb_to_xyz = float3x3(
        0.4124564, 0.3575761, 0.1804375,
        0.2126729, 0.7151522, 0.0721750,
        0.0193339, 0.1191920, 0.9503041
    );
    const float3x3 xyz_to_rgb = float3x3(
         3.2404542, -1.5371385, -0.4985314,
        -0.9692660,  1.8760108,  0.0415560,
         0.0556434, -0.2040259,  1.0572252
    );
    const float3x3 bradford = float3x3(
         0.8951,  0.2664, -0.1614,
        -0.7502,  1.7135,  0.0367,
         0.0389, -0.0685,  1.0296
    );
    const float3x3 bradford_inv = float3x3(
         0.9869929, -0.1470543,  0.1599627,
         0.4323053,  0.5183603,  0.0492912,
        -0.0085287,  0.0400428,  0.9684867
    );
    const float3 lms_t = mul(bradford, xyz_t);
    const float3 lms_0 = mul(bradford, xyz_0);
    const float3 scale = lms_t / max(lms_0, float3(1e-5, 1e-5, 1e-5));
    const float3 lms = mul(bradford, mul(rgb_to_xyz, max(hdr, 0.0))) * scale;
    return max(mul(xyz_to_rgb, mul(bradford_inv, lms)), 0.0);
}

// Scene-Linear 18% Middle-Grey Pivot Filmic Contrast (DaVinci / ACES standard).
// Anchored strictly at 0.18 linear (zero exposure drift), blends luminance-preserving & filmic density curves
// so contrast deepens shadows and expands micro-contrast BEFORE tonemap highlight roll-off (zero clipping!).
float3 cinema_linear_contrast(float3 hdr, float contrast) {
    if (abs(contrast - 1.0) <= 0.003) {
        return hdr;
    }
    const float pivot = 0.18;
    const float lum = max(dot(hdr, float3(0.2126, 0.7152, 0.0722)), 1e-5);
    const float lum_c = pivot * pow(lum / pivot, contrast);
    const float3 lum_scaled = hdr * (lum_c / lum);
    const float3 ch_scaled = pivot * pow(max(hdr, 1e-5) / pivot, contrast);
    // 70% hue/chroma-safe luminance pivot + 30% rich 35mm print-film density
    return max(lerp(lum_scaled, ch_scaled, 0.30), 0.0);
}

float3 tonemapped_ex(float2 uv, float eff_exp, uint tm_mode) {
    float3 hdr = hdr_scene.SampleLevel(uv, 0.0).rgb * eff_exp;
    // Bloom was pre-exposed with the base exposure in bloomDownFS; rescale it by the auto-exposure gain
    // so it stays consistent with the scene instead of blowing out in dark scenes / vanishing in bright ones.
    const float ae_gain = eff_exp / max(frame.camera_forward.w, 1e-4);
    hdr += bloom_tex.SampleLevel(uv, 0.0).rgb * (frame.post_params.x * ae_gain);
    // 1. Bradford LMS Kelvin White Balance in Linear HDR (pre-tonemap, zero luminance drift)
    const float4 pp_a = unpack_u8_quad(frame.sun_color.w);
    const float temp = pp_a.x * 2.0 - 1.0;
    const float tint = pp_a.y * 2.0 - 1.0;
    const float contrast = 0.70 + pp_a.z * 0.70;
    hdr = cinema_white_balance(hdr, temp, tint);
    // 2. Scene-Linear 18% Middle-Grey Filmic Contrast (pre-tonemap, preserves specular roll-off)
    hdr = cinema_linear_contrast(hdr, contrast);
    if (tm_mode == 1u) return aces_tonemap(hdr);
    if (tm_mode == 2u) return neutral_tonemap(hdr);
    if (tm_mode == 3u) return agx_tonemap_look(hdr, true); // NOVA Look
    return agx_tonemap(hdr);
}

float3 tonemapped(float2 uv) {
    const uint tm_mode = uint(unpack_u8_quad(frame.water_shallow.w).z * 255.0 + 0.5);
    return tonemapped_ex(uv, frame.camera_forward.w, tm_mode);
}

float luma_of(float3 c) {
    return dot(c, float3(0.299, 0.587, 0.114));
}

[shader("vertex")]
FullscreenOut postVS(uint id : SV_VertexID) {
    return fullscreen(id);
}

// ------------------------------------------------------------------ TAA (temporal anti-aliasing)
// Jittered frames resolved into an HDR history: closest-depth dilated reprojection, Catmull-Rom
// history fetch (keeps it sharp), YCoCg variance clipping (no ghost trails) and luma-weighted
// blending (no firefly smearing). Binding 2 = current lit frame, 6 = previous history.

float3 rgb_to_ycocg(float3 c) {
    return float3(dot(c, float3(0.25, 0.5, 0.25)), dot(c, float3(0.5, 0.0, -0.5)), dot(c, float3(-0.25, 0.5, -0.25)));
}

float3 ycocg_to_rgb(float3 c) {
    return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

// 5-tap bicubic Catmull-Rom through bilinear taps (Jimenez / Karis).
float3 history_catmull_rom(float2 uv) {
    const float2 size = frame.screen.zw;
    float2 pos = uv * size;
    float2 c = floor(pos - 0.5) + 0.5;
    float2 f = pos - c;
    float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    float2 w3 = f * f * (-0.5 + 0.5 * f);
    float2 w12 = w1 + w2;
    float2 t0 = (c - 1.0) / size;
    float2 t3 = (c + 2.0) / size;
    float2 t12 = (c + w2 / w12) / size;
    float3 r = post_src.SampleLevel(float2(t12.x, t0.y), 0.0).rgb * (w12.x * w0.y) +
               post_src.SampleLevel(float2(t0.x, t12.y), 0.0).rgb * (w0.x * w12.y) +
               post_src.SampleLevel(t12, 0.0).rgb * (w12.x * w12.y) +
               post_src.SampleLevel(float2(t3.x, t12.y), 0.0).rgb * (w3.x * w12.y) +
               post_src.SampleLevel(float2(t12.x, t3.y), 0.0).rgb * (w12.x * w3.y);
    float wsum = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(r / max(wsum, 1e-4), 0.0);
}

[shader("fragment")]
float4 taaFS(FullscreenOut input) : SV_Target {
    const int2 px = int2(input.position.xy);
    const int2 size = int2(frame.screen.zw);
    float3 cur = max(hdr_scene.Load(int3(px, 0)).rgb, 0.0);

    // 3x3 neighbourhood: colour moments for clipping, closest depth for reprojection (sharp edges).
    float3 m1 = float3(0.0, 0.0, 0.0);
    float3 m2 = float3(0.0, 0.0, 0.0);
    float closest = 1.0;
    int2 closest_px = px;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            int2 p = clamp(px + int2(x, y), int2(0, 0), size - 1);
            float3 s = rgb_to_ycocg(max(hdr_scene.Load(int3(p, 0)).rgb, 0.0));
            m1 += s;
            m2 += s * s;
            float d = scene_depth.Load(int3(p, 0));
            if (d < closest) {
                closest = d;
                closest_px = p;
            }
        }
    }
    m1 /= 9.0;
    float3 sigma = sqrt(max(m2 / 9.0 - m1 * m1, 0.0));

    // Motion is taken from the closest-depth neighbour (dilation keeps foreground edges sharp) but
    // applied to this pixel's own centre.
    const float2 uv_unjit = (float2(closest_px) + 0.5) * frame.screen.xy - frame.taa.xy;
    float view_t = closest < 0.99995 ? linear_depth(closest) : 1.0e5;
    float4 prev_clip;
    if (closest >= 0.99995) {
        // Pure rotational sky reprojection (infinite far plane: removes camera translation & 1e5 precision loss!)
        const float2 ndc = uv_unjit * 2.0 - 1.0;
        const float3 sky_dir = normalize(frame.camera_forward.xyz +
                                         frame.camera_right.xyz * ndc.x * frame.camera_right.w -
                                         frame.camera_up.xyz * ndc.y * frame.camera_up.w);
        prev_clip = mul(frame.prev_view_proj, float4(sky_dir, 0.0));
    } else {
        float3 world = screen_to_world(uv_unjit, view_t);
        prev_clip = mul(frame.prev_view_proj, float4(world, 1.0));
    }
    float2 motion = prev_clip.xy / max(prev_clip.w, 1e-4) * 0.5 + 0.5 - uv_unjit;
    // Moving / deforming objects: add their own motion (taken from the same dilated closest-depth neighbour).
    if (closest < 0.99995) {
        const float4 om = nova_object_motion(closest_px);
        if (om.w > 0.5) motion += om.xy;
    }
    float2 prev_uv = (float2(px) + 0.5) * frame.screen.xy + motion;
    float2 motion_px = motion * frame.screen.zw;
    // Weapon viewmodel barrel ends at ~0.41m; keep close-up walls/blocks (>= 0.42m moving, >= 0.10m idle) fully TAA-antialiased!
    const bool taa_idle = (asuint(frame.rt_params.w) & RT_FLAG_IDLE_STILL) != 0u;
    const float kViewmodelDist = taa_idle ? 0.10 : 0.46;
    const float speed = length(motion_px);
    bool valid = frame.taa.z > 0.5 && prev_clip.w > 0.05 && all(prev_uv > 0.0) && all(prev_uv < 1.0) &&
                 view_t > kViewmodelDist;
    if (valid) {
        // Point-sampled 2x2 depth disocclusion check against previous frame's depth buffer:
        // always rejects pixels previously covered by the moving viewmodel; rejects general depth
        // disocclusion under camera motion (without breaking sub-pixel jitter convergence on static edges).
        const float2 prev_f = prev_uv * float2(size) - 0.5;
        const int2 p0 = int2(floor(prev_f));
        float best_err = 1e9;
        bool hit_viewmodel = false;
        for (int dy = 0; dy <= 1; ++dy) {
            for (int dx = 0; dx <= 1; ++dx) {
                int2 q = clamp(p0 + int2(dx, dy), int2(0, 0), size - 1);
                float pd = rt_prev_depth.Load(int3(q, 0));
                float pt = pd < 0.99995 ? linear_depth(pd) : 1.0e5;
                if (pt <= kViewmodelDist) {
                    hit_viewmodel = true;
                }
                best_err = min(best_err, abs(pt - prev_clip.w));
            }
        }
        const float depth_tol = 0.024 * prev_clip.w + 0.022;
        if (hit_viewmodel || (speed > 0.35 && closest < 0.99995 && best_err > depth_tol)) {
            valid = false;
        }
    }
    if (!valid) {
        return float4(cur, 1.0);
    }

    const bool txaa = frame.aa_params.x > 2.5;
    float3 history_rgb = history_catmull_rom(prev_uv);
    if (txaa) {
        const float2 half_texel = frame.screen.xy * 0.5;
        const float3 wide = 0.25 * (
            post_src.SampleLevel(prev_uv + float2(-half_texel.x, -half_texel.y), 0.0).rgb +
            post_src.SampleLevel(prev_uv + float2( half_texel.x, -half_texel.y), 0.0).rgb +
            post_src.SampleLevel(prev_uv + float2(-half_texel.x,  half_texel.y), 0.0).rgb +
            post_src.SampleLevel(prev_uv + float2( half_texel.x,  half_texel.y), 0.0).rgb);
        history_rgb = lerp(history_rgb, wide, 0.25);
    }
    float3 hist = rgb_to_ycocg(history_rgb);
    // Pure sky pixels (all 3x3 neighbours on far plane -> zero geometry edges!) get UE5-style 16-phase temporal
    // volumetric cloud super-sampling so cloud edges are 100% photographic silk with zero stippling!
    const bool is_pure_sky = (closest >= 0.99995);
    // Tighter box when moving: disocclusions resolve immediately; static views converge to full AA.
    const float geom_gamma = txaa ? lerp(1.30, 0.84, saturate(speed / 6.0)) : lerp(1.15, 0.72, saturate(speed / 6.0));
    const float gamma = is_pure_sky ? lerp(2.15, 1.10, saturate(speed / 4.0)) : geom_gamma;
    float3 lo = m1 - sigma * gamma;
    float3 hi = m1 + sigma * gamma;
    float3 dir = hist - m1;
    float3 ext = max(abs(hi - lo) * 0.5, 1e-5);
    float3 unit = abs(dir / ext);
    float ma = max(unit.x, max(unit.y, unit.z));
    hist = ma > 1.0 ? m1 + dir / ma : hist;

    float3 c = rgb_to_ycocg(cur);
    const float geom_alpha = txaa ? lerp(0.055, 0.22, saturate(speed / 8.0)) : lerp(0.10, 0.28, saturate(speed / 8.0));
    float alpha = is_pure_sky ? lerp(0.055, 0.20, saturate(speed / 5.0)) : geom_alpha;
    // Karis luma weighting must use TONEMAPPED luma. Raw HDR luma makes bright pixels
    // almost ignore the current frame -> specular ghost trails.
    const float ex = max(frame.camera_forward.w, 1e-4);
    const float3 lw = float3(0.2126, 0.7152, 0.0722);
    float ly_c = max(dot(cur, lw) * ex, 0.0);
    float ly_h = max(dot(history_rgb, lw) * ex, 0.0);
    ly_c = ly_c / (1.0 + ly_c);
    ly_h = ly_h / (1.0 + ly_h);
    float wc = alpha / (1.0 + ly_c);
    float wh = (1.0 - alpha) / (1.0 + ly_h);
    float3 res = ycocg_to_rgb((c * wc + hist * wh) / (wc + wh));
    res = max(res, 0.0);
    if (any(isnan(res)) || any(isinf(res))) {
        res = cur;
    }
    return float4(res, 1.0);
}

// Screen-space motion vectors (prev_px - cur_px in render pixels) for NVIDIA DLSS Super Resolution / DLAA.
[shader("fragment")]
float4 motionVecFS(FullscreenOut input) : SV_Target {
    if (frame.taa.z <= 0.5) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    const int2 px = int2(input.position.xy);
    const float d = scene_depth.Load(int3(px, 0));
    const float2 uv_unjit = (float2(px) + 0.5) * frame.screen.xy - frame.taa.xy;
    float4 prev_clip;
    if (d >= 0.99995) {
        // Pure rotational sky reprojection (infinite far plane: zero parallax drift or float precision jitter!)
        const float2 ndc = uv_unjit * 2.0 - 1.0;
        const float3 sky_dir = normalize(frame.camera_forward.xyz +
                                         frame.camera_right.xyz * ndc.x * frame.camera_right.w -
                                         frame.camera_up.xyz * ndc.y * frame.camera_up.w);
        prev_clip = mul(frame.prev_view_proj, float4(sky_dir, 0.0));
    } else {
        const float view_t = linear_depth(d);
        // First-person viewmodel moves rigidly with the camera -> zero screen-space motion (prevents rifle ghosting!)
        if (view_t <= 0.46) {
            return float4(0.0, 0.0, 0.0, 0.0);
        }
        const float3 world = screen_to_world(uv_unjit, view_t);
        prev_clip = mul(frame.prev_view_proj, float4(world, 1.0));
    }
    if (prev_clip.w <= 0.05) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    float2 prev_uv = prev_clip.xy / prev_clip.w * 0.5 + 0.5;
    if (d < 0.99995) {
        const float4 om = nova_object_motion(px);
        if (om.w > 0.5) prev_uv += om.xy; // object motion on top of camera motion (DLSS needs the full vector)
    }
    const float2 motion_px = clamp((prev_uv - uv_unjit) * frame.screen.zw, -frame.screen.zw, frame.screen.zw);
    return float4(motion_px, 0.0, 0.0);
}

// NVIDIA DLSS "Bias Current Color" (reactive) mask at render resolution: 1 = trust this frame's colour.
// Water and transmissive media change without matching motion vectors (animated normals, refracted
// background), so DLSS/DLAA would smear their history. Classes come from the exact main-pass alpha
// (the same decoding rtCompositeFS uses): water > 1.5, glass -3.00 / liquid -3.25 / ice -3.50.
[shader("fragment")]
float4 dlssReactiveFS(FullscreenOut input) : SV_Target {
    const float cls = hdr_scene.Load(int3(int2(input.position.xy), 0)).a;
    float r = 0.0;
    if (cls > 1.5) {
        r = 0.45;
    } else if (cls <= -2.99 && cls >= -4.5) {
        r = 0.65;
    }
    return float4(r, 0.0, 0.0, 0.0);
}

// ------------------------------------------------------------------ 3-Pass Cinematic Bokeh DOF (Half-Res)
// Pass 1 (dofPrefilterFS): 2x2 Karis-weighted HDR prefilter + signed thin-lens CoC into half-res RGBA16F.
// Pass 2 (dofGatherFS):    61-tap concentric 4-ring cinema diaphragm kernel (9-blade + aspect-safe cat's eye +
//                          strict FG/BG separation -> zero dotted Vogel clouds, zero foreground halo leaks!).
// Pass 3 (dofFillFS):      3x3 tent flood-fill closes all sub-texel gaps into 100% liquid-smooth cinema bokeh discs.

float dof_resolve_focus_dist() {
    float focus_d = max(frame.dof_params.y, 0.30);
    if (frame.dof_params.y < 0.0) {
        const float packed = -frame.dof_params.y - 1.0;
        const float fu = floor(packed) / 4095.0;
        const float fv = frac(packed) * (4096.0 / 4095.0);
        const float2 fuv = clamp(float2(fu, fv), float2(0.002, 0.002), float2(0.998, 0.998));
        const float2 fp = frame.screen.xy * 2.0;
        float df = scene_depth.SampleLevel(fuv, 0.0);
        df = min(df, scene_depth.SampleLevel(saturate(fuv + float2( fp.x, 0.0)), 0.0));
        df = min(df, scene_depth.SampleLevel(saturate(fuv + float2(-fp.x, 0.0)), 0.0));
        df = min(df, scene_depth.SampleLevel(saturate(fuv + float2(0.0,  fp.y)), 0.0));
        df = min(df, scene_depth.SampleLevel(saturate(fuv + float2(0.0, -fp.y)), 0.0));
        focus_d = (df < 0.99995) ? max(linear_depth(df), 0.20) : 60.0;
    }
    return focus_d;
}

float dof_signed_coc(float z, float focus_d, float coc_scale) {
    const float raw = ((z - focus_d) / max(z, 0.18)) * coc_scale;
    const float deadzone = 0.045;
    return clamp((raw >= 0.0 ? max(raw - deadzone, 0.0) : min(raw + deadzone, 0.0)) / (1.0 - deadzone), -1.0, 1.0);
}

[shader("fragment")]
float4 dofPrefilterFS(FullscreenOut input) : SV_Target {
    const float2 uv = input.uv;
    const float2 hp = frame.screen.xy * 0.5;
    const float dof_str = frame.dof_params.x;
    const float focus_d = dof_resolve_focus_dist();
    const float f_stop  = max(frame.dof_params.z, 1.0);
    const float coc_scale = (focus_d / max(f_stop * 0.45, 0.28)) * dof_str;
    const float eff_exp = frame.camera_forward.w * compute_auto_exposure_gain();
    const float ae_gain = eff_exp / max(frame.camera_forward.w, 1e-4);
    const float bloom_k = frame.post_params.x * ae_gain;

    const float2 offs[4] = {
        float2(-hp.x, -hp.y), float2( hp.x, -hp.y),
        float2(-hp.x,  hp.y), float2( hp.x,  hp.y)
    };
    float3 sum_rgb = float3(0.0, 0.0, 0.0);
    float  sum_w   = 0.0;
    float  coc_avg = 0.0;
    float  coc_min = 1.0;
    [unroll]
    for (int i = 0; i < 4; ++i) {
        const float2 suv = saturate(uv + offs[i]);
        const float d = scene_depth.SampleLevel(suv, 0.0);
        const float z = (d < 0.99995) ? linear_depth(d) : frame.camera_clip.y;
        const float sc = dof_signed_coc(z, focus_d, coc_scale);
        coc_avg += sc * 0.25;
        coc_min = min(coc_min, sc);

        float3 hdr = max(hdr_scene.SampleLevel(suv, 0.0).rgb * eff_exp +
                         bloom_tex.SampleLevel(suv, 0.0).rgb * bloom_k, 0.0);
        const float lum = dot(hdr, float3(0.2126, 0.7152, 0.0722));
        if (lum > 24.0) {
            hdr *= (24.0 + 8.0 * tanh((lum - 24.0) * 0.06)) / max(lum, 1e-4);
        }
        // Gentle Karis anti-firefly weight: eliminates single-pixel flicker while preserving glowing cinema bokeh discs
        const float kw = 1.0 / (1.0 + lum * 0.18);
        sum_rgb += hdr * kw;
        sum_w   += kw;
    }
    const float out_coc = (coc_min < -0.05) ? coc_min : coc_avg;
    return float4(sum_rgb / max(sum_w, 1e-4), out_coc);
}

[shader("fragment")]
float4 dofGatherFS(FullscreenOut input) : SV_Target {
    const float2 uv = input.uv;
    const float dof_str = frame.dof_params.x;
    const float4 c0 = post_src.SampleLevel(uv, 0.0);
    const float signed_coc0 = c0.a;
    const float abs_coc0 = abs(signed_coc0);

    // Resolution-independent maximum bokeh radius (26px full-res at 1080p = 13px half-res)
    const float aspect_corr = frame.screen.w / max(frame.screen.z, 1.0);
    const float max_r_uv_y  = lerp(12.0, 28.0, dof_str) / 1080.0;

    // 8-direction near-field CoC dilation so foreground edges feather silkily in all directions
    float max_near_coc = max(-signed_coc0, 0.0);
    const float2 dil_scale = float2(aspect_corr, 1.0) * (max_r_uv_y * 0.60);
    const float2 dil_dirs[8] = {
        float2( 1.0,  0.0), float2(-1.0,  0.0), float2( 0.0,  1.0), float2( 0.0, -1.0),
        float2( 0.7071,  0.7071), float2(-0.7071,  0.7071),
        float2( 0.7071, -0.7071), float2(-0.7071, -0.7071)
    };
    [unroll]
    for (int k = 0; k < 8; ++k) {
        const float sc = post_src.SampleLevel(saturate(uv + dil_dirs[k] * dil_scale), 0.0).a;
        max_near_coc = max(max_near_coc, max(-sc, 0.0));
    }

    const float gather_coc = max(abs_coc0, max_near_coc);
    if (gather_coc < 0.015) {
        return float4(c0.rgb, 0.0);
    }

    // Aspect-corrected radial vector for natural circular optical cat's-eye vignetting near corners
    const float2 from_ctr = float2((uv.x - 0.5) / max(aspect_corr, 1e-4), uv.y - 0.5);
    const float edge_r = length(from_ctr);
    const float2 rad_dir = (edge_r > 1e-4) ? (from_ctr / edge_r) : float2(1.0, 0.0);
    const float cat_squeeze = 1.0 - saturate((edge_r - 0.30) * 0.55) * 0.22;

    const float r_uv_y = gather_coc * max_r_uv_y;
    const float2 r_uv  = float2(r_uv_y * aspect_corr, r_uv_y);

    // Center tap
    const float center_bg_w = (signed_coc0 > 0.015) ? 1.0 : 0.05;
    float3 bg_sum = c0.rgb * center_bg_w;
    float  bg_w   = center_bg_w;
    float3 fg_sum = (signed_coc0 < -0.015) ? c0.rgb : float3(0.0, 0.0, 0.0);
    float  fg_w   = (signed_coc0 < -0.015) ? 1.0 : 0.0;

    // 4-ring Concentric Cinema Diaphragm Kernel: 6 + 12 + 18 + 24 = 60 ring taps (+ 1 center = 61 taps total!)
    // Zero per-pixel spiral noise -> 100% solid, creamy, photographic cinema bokeh discs!
    const int ring_counts[4] = { 6, 12, 18, 24 };
    for (int ring = 0; ring < 4; ++ring) {
        const int n_taps = ring_counts[ring];
        const float r_base = float(ring + 1) * 0.25;
        const float inv_n = 6.2831853 / float(n_taps);
        // Subtle Zeiss/Cooke cinema lens spherical-aberration outer ring accent
        const float ring_opt = 1.0 + 0.14 * r_base * r_base;
        for (int i = 0; i < n_taps; ++i) {
            const float a = (float(i) + 0.5 * float(ring & 1)) * inv_n;
            const float blade = 0.965 + 0.035 * cos(9.0 * a);
            const float r_norm = r_base * blade;
            float2 disc = float2(cos(a), sin(a)) * r_norm;
            const float along = dot(disc, rad_dir);
            disc -= rad_dir * (along * (1.0 - cat_squeeze));

            const float4 s = post_src.SampleLevel(saturate(uv + disc * r_uv), 0.0);
            const float sc = s.a;
            const float s_bg = max(sc, 0.0);
            const float s_fg = max(-sc, 0.0);

            // Near-field foreground bleed
            if (s_fg > 0.02) {
                const float r_cov = saturate((s_fg / max(gather_coc, 1e-4) - r_norm) * 4.5 + 0.85);
                const float wf = smoothstep(0.015, 0.16, s_fg) * r_cov * ring_opt;
                fg_sum += s.rgb * wf;
                fg_w   += wf;
            }
            // Far-field background gather (strictly rejects in-focus foreground bleed!)
            if (s_bg > 0.015) {
                const float bg_cov = saturate((s_bg / max(gather_coc, 1e-4) - r_norm) * 4.5 + 0.85);
                const float depth_ok = (signed_coc0 > 0.015)
                    ? saturate((s_bg - signed_coc0 + 0.12) * 8.0)
                    : 1.0;
                const float wb = bg_cov * depth_ok * ring_opt;
                bg_sum += s.rgb * wb;
                bg_w   += wb;
            }
        }
    }

    float3 dof_hdr = bg_sum / max(bg_w, 1e-4);
    float fg_alpha = 0.0;
    if (fg_w > 1e-3) {
        fg_alpha = saturate(fg_w / 22.0) * saturate(max_near_coc * 1.6);
        dof_hdr = lerp(dof_hdr, fg_sum / fg_w, fg_alpha);
    }
    // Store near-field feather alpha in A so postFS can softly bleed blurred foreground over sharp background
    return float4(dof_hdr, fg_alpha);
}

[shader("fragment")]
float4 dofFillFS(FullscreenOut input) : SV_Target {
    // 3x3 Tent Post-Filter (UE5 DiaphragmDOF / CoD PostFilter): seals any microscopic sub-texel spacing
    // between outer ring taps into 100% solid, liquid-smooth cinema bokeh discs.
    const float2 uv = input.uv;
    const float2 hp = frame.screen.xy * 2.0; // 1 half-res texel
    float4 c = post_src.SampleLevel(uv, 0.0) * 4.0;
    c += post_src.SampleLevel(saturate(uv + float2(-hp.x,  0.0)), 0.0) * 2.0;
    c += post_src.SampleLevel(saturate(uv + float2( hp.x,  0.0)), 0.0) * 2.0;
    c += post_src.SampleLevel(saturate(uv + float2( 0.0, -hp.y)), 0.0) * 2.0;
    c += post_src.SampleLevel(saturate(uv + float2( 0.0,  hp.y)), 0.0) * 2.0;
    c += post_src.SampleLevel(saturate(uv + float2(-hp.x, -hp.y)), 0.0);
    c += post_src.SampleLevel(saturate(uv + float2( hp.x, -hp.y)), 0.0);
    c += post_src.SampleLevel(saturate(uv + float2(-hp.x,  hp.y)), 0.0);
    c += post_src.SampleLevel(saturate(uv + float2( hp.x,  hp.y)), 0.0);
    return c * (1.0 / 16.0);
}

// ============================================================================
// AAA Wet Camera Lens Material (Dive-In Splash + Breach Spray + Gravity Dripping
// Droplets + Wiped Condensation Mist Fog)
// Driven by frame.underwater_lens: (x=wetness, y=splash, z=drip_time, w=submerged)
// ============================================================================
float2 wet_hash22(float2 p) {
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.xx + p3.yz) * p3.zy);
}

// Gravity-sliding teardrop droplets with stick-slip motion, organic silhouette, and wiped micro-bead trails.
// Returns float4(normal.x, normal.y, droplet_mask, wipe_trail_mask).
float4 wet_drop_layer(float2 uv, float aspect, float t, float2 grid, float seed, float wet_amt) {
    const float col_id = floor(uv.x * grid.x);
    const float2 cn = wet_hash22(float2(col_id, seed * 19.17));
    // Strictly monotonic downward stick-slip travel (d/dt >= 0.12 -> never moves upward!)
    const float col_t = t * (0.62 + 0.78 * cn.x) + cn.y * 6.2831853;
    const float col_scroll = (col_t - 0.60 * sin(col_t) - 0.14 * sin(2.0 * col_t)) * 0.34;

    const float2 st = float2(uv.x * grid.x, uv.y * grid.y - col_scroll);
    const float2 id = floor(st);
    const float2 gv = frac(st) - 0.5; // -0.5 = top of cell, +0.5 = bottom of cell (Vulkan Y-down)

    const float2 n  = wet_hash22(id + float2(seed * 31.7, seed * 17.3));
    const float2 n2 = wet_hash22(id * 1.73 + float2(seed * 11.3, seed * 43.1));

    // Staggered organic evaporation: smaller/earlier drops dry up smoothly before hero drops
    const float life = saturate((wet_amt - (1.0 - n2.x) * 0.56) / 0.44);
    if (life <= 0.002) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    const float base_x = (n.x - 0.5) * 0.44;
    const float wiggle = sin(uv.y * 19.0 + n.y * 6.2831853) * 0.080
                       + sin(uv.y * 43.0 + n.x * 12.56637) * 0.032;
    const float drop_x = base_x + wiggle * (0.48 - abs(base_x));
    const float drop_y = (n.y - 0.5) * 0.24;

    const float iso_x = aspect * grid.y / max(grid.x, 1e-4);
    const float2 d_raw = gv - float2(drop_x, drop_y);
    const float2 d = float2(d_raw.x * iso_x, d_raw.y);

    // Smooth C-infinity teardrop contour (zero equator kink!) + subtle organic surface-tension irregularity
    const float r = lerp(0.046, 0.092, n2.y * n2.y) * sqrt(life);
    const float taper = smoothstep(r * 1.15, -r * 1.35, d.y);
    float2 dt = d;
    dt.x *= 1.0 + taper * 0.24;
    dt.y *= 0.78;

    const float ang = atan2(dt.y, dt.x);
    const float organic = 1.0 + 0.055 * sin(ang * 3.0 + n.x * 6.2831853)
                              + 0.035 * cos(ang * 2.0 - n.y * 6.2831853);
    const float dist = length(dt) * organic;
    const float drop_mask = smoothstep(r, r * 0.72, dist) * life;
    // Gentle real-lens curvature (flatter center, steeper meniscus only near rim)
    const float radial_t = saturate(dist / max(r, 1e-4));
    const float2 drop_n = (dist < r) ? (dt / max(r, 1e-4)) * (0.55 + 0.65 * radial_t * radial_t) * drop_mask : float2(0.0, 0.0);

    // Wiped-clean glass track + irregular clinging micro-beads ABOVE the falling drop (gv.y < drop_y)
    const float above = drop_y - gv.y;
    const float trail_fade = smoothstep(0.0, 0.04, above) * smoothstep(drop_y + 0.48, drop_y + 0.08, above);
    const float trail_w = r * lerp(0.86, 0.26, saturate(above * 1.45));
    const float wipe = smoothstep(trail_w, trail_w * 0.12, abs(d.x)) * trail_fade * life;

    const float bead_freq = 10.5;
    const float bead_id = floor(st.y * bead_freq);
    const float2 bn = wet_hash22(float2(bead_id, id.x * 7.3 + id.y * 13.1 + seed * 5.7));
    const float bead_present = smoothstep(0.32, 0.48, bn.x);
    const float bead_y = (frac(st.y * bead_freq) - 0.5 + (bn.y - 0.5) * 0.38) / bead_freq;
    const float bead_x = d.x + (bn.x - 0.5) * r * 0.28;
    const float2 bead_d = float2(bead_x, bead_y);
    const float bead_r = r * lerp(0.34, 0.14, saturate(above * 1.65)) * (0.75 + 0.50 * bn.y);
    const float bead_dist = length(bead_d);
    const float bead_mask = smoothstep(bead_r, bead_r * 0.52, bead_dist)
                          * trail_fade * smoothstep(r * 0.85, r * 1.55, above) * bead_present * life * 0.88;
    const float2 bead_n = (bead_dist < bead_r) ? (bead_d / max(bead_r, 1e-4)) * bead_mask * 0.62 : float2(0.0, 0.0);

    const float total_m = saturate(max(drop_mask, bead_mask));
    const float2 total_n = drop_n + bead_n * (1.0 - drop_mask);
    return float4(total_n.x, total_n.y, total_m, wipe);
}

// Fine clinging water spray / mist micro-beads across the lens glass.
float3 wet_spray_layer(float2 uv, float aspect, float t, float2 grid, float seed, float strength) {
    const float2 st = float2(uv.x * grid.x, uv.y * grid.y - t * 0.032);
    const float2 id = floor(st);
    const float2 gv = frac(st) - 0.5;
    const float2 n  = wet_hash22(id + float2(seed * 23.1, seed * 41.7));
    const float2 n2 = wet_hash22(id * 1.91 + float2(seed * 7.7, seed * 53.3));

    const float life = saturate((strength - (1.0 - n2.x) * 0.65) / 0.35);
    if (life <= 0.002) {
        return float3(0.0, 0.0, 0.0);
    }

    const float iso_x = aspect * grid.y / max(grid.x, 1e-4);
    const float2 off = (n - 0.5) * 0.56;
    const float2 d = float2((gv.x - off.x) * iso_x, gv.y - off.y);
    const float r = lerp(0.055, 0.175, n2.y * n2.y) * sqrt(life);
    const float dist = length(d);
    const float m = smoothstep(r, r * 0.55, dist) * life;
    const float2 dn = (dist < r) ? (d / max(r, 1e-4)) * m : float2(0.0, 0.0);
    return float3(dn.x, dn.y, m);
}

float3 apply_wet_camera_lens(float3 col, float2 uv, float eff_exp, uint tm_mode) {
    const float wet    = saturate(frame.underwater_lens.x);
    const float splash = saturate(frame.underwater_lens.y);
    const float drip_t = frame.underwater_lens.z;
    const float subm   = frame.underwater_lens.w;

    // Zero overhead when the camera lens is completely dry
    if (wet <= 0.002 && splash <= 0.002) {
        return col;
    }

    const float aspect = frame.output_size.x / max(frame.output_size.y, 1.0);
    const float2 centered = (uv - 0.5) * float2(aspect, 1.0);
    const float rad = length(centered);
    const float edge_mask = smoothstep(0.14, 0.86, rad);

    // Screen-space key light direction (blends live sun direction + overhead sky key so droplets always glisten)
    const float3 sdir = normalize(frame.sun_dir.xyz);
    const float3 sun_cam = float3(
        dot(sdir, frame.camera_right.xyz),
       -dot(sdir, frame.camera_up.xyz),
        max(dot(sdir, frame.camera_forward.xyz), 0.25)
    );
    const float3 light_dir = normalize(lerp(float3(-0.26, -0.74, 0.62), normalize(sun_cam), 0.55));
    const float3 glint_tint = lerp(float3(0.90, 0.96, 1.0), saturate(frame.sun_color.rgb * 0.30 + 0.70), 0.45);

    // ------------------------------------------------------------------------
    // A. Surface-Crossing Impact Splash Sheet + Water Spray Rush (Dive IN & OUT)
    // ------------------------------------------------------------------------
    const float sp2 = splash * splash;
    float2 splash_n = float2(0.0, 0.0);
    float splash_foam = 0.0;
    if (splash > 0.005) {
        // Organic downward-rushing liquid water sheet rippling across the glass
        const float wave_a = sin(uv.y * 24.0 - drip_t * 22.0 + sin(uv.x * 12.0 + drip_t * 5.0) * 1.4);
        const float wave_b = cos(uv.x * 18.0 + uv.y * 13.0 - drip_t * 17.0);
        splash_n = float2(wave_b * 0.65, wave_a * 0.80 - 0.28) * sp2 * (0.40 + 0.65 * edge_mask);

        // High-velocity peripheral spray burst thrown outward/downward on entry/exit
        const float2 radial_uv = uv - centered * (0.042 * sp2) + float2(0.0, -drip_t * 0.24);
        const float3 burst_spray = wet_spray_layer(radial_uv, aspect, drip_t * 3.4, float2(30.0, 17.0), 9.4, splash * (0.50 + 0.55 * edge_mask));
        splash_n += burst_spray.xy * (0.82 * splash);
        splash_foam = burst_spray.z * splash * (0.40 + 0.55 * edge_mask);
    }

    // ------------------------------------------------------------------------
    // B. Diving IN (Submerged): Turbulent Plunge Bubbles + Frothy Water-Entry
    //    Spray + Subtle Underwater Housing Glass Optics
    // ------------------------------------------------------------------------
    if (subm > 0.5) {
        const float2 px = 1.0 / max(frame.output_size.xy, float2(1.0, 1.0));
        float3 out_c = col;

        // 1. Subtle waterproof camera-housing peripheral glass optics (very gentle underwater edge softness)
        const float housing_edge = smoothstep(0.52, 0.96, rad);
        if (housing_edge > 0.01 && splash <= 0.005) {
            const float2 ca_uv = (uv - 0.5) * (0.0032 * housing_edge);
            out_c = float3(
                tonemapped_ex(saturate(uv + ca_uv), eff_exp, tm_mode).r,
                col.g,
                tonemapped_ex(saturate(uv - ca_uv), eff_exp, tm_mode).b
            );
            return saturate(out_c);
        }

        // 2. Plunge Entry Splash Curtain: buoyant air bubbles streaming UPWARD (+st.y -> moves toward uv.y=0!)
        //    plus turbulent water-entry lens ripple & frothy peripheral spray!
        if (splash > 0.004) {
            const float plunge = smoothstep(0.0, 0.85, splash);
            // Two rising buoyant bubble layers (negative time in wet_spray_layer -> bubbles rise UPWARD!)
            const float2 bub_uv1 = float2(uv.x + sin(uv.y * 9.0 + drip_t * 3.8) * 0.014 * plunge,
                                          uv.y + drip_t * 0.38);
            const float2 bub_uv2 = float2(uv.x + cos(uv.y * 14.0 - drip_t * 5.2) * 0.010 * plunge,
                                          uv.y + drip_t * 0.62);
            const float3 bub_lg = wet_spray_layer(bub_uv1, aspect, 0.0, float2(16.0, 10.0), 17.3,
                                                  plunge * (0.55 + 0.55 * edge_mask));
            const float3 bub_sm = wet_spray_layer(bub_uv2, aspect, 0.0, float2(34.0, 20.0), 29.7,
                                                  plunge * (0.65 + 0.45 * edge_mask));
            const float bub_mask = saturate(max(bub_lg.z, bub_sm.z * 0.85));
            const float2 bub_n = bub_lg.xy * 1.10 + bub_sm.xy * (0.65 * (1.0 - bub_lg.z * 0.6));

            // Turbulent entry refraction combining rushing liquid sheet + rising plunge bubbles
            const float2 total_sub_n = splash_n * 0.95 + bub_n * (0.85 * plunge);
            const float2 refr_uv = saturate(uv - total_sub_n * float2(0.032 / max(aspect, 0.5), 0.032));
            const float2 disp = total_sub_n * 0.0022;
            float3 refr_c = float3(
                tonemapped_ex(saturate(refr_uv + disp), eff_exp, tm_mode).r,
                tonemapped_ex(refr_uv, eff_exp, tm_mode).g,
                tonemapped_ex(saturate(refr_uv - disp), eff_exp, tm_mode).b
            );

            // Soft turbulent plunge motion-blur + frothy turquoise-white air-bubble veil
            const float surge_blur = plunge * (0.26 + 0.42 * edge_mask);
            const float blur_r = lerp(2.0, 8.5, plunge);
            float3 b_acc = refr_c * 0.36
                         + tonemapped_ex(saturate(refr_uv + float2( blur_r,  blur_r) * px), eff_exp, tm_mode) * 0.16
                         + tonemapped_ex(saturate(refr_uv + float2(-blur_r,  blur_r) * px), eff_exp, tm_mode) * 0.16
                         + tonemapped_ex(saturate(refr_uv + float2( blur_r, -blur_r) * px), eff_exp, tm_mode) * 0.16
                         + tonemapped_ex(saturate(refr_uv + float2(-blur_r, -blur_r) * px), eff_exp, tm_mode) * 0.16;
            out_c = lerp(refr_c, b_acc, surge_blur * (1.0 - bub_mask * 0.65));

            // Crisp air-bubble Fresnel silver rings + pinpoint top specular highlights
            const float b_len = length(bub_n);
            const float bub_ring = smoothstep(0.42, 0.92, b_len) * bub_mask;
            const float3 bn3 = normalize(float3(bub_n.x, bub_n.y, sqrt(max(0.08, 1.0 - saturate(b_len * b_len * 0.80)))));
            const float bub_spec = pow(saturate(dot(bn3, light_dir)), 64.0) * bub_mask;
            const float3 foam_tint = float3(0.76, 0.93, 0.98);

            // Frothy turbulent mist around screen perimeter on dive-in impact
            const float froth_veil = plunge * plunge * (0.08 + 0.24 * edge_mask) + splash_foam * 0.22;
            out_c = lerp(out_c, foam_tint, saturate(froth_veil));
            out_c += foam_tint * (bub_ring * 0.34 * plunge) + glint_tint * (bub_spec * 0.72 * plunge);
        }
        return saturate(out_c);
    }

    // ------------------------------------------------------------------------
    // C. Emerging OUT (Above Water): Condensation Fog + Multi-Layer Dripping
    //    Droplets + Fine Spray Beads + Wiped-Clean Glass Tracks
    // ------------------------------------------------------------------------
    const float4 hero_drops = wet_drop_layer(uv, aspect, drip_t * 1.05, float2(11.0, 3.8), 1.37, wet);
    const float4 mid_drops  = wet_drop_layer(uv, aspect, drip_t * 1.52, float2(18.5, 6.2), 5.83, wet * 0.95);
    const float3 fine_spray = wet_spray_layer(uv, aspect, drip_t * 0.65, float2(38.0, 22.0), 3.19,
                                              saturate(wet * (0.45 + 0.55 * edge_mask) + splash * 0.55));

    // Combine droplet normals, masks & wiped-clean condensation trails
    const float drop_mask = saturate(max(max(hero_drops.z, mid_drops.z * 0.92), fine_spray.z * 0.76));
    const float wipe_mask = saturate(max(hero_drops.w, mid_drops.w * 0.85) + hero_drops.z + mid_drops.z);
    const float2 drop_n = hero_drops.xy * 1.05
                        + mid_drops.xy * (0.84 * (1.0 - hero_drops.z * 0.68))
                        + fine_spray.xy * (0.48 * (1.0 - saturate(hero_drops.z + mid_drops.z)));

    const float2 total_n = drop_n + splash_n * 0.82;

    // 1. Frosted Condensation Mist / Fog on Glass (stronger near lens rim, WIPED CLEAN by sliding drops!)
    const float mist_base = smoothstep(0.05, 0.92, wet) * (0.36 + 0.58 * edge_mask) + sp2 * 0.24;
    const float mist_mask = saturate(mist_base * (1.0 - wipe_mask * 0.92));

    float3 base_c = col;
    if (mist_mask > 0.008) {
        const float2 px = 1.0 / max(frame.output_size.xy, float2(1.0, 1.0));
        const float r1 = lerp(3.0, 10.5, mist_mask);
        const float r2 = r1 * 0.56;
        // 8-tap circular optical condensation defocus blur
        float3 fog_blur = col * 0.16;
        fog_blur += tonemapped_ex(saturate(uv + float2( r1,  0.0) * px), eff_exp, tm_mode) * 0.105;
        fog_blur += tonemapped_ex(saturate(uv + float2(-r1,  0.0) * px), eff_exp, tm_mode) * 0.105;
        fog_blur += tonemapped_ex(saturate(uv + float2( 0.0,  r1) * px), eff_exp, tm_mode) * 0.105;
        fog_blur += tonemapped_ex(saturate(uv + float2( 0.0, -r1) * px), eff_exp, tm_mode) * 0.105;
        fog_blur += tonemapped_ex(saturate(uv + float2( r2,  r2) * px), eff_exp, tm_mode) * 0.105;
        fog_blur += tonemapped_ex(saturate(uv + float2(-r2,  r2) * px), eff_exp, tm_mode) * 0.105;
        fog_blur += tonemapped_ex(saturate(uv + float2( r2, -r2) * px), eff_exp, tm_mode) * 0.105;
        fog_blur += tonemapped_ex(saturate(uv + float2(-r2, -r2) * px), eff_exp, tm_mode) * 0.105;

        // Humid vapor scatter veil scaled softly by scene brightness so dark areas stay natural
        const float scene_lum = saturate(dot(fog_blur, float3(0.2126, 0.7152, 0.0722)));
        const float3 humid_veil = lerp(float3(0.10, 0.14, 0.17), float3(0.82, 0.91, 0.96), smoothstep(0.02, 0.65, scene_lum));
        const float3 misted = lerp(fog_blur, humid_veil, mist_mask * 0.22);
        base_c = lerp(col, misted, saturate(mist_mask * 0.92));
    }

    // 2. Pure Transparent Dielectric Refraction (crisp glass lens optics, NO opaque marble/soap shading!)
    const float refract_w = saturate(drop_mask + sp2 * 0.85 + splash_foam * 0.72);
    if (refract_w > 0.004) {
        // Real water droplet acts as a sharp magnifying lens over the blurred misty glass
        const float2 refr_shift = total_n * float2(0.036 / max(aspect, 0.5), 0.036);
        const float2 uv_g = saturate(uv - refr_shift);
        const float2 disp = refr_shift * 0.024; // subtle water Abbe-number dispersion (zero rainbow soap stripes!)
        float3 refr_c = float3(
            tonemapped_ex(saturate(uv_g - disp), eff_exp, tm_mode).r,
            tonemapped_ex(uv_g, eff_exp, tm_mode).g,
            tonemapped_ex(saturate(uv_g + disp), eff_exp, tm_mode).b
        );

        // 3D dome normal for razor-thin Fresnel meniscus edge + tiny crisp pinpoint specular glint
        const float n_len2 = dot(total_n, total_n);
        const float n_len = sqrt(n_len2);
        const float nz = sqrt(max(0.08, 1.0 - saturate(n_len2 * 0.80)));
        const float3 N = normalize(float3(total_n.x, total_n.y, nz));

        // Thin Fresnel rim strictly at the outermost meniscus edge (keeps interior crystal-clear transparent!)
        const float rim_edge = smoothstep(0.58, 0.96, n_len) * drop_mask;
        const float bg_lum = saturate(dot(refr_c, float3(0.2126, 0.7152, 0.0722)));
        // Bright sky droplets have a subtle crisp darker refraction rim; dark-background droplets catch subtle bright edge light
        const float rim_shade = lerp(1.06, 0.88, smoothstep(0.12, 0.65, bg_lum));
        refr_c *= lerp(1.0, rim_shade, rim_edge);

        // Crisp pinpoint dielectric specular glint (water IOR 1.333 -> F0 = 0.02 -> tight sharp glint, no wide grey plastic highlight!)
        const float spec_pin = pow(saturate(dot(N, light_dir)), 96.0) * (drop_mask * 0.90 + splash_foam * 0.55);
        // Subtle lower-rim internal focus brightening scaled by scene brightness
        const float bottom_caustic = saturate(total_n.y) * rim_edge * (0.04 + 0.14 * bg_lum);

        refr_c += glint_tint * (spec_pin * (0.28 + 0.55 * bg_lum) + bottom_caustic)
                + float3(0.80, 0.92, 0.97) * (splash_foam * 0.14);

        base_c = lerp(base_c, refr_c, refract_w);
    }

    return saturate(base_c);
}

[shader("fragment")]
float4 postFS(FullscreenOut input) : SV_Target {
    const float2 raw_uv = input.uv;
    // Use resolved output texel size (matches dlss_output_ 1:1 when DLSS is active, and equals screen.xy otherwise!)
    const float2 px = 1.0 / max(frame.output_size.xy, float2(1.0, 1.0));

    // 0. Cinema Letterbox / Pillarbox matte (1.85:1, 2.39:1 Anamorphic Scope, 4:3 Classic)
    const float target_aspect = frame.dof_params.w;
    if (target_aspect > 0.01) {
        const float cur_aspect = frame.output_size.x / max(frame.output_size.y, 1.0);
        if (target_aspect > cur_aspect + 0.01) {
            const float bar = 0.5 * (1.0 - cur_aspect / target_aspect);
            if (raw_uv.y < bar || raw_uv.y > 1.0 - bar) {
                return float4(0.0, 0.0, 0.0, 1.0);
            }
        } else if (target_aspect < cur_aspect - 0.01) {
            const float bar = 0.5 * (1.0 - target_aspect / cur_aspect);
            if (raw_uv.x < bar || raw_uv.x > 1.0 - bar) {
                return float4(0.0, 0.0, 0.0, 1.0);
            }
        }
    }

    // 1. Optical Barrel / Pincushion Lens Distortion (with corner-preserving auto-zoom)
    float2 uv = raw_uv;
    const float k_dist = frame.lens_params.z;
    if (abs(k_dist) > 1e-4) {
        const float2 p = raw_uv * 2.0 - 1.0;
        const float r2 = dot(p, p);
        const float corner_scale = k_dist > 0.0 ? (1.0 / (1.0 + k_dist * 0.65)) : (1.0 / max(1.0 + k_dist * 1.1, 0.5));
        const float2 pd = p * (1.0 + k_dist * r2) * corner_scale;
        uv = saturate(pd * 0.5 + 0.5);
    }

    // Smooth Auto Exposure (Eye Adaptation) + Tonemapper selection
    const float4 pp_a = unpack_u8_quad(frame.sun_color.w);
    const float4 pp_b = unpack_u8_quad(frame.water_shallow.w);
    const uint tm_mode = uint(pp_b.z * 255.0 + 0.5);
    const float eff_exp = frame.camera_forward.w * compute_auto_exposure_gain();

    // FXAA (console variant) on the tonemapped image.
    float3 m = tonemapped_ex(uv, eff_exp, tm_mode);
    float3 c_nw = tonemapped_ex(uv + float2(-px.x, -px.y), eff_exp, tm_mode);
    float3 c_ne = tonemapped_ex(uv + float2(px.x, -px.y), eff_exp, tm_mode);
    float3 c_sw = tonemapped_ex(uv + float2(-px.x, px.y), eff_exp, tm_mode);
    float3 c_se = tonemapped_ex(uv + float2(px.x, px.y), eff_exp, tm_mode);
    float l_nw = luma_of(c_nw);
    float l_ne = luma_of(c_ne);
    float l_sw = luma_of(c_sw);
    float l_se = luma_of(c_se);
    float l_m = luma_of(m);
    float l_min = min(l_m, min(min(l_nw, l_ne), min(l_sw, l_se)));
    float l_max = max(l_m, max(max(l_nw, l_ne), max(l_sw, l_se)));
    float3 c = m;
    const uint pt_flags = asuint(frame.rt_params.w);
    const bool is_pt_raw = ((pt_flags & RT_FLAG_PATH_TRACE) != 0u) && ((pt_flags & RT_FLAG_PT_DENOISE) == 0u);
    // TAA and Raw Reference Path Tracing (64-tap Halton SSAA) already resolve edges; FXAA on top would only soften the image.
    if (!is_pt_raw && uint(frame.aa_params.x + 0.5) == 1u && l_max - l_min > max(0.0312, l_max * 0.125)) {
        float2 dir = float2(-((l_nw + l_ne) - (l_sw + l_se)), (l_nw + l_sw) - (l_ne + l_se));
        float reduce = max((l_nw + l_ne + l_sw + l_se) * 0.03125, 1.0 / 128.0);
        float inv = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
        dir = clamp(dir * inv, -8.0, 8.0) * px;
        float3 a = 0.5 * (tonemapped_ex(uv + dir * (1.0 / 3.0 - 0.5), eff_exp, tm_mode) +
                          tonemapped_ex(uv + dir * (2.0 / 3.0 - 0.5), eff_exp, tm_mode));
        float3 b = a * 0.5 + 0.25 * (tonemapped_ex(uv - dir * 0.5, eff_exp, tm_mode) +
                                     tonemapped_ex(uv + dir * 0.5, eff_exp, tm_mode));
        float l_b = luma_of(b);
        c = (l_b < l_min || l_b > l_max) ? a : b;
    }

    // AMD FidelityFX-style Contrast-Adaptive Sharpening (CAS) reusing the 4 FXAA neighbor taps (0 extra texture reads!)
    if (!is_pt_raw) {
        float3 mn = min(c, min(min(c_nw, c_ne), min(c_sw, c_se)));
        float3 mx = max(c, max(max(c_nw, c_ne), max(c_sw, c_se)));
        float3 amp = saturate(min(mn, 2.0 - mx) / max(mx, 1e-4));
        // Off under TAA: its Catmull-Rom history is already sharp and CAS would ring on resolved edges.
        float3 w = -sqrt(amp) * (frame.taa.w > 0.5 ? 0.0 : 0.14);
        c = saturate((c + (c_nw + c_ne + c_sw + c_se) * w) / max(1.0 + 4.0 * w, 1e-4));
    }

    // 2. Cinematic 3-Pass Half-Res Bokeh Depth-of-Field Composite (full-res sharp edge preservation!)
    const float dof_str = frame.dof_params.x;
    float dof_blur_mask = 0.0;
    if (dof_str > 0.001) {
        const float d0 = scene_depth.SampleLevel(uv, 0.0);
        const float z0 = (d0 < 0.99995) ? linear_depth(d0) : frame.camera_clip.y;
        const float focus_d = dof_resolve_focus_dist();
        const float f_stop = max(frame.dof_params.z, 1.0);
        const float coc_scale = (focus_d / max(f_stop * 0.45, 0.28)) * dof_str;
        const float abs_coc0 = abs(dof_signed_coc(z0, focus_d, coc_scale));

        const float4 dof_s = dof_tex.SampleLevel(uv, 0.0);
        const float bg_blend = smoothstep(0.025, 0.22, abs_coc0);
        const float blend_dof = max(bg_blend, dof_s.a);
        if (blend_dof > 0.002) {
            float3 hdr_dof = max(dof_s.rgb, 0.0);
            const float wb_temp = pp_a.x * 2.0 - 1.0;
            const float wb_tint = pp_a.y * 2.0 - 1.0;
            const float dof_contrast = 0.70 + pp_a.z * 0.70;
            hdr_dof = cinema_white_balance(hdr_dof, wb_temp, wb_tint);
            hdr_dof = cinema_linear_contrast(hdr_dof, dof_contrast);
            float3 dof_ldr = (tm_mode == 1u) ? aces_tonemap(hdr_dof)
                           : (tm_mode == 2u) ? neutral_tonemap(hdr_dof)
                                             : agx_tonemap_look(hdr_dof, tm_mode == 3u);
            dof_blur_mask = blend_dof;
            c = lerp(c, dof_ldr, blend_dof);
        }
    }

    // 2b. Halo-Free Contrast Adaptive Sharpening (AMD FidelityFX RCAS) when TAA/DLSS is active (uses exact output texel step!)
    if (frame.taa.w > 0.5 && dof_blur_mask < 0.25) {
        const float2 tx = px;
        const float3 nN = tonemapped_ex(saturate(uv + float2(0.0, -tx.y)), eff_exp, tm_mode);
        const float3 nS = tonemapped_ex(saturate(uv + float2(0.0,  tx.y)), eff_exp, tm_mode);
        const float3 nE = tonemapped_ex(saturate(uv + float2( tx.x, 0.0)), eff_exp, tm_mode);
        const float3 nW = tonemapped_ex(saturate(uv + float2(-tx.x, 0.0)), eff_exp, tm_mode);
        const float3 mn = min(c, min(min(nN, nS), min(nE, nW)));
        const float3 mx = max(c, max(max(nN, nS), max(nE, nW)));
        const float3 amp = sqrt(saturate(min(mn, 1.0 - mx) / max(mx, float3(1e-4, 1e-4, 1e-4))));
        const float sharp_k = -0.020 * (1.0 - dof_blur_mask * 4.0);
        const float3 w = amp * sharp_k;
        const float3 rcas = (c + (nN + nS + nE + nW) * w) / (1.0 + 4.0 * w);
        c = saturate(rcas);
    }

    // 2c. Wet Camera Lens Material (dive-in splash sheet, breach water spray, gravity dripping droplets & wiped condensation fog)
    c = apply_wet_camera_lens(c, uv, eff_exp, tm_mode);

    // 3. Lateral Chromatic Aberration (strictly gated on in-focus pixels so unblurred R/B NEVER mixes with blurred G -> ZERO green halo!)
    const float ca_str = frame.lens_params.y * (1.0 - dof_blur_mask);
    if (ca_str > 0.001) {
        const float2 to_edge = uv - 0.5;
        const float r2 = dot(to_edge, to_edge);
        const float2 shift = to_edge * (ca_str * 0.018 * r2);
        const float r_ch = tonemapped_ex(saturate(uv + shift), eff_exp, tm_mode).r;
        const float b_ch = tonemapped_ex(saturate(uv - shift), eff_exp, tm_mode).b;
        c = float3(r_ch, c.g, b_ch);
    }

    // 4. Physical Lens Vignette + Perceptual Display-Space Finishing (DaVinci / Kodak 2383 / UE5 standard!)
    // White Balance & 18%-Pivot Contrast already ran in Linear HDR inside tonemapped_ex;
    // Black-Anchored Shadow Recovery, Film Print Split-Tone + Subtractive Density, and Saturation run in display space.
    c *= 1.0 - frame.lens_params.x * smoothstep(0.35, 0.71, distance(raw_uv, 0.5));
    const float shadow_lift = pp_a.w;
    const float lumina_k = pp_b.y;
    const float sat_k = frame.post_params.y;
    if (shadow_lift > 0.004 || lumina_k > 0.004 || abs(sat_k - 1.0) > 0.004) {
        float3 g = srgb_oetf(saturate(c));
        if (shadow_lift > 0.004) {
            // Black-Anchored Filmic Toe Recovery: lifts dark room / shadow detail (-5..-1.5 EV)
            // while keeping true black (0.0) deeply anchored (zero milky grey haze!).
            const float3 inv_g = 1.0 - g;
            const float3 toe = smoothstep(0.0, 0.055, g) * (inv_g * inv_g * inv_g);
            g = saturate(g + toe * (shadow_lift * 0.26));
        }
        if (lumina_k > 0.004) {
            // Kodak 2383-inspired Print Film Look: black-anchored cool slate shadows + creamy warm highlights
            // + subtractive film density (rich colors gain depth instead of neon glow) + subtle midtone vibrance.
            const float lm = dot(g, float3(0.2126, 0.7152, 0.0722));
            const float sh_w = smoothstep(0.02, 0.14, lm) * (1.0 - smoothstep(0.14, 0.44, lm)) * (0.060 * lumina_k);
            const float hi_w = smoothstep(0.46, 0.84, lm) * (1.0 - smoothstep(0.88, 0.99, lm)) * (0.055 * lumina_k);
            g = saturate(g + float3(-0.014, 0.002, 0.024) * sh_w + float3(0.024, 0.011, -0.019) * hi_w);
            const float cmax = max(g.r, max(g.g, g.b));
            const float cmin = min(g.r, min(g.g, g.b));
            const float sat_cur = (cmax - cmin) / max(cmax, 1e-4);
            // Subtractive print density: slightly deepens already-saturated tones while enriching pale midtones
            const float density = 1.0 - sat_cur * sat_cur * (0.09 * lumina_k) * smoothstep(0.10, 0.55, lm);
            g *= density;
            const float lm2 = dot(g, float3(0.2126, 0.7152, 0.0722));
            const float vib = (1.0 - sat_cur) * (0.20 * lumina_k) * smoothstep(0.06, 0.28, lm2) * (1.0 - smoothstep(0.85, 0.99, lm2));
            g = saturate(lerp(lm2.xxx, g, 1.0 + vib));
        }
        if (abs(sat_k - 1.0) > 0.004) {
            const float gl = dot(g, float3(0.2126, 0.7152, 0.0722));
            g = saturate(lerp(gl.xxx, g, sat_k));
        }
        c = srgb_eotf(g);
    }
    float l = dot(c, float3(0.2126, 0.7152, 0.0722));

    // 5. Organic Cinema Film Grain (luminance-weighted, zero color cast)
    const float grain_str = frame.lens_params.w;
    if (grain_str > 0.001) {
        const float t_seed = frac(frame.camera_pos.w * 24.0) * 17.3;
        const float g_n = hash13(float3(input.position.xy, t_seed)) - 0.5;
        const float mid_w = 1.0 - abs(l * 2.0 - 1.0) * 0.45;
        c = saturate(c + g_n * (grain_str * 0.11 * mid_w));
    }

    // 6. Clean Outer-Only Selection Silhouette Outline (UE5 / Blender style — ZERO interior color wash!)
    // Preserves 100% of the selected object's true PBR color, shadows, contrast & reflections.
    if (frame.aa_params.y > 0.5) {
        const float m0 = post_src.SampleLevel(uv, 0.0).r;
        // Strictly outside the selected silhouette: interior pixels (m0 >= 0.70) remain 100% untouched!
        const float outside = saturate(1.0 - smoothstep(0.30, 0.70, m0));
        if (outside > 0.001) {
            const float2 texel = 1.0 / max(frame.output_size.xy, float2(1.0, 1.0));
            float inner_max = 0.0;
            float inner_avg = 0.0;
            float outer_avg = 0.0;
            [unroll]
            for (int i = 0; i < 8; ++i) {
                const float a = float(i) * 0.78539816; // pi/4
                const float2 dir = float2(cos(a), sin(a));
                const float s_in  = post_src.SampleLevel(saturate(uv + dir * texel * 1.65), 0.0).r;
                const float s_out = post_src.SampleLevel(saturate(uv + dir * texel * 3.40), 0.0).r;
                inner_max = max(inner_max, s_in);
                inner_avg += s_in;
                outer_avg += s_out;
            }
            inner_avg *= 0.125;
            outer_avg *= 0.125;
            // Crisp anti-aliased outer contour stroke + tight subtle outer feather (zero interior wash!)
            const float core = saturate((inner_max * 0.72 + inner_avg * 0.28) * outside * 1.45);
            const float halo = smoothstep(0.05, 0.85, (inner_avg * 0.55 + outer_avg * 0.45) * outside);
            const float3 glow_core = float3(0.24, 0.88, 1.00);
            const float3 glow_halo = float3(0.08, 0.62, 0.92);
            c = lerp(c, glow_core, core * 0.85);
            c = saturate(c + glow_halo * (halo * 0.22));
        }
    }

    // Crosshair: four arms around the centre with a dark outline.
    const float arm = frame.point_color.w;
    if (arm > 0.0) {
        float2 q = abs(input.position.xy - frame.output_size.xy * 0.5);
        const float gap = arm * 0.6;
        float along = max(q.x, q.y);
        float across = min(q.x, q.y);
        bool in_arm = along >= gap && along <= gap + arm;
        if (in_arm && across <= 1.0) {
            c = lerp(c, float3(0.95, 0.95, 0.9), 0.85);
        } else if (along >= gap - 1.0 && along <= gap + arm + 1.0 && across <= 2.0) {
            c *= 0.35;
        }
    }

    // Triangular dither hides banding in the 8-bit output.
    float noise = hash13(float3(input.position.xy, 1.0)) - hash13(float3(input.position.yx, 2.0));
    // Dither in display (sRGB) space: the target encodes our linear output, and +-1/255 added in
    // linear space would be stretched ~13x by that encode in dark areas (visible night-time grain).
    float3 enc = select(c <= 0.0031308, c * 12.92, 1.055 * pow(max(c, 1e-6), 1.0 / 2.4) - 0.055);
    enc = saturate(enc + noise / 255.0);
    c = select(enc <= 0.04045, enc / 12.92, pow((enc + 0.055) / 1.055, 2.4));
    return float4(c, 1.0);
}

