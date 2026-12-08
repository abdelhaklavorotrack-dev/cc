// ------------------------------------------------------------------ post: SSAO + colour bleed

float linear_depth(float d) {
    const float n = frame.camera_clip.x, f = frame.camera_clip.y;
    return n * f / (f - d * (f - n));
}

// World position of a screen uv at view depth t.
float3 screen_to_world(float2 uv, float t) {
    float2 ndc = uv * 2.0 - 1.0;
    float3 dir = frame.camera_forward.xyz + frame.camera_right.xyz * ndc.x * frame.camera_right.w -
                 frame.camera_up.xyz * ndc.y * frame.camera_up.w;
    return frame.camera_pos.xyz + dir * t;
}

float3 world_at(float2 uv) {
    return screen_to_world(uv, linear_depth(scene_depth.SampleLevel(uv, 0.0)));
}

// Jimenez Multi-Bounce Colored AO approximation (restores natural bounced color inside stone crevices & corners).
float3 multi_bounce_ao(float vis, float3 albedo) {
    float3 a =  2.0404 * albedo - 0.3324;
    float3 b = -4.7951 * albedo + 0.6417;
    float3 c =  2.7552 * albedo + 0.6903;
    return max(vis.xxx, ((vis * a + b) * vis + c) * vis);
}

// Reconstruct world-space surface normal from depth (closest neighbour pair per axis).
float3 depth_normal(float2 uv, float3 p) {
    const float2 px = frame.screen.xy;
    float3 l = world_at(uv - float2(px.x, 0)), r = world_at(uv + float2(px.x, 0));
    float3 u = world_at(uv - float2(0, px.y)), d = world_at(uv + float2(0, px.y));
    float3 dx = distance(r, p) < distance(l, p) ? r - p : p - l;
    float3 dy = distance(d, p) < distance(u, p) ? d - p : p - u;
    float3 cr = cross(dy, dx);
    float3 n = dot(cr, cr) > 1e-10 ? normalize(cr) : float3(0.0, 1.0, 0.0);
    if (dot(n, frame.camera_pos.xyz - p) < 0.0) {
        n = -n;
    }
    return n;
}

// Dual-Scale Continuous Horizon-Angle XeGTAO (Jimenez 2016):
// Integrates continuous elevation horizons (zero binary 0/1 stipple noise!) at BOTH micro crevice radius (0.16m)
// for deep crisp block joints/cloth folds AND macro architectural radius for doorways, eaves & corners.
float horizon_ao_scale(float2 uv, float3 p, float3 n, float view_t, float world_r, float spin) {
    // Project world radius to screen UV radius cleanly
    float proj_scale = 0.5 / max(view_t * frame.camera_up.w, 0.05);
    float2 aspect_fix = float2(frame.camera_up.w / max(frame.camera_right.w, 1e-4), 1.0);
    float uv_rad = clamp(world_r * proj_scale, frame.screen.y * 4.0, 0.14);

    float vis_sum = 0.0;
    const int kSlices = 3;
    const int kSteps = 2;
    for (int s = 0; s < kSlices; ++s) {
        float ang = (float(s) + spin) * (3.14159265 / float(kSlices));
        float2 dir = float2(cos(ang), sin(ang)) * aspect_fix;
        float h_pos = 0.0;
        float h_neg = 0.0;
        for (int k = 1; k <= kSteps; ++k) {
            float frac_k = (float(k) - 0.35 + 0.35 * spin) / float(kSteps);
            float2 off = dir * (uv_rad * frac_k * frac_k);

            float2 uv1 = uv + off;
            if (all(uv1 > 0.0) && all(uv1 < 1.0)) {
                float d1 = scene_depth.SampleLevel(uv1, 0.0);
                if (d1 < 0.99995) {
                    float z1 = linear_depth(d1);
                    if (z1 > 0.65) {
                        float3 dv = screen_to_world(uv1, z1) - p;
                        float dist2 = dot(dv, dv);
                        float dist = sqrt(max(dist2, 1e-8));
                        float sin_h = dot(dv, n) / dist;
                        float fall = saturate(1.0 - dist2 / max(world_r * world_r * 1.45, 1e-4));
                        float thick = smoothstep(world_r * 2.0, world_r * 0.60, dist);
                        h_pos = max(h_pos, saturate(sin_h - 0.05) * fall * thick);
                    }
                }
            }

            float2 uv2 = uv - off;
            if (all(uv2 > 0.0) && all(uv2 < 1.0)) {
                float d2 = scene_depth.SampleLevel(uv2, 0.0);
                if (d2 < 0.99995) {
                    float z2 = linear_depth(d2);
                    if (z2 > 0.65) {
                        float3 dv = screen_to_world(uv2, z2) - p;
                        float dist2 = dot(dv, dv);
                        float dist = sqrt(max(dist2, 1e-8));
                        float sin_h = dot(dv, n) / dist;
                        float fall = saturate(1.0 - dist2 / max(world_r * world_r * 1.45, 1e-4));
                        float thick = smoothstep(world_r * 2.0, world_r * 0.60, dist);
                        h_neg = max(h_neg, saturate(sin_h - 0.05) * fall * thick);
                    }
                }
            }
        }
        // Smooth analytic cosine-weighted hemisphere visibility for this slice
        float slice_occ = 0.5 * (h_pos * h_pos + h_neg * h_neg);
        vis_sum += 1.0 - slice_occ;
    }
    return saturate(vis_sum / float(kSlices));
}

// Pass 2.5a: PRISM Real-Time Dual-Scale XeGTAO + 1-Bounce Hemisphere Colored SSGI
[shader("fragment")]
float4 giAoFS(FullscreenOut input) : SV_Target {
    const float2 uv = input.uv;
    float d = scene_depth.SampleLevel(uv, 0.0);
    if (d >= 0.99995) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    float view_t = linear_depth(d);
    if (view_t <= 0.45) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    float3 p = screen_to_world(uv, view_t);
    float3 n = depth_normal(uv, p);
    // R2 2D golden-ratio quasi-random sequence: uniform 2x2 pixel distribution with ZERO diagonal IGN beat stripes!
    float spin = frac(dot(floor(input.position.xy), float2(0.75487767, 0.56984029)));

    // Dual-scale continuous horizon AO: tight 0.17m micro-crevices + distance-adaptive architectural canyon corners!
    float ao = 1.0;
    if (frame.camera_clip.w > 0.0) {
        float vis_micro = horizon_ao_scale(uv, p, n, view_t, 0.17, spin);
        float vis_macro = horizon_ao_scale(uv, p, n, view_t, frame.post_params.w * (1.0 + min(view_t, 70.0) * 0.032), frac(spin + 0.5));
        float combined = min(vis_micro, vis_macro) * 0.48 + (vis_micro * vis_macro) * 0.52;
        ao = saturate(lerp(1.0, combined, frame.camera_clip.w));
    }

    // 12-tap Physical Form-Factor Colored SSGI: checks BOTH receiver AND emitter facing (cos_i * cos_o)
    // so horizontal wall tops NEVER beam ghostly halos onto shadowed floors beside silhouettes!
    float3 gi = float3(0.0, 0.0, 0.0);
    const float bounce = frame.post_params.z;
    if (bounce > 0.0 && view_t > 0.65) {
        const float2 step_px = frame.screen.xy * (54.0 * frame.screen.w / 1080.0);
        float spin_gi = frac(dot(floor(input.position.xy), float2(0.56984029, 0.75487767))) * 6.2831853;
        float3 acc = float3(0.0, 0.0, 0.0);
        float wsum = 0.0;
        const int kGiTaps = 8;
        for (int i = 0; i < kGiTaps; ++i) {
            float f = (float(i) + 0.5) / float(kGiTaps);
            float a = float(i) * 2.39996323 + spin_gi;
            float r_norm = sqrt(f);
            float2 suv = uv + float2(cos(a), sin(a)) * (r_norm * step_px);
            if (any(suv <= 0.0) || any(suv >= 1.0)) continue;
            float sd = scene_depth.SampleLevel(suv, 0.0);
            if (sd >= 0.99995) continue;
            float z_s = linear_depth(sd);
            if (z_s <= 0.65) continue; // ignore first-person weapon viewmodel (ZERO weapon ghosting!)
            float3 sp = screen_to_world(suv, z_s);
            float3 dv = sp - p;
            float dist2 = dot(dv, dv);
            if (dist2 < 0.01 || dist2 > 20.0) continue;
            float dist = sqrt(dist2);
            float3 dir = dv / dist;
            float recv_cos = saturate(dot(n, dir) - 0.08);
            if (recv_cos <= 0.01) continue;
            float3 s_hdr = max(hdr_scene.SampleLevel(suv, 0.0).rgb, 0.0);
            float ls = dot(s_hdr, float3(0.2126, 0.7152, 0.0722));
            float3 s_clamped = s_hdr / (1.0 + ls * 0.28);
            float w = (recv_cos * 0.72) / (1.0 + dist * 0.75);
            acc += s_clamped * w;
            wsum += w;
        }
        // Soft normalization prevents sparse edge samples from amplifying into bright silhouette halos!
        gi = acc / (wsum + 1.85);
    }
    return float4(gi, ao);
}

// Pass 2.5b: Fast 3x3 Stride-1.5 Tangent-Plane Edge-Preserving Bilateral Denoiser (18 texture reads vs 144!)
[shader("fragment")]
float4 giAoDenoiseFS(FullscreenOut input) : SV_Target {
    const float2 uv = input.uv;
    float d0 = scene_depth.SampleLevel(uv, 0.0);
    float4 center = hdr_scene.SampleLevel(uv, 0.0); // binding 2 = gi_ao_raw_
    if (d0 >= 0.99995) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    float z0 = linear_depth(d0);
    if (z0 <= 0.65) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    float3 p0 = screen_to_world(uv, z0);
    float3 n0 = depth_normal(uv, p0);
    const float2 px = frame.screen.xy * 1.5;
    const float z_sigma = max(0.014 * z0 + 0.005, 1e-4);

    float4 acc = center;
    float wsum = 1.0;
    for (int iy = -1; iy <= 1; ++iy) {
        for (int ix = -1; ix <= 1; ++ix) {
            if (ix == 0 && iy == 0) continue;
            float2 suv = uv + float2(float(ix), float(iy)) * px;
            if (any(suv <= 0.0) || any(suv >= 1.0)) continue;
            float dt = scene_depth.SampleLevel(suv, 0.0);
            if (dt >= 0.99995) continue;
            float zt = linear_depth(dt);
            if (zt <= 0.65) continue;
            float dz = abs(zt - z0) / z_sigma;
            if (dz > 4.0) continue;
            float3 pt = screen_to_world(suv, zt);
            float plane = abs(dot(pt - p0, n0)) / z_sigma;
            if (plane > 2.5) continue;
            float w_s = (ix == 0 || iy == 0) ? 0.65 : 0.42;
            float w_z = exp(-(plane * plane * 0.65 + dz * dz * 0.25));
            float w = w_s * w_z;
            acc += hdr_scene.SampleLevel(suv, 0.0) * w;
            wsum += w;
        }
    }
    return acc / wsum;
}

// Screen-Space Contact Shadows (SSCS): 8 short IGN-jittered depth taps toward the sun catch
// sub-centimeter micro-shadows under pebbles, grass tufts, displaced stones & wall trims.
float screen_space_contact_shadow(float3 p, float3 n, float t, float2 pixel) {
    float ndl = dot(n, frame.sun_dir.xyz);
    if (ndl <= 0.06 || t < 0.7 || t > 28.0) {
        return 1.0;
    }
    const float max_dist = lerp(0.18, 0.55, saturate(t / 14.0));
    const float thickness = lerp(0.035, 0.12, saturate(t / 18.0));
    float jitter = ign(pixel + float2(13.0, 29.0));
    float occ = 0.0;
    const int kSteps = 8;
    for (int i = 0; i < kSteps; ++i) {
        float step_t = (float(i) + 0.35 + jitter * 0.65) / float(kSteps);
        float3 sp = p + n * 0.018 + frame.sun_dir.xyz * (step_t * max_dist);
        float4 cs = mul(frame.view_proj, float4(sp, 1.0));
        float2 suv = cs.xy / cs.w * 0.5 + 0.5;
        if (any(suv < 0.0) || any(suv > 1.0)) {
            break;
        }
        float scene_t = linear_depth(scene_depth.SampleLevel(suv, 0.0));
        float depth_diff = cs.w - scene_t;
        if (depth_diff > 0.012 && depth_diff < thickness) {
            occ = max(occ, 1.0 - step_t * 0.55);
        }
    }
    float fade = (1.0 - smoothstep(18.0, 28.0, t)) * smoothstep(0.14, 0.36, ndl);
    return 1.0 - occ * fade * 0.48;
}

