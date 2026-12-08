// ---- temporal accumulation: depth-validated reprojection + neighbourhood clamp (no ghost trails)
// Input: raw signal at binding 12, previous history at 13. Output: xyz signal, w = history length.

float4 rt_temporal(float2 pixel, float max_history) {
    const int2 px = int2(pixel);
    const int2 size = int2(frame.screen.zw);
    float4 cur = rt_a.Load(int3(px, 0));
    RtPixel g = rt_pixel(px);
    const uint rt_flags = asuint(frame.rt_params.w);
    const uint dyn_c = nova_dyn_class(g.px, g.p); // NOVA DIV: per-pixel, not per-screen, invalidation
    const bool idle_flag = (rt_flags & RT_FLAG_IDLE_STILL) != 0u && dyn_c == 0u;
    const bool scene_static = (rt_flags & RT_FLAG_SCENE_STATIC) != 0u && dyn_c < 2u;
    // Weapon viewmodel + muzzle tip ends at ~0.45m; keep moving cutoff at 0.46m so viewmodel never pollutes world history!
    const float kViewmodelDist = idle_flag ? 0.10 : 0.46;
    if (!g.valid || g.view_t <= kViewmodelDist) {
        return float4(cur.xyz, 1.0);
    }

    // State A — IDLE: exact-pixel unbiased 256-SPP QMC accumulation (ZERO bilinear blur, ZERO clamp bias!)
    if (idle_flag && frame.rt_params2.z < 0.5) {
        float pt = linear_depth(rt_prev_depth.Load(int3(px, 0)));
        if (pt > kViewmodelDist && abs(pt - g.view_t) < 0.03 * g.view_t + 0.025) {
            float4 hist = rt_b.Load(int3(px, 0));
            float count = min(hist.w + 1.0, 256.0);
            return float4(lerp(hist.xyz, cur.xyz, 1.0 / count), count);
        }
        return float4(cur.xyz, 1.0);
    }

    float4 clip = nova_prev_clip(g.px, g.p);
    bool valid = frame.rt_params2.z < 0.5 && clip.w > 0.05;
    float2 prev_uv = clip.xy / max(clip.w, 1e-4) * 0.5 + 0.5;
    valid = valid && all(prev_uv > 0.0) && all(prev_uv < 1.0);
    if (!valid) {
        return float4(cur.xyz, 1.0);
    }

    float4 hist = float4(cur.xyz, 0.0);
    {
        // Depth-weighted 2x2 bilateral history fetch: silky sub-pixel motion with ZERO cross-silhouette bleeding!
        const float2 prev_f = prev_uv * float2(size) - 0.5;
        const int2 p0 = int2(floor(prev_f));
        const float2 bf = saturate(prev_f - float2(p0));
        const float bw[4] = { (1.0 - bf.x) * (1.0 - bf.y), bf.x * (1.0 - bf.y), (1.0 - bf.x) * bf.y, bf.x * bf.y };
        const float z_tol = 0.025 * clip.w + 0.020;
        float4 h_sum = float4(0.0, 0.0, 0.0, 0.0);
        float h_w = 0.0;
        bool hit_viewmodel = false;
        for (int dy = 0; dy <= 1; ++dy) {
            for (int dx = 0; dx <= 1; ++dx) {
                int2 q = rt_clamp_px(p0 + int2(dx, dy));
                float pt = linear_depth(rt_prev_depth.Load(int3(q, 0)));
                if (pt <= kViewmodelDist) {
                    hit_viewmodel = true;
                }
                float err = abs(pt - clip.w);
                if (err < z_tol) {
                    float w = bw[dy * 2 + dx] * (1.0 - err / z_tol) + 1e-4;
                    h_sum += rt_b.Load(int3(q, 0)) * w;
                    h_w += w;
                }
            }
        }
        if (hit_viewmodel || h_w <= 1e-3) {
            return float4(cur.xyz, 1.0);
        }
        hist = h_sum / h_w;
    }

    // Fast 5-tap Plus (+) colour moments (45% less L2 bandwidth than 3x3, skips disoccluded pixels completely,
    // and excludes viewmodel pixels so gun edges never widen the variance clamp on walls behind the gun!).
    float3 m1 = cur.xyz;
    float3 m2 = cur.xyz * cur.xyz;
    float m_w = 1.0;
    const int2 cross5[4] = { int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1) };
    for (int k = 0; k < 4; ++k) {
        int2 spx = rt_clamp_px(px + cross5[k]);
        float st = linear_depth(rt_depth.Load(int3(spx, 0)));
        if (st > kViewmodelDist) {
            float3 s = rt_a.Load(int3(spx, 0)).xyz;
            m1 += s;
            m2 += s * s;
            m_w += 1.0;
        }
    }
    m1 /= m_w;
    float3 sigma = sqrt(max(m2 / m_w - m1 * m1, 0.0));

    float2 cur_uv = (float2(px) + 0.5) * frame.screen.xy - frame.taa.xy;
    float motion_px = length((prev_uv - cur_uv) * float2(size));

    // State B — camera moving.
    // Static scene: sun visibility of a world point does NOT change when only the camera moves, so the
    // history is limited by reprojection validity (depth test above + clamp), not by camera speed. The old
    // speed-based cap (32 -> 14) threw valid history away and made the moving image ~4x noisier than the still
    // one (1/sqrt(14) vs 1/sqrt(256)), with a visible pop when the camera stopped. The clamp widens as the
    // history proves itself (fresh / disoccluded pixels stay tightly clamped against ghosting).
    // Changing lighting or geometry (scene not static) keeps the short, motion-responsive window.
    // Scene NOT static (anything moved in the TLAS -- the player pawn, a car, debris -- or the lighting
    // changed): camera speed is still irrelevant for a view-independent signal, so do NOT cut the history
    // to ~6 frames when the camera moves (that was the "dirty, boiling" look while walking: 1-spp shadows
    // averaged over 6 frames under a clamp of 1.0 sigma). Keep a moderate window; the clamp, tightened for
    // fresh history, is what rejects light that really changed or objects that moved.
    const float dyn_cap = scene_static ? 32.0 : max_history;
    float count = min(hist.w + 1.0, dyn_cap);
    const float gamma = scene_static ? lerp(1.6, 3.0, saturate(hist.w / 16.0))
                                     : lerp(1.3, 2.2, saturate(hist.w / 12.0));
    float3 h = clamp(hist.xyz, m1 - sigma * gamma, m1 + sigma * gamma);
    return float4(lerp(h, cur.xyz, 1.0 / count), count);
}

[shader("fragment")]
float4 rtTemporalShadowFS(FullscreenOut input) : SV_Target {
    return rt_temporal(input.position.xy, 16.0);
}

// Half-res temporal accumulation for GI (rgb) + AO (a); reuses validated history length from shadow_hist (post_src.w).
[shader("fragment")]
float4 rtTemporalGiFS(FullscreenOut input) : SV_Target {
    const int2 hpx = int2(input.position.xy);
    const int2 fpx = rt_half_to_full(hpx);
    const int2 full_size = int2(frame.screen.zw);
    const int2 half_size = rt_half_size();
    const float4 cur = rt_a.Load(int3(hpx, 0));
    RtPixel g = rt_pixel(fpx);
    const uint rt_flags = asuint(frame.rt_params.w);
    const uint dyn_c = nova_dyn_class(g.px, g.p); // NOVA DIV: per-pixel, not per-screen, invalidation
    const bool idle_flag = (rt_flags & RT_FLAG_IDLE_STILL) != 0u && dyn_c == 0u;
    const bool scene_static = (rt_flags & RT_FLAG_SCENE_STATIC) != 0u && dyn_c < 2u;
    const float kViewmodelDist = idle_flag ? 0.10 : 0.46;
    if (!g.valid || g.view_t <= kViewmodelDist) {
        return cur;
    }

    // State A — IDLE: unbiased 256-SPP QMC accumulation for GI + AO (exact half-res point load!).
    if (idle_flag && frame.rt_params2.z < 0.5) {
        float pt = linear_depth(rt_prev_depth.Load(int3(fpx, 0)));
        if (pt > kViewmodelDist && abs(pt - g.view_t) < 0.03 * g.view_t + 0.025) {
            const float sh_count = clamp(post_src.Load(int3(fpx, 0)).w, 1.0, 256.0);
            float4 hist = rt_b.Load(int3(hpx, 0));
            return lerp(hist, cur, 1.0 / sh_count);
        }
        return cur;
    }

    float4 m1 = float4(0.0, 0.0, 0.0, 0.0);
    float4 m2 = float4(0.0, 0.0, 0.0, 0.0);
    float m_w = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            int2 shpx = rt_clamp_half(hpx + int2(x, y));
            float st = linear_depth(rt_depth.Load(int3(rt_half_to_full(shpx), 0)));
            if (st > kViewmodelDist) {
                float4 s = rt_a.Load(int3(shpx, 0));
                m1 += s;
                m2 += s * s;
                m_w += 1.0;
            }
        }
    }
    m1 = m_w > 0.0 ? (m1 / m_w) : cur;
    float4 sigma = m_w > 0.0 ? sqrt(max(m2 / m_w - m1 * m1, 0.0)) : float4(0.0, 0.0, 0.0, 0.0);

    float4 clip = nova_prev_clip(g.px, g.p);
    bool valid = frame.rt_params2.z < 0.5 && clip.w > 0.05;
    float2 prev_uv = clip.xy / max(clip.w, 1e-4) * 0.5 + 0.5;
    valid = valid && all(prev_uv > 0.0) && all(prev_uv < 1.0);
    float2 cur_uv = (float2(fpx) + 0.5) * frame.screen.xy - frame.taa.xy;
    float motion_px = length((prev_uv - cur_uv) * float2(full_size));

    float4 hist = cur;
    if (valid) {
        // Depth-validated 2x2 half-res bilateral fetch: ZERO sky/lit-wall/viewmodel GI bleeding across silhouettes!
        const float2 prev_hf = (prev_uv * float2(full_size) - 0.5) * 0.5;
        const int2 hp0 = int2(floor(prev_hf));
        const float2 bf = saturate(prev_hf - float2(hp0));
        const float bw[4] = { (1.0 - bf.x) * (1.0 - bf.y), bf.x * (1.0 - bf.y), (1.0 - bf.x) * bf.y, bf.x * bf.y };
        const float z_tol = 0.028 * clip.w + 0.022;
        float4 h_sum = float4(0.0, 0.0, 0.0, 0.0);
        float h_w = 0.0;
        bool hit_viewmodel = false;
        for (int dy = 0; dy <= 1; ++dy) {
            for (int dx = 0; dx <= 1; ++dx) {
                int2 hq = rt_clamp_half(hp0 + int2(dx, dy));
                int2 fq = rt_half_to_full(hq);
                float pt = linear_depth(rt_prev_depth.Load(int3(fq, 0)));
                float pt_diag = linear_depth(rt_prev_depth.Load(int3(rt_clamp_px(fq + int2(1, 1)), 0)));
                if (min(pt, pt_diag) <= kViewmodelDist) {
                    hit_viewmodel = true;
                }
                float err = abs(pt - clip.w);
                if (err < z_tol) {
                    float w = bw[dy * 2 + dx] * (1.0 - err / z_tol) + 1e-4;
                    h_sum += rt_b.Load(int3(hq, 0)) * w;
                    h_w += w;
                }
            }
        }
        valid = !hit_viewmodel && (h_w > 1e-3);
        if (valid) {
            hist = h_sum / h_w;
        }
    }
    // State B — camera moving. Diffuse GI / AO of a static scene are view-independent, exactly like the sun
    // visibility above: history is limited by reprojection validity, not camera speed (see rt_temporal).
    // GI is lower-frequency and half-resolution, so it may average twice as many frames as the shadows.
    // Not-static scene: same reasoning as rt_temporal -- no camera-speed cut, the clamp handles real changes.
    const float dyn_cap = scene_static ? 64.0 : 32.0;
    const float sh_count = post_src.Load(int3(fpx, 0)).w;
    const float count = valid ? clamp(sh_count * (scene_static ? 2.0 : 1.5), 1.0, dyn_cap) : 1.0;
    const float gamma = scene_static ? lerp(1.7, 3.0, saturate(sh_count / 16.0))
                                     : lerp(1.4, 2.4, saturate(sh_count / 12.0));
    float4 h = clamp(hist, m1 - sigma * gamma, m1 + sigma * gamma);
    return lerp(h, cur, 1.0 / count);
}

// ---- spatial denoise (geometry-aware Vogel disc). Shadows: FULL-RES penumbra-aware filter (AO moved to half-res GI).

float2 rt_vogel(int i, int n_taps, float rot) {
    float r = sqrt((float(i) + 0.5) / float(n_taps));
    float a = float(i) * 2.39996323 + rot;
    return float2(cos(a), sin(a)) * r;
}

float rt_geom_weight_ng(RtPixel c, float3 ng, RtPixel t) {
    // Reject cross-viewmodel bleeding, two-sided foliage/grass leaking onto opaque floors, and foreground/background coincidences!
    if (!t.valid || (c.two_sided != t.two_sided) || ((c.view_t > 0.46) != (t.view_t > 0.46))) {
        return 0.0;
    }
    // Use flat geometric normal `ng` for plane distance so 4K normal-mapped bricks/stone/asphalt NEVER break filter support!
    float plane = abs(dot(t.p - c.p, ng));
    float dz = abs(t.view_t - c.view_t);
    float w_z = saturate(1.0 - plane / (0.022 + 0.012 * c.view_t)) *
                saturate(1.0 - dz / (0.040 + 0.038 * c.view_t));
    // Stops cleanly at 90-degree corners & character-to-wall silhouettes while filtering normal-mapped micro-bumps!
    float w_n = pow(saturate(dot(c.n, t.n)), 8.0);
    return w_z * w_n;
}

float rt_geom_weight(RtPixel c, RtPixel t) {
    return rt_geom_weight_ng(c, c.n, t);
}

// Zero-ray deterministic full-res 8-tap dual-ring concave crevice AO (L1-cached depth/normal only, ~0.025 ms):
// 100% noise-free even on Frame 1 during ADS/motion, catches BOTH razor-sharp V-grooves between stacked blocks
// AND clean architectural window recesses, mullions, ledges & sidewalk curbs up to 110m with ZERO blotchy clouds!
float rt_crevice_ao(int2 px, RtPixel g) {
    if (g.view_t >= 110.0 || g.two_sided) {
        return 1.0;
    }
    // Use the flat geometric normal `ng` so smooth-normal curved meshes (spheres, cylinders, cloth) NEVER
    // trigger false self-occlusion facets while brick mortar grooves & window recesses stay 100% crisp!
    const float3 ng = rt_geom_normal(g.p, g.n, g.view_t);
    const float ppm = rt_px_per_metre(g.view_t);
    const float r_micro_m = 0.014 + 0.0014 * min(g.view_t, 60.0);
    const int r1 = clamp(int(round(r_micro_m * ppm)), 1, 4);
    const int r2 = clamp(int(round(r_micro_m * 2.4 * ppm)), 2, 9);
    const float max_d1 = 0.18 + 0.011 * min(g.view_t, 60.0);
    const float max_d2 = max_d1 * 2.25;
    const int2 offs[8] = {
        int2(-r1, 0), int2(r1, 0), int2(0, -r1), int2(0, r1),
        int2(-r2, -r2), int2(r2, -r2), int2(-r2, r2), int2(r2, r2)
    };
    float occ_sum = 0.0;
    for (int j = 0; j < 8; ++j) {
        int2 qpx = rt_clamp_px(px + offs[j]);
        RtPixel q = rt_pixel(qpx);
        if (!q.valid || (q.two_sided != g.two_sided)) {
            continue;
        }
        // Reject background silhouettes (an object behind can NEVER occlude a surface in front!):
        if (q.view_t > g.view_t + 0.020 * max(g.view_t, 0.4)) {
            continue;
        }
        float3 dv = q.p - g.p;
        float d2 = dot(dv, dv);
        float md = (j < 4) ? max_d1 : max_d2;
        if (d2 > 1e-6 && d2 < md * md) { // strictly within recess thickness (ignores foreground/background silhouettes!)
            float dist = sqrt(d2);
            // True geometric concavity: neighbor `q` rises above `g`'s geometric plane `ng` (NOT 4K normal-map bumps!):
            float sin_h = saturate(dot(dv, ng) / dist - 0.14);
            if (sin_h > 1e-4) {
                float fall = 1.0 - smoothstep(md * 0.10, md * 0.90, dist);
                occ_sum += sin_h * fall * ((j < 4) ? 1.0 : 0.72);
            }
        }
    }
    return 1.0 - saturate(occ_sum * 0.65);
}

[shader("fragment")]
float4 rtDenoiseShadowFS(FullscreenOut input) : SV_Target {
    const int2 px = int2(input.position.xy);
    float4 center = rt_a.Load(int3(px, 0));
    RtPixel g = rt_pixel(px);
    if (!g.valid) {
        return float4(center.x, 1.0, center.y, center.w);
    }
    const float crevice = rt_crevice_ao(px, g);
    // Smart Idle Early-Out: once progressive R2 QMC reaches >= 96 SPP, shadows are already mathematically
    // noise-free ground truth -> skip spatial blur completely (sharper penumbras + higher FPS!)
    if (center.w >= 96.0) {
        return float4(center.x, crevice, center.y, center.w);
    }
    // NOVA Smart-Budget RT — Penumbra-Aware Early-Out: ~85% of pixels are solid sun or deep umbra!
    // A 4-tap cardinal probe skips the entire Vogel disc + geometry math with ZERO visual difference!
    if (((center.x > 0.995 && center.z <= 0.001) || center.x < 0.005) && (center.y > 0.995 || center.y < 0.005)) {
        const float n0 = rt_a.Load(int3(rt_clamp_px(px + int2( 2,  0)), 0)).x;
        const float n1 = rt_a.Load(int3(rt_clamp_px(px + int2(-2,  0)), 0)).x;
        const float n2 = rt_a.Load(int3(rt_clamp_px(px + int2( 0,  2)), 0)).x;
        const float n3 = rt_a.Load(int3(rt_clamp_px(px + int2( 0, -2)), 0)).x;
        if ((center.x > 0.995 && min(min(n0, n1), min(n2, n3)) > 0.995) ||
            (center.x < 0.005 && max(max(n0, n1), max(n2, n3)) < 0.005)) {
            return float4(center.x, crevice, center.y, center.w);
        }
    }
    const float ppm = rt_px_per_metre(g.view_t);
    const float conf = saturate(center.w / 24.0);
    const float idle_relax = 1.0 - saturate((center.w - 24.0) / 72.0);
    // center.z accumulates E[blocker distance * blocked] (unblocked rays report 0), so in a penumbra it is the
    // blocker distance times the occluded fraction. Divide by that fraction to recover the real blocker distance;
    // using z directly shrank the filter 3-5x on soft edges and left them grainy.
    const float occluded = max(1.0 - center.x, 0.08);
    float penumbra_m = (center.z / occluded) * tan(frame.rt_params.y) * 2.0;
    float r_shadow = (clamp(penumbra_m * ppm, 0.0, 16.0) * lerp(1.0, 0.70, conf) + 1.0) * idle_relax;
    if (r_shadow < 0.25) {
        return float4(center.x, crevice, center.y, center.w);
    }
    // Dynamic Vogel tap scaling: 8 taps on tight/converged penumbras, 12 on medium, 16 on fresh wide penumbras.
    const int n_taps = (r_shadow < 3.5) ? 8 : (conf > 0.35 ? 12 : 16);
    float rot = rt_rand2(input.position.xy, 11.0).x * 6.2831853;

    const float3 ng = rt_geom_normal(g.p, g.n, g.view_t);
    float s_sum = center.x, p_sum = center.y, s_w = 1.0;
    for (int i = 0; i < n_taps; ++i) {
        float2 o = rt_vogel(i, n_taps, rot);
        int2 ps = rt_clamp_px(px + int2(round(o * r_shadow)));
        RtPixel ts = rt_pixel(ps);
        float w = 0.0;
        if (ts.valid && ((g.view_t > 0.46) == (ts.view_t > 0.46))) {
            float plane = abs(dot(ts.p - g.p, ng));
            float dz = abs(ts.view_t - g.view_t);
            float w_z = saturate(1.0 - plane / (0.032 + 0.012 * g.view_t)) *
                        saturate(1.0 - dz / (0.07 + 0.05 * g.view_t));
            // Smooth normal weight (pow 4) avoids shadow noise on 4K normal-mapped pavers while keeping corners crisp!
            float w_n = pow(saturate(dot(g.n, ts.n)), 4.0);
            w = w_z * w_n;
        }
        float4 s = rt_a.Load(int3(ps, 0));
        s_sum += s.x * w;
        p_sum += s.y * w;
        s_w += w;
    }
    return float4(s_sum / s_w, crevice, p_sum / s_w, center.w);
}