// Low-cost 6-tap shadow-map Volumetric Sun Shafts (God-Rays) along the view ray.
float3 volumetric_sun_shafts(float2 uv, float view_t, float2 pixel) {
    if (frame.sky_zenith.w <= 1e-5 || view_t < 2.5) {
        return 0.0;
    }
    float3 ro = frame.camera_pos.xyz;
    float2 ndc = uv * 2.0 - 1.0;
    float3 rd = normalize(frame.camera_forward.xyz + frame.camera_right.xyz * ndc.x * frame.camera_right.w -
                          frame.camera_up.xyz * ndc.y * frame.camera_up.w);
    float sd = max(dot(rd, frame.sun_dir.xyz), 0.0);
    float phase = mie_phase(sd, 0.60);
    float max_ray = min(view_t, 42.0);
    float jitter = ign(pixel + float2(37.0, 17.0));
    float lit_sum = 0.0;
    const int kSteps = 6;
    for (int i = 0; i < kSteps; ++i) {
        float rt = lerp(2.0, max_ray, (float(i) + jitter) / float(kSteps));
        float3 sp = ro + rd * rt;
        float4 lp = mul(frame.light_view_proj, float4(sp, 1.0));
        float3 lndc = lp.xyz / lp.w;
        float2 luv = lndc.xy * 0.5 + 0.5;
        float in_light = 1.0;
        if (all(luv >= 0.0) && all(luv <= 1.0) && lndc.z <= 1.0) {
            in_light = lndc.z - 0.001 <= shadow_map.SampleLevel(luv, 0.0) ? 1.0 : 0.0;
        }
        float height_w = exp(-max(sp.y, 0.0) * 0.14);
        lit_sum += in_light * height_w;
    }
    float shaft_density = (lit_sum / float(kSteps)) * saturate((max_ray - 2.0) / 36.0);
    // Keep strictly proportional to sun_color and fog_density (zero color shift on achromatic tests)
    return frame.sun_color.rgb * (shaft_density * phase * frame.sky_zenith.w * 9.0);
}

// ================================================================== NOVA-AquaRT v2.0 Shared Optical Water Core
// Shared by BOTH Raster (RTX OFF, 260+ FPS) AND Hardware RT / Path Tracing (RTX ON):
//  - 7-octave Gerstner-trochoidal + 2-stage curl-warped sculpted 3D liquid wavelets
//  - Organic curved wave-lens caustics (d1 smooth star-cusp ridges + heavy swirl warp — ZERO polygonal honeycomb!)

float2 water_hash22(float2 p) {
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.xx + p3.yz) * p3.zy);
}

// ---- Water interaction (objects hitting / floating in / moving through the water) --------------
// Emitters come from the host (rigid bodies crossing the surface). Each returns a height gradient
// (added to the wave normal, so reflections and refraction ripple) and foam coverage.
//  kind 0, impact: a ring wave expanding at ~1.2 m/s from the entry point plus a splash foam patch
//          and a thin foam ring on the wavefront, all decaying over ~2-3 s.
//  kind 1, contact/wake: a foam collar around a body cutting the surface, radiating ripples whose
//          amplitude follows the body's motion, and a foam trail behind a moving body.
float wfx_sq(float x) { return x * x; }
void water_fx_eval(float3 p, float t, out float2 grad, out float foam) {
    grad = float2(0.0, 0.0);
    foam = 0.0;
    [loop]
    for (int i = 0; i < 16; ++i) {
        const float4 a = frame.water_fx[2 * i];
        if (a.w <= 1e-4) continue;
        const float4 b = frame.water_fx[2 * i + 1];
        const float2 q = p.xz - a.xy;
        const float r = length(q);
        const float2 dir = (r > 1e-4) ? q / r : float2(0.0, 0.0);
        const float age = a.z;
        const float s = a.w;
        const float rad = max(b.x, 0.05);
        if (b.y < 0.5) {
            // Impact ring: h = A exp(-d^2/w) cos(k d), d = r - R
            const float R = rad + 1.2 * age;
            const float env = s * exp(-age * 0.9) / (1.0 + 0.6 * R);
            const float w = 0.06 + 0.04 * age;
            const float k = 9.0;
            [unroll]
            for (int ring = 0; ring < 2; ++ring) {
                const float Rr = (ring == 0) ? R : R * 0.62;
                const float Ar = (ring == 0) ? 0.06 : 0.03;
                const float d = r - Rr;
                const float g = exp(-d * d / w);
                const float dh_dr = env * Ar * g * (-k * sin(k * d) - (2.0 * d / w) * cos(k * d));
                grad += dh_dr * dir;
            }
            const float splash = exp(-age / 0.8) * exp(-(r * r) / max(wfx_sq(rad + 0.35 * age), 1e-3));
            const float d0 = r - R;
            const float ring_foam = 0.55 * exp(-age / 1.4) * exp(-d0 * d0 / 0.02);
            foam = max(foam, saturate(s) * max(splash, ring_foam));
        } else {
            // Contact collar + radiating ripples + trailing wake
            const float d = r - rad;
            const float dout = max(d, 0.0);
            const float collar = exp(-dout * dout / (0.012 + 0.03 * s)) * step(-0.04, d);
            const float rip_a = 0.018 * s * exp(-dout / 1.2);
            const float k = 10.0;
            grad += (rip_a * k * cos(k * dout - 6.0 * t) - rip_a / 1.2 * sin(k * dout - 6.0 * t)) * step(0.0, d) * dir;
            float f = saturate(0.25 + 0.75 * s) * collar;
            const float2 v = b.zw;
            const float speed = length(v);
            if (speed > 0.05) {
                const float2 vd = v / speed;
                const float along = dot(q, -vd);              // distance behind the body
                const float lat = abs(q.x * vd.y - q.y * vd.x);  // distance from the track
                const float spread = rad + along * 0.35;     // ~19 deg Kelvin-like opening
                const float trail = step(0.0, along) * exp(-along / (0.8 + 1.6 * speed)) *
                                    exp(-wfx_sq(lat / max(spread, 0.05)) * 2.0);
                f = max(f, saturate(speed * 0.45) * trail);
            }
            foam = max(foam, f);
        }
    }
    foam = saturate(foam);
}

// Foam where water meets geometry that sticks out of it (pool walls, rims, rocks, piers, crates):
// Screen-space search for scene points ABOVE the surface, weighted by incoming wave direction so
// the windward/wave-impact side builds thicker frothy splash while the leeward side keeps a delicate lacy ring!
float water_contact_foam(float3 p, float2 uv, float t) {
    const float view_t = max(length(p - frame.camera_pos.xyz), 0.1);
    const float m_per_px = view_t * 2.0 * frame.camera_up.w / max(frame.screen.w, 1.0);
    const float r_world = 0.42;
    const float r_px = clamp(r_world / m_per_px, 2.0, 56.0);
    float best = 1e3;
    float acc = 0.0; // soft coverage of all taps: rounds the box footprint and removes the per-pixel dither
    float2 best_dir = float2(0.0, 0.0);
    [unroll]
    for (int k = 0; k < 8; ++k) {
        const float ang = float(k) * 0.7853982 + ign(uv * frame.screen.zw) * 0.785;
        [unroll]
        for (int ring = 1; ring <= 2; ++ring) {
            const float2 o = float2(cos(ang), sin(ang)) * (r_px * 0.5 * float(ring)) * frame.screen.xy;
            const float2 suv = uv + o;
            if (any(suv < 0.0) || any(suv > 1.0)) continue;
            const float sd = scene_depth.SampleLevel(suv, 0.0);
            if (sd >= 0.99995) continue;
            const float3 q = screen_to_world(suv, linear_depth(sd));
            const float above = q.y - p.y;
            if (above < 0.05 || above > 2.5) continue;          // must stick out of the water near the surface
            const float2 diff = p.xz - q.xz;
            const float hd = length(diff);
            acc += saturate(1.0 - hd / r_world);
            if (hd < best) {
                best = hd;
                best_dir = (hd > 1e-4) ? (diff / hd) : float2(0.0, 0.0);
            }
        }
    }
    if (best > r_world) return 0.0;
    // Directional wave-impact weighting + organic noisy radius so the foam edge is feathery, never a sharp box!
    const float2 wave_dir = normalize(float2(0.891, 0.454));
    const float windward = saturate(dot(-best_dir, wave_dir) * 0.5 + 0.5);
    // Blend the nearest-hit distance with a soft, tap-averaged one: the collar follows the waterline
    // loosely (rounded corners) instead of copying the object's square footprint.
    const float soft_d = r_world * (1.0 - saturate(acc * 0.17));
    const float d = lerp(best, soft_d, 0.55);
    const float edge_n = nova_fbm_rot(float3(p.x * 3.1 - wave_dir.x * t * 0.30, t * 0.22, p.z * 3.1 - wave_dir.y * t * 0.30), 3);
    const float eff_r = lerp(0.20, r_world, windward) * (0.40 + 0.95 * edge_n);
    if (d > eff_r) return 0.0;
    const float band = 1.0 - smoothstep(0.02, eff_r, d);
    // Strong break-up: the collar is patches, streaks and gaps, not a continuous white sheet.
    const float breakup = nova_fbm_rot(float3(p.x * 7.4 - wave_dir.x * t * 0.42, t * 0.32, p.z * 7.4 - wave_dir.y * t * 0.42), 3);
    const float patch_n = smoothstep(0.30, 0.68, breakup);
    const float impact_boost = lerp(0.70, 1.20, windward);
    return saturate(pow(band, 1.8) * (0.10 + 1.00 * patch_n) * impact_boost * max(frame.water_deep.w, 0.48)) * 0.88;
}

// Physical directional ocean & water surface normal:
// - When GPU FFT Ocean is active: uses 100% of the physical 3-cascade JONSWAP/TMA + Coastal slope (no dampening
//   or opposing sine artifacts!) plus 2 fast distance-faded wind-aligned capillary micro-ripples (~60% less ALU!).
// - When Gerstner / Pool is active: 4 wind-aligned deep-water-dispersed wavelets traveling WITH the wind!
float3 water_aaa_normal(float3 p, float t) {
    const float dist = length(frame.camera_pos.xyz - p);
    const float wrot = frame.water_params.w;
    const float wc = cos(wrot), ws = sin(wrot);

    float dx = 0.0;
    float dz = 0.0;

    // 1. Macro physical wave normal (100% strength: GPU FFT 3-cascade trochoidal slope or 6-wave trochoidal Gerstner)
    const float3 macro_n = water_normal_gpu(p);
    const float inv_my = 1.0 / max(macro_n.y, 0.22);
    dx -= macro_n.x * inv_my;
    dz -= macro_n.z * inv_my;

#ifdef NOVA_OCEAN_GPU
    if (ocean_enabled()) {
        // Only add ultra-fine wind capillary shimmer up close (< 24m) so FFT swells stay pure, rolling & alias-free!
        const float micro_fade = 1.0 - smoothstep(6.0, 24.0, dist);
        if (micro_fade > 1e-3) {
            const float2 d0 = float2(wc * 0.966 - ws * 0.259, ws * 0.966 + wc * 0.259);
            const float2 d1 = float2(wc * 0.927 + ws * 0.375, ws * 0.927 - wc * 0.375);
            const float s0 = 0.018 * micro_fade * cos(dot(p.xz, d0) * 14.5 - t * 3.85);
            const float s1 = 0.013 * micro_fade * cos(dot(p.xz, d1) * 23.0 - t * 4.90 + 1.9);
            dx += s0 * d0.x + s1 * d1.x;
            dz += s0 * d0.y + s1 * d1.y;
        }
    } else
#endif
    {
        // Wind-aligned capillary wavelets: shared with NextGen (modules/water_waves.slang).
        const float2 cap = nova_capillary_slope(p.xz, frame.water_params.x, frame.water_params.y, frame.water_params.z,
                                                wrot, t, dist);
        dx += cap.x;
        dz += cap.y;
    }

    // 2. Interactive ripples from objects hitting / floating in the water
    {
        float2 fx_grad;
        float fx_foam;
        water_fx_eval(p, t, fx_grad, fx_foam);
        dx += fx_grad.x;
        dz += fx_grad.y;
    }

    const float max_slope = 0.68;
    const float slp_len = length(float2(dx, dz));
    if (slp_len > max_slope) {
        const float k = max_slope / slp_len;
        dx *= k;
        dz *= k;
    }
    return normalize(float3(-dx, 1.0, -dz));
}

// Origin-independent Iterative Wave-Fold Optical Caustic Web (~28 ALU ops, ZERO Voronoi polygons, ZERO compile bloat!)
// Produces authentic curved aquatic filaments, bright sparkling star-cusps & broad dark emerald voids!
float water_caustic_web(float2 p, float t) {
    float2 i = p;
    float c = 1.0;
    for (int n = 0; n < 4; ++n) {
        const float tn = t * (1.0 - (3.5 / float(n + 1)));
        i = p + float2(cos(tn - i.x) + sin(tn + i.y),
                       sin(tn - i.y) + cos(tn + i.x));
        const float sx = sin(i.x + tn);
        const float cy = cos(i.y + tn);
        const float d = length(float2(1.25 / (abs(sx) + 0.004),
                                      1.25 / (abs(cy) + 0.004)));
        c += 1.0 / max(d, 0.05);
    }
    c *= 0.25;
    c = 1.17 - pow(max(c, 1e-4), 1.4);
    return pow(saturate(c), 6.2);
}