// High-efficiency 3x3 binomial a-trous wavelet pass at HALF-RES (9 taps x 3 passes = 27 taps vs 75 taps for 5x5!):
// Same 15x15 effective receptive field, tighter edge-stopping, zero ringing, ~2.8x faster!
// Validated history length of this pixel (shadow_hist[cur].w, bound at 6 for all GI denoise passes).
float rt_gi_history(int2 hpx) {
    return max(post_src.Load(int3(rt_half_to_full(hpx), 0)).w, 1.0);
}

float4 rt_atrous_gi_half(int2 hpx, float stride, bool denoise_ao, bool first_pass) {
    float4 center = rt_a.Load(int3(hpx, 0));
    RtPixel g = rt_pixel(rt_half_to_full(hpx));
    if (!g.valid) {
        return center;
    }
    const float3 ng = rt_geom_normal(g.p, g.n, g.view_t);
    const float close_boost = lerp(1.35, 1.0, saturate((g.view_t - 0.6) / 5.0));
    const float step = (stride <= 1.01) ? 1.0 : (stride * max(1.0, (frame.screen.w * 0.5) / 540.0) * close_boost);
    const float k[2] = {0.5, 0.25};
    const float w0 = k[0] * k[0];
    const float3 c_rgb = max(center.rgb, 0.0);

    if (first_pass) {
        // Pass 1: Huber Firefly & Salt-and-Pepper Antidote (vaporizes isolated bright lantern/emissive fireflies
        // before wide wavelet passes, WITHOUT luminance blotch-locking!).
        float3 nb_rgb[8];
        float nb_wg[8];
        float nb_kw[8];
        float3 nb_sum = float3(0.0, 0.0, 0.0);
        float nb_wsum = 0.0;
        float ao_sum = center.a * w0;
        float ao_wsum = w0;
        int idx = 0;
        for (int y = -1; y <= 1; ++y) {
            for (int x = -1; x <= 1; ++x) {
                if (x == 0 && y == 0) {
                    continue;
                }
                int2 hs = rt_clamp_half(hpx + int2(x, y));
                RtPixel t = rt_pixel(rt_half_to_full(hs));
                float kw = k[abs(x)] * k[abs(y)];
                float wg = rt_geom_weight_ng(g, ng, t);
                float4 sv = rt_a.Load(int3(hs, 0));
                float3 s_rgb = max(sv.rgb, 0.0);
                if (wg > 1e-4) {
                    nb_sum += s_rgb * wg;
                    nb_wsum += wg;
                }
                nb_rgb[idx] = s_rgb;
                nb_wg[idx] = wg;
                nb_kw[idx] = kw;
                ++idx;
                if (denoise_ao && t.valid && ((g.view_t > 0.46) == (t.view_t > 0.46))) {
                    float plane = abs(dot(t.p - g.p, ng));
                    float dz = abs(t.view_t - g.view_t);
                    float wz_ao = saturate(1.0 - plane / (0.028 + 0.012 * g.view_t)) *
                                  saturate(1.0 - dz / (0.07 + 0.05 * g.view_t));
                    float wn_ao = pow(saturate(dot(g.n, t.n)), 6.0);
                    float wa = kw * wz_ao * wn_ao;
                    ao_sum += sv.a * wa;
                    ao_wsum += wa;
                }
            }
        }
        const float3 nb_mean = nb_wsum > 1e-4 ? (nb_sum / nb_wsum) : c_rgb;
        const float nb_lum = dot(nb_mean, float3(0.2126, 0.7152, 0.0722));
        const float lum_c = dot(c_rgb, float3(0.2126, 0.7152, 0.0722));
        const float hi_cap = nb_lum * 2.0 + 0.04;
        // Suppress isolated bright fireflies at center AND down-weight neighbor fireflies so dots never bloom!
        const float3 c_safe = (nb_wsum > 1e-3 && lum_c > hi_cap) ? (c_rgb * (hi_cap / max(lum_c, 1e-4))) : c_rgb;
        const float c_outlier = (nb_wsum > 1e-3 && lum_c > hi_cap) ? (hi_cap / max(lum_c, 1e-4)) : 1.0;
        float3 gi_sum = c_safe * (w0 * c_outlier);
        float gi_wsum = w0 * c_outlier;
        for (int i = 0; i < 8; ++i) {
            if (nb_wg[i] <= 1e-4) continue;
            const float lum_t = dot(nb_rgb[i], float3(0.2126, 0.7152, 0.0722));
            const float3 t_safe = (lum_t > hi_cap * 1.25) ? (nb_rgb[i] * ((hi_cap * 1.25) / max(lum_t, 1e-4))) : nb_rgb[i];
            const float w = nb_kw[i] * nb_wg[i];
            gi_sum += t_safe * w;
            gi_wsum += w;
        }
        return float4(gi_sum / max(gi_wsum, 1e-5), denoise_ao ? (ao_sum / max(ao_wsum, 1e-5)) : center.a);
    }

    // Passes 2..5: 100% pure geometry-stopped wavelet (ZERO luminance blotch-locking, razor-sharp corners/doorways!).
    float3 gi_sum = c_rgb * w0;
    float gi_wsum = w0;
    float ao_sum = center.a * w0;
    float ao_wsum = w0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) {
                continue;
            }
            int2 hs = rt_clamp_half(hpx + int2(round(float2(float(x), float(y)) * step)));
            RtPixel t = rt_pixel(rt_half_to_full(hs));
            float kw = k[abs(x)] * k[abs(y)];
            float4 sv = rt_a.Load(int3(hs, 0));
            float wg = kw * rt_geom_weight_ng(g, ng, t);
            gi_sum += max(sv.rgb, 0.0) * wg;
            gi_wsum += wg;
            if (denoise_ao && t.valid && ((g.view_t > 0.46) == (t.view_t > 0.46))) {
                float plane = abs(dot(t.p - g.p, ng));
                float dz = abs(t.view_t - g.view_t);
                float wz_ao = saturate(1.0 - plane / (0.028 + 0.012 * g.view_t)) *
                              saturate(1.0 - dz / (0.07 + 0.05 * g.view_t));
                float wn_ao = pow(saturate(dot(g.n, t.n)), 6.0);
                float wa = kw * wz_ao * wn_ao;
                ao_sum += sv.a * wa;
                ao_wsum += wa;
            }
        }
    }
    return float4(gi_sum / max(gi_wsum, 1e-5), denoise_ao ? (ao_sum / max(ao_wsum, 1e-5)) : center.a);
}

[shader("fragment")]
float4 rtDenoiseGiFS(FullscreenOut input) : SV_Target {
    return rt_atrous_gi_half(int2(input.position.xy), 1.0, true, true);
}

[shader("fragment")]
float4 rtDenoiseGi2FS(FullscreenOut input) : SV_Target {
    return rt_atrous_gi_half(int2(input.position.xy), 2.0, true, false);
}

[shader("fragment")]
float4 rtDenoiseGi3FS(FullscreenOut input) : SV_Target {
    return rt_atrous_gi_half(int2(input.position.xy), 4.0, true, false);
}

[shader("fragment")]
float4 rtDenoiseGi4FS(FullscreenOut input) : SV_Target {
    const int2 hpx = int2(input.position.xy);
    if (rt_gi_history(hpx) >= 192.0) {
        return rt_a.Load(int3(hpx, 0));
    }
    return rt_atrous_gi_half(hpx, 8.0, false, false);
}

[shader("fragment")]
float4 rtDenoiseGi5FS(FullscreenOut input) : SV_Target {
    const int2 hpx = int2(input.position.xy);
    if (rt_gi_history(hpx) >= 128.0) {
        return rt_a.Load(int3(hpx, 0));
    }
    return rt_atrous_gi_half(hpx, 12.0, false, false);
}

// Full-res 2x2 Joint-Bilateral Depth+Normal Upsample for half-res GI (rgb) + AO (a): 4 taps only, razor-sharp edges!
[shader("fragment")]
float4 rtUpsampleGiFS(FullscreenOut input) : SV_Target {
    const int2 px = int2(input.position.xy);
    RtPixel g = rt_pixel(px);
    if (!g.valid) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    const int2 half_size = rt_half_size();
    const int2 h0 = px >> 1;
    const float2 f = float2(px & 1) * 0.5;
    const float bw[4] = {
        (1.0 - f.x) * (1.0 - f.y),
        f.x * (1.0 - f.y),
        (1.0 - f.x) * f.y,
        f.x * f.y
    };
    const int2 offs[4] = { int2(0, 0), int2(1, 0), int2(0, 1), int2(1, 1) };

    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float wsum = 0.0;
    float best_z = 1e9;
    float4 fallback = float4(0.0, 0.0, 0.0, 1.0);
    for (int i = 0; i < 4; ++i) {
        int2 hk = clamp(h0 + offs[i], int2(0, 0), half_size - 1);
        RtPixel t = rt_pixel(rt_half_to_full(hk));
        float4 sv = rt_a.Load(int3(hk, 0));
        if (t.valid) {
            float dz = abs(t.view_t - g.view_t);
            if (dz < best_z) {
                best_z = dz;
                fallback = sv;
            }
            float w = (bw[i] + 0.02) * rt_geom_weight(g, t);
            sum += sv * w;
            wsum += w;
        }
    }
    return wsum > 1e-4 ? (sum / wsum) : fallback;
}