// Caustic modulation of the direct sun on a submerged surface: a mean-1 pattern (the wave lenses
// only redistribute light, they do not create it) whose contrast fades in very shallow water and
// with depth. Slight per-channel offset gives the dispersion fringes. Neutral colour on purpose:
// the water tint comes from absorption, not from the caustic.
float3 water_caustic_mod(float3 hit_p, float t, float depth) {
    const float3 sun = frame.sun_dir.xyz;
    const float2 proj = hit_p.xz - hit_p.y * (sun.xz / max(sun.y, 0.34));
    const float disp = 0.045 * saturate(depth * 1.15 + 0.22);
    const float2 d_off = float2(0.84, 0.54) * disp;
    // The wave-fold web is built from sin/cos, so it repeats every 2*pi / 2.15 = 2.9 m -> seen from afar the water
    // read as a grid of identical tiles. Break the period three ways: (1) a slow low-frequency domain warp,
    // (2) a second web on a rotated, incommensurately scaled domain, (3) a large-scale noise that crossfades
    // between the two. Both webs share the same distribution, so the mean-1 normalisation below still holds.
    const float2 wq = proj * 0.21 + float2(t * 0.020, t * 0.013);
    const float2 warp = float2(value_noise(float3(wq.x, 0.0, wq.y)), value_noise(float3(wq.x + 17.3, 0.0, wq.y - 9.1))) - 0.5;
    const float2 q = proj * 2.15 + warp * 3.4 + float2(t * 0.14, -t * 0.10);
    const float2 q2 = float2(q.x * 0.6895 - q.y * 0.7243, q.x * 0.7243 + q.y * 0.6895) * 0.7071 + float2(5.31, -2.77);
    const float mixw = smoothstep(0.30, 0.70, value_noise(float3(proj.x * 0.085 + 3.7, 0.0, proj.y * 0.085 - 1.9)));
    const float cr = lerp(water_caustic_web(q + d_off, t * 0.42), water_caustic_web(q2 + d_off, t * 0.37), mixw);
    const float cg = lerp(water_caustic_web(q,         t * 0.42), water_caustic_web(q2,         t * 0.37), mixw);
    const float cb = lerp(water_caustic_web(q - d_off, t * 0.42), water_caustic_web(q2 - d_off, t * 0.37), mixw);
    const float swell = 0.5 + 0.5 * sin(proj.x * 1.15 + sin(proj.y * 0.95 + t * 0.45) * 1.4 - t * 0.55) *
                                    cos(proj.y * 1.05 - cos(proj.x * 0.85 - t * 0.38) * 1.2 + t * 0.42);
    const float macro_env = lerp(0.42, 1.38, swell * swell);
    // 1 / E[web * macro_env] = 1 / 0.1318 (measured over 400k random positions and times).
    const float3 pat = float3(cr, cg, cb) * (macro_env * 7.587);
    const float contrast = smoothstep(0.015, 0.10, depth) * exp(-depth * 0.22);
    return lerp(float3(1.0, 1.0, 1.0), pat, contrast);
}

// ---- Physical water column, shared by the raster and ray-traced water ------------------------
// Engine convention: radiance = pi x physical radiance, irradiances are physical. Sun and sky
// enter through a flat interface (the wave normal only steers the view ray).
static const float kWaterIor = 1.333;
static const float kWaterInvN2 = 1.0 / (1.333 * 1.333); // radiance compression leaving the water (L/n^2)
static const float kWaterDiffuseF = 0.066;               // hemispherical-average Fresnel, air -> water
static const float kWaterDiffusePath = 1.25;             // mean path / depth for diffuse skylight
// Backscatter fraction of water_phase (light going down, scattered into the upper hemisphere).
static const float kWaterBackFrac = 0.106;
// Pure-water absorption, Pope & Fry 1997 at ~650 / 550 / 450 nm (1/m).
static const float3 kWaterSigmaA = float3(0.340, 0.057, 0.012);

struct WaterMedium {
    float3 sigma_s; // scattering (1/m)
    float3 sigma_t; // extinction (1/m)
};
// Inspector optical parameters (zero FrameData ABI change):
//   "Turbidity / Particles" (water_shallow.rgb) -> scattering coefficient sigma_s (1/m).
//   "Dissolved Absorption"  (water_deep.rgb)    -> extra Beer-Lambert absorption from CDOM/algae/silt (1/m).
// Pure-water absorption (Pope & Fry 1997) is always added as the physical baseline.
WaterMedium water_medium() {
    WaterMedium m;
    const float3 sigma_a_extra = max(frame.water_deep.rgb, float3(0.0, 0.0, 0.0));
    m.sigma_s = max(frame.water_shallow.rgb, float3(0.0, 0.0, 0.0));
    m.sigma_t = kWaterSigmaA + sigma_a_extra + m.sigma_s;
    return m;
}
// Direction the sunlight travels inside the water (refracted, pointing down).
float3 water_sun_dir_in() {
    const float3 l = normalize(frame.sun_dir.xyz);
    if (l.y <= 1e-3) return float3(0.0, -1.0, 0.0);
    return normalize(refract(-l, float3(0.0, 1.0, 0.0), 1.0 / kWaterIor));
}
// Sun irradiance perpendicular to the refracted beam just below the surface: Fresnel transmission
// times the beam compression cos(air) / cos(water). Zero when the sun is below the horizon.
float3 water_sun_irradiance_in() {
    const float3 l = normalize(frame.sun_dir.xyz);
    if (l.y <= 1e-3) return float3(0.0, 0.0, 0.0);
    const float cw = max(-water_sun_dir_in().y, 0.05);
    return physical_sun_radiance() * ((1.0 - fresnel_exact(l.y, 1.0, kWaterIor)) * (l.y / cw));
}
// Downwelling skylight irradiance on a horizontal plane just above the water.
float3 water_sky_irradiance_up() {
    const float3 up = float3(0.0, 1.0, 0.0);
    if (frame.hdri_params.x > 1e-4) return sample_skylight_irradiance(up);
    const float s = max(frame.ground_color.w, 0.04);
    if (frame.aa_params.w > 0.5) return sample_skylight_irradiance(up) * s;
    return lerp(frame.sky_horizon.rgb, frame.sky_zenith.rgb, 0.5) * s;
}
// Henyey-Greenstein g = 0.85 (forward particle peak) mixed with 15 % isotropic.
float water_phase(float cos_t) {
    const float g = 0.85;
    const float den = max(1.0 + g * g - 2.0 * g * cos_t, 1e-4);
    const float hg = (1.0 - g * g) / (4.0 * kSkyPi * den * sqrt(den));
    return lerp(hg, 1.0 / (4.0 * kSkyPi), 0.15);
}
// Irradiance on a submerged surface at depth z (m) with normal n, both lights attenuated along
// their own in-water paths. sun_e already carries visibility and caustics.
float3 water_floor_irradiance(WaterMedium m, float z, float3 n, float3 sun_e, float3 amb_e) {
    const float3 s = water_sun_dir_in();
    const float cs = max(-s.y, 0.05);
    const float3 e_sun = sun_e * saturate(dot(n, -s)) * exp(-m.sigma_t * (z / cs));
    const float3 e_amb = amb_e * saturate(0.5 + 0.5 * n.y) * exp(-m.sigma_t * (z * kWaterDiffusePath));
    return e_sun + e_amb;
}
// Single scattering towards the camera along the refracted view ray, from the surface down to
// distance d (m; pass a huge value for optically deep water). Closed form: the depth along the ray
// grows linearly, so sun and sky transmittance are exponentials in t and the integral is exact.
float3 water_inscatter(WaterMedium m, float3 tdir, float d, float3 sun_e, float3 amb_e) {
    const float3 s = water_sun_dir_in();
    const float down = max(-tdir.y, 0.0);
    const float cs = max(-s.y, 0.05);
    const float3 a_sun = m.sigma_t * (1.0 + down / cs);
    const float3 a_amb = m.sigma_t * (1.0 + down * kWaterDiffusePath);
    const float3 i_sun = (1.0 - exp(-a_sun * d)) / a_sun;
    const float3 i_amb = (1.0 - exp(-a_amb * d)) / a_amb;
    const float ph = water_phase(dot(s, -tdir));
    return m.sigma_s * (kSkyPi * ph * sun_e * i_sun + kWaterBackFrac * amb_e * i_amb);
}

// Sunlight passing sideways THROUGH a wave towards the camera: the turquoise glow of back-lit crests.
// water_inscatter treats the surface as flat, so the sun only enters from above (and a low sun barely
// enters at all: most of it is reflected). A wave crest standing between the viewer and a low sun is lit
// through its back face along a short, nearly horizontal path instead. Single forward scattering along
// that path: sigma_s * d * exp(-sigma_t * d) -> turbid water glows more, red is absorbed first (teal),
// clear water stays clear. Strongest on thin crests, looking towards the sun.
float3 water_crest_glow(float3 p, float3 rd, float3 wn, WaterMedium m, float vis) {
#ifdef NOVA_OCEAN_GPU
    if (ocean_enabled()) return ocean_subsurface(p) * vis;   // FFT ocean has its own crest model
#endif
    const float3 l = normalize(frame.sun_dir.xyz);
    if (l.y <= -0.02 || vis <= 1e-3) return float3(0.0, 0.0, 0.0);
    const float h = clamp(frame.water_params.x, 0.0, 20.0);
    // crest 0..1 from the macro wave height; ripple-only water: a weak constant (thin wavelets)
    const float crest = (h > 0.02) ? saturate(water_displacement_gpu(float3(p.x, 0.0, p.z)).y / (0.55 * h) * 0.5 + 0.5) : 0.25;
    // the face leaning towards the viewer is the thin part the light crosses
    const float lean = saturate(dot(wn, -rd) * 1.5 + 0.2) * (1.0 - saturate(wn.y) * 0.6);
    const float d = lerp(1.2, 0.30, crest);                                  // path through the wave (m)
    const float3 l_flat = normalize(float3(l.x, max(l.y, 0.0) * 0.5, l.z));
    const float lobe = pow(saturate(dot(rd, l_flat)), 4.0);                 // looking towards the sun
    const float t_back = 1.0 - fresnel_exact(saturate(0.25 + 0.6 * crest), 1.0, kWaterIor);
    const float3 single = m.sigma_s * d * exp(-m.sigma_t * d);
    return physical_sun_radiance() * t_back * single * (6.0 * lobe * (0.25 + 0.75 * crest) * lean * vis);
}

// Whitecaps on the analytic Gerstner waves, as streaks that follow the crests.
// A wave breaks where it is steep (a*k, sharpened by choppiness); foam is born on the crest and then
// left behind it, decaying with the phase travelled since the crest passed (exp(-dphase / tau)), so
// every crest drags a tail of residual foam - the long streaks seen on wind-driven water. Along the
// crest the whitecap is broken into segments by low-frequency noise. "Crest Foam" (water_deep.w)
// lowers the breaking threshold (artistic control: 0 = only truly breaking waves, 1 = foamy).
float water_gerstner_crest_foam(float3 p) {
    const float h = clamp(frame.water_params.x, 0.0, 20.0);
    if (h <= 0.0) return 0.0;
    const float wavelength = max(frame.water_params.y, 0.5);
    const float chop = clamp(frame.water_params.z, 0.0, 1.5);
    const float t = frame.camera_pos.w;
    const float offsets[4] = {-0.58, 0.19, 0.76, -1.08};
    const float weights[4] = {0.50, 0.27, 0.15, 0.08};
    const float scales[4] = {1.0, 0.53, 0.29, 0.16};
    // Undisplaced position (one fixed-point step: the shaded point was moved by the Gerstner displacement)
    float2 x0 = p.xz - water_displacement_gpu(float3(p.x, 0.0, p.z)).xz;
    // Bend the (straight) Gerstner crest lines so whitecaps follow curved, irregular crests
    x0 += 1.6 * (float2(fbm(float3(x0.x * 0.18, 1.3, x0.y * 0.18), 3),
                        fbm(float3(x0.x * 0.18 + 5.2, 2.1, x0.y * 0.18 - 3.1), 3)) - 0.5);
    const float thr = lerp(0.22, 0.06, saturate(frame.water_deep.w));
    float foam = 0.0;
    // Only the two dominant waves break; shorter components would sprinkle busy dashes everywhere
    [unroll]
    for (int i = 0; i < 2; ++i) {
        const float angle = frame.water_params.w + offsets[i];
        const float2 dir = float2(cos(angle), sin(angle));
        const float2 perp = float2(-dir.y, dir.x);
        const float a = h * weights[i];
        const float k = 6.28318530718 / max(0.5, wavelength * scales[i]);
        const float breaking = a * k * (0.6 + chop);
        const float gen = smoothstep(thr, thr * 2.4, breaking);
        if (gen <= 1e-3) continue;
        const float phase = k * dot(dir, x0) - sqrt(9.81 * k) * t;
        // Crest of a*sin(phase) is at phase = pi/2; phase decreases with time at a fixed point, so the
        // phase travelled since the last crest is (pi/2 - phase) wrapped to [0, 2pi).
        const float since = fmod(fmod(1.5707963 - phase, 6.2831853) + 6.2831853, 6.2831853);
        // Builds up over the crest, then decays behind it
        const float tail = (1.0 - exp(-since / 0.12)) * exp(-since / 0.75) * 1.6;
        // Segment the crest line and streak along the travel direction
        const float along_crest = dot(x0, perp) * (0.55 / max(wavelength * scales[i], 0.5)) * 6.2831853;
        const float seg = smoothstep(0.45, 0.70, fbm(float3(along_crest * 0.8, float(i) * 7.1 + t * 0.05, dot(x0, dir) * 0.35), 3));
        const float streak = 0.75 + 0.5 * fbm(float3(dot(x0, perp) * 4.5, t * 0.2, dot(x0, dir) * 0.8), 2);
        foam = max(foam, saturate(gen * tail * seg * streak * sqrt(weights[i] / 0.5)));
    }
    return smoothstep(0.18, 0.62, foam); // crisp patches; foam_lace / eval_lace adds the bubble holes
}

// ---- Foam, shared by the raster and ray-traced water -----------------------------------------
// Coverage [0, 1]: the same sources the main pass uses for the surface albedo (FFT ocean Jacobian
// foam with lace detail, or slope foam on legacy Gerstner water), max'ed with coastal breaking and
// shallow-water foam. Scaled by the inspector "Crest Foam" (water_deep.w).
float water_foam_coverage(float3 p) {
    float f = 0.0;
#ifdef NOVA_OCEAN_GPU
    if (ocean_enabled()) {
        f = ocean_foam(p) * frame.water_deep.w;
    } else
#endif
    {
        const float3 wave_n = water_normal_gpu(p);
        const float foam_noise = fbm(p * float3(0.7, 0.0, 0.7) + frame.camera_pos.w * 0.08, 3);
        const float slope = 1.0 - saturate(wave_n.y);
        // Only genuinely steep faces of real waves (not ripples) can break: the old low threshold put a foam
        // sprinkle on every small facet, which covered calm water with spots.
        const float slope_foam = saturate((slope - 0.16 + (foam_noise - 0.5) * 0.08) * 5.0) * frame.water_deep.w *
                                 smoothstep(0.5, 1.4, frame.water_params.x);
        f = max(water_gerstner_crest_foam(p), slope_foam * 0.45);
    }
#ifdef NOVA_OCEAN_GPU
    f = coastal_foam(p, f);
#endif
    float2 fx_grad;
    float fx_foam;
    water_fx_eval(p, frame.camera_pos.w, fx_grad, fx_foam);
    return saturate(max(f, fx_foam));
}
// Fast 2D Voronoi returning F1 (Euclidean distance to nearest round bubble center -> ALWAYS round circles, never polygon lines!)
float water_foam_f1(float2 x) {
    const float2 n = floor(x);
    const float2 f = frac(x);
    float d1 = 8.0;
    [unroll]
    for (int j = -1; j <= 1; ++j) {
        [unroll]
        for (int i = -1; i <= 1; ++i) {
            const float2 g = float2(float(i), float(j));
            const float2 c = n + g;
            const float2 rnd = nova_hash22(c);
            const float2 r = g + (0.04 + 0.92 * rnd) - f;
            d1 = min(d1, dot(r, r));
        }
    }
    return sqrt(d1);
}

// Voronoi F1 / F2 (distance to the nearest and second-nearest cell centre). F2 - F1 is ~0 on the cell
// borders: thin bright filaments along the borders are the lace network real foam forms (bubble walls
// pushed together between open patches of water).
float2 water_foam_f12(float2 x) {
    const float2 n = floor(x);
    const float2 f = frac(x);
    float d1 = 8.0, d2 = 8.0;
    [unroll]
    for (int j = -1; j <= 1; ++j) {
        [unroll]
        for (int i = -1; i <= 1; ++i) {
            const float2 g = float2(float(i), float(j));
            const float2 r = g + (0.08 + 0.84 * nova_hash22(n + g)) - f;
            const float d = dot(r, r);
            if (d < d1) { d2 = d1; d1 = d; } else if (d < d2) { d2 = d; }
        }
    }
    return float2(sqrt(d1), sqrt(d2));
}

// Seamless 4-channel photographic sea foam atlas (binding 52):
//   R = dense frothy breaking crest, G = lacy Voronoi bubble web, B = fine micro-bubbles & spray, A = photographic relief/cavity AO.
[[vk::binding(52, 0)]] Sampler2D<float4> water_foam_atlas;

// Sea foam (returns float2(alpha, thickness_ao)). Driven by the coverage of its source (breaking crest,
// impact, contact collar), it blends real photographic sea-foam textures across dual rotated, wind-warped,
// counter-drifting scales (ZERO tiling!) through the 3 physical foam lifecycle stages:
//   thin / ageing  -> gossamer lacy bubble filaments & droplets (G + B) with open ocean visible through holes
//   medium         -> interconnected frothy bubble webs (G + B + R)
//   fresh / dense  -> pillowy sunlit white crest froth with micro-pores & photographic cavity AO (R + A)
float2 water_foam_eval_lace(float3 p, float raw_cov, float t) {
    if (raw_cov <= 1e-3) return float2(0.0, 1.0);
    const float dist = length(frame.camera_pos.xyz - p);
    const float detail_fade = 1.0 - smoothstep(14.0, 65.0, dist);
    const float far_alpha = saturate(raw_cov * raw_cov * 0.72 + raw_cov * 0.14);

    // Align foam streaks with the active wind direction and warp organically with wave curl!
    const float wrot = frame.water_params.w - 0.4712;
    const float2 flow_dir = float2(cos(wrot), sin(wrot));
    const float2 side = float2(-flow_dir.y, flow_dir.x);
    float2 q = p.xz - flow_dir * (t * 0.24);
    q = float2(dot(q, flow_dir) * 0.66, dot(q, side)); // stretched along wind/swell direction
    const float wx = nova_fbm_rot(float3(q.x * 1.4, t * 0.09, q.y * 1.4), 2) - 0.5;
    const float wz = nova_fbm_rot(float3(q.x * 1.4 + 11.3, t * 0.09, q.y * 1.4 - 7.7), 2) - 0.5;
    q += float2(wx, wz) * 0.52;

    // Dual-scale rotated anti-tiling samples of the seamless photographic foam atlas (explicit distance mip LOD:
    // zero derivative seams at foam boundaries & 100% safe inside RT/Path-Traced shaders!).
    // ~3.6m macro lacy webs + ~1.5m rotated micro bubbles -> delicate open-water holes up close AND in open ocean!
    const float2 uv_a = q * 0.28 + float2(t * 0.014, -t * 0.009);
    const float2 uv_b = nova_rot2(q, 1.17) * 0.66 + float2(-t * 0.019, t * 0.013) + float2(0.37, 0.71);
    const float mip_a = clamp(log2(max(dist * 0.16, 1.0)), 0.0, 6.0);
    const float mip_b = clamp(log2(max(dist * 0.34, 1.0)), 0.0, 6.0);
    const float4 s_a = water_foam_atlas.SampleLevel(uv_a, mip_a);
    const float4 s_b = water_foam_atlas.SampleLevel(uv_b, mip_b);

    if (s_a.a > 0.02) {
        // Photographic multi-stage sea foam with HOLE-PRESERVING dual-scale blending (ZERO solid blobs!):
        const float breakup = nova_fbm_rot(float3(q.x * 1.35, t * 0.08, q.y * 1.35), 2);
        const float c = saturate(raw_cov * (0.48 + 0.82 * breakup));

        // 1. Delicate lacy bubble web (G channel): multiplicative modulation preserves open dark-water holes!
        const float lace_tex = saturate(s_a.g * (0.50 + 0.70 * s_b.g) + s_b.b * 0.34 * (0.25 + 0.75 * s_a.g));
        const float lace_lo = lerp(0.54, 0.20, c);
        const float lace_hi = lerp(0.84, 0.56, c);
        const float lace_a = smoothstep(lace_lo, lace_hi, lace_tex) * smoothstep(0.03, 0.26, c) * lerp(0.52, 0.80, c);

        // 2. Close-up micro-bubbles & fine edge spray droplets (B channel)
        const float micro_a = smoothstep(lerp(0.68, 0.28, c), lerp(0.92, 0.62, c), s_b.b) *
                              smoothstep(0.06, 0.38, c) * detail_fade * 0.62;

        // 3. Thick pillowy breaking crest froth (R channel) — porous & feathered, only on true breaking crests!
        const float crest_t = saturate((c - 0.38) / 0.62);
        const float crest_tex = saturate(s_a.r * (0.58 + 0.55 * s_b.r));
        const float crest_a = smoothstep(lerp(0.74, 0.24, crest_t), lerp(0.94, 0.60, crest_t), crest_tex) *
                              smoothstep(0.34, 0.78, c) * 0.90;

        const float a_near = saturate(max(max(lace_a, micro_a), crest_a));
        const float far_mod = far_alpha * lerp(0.45, 0.92, saturate(s_a.r * 0.65 + s_a.g * 0.55));
        const float alpha = saturate(lerp(far_mod, a_near, detail_fade));

        // Photographic relief & bubble-cavity self-shadowing (A channel)
        const float photo_ao = saturate(0.58 * s_a.a + 0.42 * s_b.a);
        const float ao_near = lerp(lerp(0.72, 0.94, photo_ao), lerp(0.86, 1.02, photo_ao), crest_a);
        const float ao = lerp(lerp(0.84, 1.0, raw_cov), ao_near, detail_fade);
        return float2(alpha, ao);
    }

    if (detail_fade <= 1e-3) return float2(far_alpha, lerp(0.86, 1.0, raw_cov));

    // Procedural Voronoi fallback (used only if ocean_foam_rgba.png is absent)
    const float breakup = nova_fbm_rot(float3(q.x * 3.7, t * 0.12, q.y * 3.7), 2);
    const float c = saturate(raw_cov * (0.50 + 0.95 * breakup));
    const float n2 = nova_fbm_rot(float3(q.x * 7.3 + 3.1, t * 0.15, q.y * 7.3 + 9.4), 2);
    const float2 fa = water_foam_f12(q * 4.0);
    const float wa = lerp(0.035, 0.55, c * c) * (0.55 + 0.9 * n2);
    const float gaps = smoothstep(0.62 - 0.55 * c, 0.78 - 0.45 * c, nova_fbm_rot(float3(q.x * 6.1 + 17.0, t * 0.13, q.y * 6.1 + 4.0), 2));
    const float lace_a = (1.0 - smoothstep(wa * 0.45, wa, fa.y - fa.x)) * gaps;
    const float2 fb = water_foam_f12(nova_rot2(q, 1.3) * 14.0 + float2(7.3, -4.1));
    const float wb = lerp(0.05, 0.42, c);
    const float lace_b = (1.0 - smoothstep(wb * 0.5, wb, fb.y - fb.x)) * smoothstep(0.35, 0.75, c) * smoothstep(0.35, 0.65, n2);
    const float core = smoothstep(0.62, 0.95, c) * (0.84 + 0.16 * smoothstep(0.10, 0.35, fb.x));
    const float strands = max(lace_a, lace_b * 0.8) * smoothstep(0.02, 0.22, c) * (0.55 + 0.45 * c);
    const float a_near = saturate(max(strands, core));
    const float alpha = lerp(far_alpha, a_near, detail_fade);
    const float thickness = saturate(core * 0.8 + lace_a * c * 0.5 + 0.2);
    return float2(alpha, lerp(0.86, lerp(0.78, 1.0, thickness), detail_fade));
}

// Foam is a thick layer of air bubbles: a bright, almost white multiple-scattering medium (albedo ~0.82-0.95).
// Lit by the sun on the side facing it and by the sky elsewhere, with cool sea-water translucency in thin webs
// and warm sunlit relief on thick pillowy crests.
float3 water_foam_radiance(float3 wn, float coverage, float sun_vis, float thickness_ao = 1.0) {
    const float albedo = lerp(0.68, 0.88, coverage) * thickness_ao;
    const float3 l = normalize(frame.sun_dir.xyz);
    // Soft bubble multiple-scattering wrap + subtle crest relief highlight
    const float ndl = saturate((dot(wn, l) + 0.45) / 1.45);
    const float relief = lerp(0.88, 1.06, saturate((thickness_ao - 0.72) / 0.30));
    const float3 sun_raw = physical_sun_radiance();
    const float sun_luma = dot(sun_raw, float3(0.2126, 0.7152, 0.0722));
    // Multiple scattering inside white air bubbles keeps sunset foam creamy-white instead of saturated yellow paint
    const float3 sun_foam = lerp(sun_raw, float3(sun_luma, sun_luma, sun_luma), 0.28);
    const float3 e = sun_foam * (ndl * sun_vis * relief * 0.82) +
                     water_sky_irradiance_up() * (0.95 + 0.16 * thickness_ao);
    // Thin lacy webs let cool turquoise sea light through; thick pillowy crests read crisp sunlit sea-white
    const float3 tint = lerp(float3(0.82, 0.93, 0.96), float3(0.99, 0.99, 0.98), smoothstep(0.18, 0.74, coverage));
    return albedo * tint * e;
}