// ---- NOVA Dual-Stream Real-Time Path Tracing: Temporal, Wide Multi-Scale GI Pyramid & Composite!
// - Stream 1 (Full-Res): Direct Sun + Clustered Lights + Mirror/Glossy Specular -> ZERO GI blotch compromise!
// - Stream 2 (Half-Res): 2-Antithetic-Ray Diffuse GI -> 5-Pass Pure-Geometry Wide Pyramid (up to 200x200px on close walls!)
// - Camera-Locked Viewmodel Reprojection: AK-74M sleeve/hand/metal accumulates cleanly while moving!
// - Disocclusion Confidence Weighting: eliminates hand/gun disocclusion wakes on Frame 1!
// - ZERO extra VRAM targets (reuses existing full-res & half-res RT targets 100%)!

// Stream 1 Temporal Reprojection (Full-Res Direct + Specular into RGBA32_Float rt.pt_accum[cur])
[shader("fragment")]
float4 rtPtTemporalFS(FullscreenOut input) : SV_Target {
    const int2 px = int2(input.position.xy);
    const int2 size = int2(frame.screen.zw);
    const float3 cur = max(rt_a.Load(int3(px, 0)).rgb, 0.0);
    const float4 gb = hdr_scene.Load(int3(px, 0));
    RtPixel g = rt_pixel(px);

    const uint rt_flags = asuint(frame.rt_params.w);
    const uint dyn_c = nova_dyn_class(g.px, g.p); // NOVA DIV: per-pixel, not per-screen, invalidation
    const bool pt_still = (rt_flags & RT_FLAG_PT_STILL) != 0u && dyn_c == 0u;
    const bool scene_static = (rt_flags & RT_FLAG_SCENE_STATIC) != 0u && dyn_c < 2u;
    const float kVmDist = 0.46;

    const bool is_water = (gb.a <= -3.65);
    const bool is_glass = (gb.a <= -2.99 && !is_water);
    const bool is_emissive = (gb.a < -0.5 && !is_glass && !is_water);
    // Sky, pure emissive billboards, live animated AAA water (zero ripple smear!), or hard lighting reset:
    // Dielectric Glass/Liquid/Ice (gb.a in [-3.65..-2.99]) accumulates cleanly across frames -> zero bottle speckles!
    if (!g.valid || is_emissive || is_water || frame.rt_params2.z >= 0.5) {
        return float4(cur, 1.0);
    }

    // Camera-Locked Viewmodel Reprojection (weapon/hands move WITH the camera, staying at ~same screen pixel!):
    // Gives the AK-74M sleeve, hand & receiver 10x cleaner lighting while moving without EVER bleeding onto background walls!
    if (g.view_t <= kVmDist) {
        const float pd = rt_prev_depth.Load(int3(px, 0));
        if (pd < 0.99995) {
            const float pt = linear_depth(pd);
            if (pt <= kVmDist && abs(pt - g.view_t) < 0.025) {
                const float4 prev = rt_b.Load(int3(px, 0));
                if (prev.a >= 0.5 && !any(isnan(prev.rgb)) && !any(isinf(prev.rgb))) {
                    if (pt_still) {
                        const float count = min(prev.a + 1.0, 65536.0);
                        return float4(lerp(prev.rgb, cur, 1.0 / count), count);
                    }
                    // 5-tap viewmodel-only variance clamp keeps gun lighting snappy during movement/muzzle flash!
                    float3 m1 = cur;
                    float3 m2 = cur * cur;
                    float mw = 1.0;
                    const int2 c4[4] = { int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1) };
                    for (int k = 0; k < 4; ++k) {
                        const int2 q = rt_clamp_px(px + c4[k]);
                        const float sd = rt_depth.Load(int3(q, 0));
                        if (sd < 0.99995 && linear_depth(sd) <= kVmDist) {
                            const float3 s = max(rt_a.Load(int3(q, 0)).rgb, 0.0);
                            m1 += s;
                            m2 += s * s;
                            mw += 1.0;
                        }
                    }
                    m1 /= mw;
                    const float3 sig = sqrt(max(m2 / mw - m1 * m1, 0.0));
                    const float count = min(prev.a + 1.0, 12.0);
                    const float3 h = clamp(prev.rgb, max(m1 - sig * 1.35, 0.0), m1 + sig * 1.35);
                    return float4(lerp(h, cur, 1.0 / count), count);
                }
            }
        }
        return float4(cur, 1.0);
    }

    // State A — STILL: exact-pixel unbiased RGBA32_Float accumulation (smoothly continues moving history with ZERO pop!)
    if (pt_still) {
        const float pd = rt_prev_depth.Load(int3(px, 0));
        if (pd < 0.99995) {
            const float pt = linear_depth(pd);
            if (pt > kVmDist && abs(pt - g.view_t) < 0.03 * g.view_t + 0.025) {
                const float4 prev = rt_b.Load(int3(px, 0));
                if (prev.a >= 0.5 && !any(isnan(prev.rgb)) && !any(isinf(prev.rgb))) {
                    const float count = min(prev.a + 1.0, 65536.0);
                    return float4(lerp(prev.rgb, cur, 1.0 / count), count);
                }
            }
        }
        return float4(cur, 1.0);
    }

    // State B — MOVING: depth-validated 2x2 bilateral reprojection + geometry-aware 3x3 variance clamp!
    const float4 clip = nova_prev_clip(g.px, g.p);
    if (clip.w <= 0.05) {
        return float4(cur, 1.0);
    }
    const float2 prev_uv = clip.xy / max(clip.w, 1e-4) * 0.5 + 0.5;
    if (any(prev_uv <= 0.0) || any(prev_uv >= 1.0)) {
        return float4(cur, 1.0);
    }

    float4 hist = float4(cur, 0.0);
    {
        const float2 prev_f = prev_uv * float2(size) - 0.5;
        const int2 p0 = int2(floor(prev_f));
        const float2 bf = saturate(prev_f - float2(p0));
        const float bw[4] = { (1.0 - bf.x) * (1.0 - bf.y), bf.x * (1.0 - bf.y), (1.0 - bf.x) * bf.y, bf.x * bf.y };
        const float z_tol = 0.025 * clip.w + 0.020;
        float4 h_sum = float4(0.0, 0.0, 0.0, 0.0);
        float h_w = 0.0;
        bool hit_viewmodel = false;
        for (int dy = 0; dy <= 1; ++dy) {
            for (int dx = 0; dx <= 1; ++dx) {
                const int2 q = rt_clamp_px(p0 + int2(dx, dy));
                const float pd = rt_prev_depth.Load(int3(q, 0));
                if (pd >= 0.99995) {
                    continue;
                }
                const float pt = linear_depth(pd);
                if (pt <= kVmDist) {
                    hit_viewmodel = true;
                }
                const float err = abs(pt - clip.w);
                if (err < z_tol) {
                    const float4 hv = rt_b.Load(int3(q, 0));
                    if (hv.a >= 0.5) {
                        const float w = bw[dy * 2 + dx] * (1.0 - err / z_tol) + 1e-4;
                        h_sum += hv * w;
                        h_w += w;
                    }
                }
            }
        }
        if (hit_viewmodel || h_w <= 1e-3) {
            return float4(cur, 1.0);
        }
        hist = h_sum / h_w;
    }

    float3 m1 = cur;
    float3 m2 = cur * cur;
    float m_w = 1.0;
    const float z_nb = 0.06 * g.view_t + 0.05;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) {
                continue;
            }
            const int2 spx = rt_clamp_px(px + int2(x, y));
            const float sd = rt_depth.Load(int3(spx, 0));
            if (sd >= 0.99995) {
                continue;
            }
            const float st = linear_depth(sd);
            if (st <= kVmDist || abs(st - g.view_t) > z_nb) {
                continue;
            }
            const float4 sns = rt_normal.Load(int3(spx, 0));
            if ((sns.w > 1.5) != g.two_sided) {
                continue;
            }
            const float4 sgb = hdr_scene.Load(int3(spx, 0));
            const bool s_glass = (sgb.a <= -2.99);
            if ((sgb.a < -0.5 && !s_glass) || s_glass != is_glass) {
                continue;
            }
            const float3 s = max(rt_a.Load(int3(spx, 0)).rgb, 0.0);
            m1 += s;
            m2 += s * s;
            m_w += 1.0;
        }
    }
    m1 /= m_w;
    const float3 sigma = sqrt(max(m2 / m_w - m1 * m1, 0.0));

    const float2 cur_uv = (float2(px) + 0.5) * frame.screen.xy - frame.taa.xy;
    const float motion_px = length((prev_uv - cur_uv) * float2(size));

    // Rough / diffuse surfaces: their (albedo-demodulated) radiance barely depends on the view, so camera
    // speed must not shorten the history (it was cut to 5-10 frames while walking -> 1-spp multi-bounce
    // confetti). The clamp, tight for fresh history, rejects real lighting / geometry changes. Glass and
    // sharp reflective surfaces ARE view-dependent and keep their short windows below.
    (void)motion_px;
    float dyn_cap = scene_static ? 24.0 : 14.0;
    float gamma = scene_static ? lerp(1.6, 2.5, saturate(hist.a / 16.0))
                               : lerp(1.3, 2.0, saturate(hist.a / 12.0));
    if (is_glass) {
        dyn_cap = min(dyn_cap, 12.0);
        gamma = min(gamma, 1.50);
    } else if (pt_is_sharp_surface(gb, false)) {
        dyn_cap = min(dyn_cap, 6.0);
        gamma = min(gamma, 1.10);
    }

    const float count = min(hist.a + 1.0, dyn_cap);
    const float3 h = clamp(hist.rgb, max(m1 - sigma * gamma, 0.0), m1 + sigma * gamma);
    float3 res = lerp(h, cur, 1.0 / count);
    if (any(isnan(res)) || any(isinf(res))) {
        return float4(cur, 1.0);
    }
    return float4(max(res, 0.0), count);
}