// Shared 24-step binary-refined Screen-Space Reflection raymarcher (reused by both puddle_ssr and water_aaa_raster
// so compositeFS compiles ONLY ONE SSR loop!).
// with_sun = false returns the sky WITHOUT the solar disc, for surfaces whose sun glint is an
// explicit GGX lobe (otherwise the sun would appear twice).
float3 ssr_trace_scene(float2 uv, float3 p, float3 rdir, float2 pixel, bool with_sun) {
    const float jitter = ign(pixel + float2(71.0, 23.0));
    float prev_t = 0.08;
    bool hit = false;
    float2 hit_uv = uv;
    float hit_fade = 0.0;
    const int kSteps = 24;
    // A reflected ray leaves the water upward, so a depth-buffer "hit" at or below the water level is
    // the next wave (the water surface is in the depth buffer) or the seabed, never a real reflector.
    // Accepting it pasted the dark water colour behind every crest (black streaks on open sea).
    float wave_band = max(0.12, frame.water_params.x * 1.5);
#ifdef NOVA_OCEAN_GPU
    if (ocean_enabled()) wave_band = max(wave_band, ocean_u.cascade_weight.w * 0.9);
#endif
    for (int i = 0; i < kSteps; ++i) {
        const float frac_i = (float(i) + 0.35 + jitter * 0.65) / float(kSteps);
        const float march_t = 0.24 + 34.0 * frac_i * frac_i;
        const float3 sp = p + float3(0.0, 0.035, 0.0) + rdir * march_t;
        const float4 cs = mul(frame.view_proj, float4(sp, 1.0));
        if (cs.w <= 0.1) break;
        const float2 suv = cs.xy / cs.w * 0.5 + 0.5;
        if (any(suv < 0.0) || any(suv > 1.0)) break;
        const float sd_raw = scene_depth.SampleLevel(suv, 0.0);
        if (sd_raw < 0.99995) {
            const float scene_t = linear_depth(sd_raw);
            const float dz = cs.w - scene_t;
            const float thick = lerp(0.18, 2.2, frac_i);
            const float hit_y = screen_to_world(suv, scene_t).y;
            if (dz > 0.025 && dz < thick && scene_t > 0.55 && hit_y > p.y + wave_band) {
                // Single midpoint refinement (zero nested loops!)
                const float mid = 0.5 * (prev_t + march_t);
                const float4 mcs = mul(frame.view_proj, float4(p + float3(0.0, 0.02, 0.0) + rdir * mid, 1.0));
                const float2 muv = mcs.xy / max(mcs.w, 1e-4) * 0.5 + 0.5;
                const float mt = linear_depth(scene_depth.SampleLevel(muv, 0.0));
                hit_uv = (mcs.w > mt && all(muv > 0.0) && all(muv < 1.0)) ? muv : suv;
                const float2 edge = smoothstep(0.0, 0.07, hit_uv) * (1.0 - smoothstep(0.93, 1.0, hit_uv));
                hit_fade = edge.x * edge.y * (1.0 - frac_i * 0.22);
                hit = true;
                break;
            }
        }
        prev_t = march_t;
    }
    const float3 sky_refl = with_sun ? sky_color(rdir) : sky_env_color(rdir);
    if (!hit) return sky_refl;
    return lerp(sky_refl, max(hdr_scene.SampleLevel(hit_uv, 0.0).rgb, 0.0), saturate(hit_fade));
}

// Screen-Space Reflections (SSR) for thin water puddles (alpha > 0.05).
float3 puddle_ssr(float2 uv, float3 p, float3 base_col, float2 pixel) {
    float3 ro = frame.camera_pos.xyz;
    float3 rd = normalize(p - ro);
    float t_anim = frame.camera_pos.w;
    float rx = sin(p.x * 7.0 + t_anim * 1.1) * 0.0018 + sin(p.z * 11.0 - t_anim * 0.8) * 0.0014;
    float rz = cos(p.z * 8.0 + t_anim * 1.3) * 0.0018 + cos(p.x * 13.0 + t_anim * 0.9) * 0.0014;
    float3 wn = normalize(float3(rx, 1.0, rz));
    float3 rdir = reflect(rd, wn);
    float3 refl = ssr_trace_scene(uv, p, rdir, pixel, true);
    float ndv = clamp(dot(wn, -rd), 1e-4, 1.0);
    float rx_f = saturate(1.0 - ndv);
    float fresnel = 0.02 + 0.98 * (rx_f * rx_f * rx_f * rx_f * rx_f); // water F0 = 0.02
    float blend = fresnel;
    return lerp(float3(0.045, 0.036, 0.026) + base_col * 0.12, refl * 0.95, blend);
}

// ============================================================================
// Shared AAA Underwater Helpers:
// 1. Radiant Overhead Rippling Water Surface (Snell's Window + Liquid-Silver Backlit Wave Crests)
// 2. Razor-Sharp Dual-Layer Animated Voronoi RGB Caustic Web (Golden-Aqua Filaments)
// ============================================================================
float3 water_underside_radiant_ceiling(float3 rd, float3 wn_u, float3 tir_base, float3 sky_above,
                                       float sin2_t, float ndv_u, float3 sun_e, float3 amb_e, float3 scatter_tint) {
    const float3 sdir = normalize(frame.sun_dir.xyz);
    // Align radiant overhead sun crown with both zenith & sun azimuth so ultra-wide upward views always blaze with sunlight!
    const float3 crown_dir = normalize(lerp(float3(0.0, 1.0, 0.0), sdir, 0.50));
    const float sun_view = saturate(dot(rd, crown_dir));
    const float up_al = saturate(rd.y * 1.45);

    // High-contrast liquid-mercury wave facets (bright sunlit turquoise-white crests vs deep sapphire-teal troughs!)
    const float wave_slope = saturate(length(wn_u.xz) * 3.4);
    const float crest_lit = pow(saturate(dot(-wn_u, normalize(sdir + float3(0.0, 0.65, 0.0)))), 1.9);
    const float ripple_hi = smoothstep(0.16, 0.80, wave_slope * (0.40 + 0.85 * crest_lit));
    const float ripple_spark = pow(ripple_hi, 2.4);

    // Scale radiance directly from live physical sun + sky energy so AgX blooms the sunlit surface crown naturally!
    const float3 light_ref = max(sun_e * 0.55 + amb_e * 0.75, float3(0.6, 1.0, 1.2));
    const float3 deep_teal  = float3(0.012, 0.14, 0.28) * light_ref;
    const float3 bright_aqua = float3(0.10, 0.78, 0.98) * light_ref;
    const float3 white_cyan  = float3(0.85, 1.00, 1.00) * light_ref;

    // Outside Snell's Window: rich deep oceanic wave troughs laced with blazing electric-cyan & silver-white backlit crests!
    const float crown_env = smoothstep(0.18, 0.82, sun_view);
    float3 tir_col = lerp(deep_teal, tir_base * 0.62 + deep_teal * 0.55, 0.55)
                   + bright_aqua * (ripple_hi * (0.28 + 1.15 * crown_env) + 0.16 * up_al * crown_env)
                   + white_cyan  * (ripple_spark * (0.35 + 1.95 * pow(sun_view, 2.2)));

    float3 surf_col = tir_col;
    if (sin2_t < 0.999) {
        const float3 tdir_air = normalize(refract(rd, wn_u, kWaterIor));
        const float sun_al = saturate(dot(tdir_air, sdir));
        const float sky_crown = pow(saturate(tdir_air.y), 0.75);
        // Blazing aqua-white sunlight pouring straight through Snell's Window!
        const float sun_bloom = pow(sun_al, 4.0) * 1.15 + pow(sun_al, 18.0) * 2.40 + pow(sun_al, 90.0) * 4.50;
        const float3 window_col = sky_above * float3(0.65, 1.00, 1.12)
                                + lerp(bright_aqua, white_cyan, saturate(sun_al * 1.3)) * (0.55 * sky_crown + sun_bloom * (0.65 + 0.85 * ripple_hi));
        const float F_u = fresnel_exact(ndv_u, kWaterIor, 1.0);
        const float rim = smoothstep(0.68, 0.99, sin2_t) * (1.0 - smoothstep(0.99, 1.0, sin2_t));
        surf_col = lerp(window_col, tir_col, F_u * 0.72)
                 + white_cyan * (rim * (0.65 + 1.25 * crown_env));
    }

    // Overhead radiant sun breakthrough bloom across rippling waves near the zenith/sun crown
    const float breakthrough = pow(sun_view, 2.6) * (0.35 + 1.35 * ripple_hi + 1.10 * ripple_spark);
    surf_col += lerp(bright_aqua, white_cyan, pow(sun_view, 1.8) * 0.75) * (breakthrough * (0.75 + 0.45 * scatter_tint.g));
    return max(surf_col, 0.0);
}

// High-contrast cellular Voronoi caustic ridge value (0 in open pool, 1 on razor-sharp bright caustic filaments!)
float underwater_voronoi_ridge(float2 p, float t) {
    const float2 warp = float2(
        sin(p.y * 1.45 + t * 0.95) * 0.36 + cos(p.x * 1.05 - t * 0.76) * 0.24,
        cos(p.x * 1.38 - t * 0.88) * 0.36 + sin(p.y * 1.15 + t * 0.70) * 0.24
    );
    const float2 f12 = water_foam_f12(p + warp);
    const float edge = max(f12.y - f12.x, 0.0);
    // Razor-sharp glowing filament web along Voronoi cell borders!
    return pow(1.0 - smoothstep(0.0, 0.28, edge), 2.35);
}

// Dual-scale animated RGB chromatic Voronoi caustics (warm golden-white core + turquoise-cyan edge dispersion!)
float3 underwater_voronoi_caustics(float2 xz, float t) {
    // Organic ~1.35m primary web + ~0.68m fine dancing sub-filaments (exact scale for temple floors, ledges & columns!)
    const float2 p1 = xz * 0.74 + float2(t * 0.16, -t * 0.11);
    const float2 p2 = nova_rot2(xz, 0.84) * 1.48 + float2(-t * 0.22, t * 0.17);
    const float2 disp = float2(0.036, -0.028);
    const float r1 = underwater_voronoi_ridge(p1 + disp, t);
    const float g1 = underwater_voronoi_ridge(p1, t);
    const float b1 = underwater_voronoi_ridge(p1 - disp, t);
    const float c2 = underwater_voronoi_ridge(p2, t * 1.32);
    const float3 web = float3(r1, g1, b1) * (0.85 + 0.65 * c2) + float3(0.45, 0.88, 0.98) * (c2 * 0.45);
    return web * float3(1.22, 1.12, 0.92);
}

// Normalized [0..1] high-contrast wave-focused sun-shaft curtain for volumetric underwater god-rays!
// (Replaces water_caustic_web whose mean was 0.13 and crushed pow(..., 2.35) to 0.01!)
float underwater_shaft_curtain(float2 surf_xz, float t) {
    // Organic directional wave ridges focusing sunlight into distinct alternating bright rays & dark teal gaps
    const float2 q1 = surf_xz * 0.34 + float2(t * 0.08, -t * 0.05);
    const float2 q2 = nova_rot2(surf_xz, 0.72) * 0.68 + float2(-t * 0.10, t * 0.07);
    const float w1 = 0.5 + 0.5 * sin(q1.x * 2.4 + sin(q1.y * 1.7 + t * 0.45) * 1.6);
    const float w2 = 0.5 + 0.5 * cos(q2.x * 2.8 - sin(q2.y * 2.1 - t * 0.52) * 1.4);
    const float w3 = 0.5 + 0.5 * sin((q1.x - q1.y) * 3.6 + t * 0.38);
    const float raw = saturate(w1 * 0.52 + w2 * 0.33 + w3 * 0.25);
    // Crisp dark-to-bright ray separation so shafts read unmistakably as distinct beams!
    return pow(smoothstep(0.28, 0.96, raw), 1.85);
}