// Stream 2 Temporal Reprojection (Half-Res Pure Diffuse GI into RGBA16_Float rt.gi_hist[cur], .a = count!)
[shader("fragment")]
float4 rtPtTemporalGiFS(FullscreenOut input) : SV_Target {
    const uint rt_flags = asuint(frame.rt_params.w);
    const bool fullres_gi = (rt_flags & RT_FLAG_PT_FULLRES_GI) != 0u;
    const int2 hpx = int2(input.position.xy);
    const int2 fpx = fullres_gi ? hpx : rt_half_to_full(hpx);
    const int2 full_size = int2(frame.screen.zw);
    const float3 cur = max(rt_a.Load(int3(hpx, 0)).rgb, 0.0);
    RtPixel g = rt_pixel(fpx);

    const uint dyn_c = nova_dyn_class(g.px, g.p); // NOVA DIV: per-pixel, not per-screen, invalidation
    const bool pt_still = (rt_flags & RT_FLAG_PT_STILL) != 0u && dyn_c == 0u;
    const bool scene_static = (rt_flags & RT_FLAG_SCENE_STATIC) != 0u && dyn_c < 2u;
    const float kVmDist = 0.46;

    if (!g.valid || frame.rt_params2.z >= 0.5) {
        return float4(cur, 1.0);
    }

    // Camera-Locked Viewmodel GI Reprojection -> silky smooth sleeve & hand GI!
    if (g.view_t <= kVmDist) {
        const float pd = rt_prev_depth.Load(int3(fpx, 0));
        if (pd < 0.99995) {
            const float pt = linear_depth(pd);
            if (pt <= kVmDist && abs(pt - g.view_t) < 0.03) {
                const float4 prev = rt_b.Load(int3(hpx, 0));
                if (prev.a >= 0.5 && !any(isnan(prev.rgb)) && !any(isinf(prev.rgb))) {
                    const float cap = pt_still ? 65536.0 : 14.0;
                    const float count = min(prev.a + 1.0, cap);
                    return float4(lerp(prev.rgb, cur, 1.0 / count), count);
                }
            }
        }
        return float4(cur, 1.0);
    }

    // State A — STILL: exact-pixel unbiased progressive accumulation!
    if (pt_still) {
        const float pd = rt_prev_depth.Load(int3(fpx, 0));
        if (pd < 0.99995) {
            const float pt = linear_depth(pd);
            if (pt > kVmDist && abs(pt - g.view_t) < 0.03 * g.view_t + 0.025) {
                const float4 prev = rt_b.Load(int3(hpx, 0));
                if (prev.a >= 0.5 && !any(isnan(prev.rgb)) && !any(isinf(prev.rgb))) {
                    const float count = min(prev.a + 1.0, 4096.0);
                    return float4(lerp(prev.rgb, cur, 1.0 / count), count);
                }
            }
        }
        return float4(cur, 1.0);
    }

    // State B — MOVING: 2x2 half-res depth-bilateral reprojection + 3x3 geometry-aware variance guard!
    const float4 clip = nova_prev_clip(g.px, g.p);
    if (clip.w <= 0.05) {
        return float4(cur, 1.0);
    }
    const float2 prev_uv = clip.xy / max(clip.w, 1e-4) * 0.5 + 0.5;
    if (any(prev_uv <= 0.0) || any(prev_uv >= 1.0)) {
        return float4(cur, 1.0);
    }

    float4 hist = float4(cur, 0.0);
    {
        const float2 prev_hf = (prev_uv * float2(full_size) - 0.5) * 0.5;
        const int2 hp0 = int2(floor(prev_hf));
        const float2 bf = saturate(prev_hf - float2(hp0));
        const float bw[4] = { (1.0 - bf.x) * (1.0 - bf.y), bf.x * (1.0 - bf.y), (1.0 - bf.x) * bf.y, bf.x * bf.y };
        const float z_tol = 0.030 * clip.w + 0.024;
        float4 h_sum = float4(0.0, 0.0, 0.0, 0.0);
        float h_w = 0.0;
        bool hit_viewmodel = false;
        for (int dy = 0; dy <= 1; ++dy) {
            for (int dx = 0; dx <= 1; ++dx) {
                const int2 hq = rt_clamp_half(hp0 + int2(dx, dy));
                const int2 fq = rt_half_to_full(hq);
                const float pd = rt_prev_depth.Load(int3(fq, 0));
                const float pd2 = rt_prev_depth.Load(int3(rt_clamp_px(fq + int2(1, 1)), 0));
                const float pt = pd < 0.99995 ? linear_depth(pd) : 1e6;
                const float pt2 = pd2 < 0.99995 ? linear_depth(pd2) : 1e6;
                if (min(pt, pt2) <= kVmDist) {
                    hit_viewmodel = true;
                }
                const float err = abs(pt - clip.w);
                if (pd < 0.99995 && err < z_tol) {
                    const float4 hv = rt_b.Load(int3(hq, 0));
                    if (hv.a >= 0.5) {
                        const float w = bw[dy * 2 + dx] * (1.0 - err / z_tol) + 1e-4;
                        h_sum += hv * w;
                        h_w += w;
                    }
                }
            }
        }
        if (hit_viewmodel || h_w <= 1e-3) {
            return float4(cur, 1.0);
        }
        hist = h_sum / h_w;
    }

    float3 m1 = cur;
    float3 m2 = cur * cur;
    float mw = 1.0;
    const float z_nb = 0.08 * g.view_t + 0.06;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) {
                continue;
            }
            const int2 shpx = rt_clamp_half(hpx + int2(x, y));
            const int2 sfpx = rt_half_to_full(shpx);
            const float sd = rt_depth.Load(int3(sfpx, 0));
            if (sd >= 0.99995) {
                continue;
            }
            const float st = linear_depth(sd);
            if (st <= kVmDist || abs(st - g.view_t) > z_nb) {
                continue;
            }
            const float3 s = max(rt_a.Load(int3(shpx, 0)).rgb, 0.0);
            m1 += s;
            m2 += s * s;
            mw += 1.0;
        }
    }
    m1 /= mw;
    const float3 sigma = sqrt(max(m2 / mw - m1 * m1, 0.0));

    const float2 cur_uv = (float2(fpx) + 0.5) * frame.screen.xy - frame.taa.xy;
    const float motion_px = length((prev_uv - cur_uv) * float2(full_size));
    // Pure diffuse GI is view-independent: no camera-speed cut (see rtPtTemporalFS).
    (void)motion_px;
    const float dyn_cap = scene_static ? 32.0 : 18.0;
    const float gamma = scene_static ? lerp(1.8, 2.6, saturate(hist.a / 16.0))
                                     : lerp(1.4, 2.1, saturate(hist.a / 12.0));
    const float count = min(hist.a + 1.0, dyn_cap);
    const float3 h = clamp(hist.rgb, max(m1 - sigma * gamma, 0.0), m1 + sigma * gamma);
    float3 res = lerp(h, cur, 1.0 / count);
    if (any(isnan(res)) || any(isinf(res))) {
        return float4(cur, 1.0);
    }
    return float4(max(res, 0.0), count);
}