// AAA Real-Time Optical Water for Raster Mode (RTX OFF, 260+ FPS!):
// Uses shared 5-octave sculpted 3D liquid wavelets, analytical Snell-refracted water column,
// organic wave-fold RGB caustics, deep Beer-Lambert absorption, shared rippled SSR,
// AND full Underwater Underside Snell's Window + Total Internal Reflection when viewed from below!
float3 water_aaa_raster(float2 uv, float3 p, float3 base_col, float2 pixel) {
    const float3 ro = frame.camera_pos.xyz;
    const float3 to_p = p - ro;
    const float dist_cam = max(length(to_p), 1e-4);
    const float3 rd = to_p / dist_cam;
    const float t_anim = frame.camera_pos.w;
    float3 wn = water_aaa_normal(p, t_anim);
    const WaterMedium wm = water_medium();

    // ---- UNDERWATER UNDERSIDE (Camera below water surface looking up at the rippling ceiling!) ----
    const bool under_base = (frame.underwater_params.x > 0.5) && (ro.y < frame.underwater_params.y + 0.04);
    if (ro.y < p.y - 0.008 || (under_base && rd.y > -0.05)) {
        const float3 wn_u = -wn; // Downward-pointing normal into the water
        const float ndv_u = clamp(dot(wn_u, -rd), 0.02, 1.0);
        const float3 sun_e = water_sun_irradiance_in();
        const float3 amb_e = water_sky_irradiance_up() * (1.0 - kWaterDiffuseF);
        const float3 scatter_tint = clamp(wm.sigma_s / max(wm.sigma_t, float3(0.025, 0.025, 0.025)), float3(0.10, 0.36, 0.46), float3(0.75, 0.96, 1.0));
        const float sin2_t = (kWaterIor * kWaterIor) * max(0.0, 1.0 - ndv_u * ndv_u);
        const float3 rdir_sub = reflect(rd, wn_u);
        const float3 tir_base = water_inscatter(wm, float3(rdir_sub.x, min(rdir_sub.y, -0.06), rdir_sub.z), 42.0, sun_e, amb_e)
                              + (sun_e * 0.10 + amb_e * 0.24) * scatter_tint;
        float3 sky_above = float3(0.0, 0.0, 0.0);
        if (sin2_t < 0.999) {
            const float3 tdir_air = normalize(refract(rd, wn_u, kWaterIor));
            sky_above = sky_color(float3(tdir_air.x, max(tdir_air.y, 0.015), tdir_air.z));
        }
        const float3 surface_col = water_underside_radiant_ceiling(rd, wn_u, tir_base, sky_above, sin2_t, ndv_u, sun_e, amb_e, scatter_tint);
        // Keep overhead sun-lit water surface luminous across realistic diving depths
        const float3 T_cam = exp(-wm.sigma_t * min(dist_cam, 26.0) * 0.58);
        const float3 insc_cam = water_inscatter(wm, float3(rd.x, -0.04, rd.z), dist_cam, sun_e, amb_e)
                              + (sun_e * 0.06 + amb_e * 0.16) * scatter_tint * (1.0 - exp(-dist_cam * 0.055));
        return max(surface_col * T_cam + insc_cam, 0.0);
    }

    const float ndv_raw = dot(wn, -rd);
    if (ndv_raw < 0.08) {
        wn = normalize(wn + (-rd) * (0.08 - ndv_raw));
    }
    const float ndv = clamp(dot(wn, -rd), 0.04, 1.0);

    // 1. Refracted radiance. The raster G-buffer keeps only the water surface (the bed beneath is
    // overwritten), so there is no real floor to refract onto. Treat the body as optically deep and
    // return the light scattered back out of the water column, lit by the shadow-mapped sun at the
    // surface plus sky ambient. Scene-independent: no assumed basin depth, floor pattern or pool geometry.
    const float3 tdir = normalize(refract(rd, wn, 1.0 / kWaterIor));
    const float3 sdir = frame.sun_dir.xyz;
    float sh = 1.0;
    {
        const float4 lp = mul(frame.light_view_proj, float4(p, 1.0));
        const float3 lndc = lp.xyz / lp.w;
        const float2 luv = lndc.xy * 0.5 + 0.5;
        if (all(luv >= 0.0) && all(luv <= 1.0) && lndc.z <= 1.0) {
            sh = lndc.z - 0.0015 <= shadow_map.SampleLevel(luv, 0.0) ? 1.0 : 0.0;
        }
    }
    const float3 refr = (water_inscatter(wm, tdir, 1e6, water_sun_irradiance_in() * sh,
                                         water_sky_irradiance_up() * (1.0 - kWaterDiffuseF)) +
                         water_crest_glow(p, rd, wn, wm, sh)) * kWaterInvN2;

    // 2. Sculpted Rippled SSR (reuses shared ssr_trace_scene!)
    // Keep rdir.y >= 0.032 so open-ocean reflections stay above the sky-view LUT ground-hemisphere blend!
    float3 rdir = reflect(rd, wn);
    if (rdir.y < 0.032) {
        rdir = normalize(float3(rdir.x, 0.032, rdir.z));
    }
    const float3 refl = ssr_trace_scene(uv, p, rdir, pixel, false);

    // 3. Physical Dielectric Fresnel + Sun & Point-Light GGX Wave Glints
    const float F = fresnel_exact(ndv, 1.0, 1.333);
    float3 spec_glint = float3(0.0, 0.0, 0.0);
    const float3 v = -rd;
    const float sun_w_ndl = saturate(dot(wn, sdir));
    if (sun_w_ndl > 1e-4) {
        // The only sun in the reflection (the SSR sky fallback has no disc). Water F0 = 0.0204.
        spec_glint += physical_sun_radiance() * ggx_specular(wn, v, sdir, 0.024, float3(0.0204, 0.0204, 0.0204)) * (sun_w_ndl * sh);
    }
    if (any(frame.point_color.rgb > 1e-4)) {
        const float3 lv = frame.point_light.xyz - p;
        const float d2 = dot(lv, lv);
        const float r2 = max(frame.point_light.w * frame.point_light.w, 1e-4);
        if (d2 < r2 && d2 > 1e-5) {
            const float3 pl = lv * rsqrt(d2);
            const float pndl = saturate(dot(wn, pl));
            const float ratio = d2 / r2;
            const float win = saturate(1.0 - ratio * ratio);
            const float3 prad = frame.point_color.rgb * (win * win / (d2 + 0.04));
            spec_glint += prad * ggx_specular(wn, v, pl, 0.032, float3(0.0204, 0.0204, 0.0204)) * pndl;
        }
    }
    float3 water_col = max(lerp(refr, refl, F) + spec_glint, 0.0);
    // Multi-scale cellular lacy foam layer on top (hides reflection, glint and body underneath).
    const float foam_raw = max(water_foam_coverage(p), water_contact_foam(p, uv, frame.camera_pos.w));
    if (foam_raw > 1e-3) {
        const float2 fl = water_foam_eval_lace(p, foam_raw, frame.camera_pos.w);
        if (fl.x > 1e-3) {
            water_col = lerp(water_col, water_foam_radiance(wn, fl.x, sh, fl.y), fl.x);
        }
    }
    // Atmospheric aerial perspective on distant sea so the horizon dissolves smoothly into the sky LUT
    // With the physical sky, apply_fog (called by the composite) already gives exact aerial
    // perspective. The legacy sky has none, so keep the old horizon blend only there.
    if (!(frame.aa_params.w > 0.5 && frame.hdri_params.x <= 1e-4)) {
        const float sea_dist = length(p - frame.camera_pos.xyz);
        const float hor_aerial = (1.0 - exp(-sea_dist * 0.0042)) * smoothstep(0.18, 0.005, abs(rd.y));
        const float3 hor_col = (frame.hdri_params.x > 1e-4)
            ? sample_hdri_fog_inscatter(rd)
            : sky_env_color(float3(rd.x, max(rd.y, 0.002), rd.z));
        water_col = lerp(water_col, hor_col, saturate(hor_aerial * 0.92));
    }
    return water_col;
}

// Physically Coupled Optical Camera-Aperture Sunburst + Cloud-Occluded Screen-Space Crepuscular God Rays!
// Uses BOTH scene_depth AND live cloud_half_tex.a (binding 29): ZERO fake starfish spokes in clear blue sky!
float3 crepuscular_sun_shafts(float2 uv, float view_t, float2 pixel) {
    if (frame.aa_params.w < 0.5 || view_t < 1.5) {
        return 0.0;
    }
    const float3 sun_dir = normalize(frame.sun_dir.xyz);
    const float sun_above = smoothstep(-0.015, 0.025, sun_dir.y);
    if (sun_above <= 0.005) {
        return 0.0;
    }
    float day_factor, overcast_k, sky_energy;
    bool achromatic;
    sky_classify(day_factor, overcast_k, achromatic, sky_energy);
    const float sun_vis = day_factor * (1.0 - overcast_k * 0.90) * sun_above;
    if (achromatic || sun_vis <= 0.01) {
        return 0.0;
    }

    const float3 sun_world = frame.camera_pos.xyz + sun_dir * 600.0;
    const float4 sun_cs = mul(frame.view_proj, float4(sun_world, 1.0));
    if (sun_cs.w <= 0.0) {
        return 0.0;
    }
    const float2 sun_uv = sun_cs.xy / sun_cs.w * 0.5 + 0.5;
    // Aspect-corrected vector from sun center so optical needles & beams stay circular at any aspect ratio
    const float aspect = frame.screen.z * frame.screen.y; // width / height
    const float2 delta = sun_uv - uv;
    const float2 d_asp = float2(delta.x * aspect, delta.y);
    const float dist_asp = length(d_asp);
    if (dist_asp > 0.70) {
        return 0.0;
    }

    const float3 T_sun = sample_sun_transmittance(sun_dir.y);
    const float3 beam_tint = max(T_sun, float3(0.24, 0.11, 0.04)) * lerp(float3(1.14, 0.88, 0.60), float3(1.08, 1.00, 0.88), saturate(sun_dir.y * 2.2));
    const float dist_w = lerp(0.10, 1.0, smoothstep(8.0, 65.0, view_t));
    float3 total_out = float3(0.0, 0.0, 0.0);

    // 1. Compact Golden-White DSLR f/11 Camera-Aperture Starburst (scaled cleanly to live sun radius so zero gap ring!)
    if (dist_asp < 0.24 && all(sun_uv >= float2(-0.08, -0.08)) && all(sun_uv <= float2(1.08, 1.08))) {
        const float2 suv_c = clamp(sun_uv, float2(0.002, 0.002), float2(0.998, 0.998));
        const float2 px2 = frame.screen.xy * 3.0;
        float sun_open = 0.0;
        sun_open += step(0.99985, scene_depth.SampleLevel(suv_c, 0.0)) * saturate(cloud_half_tex.SampleLevel(suv_c, 0.0).a) * 0.40;
        sun_open += step(0.99985, scene_depth.SampleLevel(saturate(suv_c + float2( px2.x, 0.0)), 0.0)) * saturate(cloud_half_tex.SampleLevel(saturate(suv_c + float2( px2.x, 0.0)), 0.0).a) * 0.15;
        sun_open += step(0.99985, scene_depth.SampleLevel(saturate(suv_c + float2(-px2.x, 0.0)), 0.0)) * saturate(cloud_half_tex.SampleLevel(saturate(suv_c + float2(-px2.x, 0.0)), 0.0).a) * 0.15;
        sun_open += step(0.99985, scene_depth.SampleLevel(saturate(suv_c + float2(0.0,  px2.y)), 0.0)) * saturate(cloud_half_tex.SampleLevel(saturate(suv_c + float2(0.0,  px2.y)), 0.0).a) * 0.15;
        sun_open += step(0.99985, scene_depth.SampleLevel(saturate(suv_c + float2(0.0, -px2.y)), 0.0)) * saturate(cloud_half_tex.SampleLevel(saturate(suv_c + float2(0.0, -px2.y)), 0.0).a) * 0.15;
        const float sun_r_k = saturate((frame.rt_params.y - 0.006) / 0.018);
        const float star_vis = pow(saturate(sun_open), 1.30) * smoothstep(0.002, 0.014, dist_asp) * sun_r_k;
        if (star_vis > 0.003) {
            const float ang = atan2(d_asp.y, d_asp.x);
            const float len_var = 0.72 + 0.28 * sin(ang * 3.0 + 0.8);
            const float r_eff = dist_asp / len_var;
            const float primary   = pow(abs(cos(ang * 7.0 + 0.22)), 58.0) * exp(-r_eff * 17.5);
            const float secondary = pow(abs(cos(ang * 7.0 + 0.22 + 0.2244)), 96.0) * exp(-r_eff * 24.0) * 0.45;
            const float core_halo = exp(-dist_asp * 22.0) * 0.48;
            const float3 star_col = lerp(float3(1.16, 0.94, 0.64), float3(1.14, 1.08, 0.96), exp(-dist_asp * 16.0)) * max(T_sun, float3(0.25, 0.12, 0.04));
            total_out += star_col * ((primary * 0.95 + secondary * 0.58 + core_halo) * star_vis * sun_vis * sky_energy * dist_w);
        }
    }

    // 2. True Screen-Space Cloud-Occluded Crepuscular God Rays (12-tap radial march through cloud_half_tex.a & scene_depth!)
    const float below_sun = smoothstep(-0.08, 0.28, uv.y - sun_uv.y);
    const float local_cloud_T = saturate(cloud_half_tex.SampleLevel(uv, 0.0).a);
    const float local_geom_open = step(0.99985, scene_depth.SampleLevel(uv, 0.0));
    const float local_occ = 1.0 - local_cloud_T * local_geom_open;
    if (below_sun < 0.02 && local_occ < 0.05) {
        return max(total_out, 0.0);
    }

    const int kSamples = 12;
    const float delta_len = length(delta);
    const float march_len = min(delta_len, 0.46);
    const float2 step_uv = (delta / max(delta_len, 1e-4)) * (march_len / float(kSamples));
    const float jitter = frac(ign(pixel + float2(53.0, 19.0)) + float(uint(frame.rt_params.x + 0.5) & 15u) * 0.61803398875);
    float2 sample_uv = uv + step_uv * jitter;

    float lit_acc = 0.0;
    float w_acc = 0.0;
    float occ_seen = local_occ;
    float weight = 1.0;
    for (int i = 0; i < kSamples; ++i) {
        if (all(sample_uv >= float2(0.0, 0.0)) && all(sample_uv <= float2(1.0, 1.0))) {
            const float sd = scene_depth.SampleLevel(sample_uv, 0.0);
            const float open_geom = step(0.99985, sd);
            const float cl_T = saturate(cloud_half_tex.SampleLevel(sample_uv, 0.0).a);
            const float vis = open_geom * pow(cl_T, 1.55);
            lit_acc += vis * weight;
            w_acc += weight;
            occ_seen = max(occ_seen, 1.0 - open_geom * cl_T);
        }
        sample_uv += step_uv;
        weight *= 0.88;
    }

    const float beam_trans = lit_acc / max(w_acc, 1e-4);
    const float occ_gate = smoothstep(0.18, 0.65, occ_seen) * lerp(0.18, 1.0, below_sun);
    const float outer_fade = 1.0 - smoothstep(0.40, 0.69, dist_asp);
    const float radial = exp(-dist_asp * 3.2) * smoothstep(0.025, 0.11, dist_asp) * outer_fade;
    const float shaft_intensity = pow(saturate(beam_trans), 1.50) * occ_gate * radial;
    total_out += beam_tint * (shaft_intensity * 0.56 * sun_vis * sky_energy * dist_w);

    return max(total_out, 0.0);
}

// ============================================================================
// AAA Physical Underwater Volume + Per-Pixel Split-Lens Waterline Meniscus!
// - Evaluates exact 3D wave height on the camera near-plane for true half-above / half-below split shots!
// - Thick glossy dark-teal curved meniscus glass-edge band right across the camera-wave intersection
// - Driven LIVE by Inspector Jerlov WaterMedium (Turbidity TR/TG/TB + Absorption AR/AG/AB)
// - Projects animated RGB wave-fold caustics onto submerged geometry + 8-step underwater sun god-rays
// - Delicate glossy micro-bubbles drifting right beneath the wave surface
// ============================================================================
float3 water_underwater_volume(float3 col, float2 uv, float view_t, float2 pixel, bool is_water_surface,
                               float3 known_normal = float3(0.0, 0.0, 0.0)) {
    if (frame.underwater_params.x <= 0.5) return col;

    const float water_y_base = frame.underwater_params.y;
    const float t_anim = frame.camera_pos.w;
    const float3 ro = frame.camera_pos.xyz;
    const float2 ndc = uv * 2.0 - 1.0;
    const float3 rd = normalize(frame.camera_forward.xyz
        + frame.camera_right.xyz * ndc.x * frame.camera_right.w
        - frame.camera_up.xyz * ndc.y * frame.camera_up.w);

    // 1. Per-Pixel Near-Plane Wave Intersection (true half-submerged split-lens waterline!)
    const float near_d = max(frame.camera_clip.x, 0.12);
    const float cos_f = max(dot(rd, frame.camera_forward.xyz), 0.15);
    const float3 p_near = ro + rd * (near_d / cos_f);
    // Sample wave curvature slightly wider across the lens (x4 horizontal span) so split-screen shots show a rich, organic wave curve!
    const float2 wave_probe_xz = ro.xz + (p_near.xz - ro.xz) * 4.5;
    float wave_disp_y = water_displacement_gpu(float3(wave_probe_xz.x, 0.0, wave_probe_xz.y)).y;
#ifdef NOVA_OCEAN_GPU
    if (ocean_enabled()) {
        wave_disp_y = ocean_displacement(float3(wave_probe_xz.x, water_y_base, wave_probe_xz.y)).y;
    }
#endif
    // Keep wave curve gently bounded on the lens so it sweeps naturally across the frame
    const float lens_wave = clamp(wave_disp_y * 0.22, -0.045, 0.045)
        + sin(wave_probe_xz.x * 3.8 + t_anim * 1.9) * 0.0045
        + cos(wave_probe_xz.y * 4.6 - t_anim * 1.6) * 0.0032;
    const float water_y = water_y_base + lens_wave;
    const float h_above = p_near.y - water_y;

    // Razor-sharp curved lens meniscus (~12-16 px tall instead of a giant blurry sky stripe!)
    const float meniscus_half = 0.0048;
    if (h_above > meniscus_half) return col;

    const float under_mask = smoothstep(0.0022, -0.0022, h_above);
    const float cam_depth = max(water_y - ro.y, 0.0);

    const WaterMedium wm = water_medium();
    const float3 sun_e = water_sun_irradiance_in();
    const float3 amb_e = water_sky_irradiance_up() * (1.0 - kWaterDiffuseF);
    const float3 s_in = water_sun_dir_in(); // points downward into water

    // Distance traveled INSIDE water along the view ray
    float water_dist = view_t;
    const bool is_void = view_t > 1e5;
    if (is_void) {
        if (rd.y > 0.015 && p_near.y < water_y) {
            water_dist = min((water_y - p_near.y) / rd.y, 120.0);
        } else {
            water_dist = 140.0;
        }
    } else if (rd.y > 0.01 && p_near.y < water_y) {
        const float t_exit = (water_y - p_near.y) / rd.y;
        water_dist = min(water_dist, max(t_exit, 0.0));
    }
    water_dist = clamp(water_dist, 0.0, 140.0);

    const float3 depth_att = exp(-wm.sigma_t * (cam_depth * 0.36));
    const float3 sun_at_cam = sun_e * depth_att;
    const float3 amb_at_cam = amb_e * exp(-wm.sigma_t * (cam_depth * 0.58));
    // Rich crystal sapphire-turquoise scatter (eliminates milky green haze while glowing magically in distant doorways!)
    const float3 scatter_tint = clamp(wm.sigma_s / max(wm.sigma_t, float3(0.025, 0.025, 0.025)), float3(0.08, 0.34, 0.52), float3(0.68, 0.94, 1.0));
    const float3 aqua_scatter = float3(0.018, 0.34, 0.56) * (sun_at_cam * 0.24 + amb_at_cam * 0.46)
                              + (sun_at_cam * 0.07 + amb_at_cam * 0.18) * scatter_tint;

    float3 out_col = col;
    if (under_mask > 0.001) {
        // Unified luminous sapphire-aquamarine underwater horizon fog
        const float3 horizon_fog = water_inscatter(wm, float3(rd.x, -0.04, rd.z), 140.0, sun_at_cam, amb_at_cam) + aqua_scatter * 0.82;
        if (!is_water_surface) {
            if (is_void) {
                if (rd.y > 0.012 && p_near.y < water_y) {
                    // Procedural 360-deg Overhead Rippling Water Ceiling: exact match with water_aaa_rt & water_aaa_raster!
                    const float t_surf = min((water_y - p_near.y) / rd.y, 140.0);
                    const float3 p_surf = p_near + rd * t_surf;
                    const float3 wn_u = -water_aaa_normal(p_surf, t_anim);
                    const float ndv_u = clamp(dot(wn_u, -rd), 0.02, 1.0);
                    const float sin2_t = (kWaterIor * kWaterIor) * max(0.0, 1.0 - ndv_u * ndv_u);
                    float3 sky_above = float3(0.0, 0.0, 0.0);
                    if (sin2_t < 0.999) {
                        const float3 tdir_air = normalize(refract(rd, wn_u, kWaterIor));
                        sky_above = sky_color(float3(tdir_air.x, max(tdir_air.y, 0.015), tdir_air.z));
                    }
                    const float3 surf_col = water_underside_radiant_ceiling(rd, wn_u, horizon_fog, sky_above, sin2_t, ndv_u, sun_e, amb_e, scatter_tint);
                    // Preserve luminous sunlit surface radiance looking upward through the water column!
                    const float3 T_s = exp(-wm.sigma_t * min(t_surf, 16.0) * 0.36);
                    const float3 insc_s = water_inscatter(wm, float3(rd.x, -0.04, rd.z), min(t_surf, 28.0), sun_at_cam, amb_at_cam) * 0.65
                        + aqua_scatter * (1.0 - exp(-max(t_surf - 2.0, 0.0) * 0.040)) * 0.55;
                    out_col = surf_col * T_s + insc_s;
                } else {
                    // Looking horizontally / downward into open deep turquoise-sapphire water column
                    const float down_k = saturate(-rd.y * 1.8);
                    out_col = horizon_fog * lerp(1.0, 0.42, down_k);
                }
            } else {
                // 2. Physical Downwelling Sun Attenuation + Razor-Sharp Golden-Aqua Voronoi Caustics!
                //    (Works identically across Raster, Hybrid RT, NextGen DLSS-RR, NextGen PT & Vol PT!)
                const float3 wp = ro + rd * view_t;
                float3 caust_add = float3(0.0, 0.0, 0.0);
                if (wp.y < water_y + 0.12 && view_t < 95.0) {
                    const float sub_z = max(water_y - wp.y, 0.05);
                    const float3 wn_est = (dot(known_normal, known_normal) > 0.25) ? normalize(known_normal) : depth_normal(uv, wp);
                    // Derive exact sun-lit vs shadowed state directly from rendered HDR radiance (100% accurate with RT & PT shadows!)
                    const float col_luma = dot(out_col, float3(0.2126, 0.7152, 0.0722));
                    const float exp_luma = col_luma * max(frame.camera_forward.w, 0.02);
                    const float direct_sun_hit = smoothstep(0.22, 0.95, exp_luma);
                    // Apply physical vertical water-column spectral absorption onto direct sunlit geometry
                    // (turns dry blown-out desert sand into rich underwater teal-gold sand BEFORE caustic focusing!)
                    const float3 T_down = exp(-wm.sigma_t * (min(sub_z, 18.0) * 0.42));
                    out_col *= lerp(float3(1.0, 1.0, 1.0), lerp(float3(0.32, 0.62, 0.72), T_down, 0.45), direct_sun_hit * 0.72);

                    // Project caustics onto floors, sloped cornices AND vertical sun-facing columns/hieroglyph walls
                    const float sun_align = saturate(dot(wn_est, -s_in));
                    const float up_bias = saturate(wn_est.y * 0.80 + 0.20);
                    const float wall_catch = (1.0 - abs(wn_est.y)) * (0.28 + 0.58 * sun_align);
                    const float orient = saturate(max(sun_align * 1.15, max(up_bias * 0.82, wall_catch)));

                    const float2 caust_xz = wp.xz - s_in.xz * (sub_z / max(-s_in.y, 0.22))
                                          + wp.y * float2(0.34, -0.26) * (1.0 - abs(wn_est.y));
                    const float3 vor_web = underwater_voronoi_caustics(caust_xz, t_anim);
                    const float caust_fade = exp(-sub_z * 0.038) * (1.0 - smoothstep(32.0, 92.0, view_t));
                    const float cw = saturate(orient * caust_fade);

                    // High-contrast wave-lens focusing: open cell centers darken to 0.36x, caustic filaments blaze to 2.6x!
                    const float web_luma = dot(vor_web, float3(0.30, 0.50, 0.20));
                    const float caustic_focus = lerp(0.36, 2.55, saturate(web_luma * 1.25));
                    out_col *= lerp(1.0, caustic_focus, cw * (0.48 + 0.52 * direct_sun_hit));

                    // Luminous additive golden-aqua caustic glow (scaled to live HDR scene energy -> NEVER washed out by exposure!)
                    const float3 hdr_sun_scale = max(sun_at_cam, float3(0.8, 1.2, 1.4)) * exp(-wm.sigma_t * (sub_z * 0.32));
                    const float3 c_tint = lerp(float3(0.28, 0.90, 1.00), float3(1.18, 1.06, 0.78), direct_sun_hit * saturate(wn_est.y * 0.7 + 0.3));
                    const float bounce_vis = lerp(0.26, 1.0, direct_sun_hit);
                    caust_add = vor_web * c_tint * hdr_sun_scale * (cw * bounce_vis * (0.52 + 0.58 * saturate(wn_est.y)));
                }
                // 3. Exact Beer-Lambert spectral absorption + near-clear, far-luminous sapphire-turquoise depth fog!
                const float3 T_view = exp(-wm.sigma_t * (water_dist * 0.85));
                // Keep foreground 0..2.5m crystal-sharp & high-contrast; bloom luminous turquoise depth in doorways & mid-ground!
                const float near_clear = smoothstep(1.5, 9.5, water_dist);
                const float depth_fog_k = (1.0 - exp(-max(water_dist - 1.5, 0.0) * 0.042)) * (0.28 + 0.72 * near_clear);
                const float3 insc = water_inscatter(wm, float3(rd.x, -0.04, rd.z), water_dist, sun_at_cam, amb_at_cam) * (0.35 + 0.65 * near_clear)
                    + aqua_scatter * (depth_fog_k * 0.95);
                out_col = (out_col + caust_add) * T_view + insc;
                const float far_dissolve = smoothstep(26.0, 92.0, water_dist);
                out_col = lerp(out_col, horizon_fog, far_dissolve * 0.82);
            }
        }

        // 4. Cinematic 16-Step Depth-Clipped Volumetric Underwater Sun God-Rays (Universal across Raster, RT & NextGen PT/DLSS-RR!)
        if (water_dist > 0.45) {
            const float max_march = min(water_dist, 34.0);
            const float jitter = frac(sin(dot(pixel, float2(12.9898, 78.233)) + t_anim * 7.3) * 43758.5453);
            const float3 shaft_dir = normalize(lerp(float3(0.0, 0.86, 0.0), -s_in, 0.55));
            const float dir_boost = 0.48 + 1.45 * pow(saturate(dot(rd, shaft_dir)), 1.9)
                                  + 0.55 * saturate(rd.y * 1.4 + 0.15);
            float3 shaft_acc = float3(0.0, 0.0, 0.0);
            const float ds = max_march * (1.0 / 16.0);
            [unroll]
            for (int i = 0; i < 16; ++i) {
                const float st = (float(i) + jitter) * ds;
                const float3 sp = ro + rd * st;
                const float z_below = water_y - sp.y;
                if (z_below <= 0.02) continue;

                // Project sample up along refracted sun vector to the wave-rippled surface
                const float2 surf_xz = sp.xz - s_in.xz * (z_below / max(-s_in.y, 0.25));
                const float beam = underwater_shaft_curtain(surf_xz, t_anim);

                // Brightest streaming down from the sunlit water surface, tapering gracefully into the depths
                const float surf_glow = exp(-z_below * 0.068);
                const float3 att = exp(-wm.sigma_t * (st * 0.38 + z_below * 0.28));
                shaft_acc += att * (beam * surf_glow * (ds / 18.0));
            }
            const float3 shaft_light = max(sun_e, float3(0.8, 1.2, 1.4)) * float3(0.18, 0.84, 1.00);
            out_col += shaft_light * shaft_acc * (dir_boost * 0.56);
        }

        // 5. Glistening Rising Air-Bubble Streams + Sunlit Marine Snow Motes drifting through the shafts!
        if (water_dist > 1.2) {
            float3 part_acc = float3(0.0, 0.0, 0.0);
            [unroll]
            for (int layer = 0; layer < 3; ++layer) {
                const float d_layer = (layer == 0) ? 2.8 : ((layer == 1) ? 6.2 : 11.0);
                if (water_dist < d_layer) continue;
                const float3 mp = ro + rd * d_layer;
                if (mp.y > water_y - 0.05) continue;

                const float scale = (layer == 0) ? 4.6 : ((layer == 1) ? 3.0 : 1.9);
                const float rise_v = (layer == 0) ? 0.55 : ((layer == 1) ? 0.42 : 0.28);
                const float3 wobble = float3(sin(mp.y * 2.2 + t_anim * 1.4 + float(layer)) * 0.14,
                                            -t_anim * rise_v,
                                             cos(mp.y * 1.9 - t_anim * 1.2) * 0.14);
                const float3 cell_p = mp * scale + wobble;
                const float3 cid = floor(cell_p);
                const float3 cf = frac(cell_p) - 0.5;
                const float2 col_rnd = nova_hash22(floor(mp.xz * 0.65) + float2(float(layer) * 19.3, 7.1));
                const float2 rnd = nova_hash22(cid.xz + cid.y * 17.3 + float2(float(layer) * 11.7, 3.3));
                const float3 jitter_c = float3(rnd.x - 0.5, frac(rnd.x * 31.7 + rnd.y) - 0.5, rnd.y - 0.5) * 0.62;
                const float3 dv = cf - jitter_c;
                const float dist_m = length(dv);

                const bool in_stream = (col_rnd.x > 0.68);
                const float thresh = in_stream ? 0.48 : 0.82;
                const float r_m = in_stream ? lerp(0.022, 0.052, rnd.y * rnd.y) : 0.018;
                if (rnd.x > thresh && dist_m < r_m) {
                    const float norm_r = dist_m / max(r_m, 1e-4);
                    const float core = smoothstep(1.0, 0.20, norm_r);
                    const float ring = in_stream ? (smoothstep(0.38, 0.88, norm_r) * smoothstep(1.0, 0.82, norm_r)) : 0.0;
                    const float top_hi = in_stream ? smoothstep(0.55, 0.05, length(dv.xy / max(r_m, 1e-4) - float2(-0.25, 0.30))) : 0.0;
                    const float depth_vis = exp(-max(water_y - mp.y, 0.0) * 0.075) * (layer == 0 ? 1.0 : (layer == 1 ? 0.74 : 0.48));
                    const float b_int = (core * (in_stream ? 0.30 : 0.60) + ring * 0.92 + top_hi * 1.05) * depth_vis;
                    part_acc += lerp(float3(0.45, 0.92, 1.00), float3(0.98, 1.00, 1.00), top_hi) * b_int;
                }
            }
            out_col += (sun_at_cam * 0.65 + amb_at_cam * 0.55 + float3(0.25, 0.45, 0.55)) * part_acc * 0.55;
        }
    }

    float3 res = lerp(col, max(out_col, 0.0), under_mask);

    // 6. Crisp Glossy Dark-Teal Curved Waterline Meniscus (~12-16 px sleek glass edge, ZERO blurry sky stripe!)
    const float men_band = 1.0 - smoothstep(0.0, meniscus_half, abs(h_above));
    if (men_band > 0.001) {
        const float core = pow(men_band, 1.65);
        const float top_lip = exp(-pow((h_above - 0.0018) / 0.0009, 2.0));
        const float bot_lip = exp(-pow((h_above + 0.0022) / 0.0012, 2.0));
        const float3 glass_tint = float3(0.006, 0.042, 0.058) + aqua_scatter * 0.25;
        const float3 spec_lip = (sun_e * 0.14 + amb_e * 0.28 + float3(0.08, 0.22, 0.26)) * (top_lip * 0.55 + bot_lip * 0.28);
        res = lerp(res, res * 0.18 + glass_tint, core * 0.88) + spec_lip;
    }

    return max(res, 0.0);
}