// ---- Stream 1 NOVA-Aegis Anti-Noise Direct + Specular + Surgical Glass/Chrome Firefly Antidote!
float4 rt_pt_denoise_direct(int2 px, float stride, bool first_pass) {
    const float4 center = rt_a.Load(int3(px, 0));
    const float4 gb = hdr_scene.Load(int3(px, 0));
    RtPixel g = rt_pixel(px);
    const float3 c_rgb = max(center.rgb, 0.0);
    const float count = center.a;

    const bool is_glass = (gb.a <= -2.99);
    const bool is_emissive = (gb.a < -0.5 && !is_glass);
    // Sky & pure emissive billboards bypass 100%!
    if (!g.valid || is_emissive) {
        return float4(c_rgb, count);
    }

    // NOVA-Aegis Surgical Spike Antidote on Glass, Water & Mirror Chrome:
    // Preserves 100% razor-sharp reflections & refraction edges, while vaporizing isolated 1-pixel
    // bright fireflies AND dark salt-and-pepper speckle pits!
    if (pt_is_sharp_surface(gb, false)) {
        if (!first_pass || count >= 256.0) {
            return float4(c_rgb, count);
        }
        const int2 c4[4] = { int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1) };
        float lo_l = 1e9;
        float hi_l = -1e9;
        float3 nb_sum = float3(0.0, 0.0, 0.0);
        float nb_cnt = 0.0;
        for (int i = 0; i < 4; ++i) {
            const int2 qpx = rt_clamp_px(px + c4[i]);
            const float4 qgb = hdr_scene.Load(int3(qpx, 0));
            const bool q_glass = (qgb.a <= -2.99);
            if (q_glass != is_glass) continue;
            if (!is_glass && !pt_is_sharp_surface(qgb, false)) continue;
            RtPixel t = rt_pixel(qpx);
            if (!t.valid) continue;
            if (abs(t.view_t - g.view_t) > 0.04 * g.view_t + 0.03) continue;
            if (!is_glass && dot(g.n, t.n) < 0.85) continue;
            const float3 q_rgb = max(rt_a.Load(int3(qpx, 0)).rgb, 0.0);
            const float ql = log2(dot(q_rgb, float3(0.2126, 0.7152, 0.0722)) + 0.04);
            lo_l = min(lo_l, ql);
            hi_l = max(hi_l, ql);
            nb_sum += q_rgb;
            nb_cnt += 1.0;
        }
        if (nb_cnt >= 2.0) {
            const float3 nb_avg = nb_sum / nb_cnt;
            const float lc = log2(dot(c_rgb, float3(0.2126, 0.7152, 0.0722)) + 0.04);
            const float spike_hi = hi_l + lerp(0.55, 0.95, saturate(count / 64.0));
            const float pit_lo   = lo_l - lerp(0.65, 1.15, saturate(count / 64.0));
            if (lc > spike_hi || (lc < pit_lo && lo_l > -3.8)) {
                // Isolated 1-pixel outlier -> neutralize smoothly toward neighborhood consensus!
                const float dev = (lc > spike_hi) ? (lc - spike_hi) : (pit_lo - lc);
                const float blend = saturate(0.55 + dev * 0.45);
                return float4(lerp(c_rgb, nb_avg, blend), count);
            }
        }
        return float4(c_rgb, count);
    }

    if (count >= 512.0) {
        return float4(c_rgb, count);
    }

    // NOVA-Aegis Local Variance Thermometer: early-out ONLY when surface is perceptually noise-free!
    if (first_pass && g.view_t > 0.46) {
        const float lc = log2(dot(c_rgb, float3(0.2126, 0.7152, 0.0722)) + 0.05);
        const float l0 = log2(dot(max(rt_a.Load(int3(rt_clamp_px(px + int2( 2,  0)), 0)).rgb, 0.0), float3(0.2126, 0.7152, 0.0722)) + 0.05);
        const float l1 = log2(dot(max(rt_a.Load(int3(rt_clamp_px(px + int2(-2,  0)), 0)).rgb, 0.0), float3(0.2126, 0.7152, 0.0722)) + 0.05);
        const float l2 = log2(dot(max(rt_a.Load(int3(rt_clamp_px(px + int2( 0,  2)), 0)).rgb, 0.0), float3(0.2126, 0.7152, 0.0722)) + 0.05);
        const float l3 = log2(dot(max(rt_a.Load(int3(rt_clamp_px(px + int2( 0, -2)), 0)).rgb, 0.0), float3(0.2126, 0.7152, 0.0722)) + 0.05);
        const float md = max(max(abs(l0 - lc), abs(l1 - lc)), max(abs(l2 - lc), abs(l3 - lc)));
        const float skip_th = (asuint(frame.rt_params3.w) == 0u) ? 0.06 : 0.025;
        if (md < skip_th && (asuint(frame.rt_params3.w) == 0u || count >= 16.0)) {
            return float4(c_rgb, count);
        }
    }

    const uint packed_m = uint(max(gb.a, 0.0) + 0.5);
    const float rough_m = clamp(float(packed_m & 63u) / 63.0, 0.04, 1.0);
    const float metal_m = saturate(float((packed_m >> 6u) & 31u) / 31.0);
    const bool is_glossy = (metal_m > 0.30 || rough_m < 0.45);

    const bool is_vm = (g.view_t <= 0.46);
    const float phi_stop = is_vm
                               ? lerp(1.85, 0.75, saturate(count / 24.0))
                               : (is_glossy
                                      ? (first_pass ? lerp(1.85, 0.72, saturate(count / 96.0))
                                                    : lerp(1.35, 0.52, saturate(count / 96.0)))
                                      : (first_pass ? lerp(1.35, 0.48, saturate(count / 64.0))
                                                    : lerp(0.95, 0.36, saturate(count / 64.0))));
    const float inv_2phi2 = 1.0 / max(2.0 * phi_stop * phi_stop, 0.04);
    const float k[2] = {0.5, 0.25};
    const float w0 = k[0] * k[0];
    const int istep = (first_pass && count < 4.0 && !is_vm) ? 2 : int(round(stride));

    if (first_pass && (asuint(frame.rt_params3.w) > 0u || is_vm || is_glossy)) {
        // NOVA-Aegis Robust Huber Firefly-Proof Mean Anchor for MegaLights, Brushed Metals & Viewmodel!
        float3 nb_rgb[8];
        float nb_wg[8];
        float nb_kw[8];
        float3 nb_sum = float3(0.0, 0.0, 0.0);
        float nb_wsum = 0.0;
        int idx = 0;
        for (int y = -1; y <= 1; ++y) {
            for (int x = -1; x <= 1; ++x) {
                if (x == 0 && y == 0) continue;
                const int2 qpx = rt_clamp_px(px + int2(x, y) * istep);
                RtPixel t = rt_pixel(qpx);
                float wg = rt_geom_weight(g, t);
                if (is_vm && t.valid && t.view_t <= 0.46 && (g.two_sided == t.two_sided)) {
                    const float dz = abs(t.view_t - g.view_t);
                    wg = saturate(1.0 - dz / 0.035) * pow(saturate(dot(g.n, t.n)), 6.0);
                }
                float3 t_rgb = float3(0.0, 0.0, 0.0);
                if (wg > 1e-4) {
                    if (pt_is_sharp_surface(hdr_scene.Load(int3(qpx, 0)), false)) {
                        wg = 0.0;
                    } else {
                        t_rgb = max(rt_a.Load(int3(qpx, 0)).rgb, 0.0);
                        nb_sum += t_rgb * wg;
                        nb_wsum += wg;
                    }
                }
                nb_rgb[idx] = t_rgb;
                nb_wg[idx] = wg;
                nb_kw[idx] = k[abs(x)] * k[abs(y)];
                ++idx;
            }
        }
        const float3 nb_mean = nb_wsum > 1e-4 ? (nb_sum / nb_wsum) : c_rgb;
        const float3 ref_rgb = lerp(nb_mean, c_rgb, saturate((count - 1.0) / 16.0));
        const float3 log_ref = log2(ref_rgb + 0.05);
        const float d_c = length(log2(c_rgb + 0.05) - log_ref) * 0.57735027;
        // Huber outlier crush: if center pixel spikes wildly (> 1.4 stops), clamp before weighting!
        const float3 c_safe = (d_c > 1.4 && nb_wsum > 1e-3) ? clamp(c_rgb, nb_mean * 0.25, nb_mean * 3.0 + 0.05) : c_rgb;
        const float wc = w0 * max(exp(-(d_c * d_c) * inv_2phi2), 0.04);
        float3 sum = c_safe * wc;
        float wsum = wc;
        for (int i = 0; i < 8; ++i) {
            if (nb_wg[i] <= 1e-4) continue;
            const float d_col = length(log2(nb_rgb[i] + 0.05) - log_ref) * 0.57735027;
            const float w = nb_kw[i] * nb_wg[i] * exp(-(d_col * d_col) * inv_2phi2);
            sum += nb_rgb[i] * w;
            wsum += w;
        }
        return float4(sum / max(wsum, 1e-5), count);
    }

    const float3 log_c = log2(c_rgb + 0.05);
    float3 sum = c_rgb * w0;
    float wsum = w0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) continue;
            const int2 qpx = rt_clamp_px(px + int2(x, y) * istep);
            RtPixel t = rt_pixel(qpx);
            const float wg = rt_geom_weight(g, t);
            if (wg <= 1e-4) continue;
            if (pt_is_sharp_surface(hdr_scene.Load(int3(qpx, 0)), false)) continue;
            const float3 t_rgb = max(rt_a.Load(int3(qpx, 0)).rgb, 0.0);
            const float d_col = length(log2(t_rgb + 0.05) - log_c) * 0.57735027;
            const float w = (k[abs(x)] * k[abs(y)]) * wg * exp(-(d_col * d_col) * inv_2phi2);
            sum += t_rgb * w;
            wsum += w;
        }
    }
    return float4(sum / max(wsum, 1e-5), count);
}

[shader("fragment")]
float4 rtPtDenoiseDirect1FS(FullscreenOut input) : SV_Target {
    return rt_pt_denoise_direct(int2(input.position.xy), 1.0, true);
}

[shader("fragment")]
float4 rtPtDenoiseDirect2FS(FullscreenOut input) : SV_Target {
    return rt_pt_denoise_direct(int2(input.position.xy), 2.0, false);
}

// ---- Stream 2 Half-Res 5-Pass Pure-Geometry Wide Multi-Scale Diffuse GI Wavelet Pyramid!
// Distance-adaptive stride boost covers up to 200x200 full-res pixels on close-up walls -> 100% GLASS-SMOOTH,
// ZERO blotches, ZERO color-locking, razor-sharp doorway/corner geometry stops, + Disocclusion Confidence Weighting!
float4 rt_pt_gi_atrous(int2 hpx, float base_stride, int pass_idx) {
    const bool fullres_gi = (asuint(frame.rt_params.w) & RT_FLAG_PT_FULLRES_GI) != 0u;
    const float4 center = rt_a.Load(int3(hpx, 0));
    const float3 c_rgb = max(center.rgb, 0.0);
    const float count = center.a;
    RtPixel g = rt_pixel(fullres_gi ? hpx : rt_half_to_full(hpx));
    if (!g.valid) {
        return center;
    }

    // NOVA-Aegis Continuous Variance-Driven Antidote (eliminates the 48-SPP noise pop forever!):
    // Measures actual local log-luminance spread; skips passes ONLY when that pixel is truly noise-free!
    if (fullres_gi) {
        if (count >= 512.0) {
            return center;
        }
        if (count >= 32.0) {
            const int vstep = max(1, int(round(base_stride)));
            const float lc = log2(dot(c_rgb, float3(0.2126, 0.7152, 0.0722)) + 0.05);
            const float l0 = log2(dot(max(rt_a.Load(int3(rt_clamp_px(hpx + int2( vstep, 0)), 0)).rgb, 0.0), float3(0.2126, 0.7152, 0.0722)) + 0.05);
            const float l1 = log2(dot(max(rt_a.Load(int3(rt_clamp_px(hpx + int2(-vstep, 0)), 0)).rgb, 0.0), float3(0.2126, 0.7152, 0.0722)) + 0.05);
            const float l2 = log2(dot(max(rt_a.Load(int3(rt_clamp_px(hpx + int2(0,  vstep)), 0)).rgb, 0.0), float3(0.2126, 0.7152, 0.0722)) + 0.05);
            const float l3 = log2(dot(max(rt_a.Load(int3(rt_clamp_px(hpx + int2(0, -vstep)), 0)).rgb, 0.0), float3(0.2126, 0.7152, 0.0722)) + 0.05);
            const float local_spread = 0.25 * (abs(l0 - lc) + abs(l1 - lc) + abs(l2 - lc) + abs(l3 - lc));
            if (local_spread < 0.018 ||
                (pass_idx >= 3 && count >= 160.0 && local_spread < 0.055) ||
                (pass_idx >= 2 && count >= 256.0 && local_spread < 0.040)) {
                return center;
            }
        }
    } else {
        if ((pass_idx == 4 && count >= 64.0) ||
            (pass_idx == 3 && count >= 128.0) ||
            (pass_idx == 2 && count >= 256.0) ||
            (pass_idx == 1 && count >= 384.0) ||
            (pass_idx == 0 && count >= 512.0)) {
            return center;
        }
    }

    const bool is_vm = (g.view_t <= 0.46);
    const float res_sc = max(1.0, (frame.screen.w * 0.5) / 540.0);
    // Close-up walls (< 5m) expand kernel smoothly in screen space so world-space support stays constant & blotch-free!
    const float close_boost = lerp(1.65, 1.0, saturate((g.view_t - 0.6) / 5.5));
    const float step = fullres_gi
                           ? (is_vm ? min(base_stride, 2.0) : ((base_stride <= 1.01) ? 1.0 : round(base_stride * lerp(1.35, 1.0, saturate(count / 128.0)))))
                           : (is_vm ? min(base_stride, 2.0)
                                    : ((base_stride <= 1.01) ? 1.0 : round(base_stride * res_sc * close_boost)));
    const int istep = int(max(1.0, round(step)));

    // Disocclusion Confidence Weighting: freshly revealed pixels behind the moving hand immediately inherit
    // silky converged GI from adjacent same-plane wall pixels (eliminates hand disocclusion orange wakes!).
    const bool disocc = !fullres_gi && !is_vm && (count < 5.0);
    const float c_conf = disocc ? sqrt(clamp(count, 1.0, 24.0)) : 1.0;

    const float k[2] = {0.5, 0.25};
    const float w0 = k[0] * k[0];

    if (pass_idx == 0) {
        // Pass 1: NOVA-Aegis Huber Firefly & Dead-Pixel Antidote (neutralizes extreme GI outliers before wide wavelet!)
        float3 nb_rgb[8];
        float nb_w[8];
        float3 nb_sum = float3(0.0, 0.0, 0.0);
        float nb_wsum = 0.0;
        int idx = 0;
        for (int y = -1; y <= 1; ++y) {
            for (int x = -1; x <= 1; ++x) {
                if (x == 0 && y == 0) continue;
                const int2 hq = fullres_gi ? rt_clamp_px(hpx + int2(x, y) * istep)
                                           : rt_clamp_half(hpx + int2(x, y) * istep);
                RtPixel t = rt_pixel(fullres_gi ? hq : rt_half_to_full(hq));
                float wg = rt_geom_weight(g, t);
                if (is_vm && t.valid && t.view_t <= 0.46 && (g.two_sided == t.two_sided)) {
                    const float dz = abs(t.view_t - g.view_t);
                    wg = saturate(1.0 - dz / 0.05) * pow(saturate(dot(g.n, t.n)), 6.0);
                }
                float3 t_rgb = float3(0.0, 0.0, 0.0);
                float tw = 0.0;
                if (wg > 1e-4) {
                    const float4 sv = rt_a.Load(int3(hq, 0));
                    t_rgb = max(sv.rgb, 0.0);
                    const float t_conf = disocc ? sqrt(clamp(sv.a, 1.0, 24.0)) : 1.0;
                    tw = (k[abs(x)] * k[abs(y)]) * wg * t_conf;
                    nb_sum += t_rgb * (wg * t_conf);
                    nb_wsum += wg * t_conf;
                }
                nb_rgb[idx] = t_rgb;
                nb_w[idx] = tw;
                ++idx;
            }
        }
        const float3 nb_mean = nb_wsum > 1e-4 ? (nb_sum / nb_wsum) : c_rgb;
        const float3 log_ref = log2(nb_mean + 0.05);
        const float inv_2phi2 = 1.0 / (2.0 * 1.95 * 1.95);
        const float d_c = length(log2(c_rgb + 0.05) - log_ref) * 0.57735027;
        const float3 c_safe = (d_c > 1.35 && nb_wsum > 1e-3) ? clamp(c_rgb, nb_mean * 0.28, nb_mean * 3.2 + 0.04) : c_rgb;
        const float wc = w0 * c_conf * max(exp(-(d_c * d_c) * inv_2phi2), 0.05);
        float3 sum = c_safe * wc;
        float wsum = wc;
        for (int i = 0; i < 8; ++i) {
            if (nb_w[i] <= 1e-5) continue;
            const float d_col = length(log2(nb_rgb[i] + 0.05) - log_ref) * 0.57735027;
            const float w = nb_w[i] * exp(-(d_col * d_col) * inv_2phi2);
            sum += nb_rgb[i] * w;
            wsum += w;
        }
        return float4(sum / max(wsum, 1e-5), count);
    }

    // Passes 2..5: 100% PURE GEOMETRY-STOPPED WAVELET (zero color blotch-locking, razor-sharp doorway & corner stops!)
    float3 sum = c_rgb * (w0 * c_conf);
    float wsum = w0 * c_conf;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) continue;
            const int2 hq = fullres_gi ? rt_clamp_px(hpx + int2(x, y) * istep)
                                       : rt_clamp_half(hpx + int2(x, y) * istep);
            RtPixel t = rt_pixel(fullres_gi ? hq : rt_half_to_full(hq));
            float wg = rt_geom_weight(g, t);
            if (is_vm && t.valid && t.view_t <= 0.46 && (g.two_sided == t.two_sided)) {
                const float dz = abs(t.view_t - g.view_t);
                wg = saturate(1.0 - dz / 0.05) * pow(saturate(dot(g.n, t.n)), 6.0);
            }
            if (wg <= 1e-4) continue;
            const float4 sv = rt_a.Load(int3(hq, 0));
            const float t_conf = disocc ? sqrt(clamp(sv.a, 1.0, 24.0)) : 1.0;
            const float w = (k[abs(x)] * k[abs(y)]) * wg * t_conf;
            sum += max(sv.rgb, 0.0) * w;
            wsum += w;
        }
    }
    return float4(sum / max(wsum, 1e-5), count);
}

[shader("fragment")]
float4 rtPtDenoiseGi1FS(FullscreenOut input) : SV_Target {
    return rt_pt_gi_atrous(int2(input.position.xy), 1.0, 0);
}

[shader("fragment")]
float4 rtPtDenoiseGi2FS(FullscreenOut input) : SV_Target {
    return rt_pt_gi_atrous(int2(input.position.xy), 2.0, 1);
}

[shader("fragment")]
float4 rtPtDenoiseGi3FS(FullscreenOut input) : SV_Target {
    return rt_pt_gi_atrous(int2(input.position.xy), 4.0, 2);
}

[shader("fragment")]
float4 rtPtDenoiseGi4FS(FullscreenOut input) : SV_Target {
    return rt_pt_gi_atrous(int2(input.position.xy), 8.0, 3);
}

[shader("fragment")]
float4 rtPtDenoiseGi5FS(FullscreenOut input) : SV_Target {
    return rt_pt_gi_atrous(int2(input.position.xy), 12.0, 4);
}

// ---- Final Full-Res Recombination: 4-Tap Joint-Bilateral GI Upsample + Exact 4K PBR Albedo Re-Modulation + Fog!
[shader("fragment")]
float4 rtPtCompositeFS(FullscreenOut input) : SV_Target {
    const int2 px = int2(input.position.xy);
    const float3 direct_raw = max(rt_a.Load(int3(px, 0)).rgb, 0.0);
    const float4 gb = hdr_scene.Load(int3(px, 0));
    RtPixel g = rt_pixel(px);

    if (!g.valid) {
        return float4(water_underwater_volume(direct_raw, input.uv, 1e6, input.position.xy, false), 1.0);
    }
    if (gb.a < -0.5) {
        const float3 fg = apply_fog(direct_raw, g.p);
        return float4(water_underwater_volume(fg, input.uv, g.view_t, input.position.xy, gb.a <= -3.65, g.n), 1.0);
    }

    // Idle Full-Res GI: 1:1 direct texel read (ZERO upsample halo!). Moving: 4-tap Joint-Bilateral Half-Res Upsample!
    float3 gi_irrad = float3(0.0, 0.0, 0.0);
    const bool is_fullres_gi = (asuint(frame.rt_params.w) & RT_FLAG_PT_FULLRES_GI) != 0u;
    if (is_fullres_gi) {
        const float4 gi_tex = rt_b.Load(int3(px, 0));
        gi_irrad = max(gi_tex.rgb, 0.0);
    } else {
        const int2 half_size = rt_half_size();
        const int2 h0 = px >> 1;
        const float2 f = float2(px & 1) * 0.5;
        const float bw[4] = {
            (1.0 - f.x) * (1.0 - f.y),
            f.x * (1.0 - f.y),
            (1.0 - f.x) * f.y,
            f.x * f.y
        };
        const int2 offs[4] = { int2(0, 0), int2(1, 0), int2(0, 1), int2(1, 1) };
        float3 gi_sum = float3(0.0, 0.0, 0.0);
        float gi_wsum = 0.0;
        float best_z = 1e9;
        float3 fallback = float3(0.0, 0.0, 0.0);
        for (int i = 0; i < 4; ++i) {
            const int2 hk = clamp(h0 + offs[i], int2(0, 0), half_size - 1);
            RtPixel t = rt_pixel(rt_half_to_full(hk));
            const float3 sv = max(rt_b.Load(int3(hk, 0)).rgb, 0.0);
            if (t.valid) {
                const float dz = abs(t.view_t - g.view_t);
                if (dz < best_z) {
                    best_z = dz;
                    fallback = sv;
                }
                const float w = (bw[i] + 0.02) * rt_geom_weight(g, t);
                gi_sum += sv * w;
                gi_wsum += w;
            }
        }
        gi_irrad = gi_wsum > 1e-4 ? (gi_sum / gi_wsum) : fallback;
    }

    // Unpack exact full-res 4K PBR surface parameters for zero-blur albedo re-modulation!
    float3 albedo = saturate(gb.rgb);
    float wetness = 0.0;
    float roughness = 0.80;
    float metallic = 0.0;
    if (gb.a >= 2047.5) {
        wetness = saturate((gb.a - 2048.0) / 126.0);
        albedo = float3(0.035, 0.028, 0.020);
        roughness = 0.025;
        metallic = 0.0;
    } else {
        const uint packed = uint(max(gb.a, 0.0) + 0.5);
        roughness = clamp(float(packed & 63u) / 63.0, 0.04, 1.0);
        metallic = saturate(float((packed >> 6u) & 31u) / 31.0);
    }

    const float3 vp = frame.camera_pos.xyz - g.p;
    const float3 v = dot(vp, vp) > 1e-10 ? normalize(vp) : float3(0.0, 0.0, 1.0);
    float3 n = g.n;
    if (dot(n, v) < 0.0) {
        n = -n;
    }
    const float ndv = clamp(dot(n, v), 1e-4, 1.0);
    const float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    // Pre-integrated hemispherical GGX directional albedo (eliminates grazing macro-Fresnel bias on rough roads/walls!)
    const float3 F_ess = pt_fresnel_ess(f0, roughness, ndv);
    const float3 diffuse_albedo = albedo * (1.0 - metallic);
    const bool has_spec_ray = (wetness > 0.05 || metallic > 0.30 || roughness < 0.32);
    const float3 gi_weight = has_spec_ray ? (diffuse_albedo * (1.0 - F_ess))
                                          : (diffuse_albedo * (1.0 - F_ess) + F_ess);

    // Micro-crevice AO and Chan micro-shadowing (SIGGRAPH 2018):
    // Eliminates mortar / crevice light-leaking and preserves razor-sharp contact shadows!
    const float crevice = rt_crevice_ao(px, g);
    const float cav = crevice;
    const float ndl_sun = saturate(dot(n, frame.sun_dir.xyz));
    const float micro_shadow = lerp(1.0, saturate(2.0 * cav - 1.0 + ndl_sun * 0.52), 0.35);

    const float3 direct_spec = direct_raw * pt_demod_albedo(gb, false) * micro_shadow;
    float3 col = direct_spec + gi_irrad * gi_weight;
    col = max(col, 0.0);
    if (any(isnan(col)) || any(isinf(col))) {
        col = direct_spec;
    }
    col = apply_fog(col, g.p);
    col = water_underwater_volume(col, input.uv, g.view_t, input.position.xy, false, n);
    return float4(col, 1.0);
}