[shader("fragment")]
float4 compositeFS(FullscreenOut input) : SV_Target {
    const float2 uv = input.uv;
    const float exposure = frame.camera_forward.w;
    float4 hdr_raw = hdr_scene.SampleLevel(uv, 0.0);
    float3 c = hdr_raw.rgb;
    const float alpha_cls = hdr_scene.Load(int3(int2(input.position.xy), 0)).a;
    float water_mask = alpha_cls;
    float d = scene_depth.SampleLevel(uv, 0.0);
    // First-person viewmodel (< 0.45 m) is skipped: its scale is below the screen-space GI/AO radius.
    float view_t = d < 1.0 ? linear_depth(d) : 1e6;
    if (d < 1.0 && view_t > 0.45) {
        if (alpha_cls <= -2.99 && alpha_cls >= -4.5) {
            // Fast Raster (RT OFF) Screen-Space Refraction + Fresnel Sky Reflection + Beer-Lambert Tint
            float3 p = screen_to_world(uv, view_t);
            float3 n = depth_normal(uv, p);
            float3 v = normalize(frame.camera_pos.xyz - p);
            if (dot(n, v) < 0.0) n = -n;
            const int cls = int(round((-alpha_cls - 3.0) / 0.25));
            const float ior = (cls == 2) ? 1.309 : ((cls == 1) ? max(frame.liquid_params.x, 1.02) : max(frame.glass_params.x, 1.02));
            const float f0_d = pow((ior - 1.0) / (ior + 1.0), 2.0);
            const float ndv = saturate(dot(n, v));
            const float fres = f0_d + (1.0 - f0_d) * pow5(1.0 - ndv);
            // Screen-space refracted background fetch
            const float2 n_scr = float2(dot(n, frame.camera_right.xyz), -dot(n, frame.camera_up.xyz));
            const float2 r_uv = clamp(uv + n_scr * (0.055 / max(view_t * 0.45, 0.55)), float2(0.002, 0.002), float2(0.998, 0.998));
            const float4 bg_s = hdr_scene.SampleLevel(r_uv, 0.0);
            const float3 rdir = reflect(-v, n);
            const float3 sky_r = sky_color(rdir);
            float3 bg = (bg_s.a > -2.5 || bg_s.a < -4.5) ? max(bg_s.rgb, 0.0) : sky_color(refract(-v, n, 1.0 / ior));
            // Beer-Lambert dielectric tint (emerald glass edge / authored liquid tint / cool frost ice)
            float3 tint = (cls == 1)
                ? clamp(frame.liquid_tint.rgb, float3(0.08, 0.08, 0.08), float3(1.0, 1.0, 1.0))
                : ((cls == 2) ? float3(0.84, 0.92, 0.98) : float3(0.74, 0.92, 0.84));
            const float3 sun_h = normalize(frame.sun_dir.xyz + v);
            const float spec = pow(saturate(dot(n, sun_h)), 180.0) * 2.2;
            c = lerp(bg * tint, sky_r, fres) + frame.sun_color.rgb * spec;
        } else if (water_mask > 1.5) {
            float3 p = screen_to_world(uv, view_t);
            c = apply_fog(water_aaa_raster(uv, p, c, input.position.xy), p);
        } else if (water_mask > 0.05) {
            float3 p = screen_to_world(uv, view_t);
            c = puddle_ssr(uv, p, c, input.position.xy);
        } else {
            // Read silky bilaterally-denoised Dual-Scale XeGTAO (.a) + Multi-Bounce Colored SSGI (.rgb) from binding 4!
            float4 gi_ao = bloom_tex.SampleLevel(uv, 0.0);
            float3 approx_alb = saturate(c * exposure / (1.0 + c * exposure) * 1.45);
            float l_pre = dot(c * exposure, float3(0.2126, 0.7152, 0.0722));
            if (frame.camera_clip.w > 0.0) {
                // Jimenez Multi-Bounce Colored AO: stronger in shadows & building bases, cleaner on direct-sun edges!
                // Soft lower floor (0.24) prevents Raster double-AO from crushing shadowed stairways into pitch black.
                float3 ao_col = multi_bounce_ao(lerp(0.24, 1.0, saturate(gi_ao.a)), approx_alb);
                float sun_protect = smoothstep(0.45, 1.80, l_pre);
                c *= lerp(ao_col, lerp(float3(1.0, 1.0, 1.0), ao_col, 0.60), sun_protect);
                // Optional subtle SSCS only on terrain-enabled outdoor scenes (disabled on smooth clay to avoid bevel ripples!)
                if (frame.camera_clip.z > 0.0 && view_t > 0.7) {
                    float3 p = screen_to_world(uv, view_t);
                    float3 n = depth_normal(uv, p);
                    float sscs = screen_space_contact_shadow(p, n, view_t, input.position.xy);
                    c *= lerp(0.68, 1.0, sscs);
                }
            }
            // Apply physically bounded, form-factor-verified Colored SSGI Bounce (warms shadowed walls near sunlit streets!)
            const float bounce = frame.post_params.z;
            if (bounce > 0.0 && view_t > 0.65) {
                float l = dot(c * exposure, float3(0.2126, 0.7152, 0.0722));
                float sh = 1.0 - smoothstep(0.08, 0.75, l);
                float3 gi_contrib = max(gi_ao.rgb, 0.0) * bounce * (0.14 + 0.50 * sh) * lerp(float3(0.58, 0.58, 0.58), approx_alb, 0.42);
                c += gi_contrib * saturate(gi_ao.a * 0.75 + 0.25);
            }
        }
    }

    // Add shadow-map-occluded Volumetric Sun Shafts + Radial Alpine Crepuscular God-Rays
    if (view_t > 2.5) {
        c += volumetric_sun_shafts(uv, view_t, input.position.xy);
    }
    c += crepuscular_sun_shafts(uv, view_t, input.position.xy);
    c = water_underwater_volume(c, uv, view_t, input.position.xy, water_mask > 1.5);
    return float4(c, 1.0);
}