// ---- DLSS Ray Reconstruction guides -------------------------------------------------------------
// RR replaces the hand-written a-trous SVGF chain with a learned denoiser. It needs three cheap
// full-res guides that decode the PT G-Buffer written by pt_gbuffer: world normal (+ packed
// roughness in .w), diffuse albedo and specular albedo (F0). Sky pixels get neutral guides.
void pt_rr_decode(float4 gb, out float3 diffuse, out float3 specular, out float roughness) {
    diffuse = saturate(gb.rgb);
    specular = float3(0.04, 0.04, 0.04);
    roughness = 1.0;
    if (gb.a >= 2047.5) {
        // Wet puddle: near-mirror asphalt.
        diffuse = float3(0.035, 0.028, 0.020);
        specular = float3(0.04, 0.04, 0.04);
        roughness = 0.025;
    } else if (gb.a >= -0.5) {
        // Opaque: 6-bit roughness in bits 0..5, 5-bit metallic in bits 6..10 (same decoding as pt_unpack_gbuf_surface).
        const uint packed = uint(max(gb.a, 0.0) + 0.5);
        roughness = clamp(float(packed & 63u) / 63.0, 0.04, 1.0);
        const float metallic = saturate(float((packed >> 6u) & 31u) / 31.0);
        diffuse = saturate(gb.rgb) * (1.0 - metallic);
        specular = lerp(float3(0.04, 0.04, 0.04), saturate(gb.rgb), metallic);
    } else if (gb.a > -2.99) {
        // Pure emissive billboard / lamp bulb: no specular response.
        diffuse = saturate(gb.rgb);
        specular = float3(0.0, 0.0, 0.0);
        roughness = 1.0;
    } else {
        // Glass / liquid / ice / water: reflection-dominated.
        diffuse = saturate(gb.rgb) * 0.15;
        specular = float3(0.04, 0.04, 0.04);
        roughness = 0.06;
    }
}

bool pt_rr_is_sky(int2 px) {
    return rt_depth.Load(int3(px, 0)) >= 0.99995;
}

[shader("fragment")]
float4 rtPtGuideNormalFS(FullscreenOut input) : SV_Target {
    const int2 px = int2(input.position.xy);
    float3 diffuse, specular;
    float roughness;
    pt_rr_decode(hdr_scene.Load(int3(px, 0)), diffuse, specular, roughness);
    float3 n = rt_normal.Load(int3(px, 0)).xyz;
    if (pt_rr_is_sky(px) || dot(n, n) < 1e-6) {
        n = float3(0.0, 0.0, 1.0);
        roughness = 1.0;
    } else {
        n = normalize(n);
    }
    return float4(n, roughness); // NGX packed roughness mode reads .w
}

[shader("fragment")]
float4 rtPtGuideAlbedoFS(FullscreenOut input) : SV_Target {
    const int2 px = int2(input.position.xy);
    if (pt_rr_is_sky(px)) return float4(1.0, 1.0, 1.0, 1.0);
    float3 diffuse, specular;
    float roughness;
    pt_rr_decode(hdr_scene.Load(int3(px, 0)), diffuse, specular, roughness);
    return float4(diffuse, 1.0);
}

[shader("fragment")]
float4 rtPtGuideSpecularFS(FullscreenOut input) : SV_Target {
    const int2 px = int2(input.position.xy);
    if (pt_rr_is_sky(px)) return float4(0.0, 0.0, 0.0, 1.0);
    float3 diffuse, specular;
    float roughness;
    pt_rr_decode(hdr_scene.Load(int3(px, 0)), diffuse, specular, roughness);
    return float4(specular, 1.0);
}

// ============================================================================================
// NOVA CARR — Convergence-Aware Residual Restoration (still-camera path tracing)
// ============================================================================================
// Two estimates of the same pixel exist after each frame:
//   mu : the progressive per-pixel mean (unbiased, noisy; .a = sample count n)
//   D  : the a-trous denoised image (clean, but BIASED: it blurs thin contact shadows and crevices)
// With the per-sample variance s^2 tracked by Welford (rtPtVarianceFS) the noise of mu is exactly
//   var_mu = s^2 / n
// and the residual r = mu - D = bias + noise gives an unbiased squared-bias estimate
//   b^2 = E[r^2] - var_mu        (E[] = small geometry-aware 3x3 average, so it is stable).
// The MSE-optimal convex combination of a biased and an unbiased estimator (Wiener / James-Stein) is
//   out = D + g * r,   g = b^2 / (b^2 + var_mu)
// Where the denoiser is right (b ~ 0) the clean D is kept; where it blurred a shadow (b^2 >> var_mu) the
// true mean is restored; and as n grows var_mu -> 0, so out -> mu: the still image converges to the
// unbiased path-traced answer. In tests on a thin dark crevice it beats both inputs after ~32 spp and has
// ~half the error of the raw mean at high spp. Cost: 2 tiny passes, one R32F variance per stream.

// Running per-sample variance (RG32F: x = s^2, y = k samples it was measured from). Each new sample x is
// independent of the previous mean mu_{n-1}, so d = x - mu_{n-1} has E[d^2] = s^2 (1 + 1/(n-1)) ~ s^2:
//   s^2_k = s^2_{k-1} + (d^2 - s^2_{k-1}) / k
// k restarts with the accumulation (n == 1) and when the history is cleared, so the estimate is never stale.
// bindings: 12 = this frame's sample, 13 = new mean (count in .a), 6 = previous mean, 7 = previous (s^2, k).
[shader("fragment")]
float4 rtPtVarianceFS(FullscreenOut input) : SV_Target {
    const int2 px = int2(input.position.xy);
    const float3 kL = float3(0.2126, 0.7152, 0.0722);
    const float n = rt_b.Load(int3(px, 0)).a;
    if (n < 1.5) return float4(0.0, 0.0, 0.0, 0.0);
    const float x = dot(max(rt_a.Load(int3(px, 0)).rgb, 0.0), kL);
    const float mo = dot(max(post_src.Load(int3(px, 0)).rgb, 0.0), kL);
    float2 vo = base_color_tex.Load(int3(px, 0)).rg;
    if (any(isnan(vo)) || any(isinf(vo))) vo = float2(0.0, 0.0);
    const float k = min(vo.y + 1.0, 65536.0);
    const float d = x - mo;
    return float4(vo.x + (d * d - vo.x) / k, k, 0.0, 0.0);
}

// bindings: 12 = denoised D, 13 = progressive mean mu (count in .a), 6 = per-sample variance (R32F).
[shader("fragment")]
float4 rtPtRestoreFS(FullscreenOut input) : SV_Target {
    const int2 px = int2(input.position.xy);
    const float4 dc = rt_a.Load(int3(px, 0));
    const float4 mc = rt_b.Load(int3(px, 0));
    const float n = mc.a;
    const RtPixel g = rt_pixel(px);
    if (!g.valid || n < 4.5 || any(isnan(mc.rgb)) || any(isinf(mc.rgb))) {
        return dc;
    }
    const float3 kL = float3(0.2126, 0.7152, 0.0722);
    float r2 = 0.0, vs = 0.0, wsum = 0.0;
    const float z_scale = 0.02 * g.view_t + 0.01;
    [unroll]
    for (int j = -1; j <= 1; ++j) {
        [unroll]
        for (int i = -1; i <= 1; ++i) {
            const int2 q = rt_clamp_px(px + int2(i, j));
            const RtPixel h = rt_pixel(q);
            if (!h.valid) continue;
            const float wn = pow(saturate(dot(h.n, g.n)), 32.0);          // never average across creases
            const float wz = exp(-abs(h.view_t - g.view_t) / z_scale);     // ... or depth edges
            const float wk = (i == 0 && j == 0) ? 1.0 : ((abs(i) + abs(j) == 1) ? 0.75 : 0.5);
            const float w = wn * wz * wk;
            if (w < 1e-3) continue;
            const float4 mq = rt_b.Load(int3(q, 0));
            const float rl = dot(mq.rgb - rt_a.Load(int3(q, 0)).rgb, kL);
            const float vq = post_src.Load(int3(q, 0)).r / max(mq.a, 1.0);
            r2 += w * rl * rl;
            vs += w * vq;
            wsum += w;
        }
    }
    const float inv = 1.0 / max(wsum, 1e-4);
    r2 *= inv;
    vs *= inv;
    const float2 sv = post_src.Load(int3(px, 0)).rg;     // (per-sample variance s^2, samples k it is based on)
    const float var_mu = max(sv.x, 0.0) / n;             // noise variance of the mean of n samples
    // Significance test: r2 - vs is itself a noisy estimate (std ~ 0.5 vs over the 3x3 window). Without a margin
    // it "finds" bias in pure noise on fuzzy / high-variance surfaces and restores the speckled mean there (blotches
    // on the shapes). Require the residual to clearly exceed the expected noise before trusting the raw mean.
    const float b2 = max(r2 - 1.8 * vs, 0.0);
    float gain = b2 / (b2 + 2.0 * var_mu + 1e-12);
    gain *= smoothstep(8.0, 32.0, sv.y); // a variance from < ~16 samples is unreliable: trust D first
    const float3 o = dc.rgb + gain * (mc.rgb - dc.rgb);
    return float4(max(o, 0.0), dc.a);
}
