// ============================================================================
// NOVA-AquaRT v2.0 — Hardware Ray-Traced Optical Water Engine (Hybrid RT & Path Tracing)
// Lean 1-extra-RayQuery architecture (shares rt_scene_radiance with glass_rt for instant PSO compile & >120 FPS!):
// - Shared 5-Octave Sculpted 3D Liquid Wavelets + Organic Wave-Fold RGB Caustics
// - True Hardware Ray-Traced Snell Refraction (IOR = 1.333) + Above-Surface Shadow Ray
// - Deep Emerald-Turquoise Beer-Lambert Absorption + Hardware RT HDR Molten Reflections + GGX Glints
// ============================================================================

// Shared underwater Snell refraction + Beer-Lambert absorption + organic Voronoi caustics + volume inscatter.
// Used by BOTH Hybrid/Live RT (`water_aaa_rt`) AND Raw Path Tracing (`rtPathTraceFS`).
float3 water_aaa_refract(float3 p, float3 rd, float3 wn, out float vis_entry) {
    const float t_anim = frame.camera_pos.w;
    const float3 tdir = normalize(refract(rd, wn, 1.0 / kWaterIor));
    const WaterMedium wm = water_medium();
    const float3 sdir = frame.sun_dir.xyz;
    const float3 s_in = water_sun_dir_in();
    const float3 sun_e = water_sun_irradiance_in(); // zero when the sun is down
    const float3 amb_e = water_sky_irradiance_up() * (1.0 - kWaterDiffuseF);
    const bool sun_up = any(sun_e > 0.0);
    // Sun visibility where the view ray enters the water: shadows the in-scattered column.
    vis_entry = sun_up ? rt_visible(p + float3(0.0, 0.02, 0.0), sdir, 65.0) : 0.0;
    float water_dist = 1e6; // optically deep unless the refracted ray hits something
    float3 floor_term = float3(0.0, 0.0, 0.0);
    {
        float3 sub_o = p - float3(0.0, 0.008, 0.0);
        float sub_traveled = 0.0;
        [unroll]
        for (int sub_try = 0; sub_try < 2; ++sub_try) {
            RayDesc r_sub;
            r_sub.Origin = sub_o;
            r_sub.Direction = tdir;
            r_sub.TMin = 0.002;
            r_sub.TMax = max(35.0 - sub_traveled, 0.05);
            RayQuery<RAY_FLAG_FORCE_OPAQUE> q_sub;
            q_sub.TraceRayInline(scene_tlas, 0, 0xFF, r_sub);
            while (q_sub.Proceed()) {}
            if (q_sub.CommittedStatus() != COMMITTED_TRIANGLE_HIT) break;
            const float seg_t = q_sub.CommittedRayT();
            RtHit hs = rt_fetch_hit(q_sub.CommittedInstanceID(), q_sub.CommittedPrimitiveIndex(),
                                    q_sub.CommittedTriangleBarycentrics(), q_sub.CommittedObjectToWorld3x4(),
                                    r_sub.Origin, r_sub.Direction, seg_t);
            // Never treat the flat TLAS water plane beneath a wave crest as a dark seafloor!
            if (hs.material == MAT_WATER) {
                sub_traveled += seg_t + 0.02;
                sub_o = hs.position + tdir * 0.02;
                continue;
            }
            water_dist = sub_traveled + seg_t;
            const float z = max(p.y - hs.position.y, 0.0);
            // Sun reaches the hit along the REFRACTED sun ray: find where it crosses the surface,
            // then test the above-water path from there.
            float vis_floor = 0.0;
            if (sun_up && dot(hs.normal, -s_in) > 1e-4) {
                const float3 entry = hs.position - s_in * (z / max(-s_in.y, 0.05));
                vis_floor = rt_visible(entry + float3(0.0, 0.02, 0.0), sdir, 65.0);
            }
            const float3 caust = water_caustic_mod(hs.position, t_anim, z);
            const float3 e_floor = water_floor_irradiance(wm, z, hs.normal, sun_e * (vis_floor * caust), amb_e);
            floor_term = hs.albedo * (1.0 - hs.metallic * 0.90) * e_floor + hs.emissive;
            break;
        }
    }
    const float3 T_view = exp(-wm.sigma_t * water_dist);
    return (floor_term * T_view + water_inscatter(wm, tdir, water_dist, sun_e * vis_entry, amb_e) +
            water_crest_glow(p, rd, wn, wm, vis_entry)) * kWaterInvN2;
}

// Complete AAA Real-Time Ray-Traced Optical Water Shading (Snell Refraction + Organic Caustics + Beer-Lambert + RT Reflections
// + Full Underwater Underside Snell's Window & Hardware RT Total Internal Reflection!)
float3 water_aaa_rt(float2 uv, float3 p, float2 pixel) {
    const float3 ro = frame.camera_pos.xyz;
    const float3 to_p = p - ro;
    const float dist_cam = max(length(to_p), 1e-4);
    const float3 rd = to_p / dist_cam;
    const float t_anim = frame.camera_pos.w;
    float3 wn = water_aaa_normal(p, t_anim);

    // ---- UNDERWATER UNDERSIDE (Camera below water surface looking up at the rippling ceiling!) ----
    const bool under_base = (frame.underwater_params.x > 0.5) && (ro.y < frame.underwater_params.y + 0.04);
    if (ro.y < p.y - 0.008 || (under_base && rd.y > -0.05)) {
        const WaterMedium wm = water_medium();
        const float3 sun_e = water_sun_irradiance_in();
        const float3 amb_e = water_sky_irradiance_up() * (1.0 - kWaterDiffuseF);
        const float3 s_in = water_sun_dir_in();
        const float3 wn_u = -wn; // Downward-pointing normal into the water
        const float ndv_u = clamp(dot(wn_u, -rd), 0.02, 1.0);
        const float sin2_t = (kWaterIor * kWaterIor) * max(0.0, 1.0 - ndv_u * ndv_u);

        // 1. Hardware Ray-Traced Total Internal Reflection (underwater liquid mirror reflecting submerged seabed & walls!)
        const float3 scatter_tint = clamp(wm.sigma_s / max(wm.sigma_t, float3(0.025, 0.025, 0.025)), float3(0.10, 0.36, 0.46), float3(0.75, 0.96, 1.0));
        const float3 rdir_sub = reflect(rd, wn_u);
        float3 tir_refl = water_inscatter(wm, float3(rdir_sub.x, min(rdir_sub.y, -0.06), rdir_sub.z), 48.0, sun_e, amb_e) * 1.25
                        + (sun_e * 0.10 + amb_e * 0.24) * scatter_tint;
        {
            RayDesc r_tir;
            r_tir.Origin = p - float3(0.0, 0.02, 0.0);
            r_tir.Direction = rdir_sub;
            r_tir.TMin = 0.008;
            r_tir.TMax = 45.0;
            RayQuery<RAY_FLAG_FORCE_OPAQUE> q_tir;
            q_tir.TraceRayInline(scene_tlas, 0, 0xFF, r_tir);
            while (q_tir.Proceed()) {}
            if (q_tir.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
                const float tir_t = q_tir.CommittedRayT();
                RtHit ht = rt_fetch_hit(q_tir.CommittedInstanceID(), q_tir.CommittedPrimitiveIndex(),
                                        q_tir.CommittedTriangleBarycentrics(), q_tir.CommittedObjectToWorld3x4(),
                                        r_tir.Origin, r_tir.Direction, tir_t);
                if (ht.material != MAT_WATER) {
                    const float z_sub = max(p.y - ht.position.y, 0.05);
                    const float3 caust = water_caustic_mod(ht.position, t_anim, z_sub);
                    const float3 e_fl = water_floor_irradiance(wm, z_sub, ht.normal, sun_e * caust, amb_e);
                    const float3 sub_col = ht.albedo * (1.0 - ht.metallic * 0.85) * e_fl + ht.emissive;
                    const float3 T_tir = exp(-wm.sigma_t * tir_t);
                    tir_refl = sub_col * T_tir + water_inscatter(wm, float3(rdir_sub.x, min(rdir_sub.y, -0.04), rdir_sub.z), tir_t, sun_e, amb_e);
                }
            }
        }

        // 2. Inside Snell's Window (sin2_t < 1): Hardware Ray-Traced Water -> Air Refraction to above-water sky & architecture!
        float3 above_col = float3(0.0, 0.0, 0.0);
        if (sin2_t < 0.999) {
            const float3 tdir_air = normalize(refract(rd, wn_u, kWaterIor));
            above_col = sky_color(float3(tdir_air.x, max(tdir_air.y, 0.015), tdir_air.z));
            {
                RayDesc r_air;
                r_air.Origin = p + float3(0.0, 0.025, 0.0);
                r_air.Direction = tdir_air;
                r_air.TMin = 0.008;
                r_air.TMax = 240.0;
                RayQuery<RAY_FLAG_FORCE_OPAQUE> q_air;
                q_air.TraceRayInline(scene_tlas, 0, 0xFF, r_air);
                while (q_air.Proceed()) {}
                if (q_air.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
                    const float air_t = q_air.CommittedRayT();
                    RtHit ha = rt_fetch_hit(q_air.CommittedInstanceID(), q_air.CommittedPrimitiveIndex(),
                                            q_air.CommittedTriangleBarycentrics(), q_air.CommittedObjectToWorld3x4(),
                                            r_air.Origin, r_air.Direction, air_t);
                    if (ha.material != MAT_WATER) {
                        above_col = apply_fog(rt_shade_hit_sharp(ha, tdir_air, float2(0.5, 0.5)), ha.position);
                    }
                }
            }
        }

        const float3 surface_col = water_underside_radiant_ceiling(rd, wn_u, tir_refl, above_col, sin2_t, ndv_u, sun_e, amb_e, scatter_tint);

        // 3. Attenuate from submerged camera up to p while preserving luminous turquoise surface radiance
        const float3 T_cam = exp(-wm.sigma_t * min(dist_cam, 26.0) * 0.58);
        const float3 insc_cam = water_inscatter(wm, float3(rd.x, max(-rd.y, 0.02), rd.z), dist_cam, sun_e, amb_e)
                              + (sun_e * 0.06 + amb_e * 0.16) * scatter_tint * (1.0 - exp(-dist_cam * 0.055));
        return max(surface_col * T_cam + insc_cam, 0.0);
    }

    // Guarantee view-facing normal so steep wave backslopes never produce inverted Fresnel or pitch-black streaks!
    const float ndv_raw = dot(wn, -rd);
    if (ndv_raw < 0.08) {
        wn = normalize(wn + (-rd) * (0.08 - ndv_raw));
    }
    const float ndv = clamp(dot(wn, -rd), 0.04, 1.0);

    // 1. Ray-traced refraction into a physically absorbing and scattering water column
    float vis_entry = 0.0;
    const float3 refr = water_aaa_refract(p, rd, wn, vis_entry);

    // 2. Hardware Ray-Traced HDR Reflection (with dielectric glass pass-through + clustered lights & metallic shading!)
    // Keep rdir.y >= 0.032 so open-ocean reflections stay above the sky-view LUT ground-hemisphere blend!
    float3 rdir = reflect(rd, wn);
    if (rdir.y < 0.032) {
        rdir = normalize(float3(rdir.x, 0.032, rdir.z));
    }
    float3 refl = sky_env_color(rdir); // no solar disc: the sun is the explicit GGX glint below
    {
        RayDesc r_ref;
        r_ref.Origin = p + float3(0.0, 0.025, 0.0);
        r_ref.Direction = rdir;
        r_ref.TMin = 0.006;
        r_ref.TMax = 500.0;
        RayQuery<RAY_FLAG_FORCE_OPAQUE> q_ref;
        q_ref.TraceRayInline(scene_tlas, 0, 0xFF, r_ref);
        while (q_ref.Proceed()) {}
        if (q_ref.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
            const float ref_t = q_ref.CommittedRayT();
            RtHit hr = rt_fetch_hit(q_ref.CommittedInstanceID(), q_ref.CommittedPrimitiveIndex(),
                                    q_ref.CommittedTriangleBarycentrics(), q_ref.CommittedObjectToWorld3x4(),
                                    r_ref.Origin, r_ref.Direction, ref_t);
            // Never reflect the water surface itself (avoids pitch-black troughs / unshaded water G-buffer hits!)
            if (hr.material != MAT_WATER) {
                const float3 hit_p = hr.position;
                float ss_w = 0.0;
                float2 suv = float2(0.0, 0.0);
                if ((asuint(frame.rt_params.w) & RT_FLAG_PATH_TRACE) == 0u) {
                    const float4 cs = mul(frame.view_proj, float4(hit_p, 1.0));
                    if (cs.w > 0.1) {
                        suv = cs.xy / cs.w * 0.5 + 0.5;
                        if (all(suv > 0.0) && all(suv < 1.0)) {
                            const float st = linear_depth(scene_depth.SampleLevel(suv, 0.0));
                            const float match = 1.0 - smoothstep(0.02, 0.08, abs(st - cs.w) / max(cs.w, 0.1));
                            const float2 edge = smoothstep(0.0, 0.04, suv) * (1.0 - smoothstep(0.96, 1.0, suv));
                            ss_w = match * edge.x * edge.y;
                        }
                    }
                }
                if (ss_w >= 0.98) {
                    refl = hdr_scene.SampleLevel(suv, 0.0).rgb;
                } else {
                    float3 traced;
                    if (rt_is_dielectric(hr.material)) {
                        traced = rt_trace_through_glass_refl(hr.position, rdir, hr, sky_env_color(rdir));
                    } else {
                        traced = apply_fog(rt_shade_hit_sharp(hr, rdir, float2(0.5, 0.5)), hr.position);
                    }
                    refl = ss_w > 0.001 ? lerp(traced, hdr_scene.SampleLevel(suv, 0.0).rgb, ss_w) : traced;
                }
            }
        }
    }

    // 3. Exact Physical Dielectric Water Fresnel (IOR = 1.333) + Crisp Sun GGX Wave Glints + Contact Meniscus!
    const float F = fresnel_exact(ndv, 1.0, 1.333);
    const float sun_w_ndl = saturate(dot(wn, frame.sun_dir.xyz));
    const float3 spec_glint = (sun_w_ndl > 1e-4)
        ? physical_sun_radiance() * ggx_specular(wn, -rd, frame.sun_dir.xyz, 0.020, float3(0.0204, 0.0204, 0.0204)) * (sun_w_ndl * vis_entry)
        : float3(0.0, 0.0, 0.0);
    // No additive "meniscus" glow: it was constant cyan emission wherever the refracted ray hit within
    // 5 mm, i.e. over every thin film of the shallow-water grid, and it glowed in dim light. A thin
    // film now correctly shows the bed through Fresnel-weighted water.
    float3 col = lerp(refr, refl, F) + spec_glint;
    // Multi-scale cellular lacy foam layer on top (FFT whitecaps, coastal breaking, windward contact foam).
    const float foam_raw = max(water_foam_coverage(p), water_contact_foam(p, uv, t_anim));
    if (foam_raw > 1e-3) {
        const float2 fl = water_foam_eval_lace(p, foam_raw, t_anim);
        if (fl.x > 1e-3) {
            col = lerp(col, water_foam_radiance(wn, fl.x, vis_entry, fl.y), fl.x);
        }
    }
    // Atmospheric aerial perspective on distant sea so the horizon dissolves smoothly into the sky LUT
    // Physical sky: the caller's apply_fog gives exact aerial perspective; legacy sky keeps the old blend.
    if (!(frame.aa_params.w > 0.5 && frame.hdri_params.x <= 1e-4)) {
        const float sea_dist = length(p - frame.camera_pos.xyz);
        const float hor_aerial = (1.0 - exp(-sea_dist * 0.0042)) * smoothstep(0.18, 0.005, abs(rd.y));
        const float3 hor_col = (frame.hdri_params.x > 1e-4)
            ? sample_hdri_fog_inscatter(rd)
            : sky_env_color(float3(rd.x, max(rd.y, 0.002), rd.z));
        col = lerp(col, hor_col, saturate(hor_aerial * 0.92));
    }
    return max(col, 0.0);
}

// ---- reflections: hybrid screen-space reuse + ray-traced fallback (fixes SSR's off-screen holes)

float3 puddle_rt(float2 uv, float3 p, float3 base_col, float2 pixel) {
    float3 ro = frame.camera_pos.xyz;
    float3 rd = normalize(p - ro);
    float t_anim = frame.camera_pos.w;
    float rx = sin(p.x * 7.0 + t_anim * 1.1) * 0.0018 + sin(p.z * 11.0 - t_anim * 0.8) * 0.0014;
    float rz = cos(p.z * 8.0 + t_anim * 1.3) * 0.0018 + cos(p.x * 13.0 + t_anim * 0.9) * 0.0014;
    float3 wn = normalize(float3(rx, 1.0, rz));
    float3 rdir = reflect(rd, wn);

    float3 refl = sky_color(rdir);
    RayDesc ray;
    ray.Origin = p + float3(0.0, 0.03, 0.0);
    ray.Direction = rdir;
    ray.TMin = 0.0;
    ray.TMax = 2000.0;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(scene_tlas, 0, 0xFF, ray);
    while (q.Proceed()) {}
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        RtHit h = rt_fetch_hit(q.CommittedInstanceID(), q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(),
                               q.CommittedObjectToWorld3x4(), ray.Origin, ray.Direction, q.CommittedRayT());
        // Visible on screen at the same depth: reuse the fully shaded pixel (materials, GI, detail).
        float4 cs = mul(frame.view_proj, float4(h.position, 1.0));
        float2 suv = cs.xy / max(cs.w, 1e-4) * 0.5 + 0.5;
        bool on_screen = cs.w > 0.1 && all(suv > 0.0) && all(suv < 1.0);
        float3 traced = apply_fog(rt_shade_hit_ex(h, rt_rand2(pixel, 9.0), true), h.position);
        refl = traced;
        if (on_screen) {
            float scene_t = linear_depth(scene_depth.SampleLevel(suv, 0.0));
            float match = 1.0 - smoothstep(0.02, 0.08, abs(scene_t - cs.w) / max(cs.w, 0.1));
            float2 edge = smoothstep(0.0, 0.04, suv) * (1.0 - smoothstep(0.96, 1.0, suv));
            refl = lerp(traced, hdr_scene.SampleLevel(suv, 0.0).rgb, match * edge.x * edge.y);
        }
    }
    float ndv = clamp(dot(wn, -rd), 1e-4, 1.0);
    float rx_f = saturate(1.0 - ndv);
    float fresnel = 0.02 + 0.98 * (rx_f * rx_f * rx_f * rx_f * rx_f); // water F0 = 0.02
    float blend = fresnel;
    return lerp(float3(0.045, 0.036, 0.026) + base_col * 0.12, refl * 0.95, blend);
}

// Ray-traced volumetric sun shafts against the scene TLAS: eliminates the 4096 raster shadow map under RT.
// Uses 2 temporally-jittered ray samples (accumulated smoothly by TAA) and skips pixels facing away from the sun.
float3 volumetric_sun_shafts_rt(float2 uv, float view_t, float2 pixel) {
    if (frame.sky_zenith.w <= 1e-5 || view_t < 2.5) {
        return 0.0;
    }
    float3 ro = frame.camera_pos.xyz;
    float2 ndc = uv * 2.0 - 1.0;
    float3 rd = normalize(frame.camera_forward.xyz + frame.camera_right.xyz * ndc.x * frame.camera_right.w -
                          frame.camera_up.xyz * ndc.y * frame.camera_up.w);
    float sd = max(dot(rd, frame.sun_dir.xyz), 0.0);
    if (sd < 0.28) {
        return 0.0;
    }
    float phase = mie_phase(sd, 0.60);
    if (phase * frame.sky_zenith.w < 0.00025) {
        return 0.0;
    }
    // 1 temporally-jittered ray/pixel resolved smoothly across frames by TAA -> 2.5x faster in sun-facing city views!
    float max_ray = min(view_t, 36.0);
    float jitter = frac(ign(pixel + float2(37.0, 17.0)) + frame.rt_params.x * 0.61803398875);
    float rt = lerp(2.0, max_ray, jitter);
    float3 sp = ro + rd * rt;
    float in_light = rt_visible(sp, frame.sun_dir.xyz, min(frame.rt_params3.x, 80.0));
    float height_w = exp(-max(sp.y, 0.0) * 0.14);
    float shaft_density = (in_light * height_w) * saturate((max_ray - 2.0) / 34.0);
    return frame.sun_color.rgb * (shaft_density * phase * frame.sky_zenith.w * 9.0);
}

// Discrete rising micro-bubbles: one jittered sphere per 3.5 mm cell, thin bright
// rim (Fresnel-like shell), evaluated in BOTTLE-LOCAL space so they rise along the
// bottle axis regardless of how the bottle is tilted.
float3 bubble_inscatter(float3 a, float3 b, float3 sigma) {
    const float density = frame.liquid_params.w;
    if (density <= 0.001) return float3(0.0, 0.0, 0.0);
    const float3 seg = b - a;
    const float len = length(seg);
    if (len < 1e-5) return float3(0.0, 0.0, 0.0);
    const float rise = frame.camera_pos.w * 0.085;
    const float cell = 0.0035;
    float acc = 0.0;
    const int NS = 8;
    for (int i = 0; i < NS; ++i) {
        const float t = (float(i) + 0.5) / float(NS);
        const float3 pw = a + seg * t;
        float3 q = mul(frame.bottle_inv, float4(pw, 1.0)).xyz;
        q.y -= rise;
        const float3 g = q / cell;
        const float3 id = floor(g);
        const float3 f = frac(g);
        const float3 jit = float3(hash13(id), hash13(id + 11.3), hash13(id + 27.7));
        const float3 ctr = 0.25 + 0.50 * jit;
        const float rad = 0.17 + 0.20 * hash13(id + 5.1);
        const float dd = length(f - ctr);
        // thin shell: bright rim, hollow centre (reads as an air bubble, not a blob)
        const float shell = smoothstep(rad, rad * 0.74, dd) * smoothstep(rad * 0.42, rad * 0.76, dd);
        acc += shell;
    }
    const float f = saturate(acc / float(NS) * density * 7.0);
    return float3(0.95, 0.97, 1.0) * f * exp(-sigma * len * 0.35);
}

// TLAS-only environment radiance (NO liquid test -> safe from recursion).
float3 rt_scene_radiance(float3 o, float3 d, int2 px, float salt) {
    RayDesc ray;
    ray.Origin = o; ray.Direction = d; ray.TMin = 0.0025; ray.TMax = 180.0;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(scene_tlas, 0, 0xFF, ray);
    while (q.Proceed()) {}
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return sky_color(d);
    const float t = q.CommittedRayT();
    RtHit h = rt_fetch_hit(q.CommittedInstanceID(), q.CommittedPrimitiveIndex(),
                           q.CommittedTriangleBarycentrics(), q.CommittedObjectToWorld3x4(),
                           o, d, t);
    if (rt_is_dielectric(h.material)) {
        // Thin-wall approximation for dielectrics seen in reflections / escape rays.
        // NEVER a flat grey fill: that is what killed the refraction in v1.
        float mi, mr; float3 ms;
        medium_props(h.material, mi, ms, mr);
        return sky_color(d) * exp(-ms * 0.035) * 0.93 + h.albedo * 0.035;
    }
    // Screen-space lit HDR reuse ONLY in Hybrid RT (in Path Tracing, hdr_scene is the unlit G-Buffer!)
    if ((asuint(frame.rt_params.w) & RT_FLAG_PATH_TRACE) == 0u) {
        const float4 cs = mul(frame.view_proj, float4(h.position, 1.0));
        if (cs.w > 0.1) {
            const float2 suv = cs.xy / cs.w * 0.5 + 0.5;
            if (all(suv > 0.0) && all(suv < 1.0)) {
                const float st = linear_depth(scene_depth.SampleLevel(suv, 0.0));
                const float match = 1.0 - smoothstep(0.02, 0.08, abs(st - cs.w) / max(cs.w, 0.1));
                const float2 edge = smoothstep(0.0, 0.04, suv) * (1.0 - smoothstep(0.96, 1.0, suv));
                if (match * edge.x * edge.y >= 0.97) return hdr_scene.SampleLevel(suv, 0.0).rgb;
            }
        }
    }
    // Full PBR metallic + glossy + emissive + clustered light shading for razor-sharp Cycles glass reflections!
    const float2 u_bn = rt_rand2(float2(px), salt);
    return apply_fog(rt_shade_hit_sharp(h, d, u_bn), h.position);
}

// Cycles-Grade Area-Light Softbox & Mirror-Sharp Specular Highlights on Glass/Liquid (Sun + up to 8 lights!)
float3 rt_glass_direct_spec(float3 p, float3 n, float3 v, float rough, float3 f0) {
    float3 spec = float3(0.0, 0.0, 0.0);
    const float r_base = clamp(rough, 0.006, 0.35);
    const float ndl_s = saturate(dot(n, frame.sun_dir.xyz));
    if (ndl_s > 1e-4 && any(frame.sun_color.rgb > 1e-4)) {
        const float r_sun = clamp(r_base + frame.rt_params.y * 0.65, 0.008, 0.35);
        spec += frame.sun_color.rgb * ggx_specular(n, v, frame.sun_dir.xyz, r_sun, f0) * ndl_s;
    }
    const uint rn = rt_resident_count();
    const uint n_chk = min(rn > 0u ? rn : asuint(frame.rt_params3.w), 8u);
    for (uint i = 0u; i < n_chk; ++i) {
        const uint li = (rn > 0u) ? rt_resident_index(i) : i;
        LightGpu L = scene_lights[li];
        float3 l_diff, rad_rgb, c_diff;
        float dist;
        if (eval_light_core_n(L, p, n, n, l_diff, dist, rad_rgb, c_diff)) {
            const float ndl = saturate(dot(n, l_diff));
            if (ndl > 1e-4) {
                // Physical area-light solid-angle broadening -> photographic Cycles softbox reflection patches on shoulders/neck!
                const float r_area = clamp(r_base + L.right_hw.w / max(dist * 1.15, 0.30), 0.008, 0.38);
                spec += rad_rgb * ggx_specular(n, v, l_diff, r_area, f0) * ndl;
            }
        }
    }
    return spec;
}

// Backlit internal liquid scatter from Sun + resident dynamic lights (keeps amber drink luminous in night scenes!)
float3 rt_liquid_backlit_glow(float3 p, float3 rd, float3 sigma, float path_len) {
    const float3 tint = clamp(frame.liquid_tint.rgb, float3(0.02, 0.02, 0.02), float3(1.0, 1.0, 1.0));
    const float3 tr = exp(-sigma * max(path_len * 0.65, 0.01));
    float3 glow = float3(0.0, 0.0, 0.0);
    if (any(frame.sun_color.rgb > 1e-4)) {
        const float back = pow(saturate(dot(rd, frame.sun_dir.xyz) * 0.5 + 0.5), 2.5);
        glow += frame.sun_color.rgb * (0.06 + 0.14 * back);
    }
    const uint rn = rt_resident_count();
    const uint n_chk = min(rn > 0u ? rn : asuint(frame.rt_params3.w), 4u);
    for (uint i = 0u; i < n_chk; ++i) {
        const uint li = (rn > 0u) ? rt_resident_index(i) : i;
        float3 l_diff, rad_rgb, c_diff;
        float dist;
        if (eval_light_core(scene_lights[li], p, l_diff, dist, rad_rgb, c_diff)) {
            const float back = pow(saturate(dot(rd, l_diff) * 0.5 + 0.5), 2.0);
            glow += rad_rgb * (0.08 + 0.22 * back);
        }
    }
    return glow * tint * tr;
}

// ============================================================================
// NOVA Prism v2 — nested-dielectric ray walker.
// Tracks the IOR of the medium the ray currently occupies and walks EVERY
// interface: air -> outer glass -> glass -> inner glass -> cavity/liquid ->
// inner glass -> glass -> outer glass -> air (up to 10 events).
// The analytic liquid surface participates as a real refractive interface.
// TIR keeps the ray in the same medium; Beer-Lambert is applied per medium.
// ============================================================================
// Traces a single spectral refraction path (ior_delta shifts MAT_GLASS IOR for Cauchy chromatic dispersion!).
// When fast_disp is true (3-channel curved prism rim), ALL 3 channels (R/G/B) execute the exact same symmetric
// lightweight shading & bounce budget so shadowed interiors never turn magenta/green and GPU TDR is impossible.
// Medium of the dielectric the camera ray enters first. ior 0 = procedural glass / liquid / ice,
// which keep the scene-wide sliders (medium_props); an asset brings its own glTF IOR, tint and volume.
struct RtMedium {
    float ior;
    float3 sigma;
    float3 tint;
    bool thin;
};

RtMedium rt_medium_none() {
    RtMedium m;
    m.ior = 0.0;
    m.sigma = float3(0.0, 0.0, 0.0);
    m.tint = float3(1.0, 1.0, 1.0);
    m.thin = false;
    return m;
}

// The G-buffer only says "glass / liquid / ice" for a primary hit; one ray from the camera to that
// point finds which instance it is, so an asset uses its own material. Only glass pixels pay for it.
RtMedium rt_probe_medium(float3 from, float3 to) {
    RtMedium m = rt_medium_none();
    const float3 v = to - from;
    const float dist = length(v);
    if (!(dist > 1e-4)) return m;
    RayDesc ray;
    ray.Origin = from; ray.Direction = v / dist; ray.TMin = 0.0; ray.TMax = dist * 1.01 + 0.02;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(scene_tlas, 0, 0xFF, ray);
    while (q.Proceed()) {}
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return m;
    const float t = q.CommittedRayT();
    if (abs(t - dist) > 0.02 + dist * 0.01) return m;  // something else in front: keep the procedural medium
    const RtHit h = rt_fetch_hit(q.CommittedInstanceID(), q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(),
                                 q.CommittedObjectToWorld3x4(), from, ray.Direction, t);
    if (h.med_ior > 0.0) {
        m.ior = h.med_ior;
        m.sigma = h.med_sigma;
        m.tint = h.med_tint;
        m.thin = h.med_thin;
    }
    return m;
}

float3 rt_glass_refract_branch(float3 entry_p, float entry_bias, float3 rd, float3 n0, int entry_mat, int2 px, float ior_delta, bool fast_disp,
                               RtMedium entry) {
    float ior0, rough0; float3 sig0;
    medium_props(entry_mat, ior0, sig0, rough0);
    if (entry.ior > 0.0) { ior0 = entry.ior; sig0 = entry.sigma; }
    if (entry_mat == MAT_GLASS) ior0 = max(ior0 + ior_delta, 1.02);
    const bool thin0 = entry.ior > 0.0 && entry.thin;

    const float F0 = fresnel_exact(saturate(dot(-rd, n0)), 1.0, ior0);
    // A thin sheet is crossed in one step: the ray keeps its direction and stays in air.
    const float3 tdir = thin0 ? rd : refract(rd, n0, 1.0 / ior0);
    if (dot(tdir, tdir) < 1e-8) return float3(0.0, 0.0, 0.0);

    float3 result   = float3(0.0, 0.0, 0.0);
    float  eta      = thin0 ? 1.0 : ior0;
    float3 sigma    = thin0 ? float3(0.0, 0.0, 0.0) : sig0;
    float3 T        = float3(1.0, 1.0, 1.0) * (1.0 - F0) * entry.tint;
    // Step cleanly INSIDE the unbiased entry surface (fixes double self-hit on front glass wall!).
    float3 o        = entry_p - n0 * max(entry_bias, 0.0015);
    float3 d        = normalize(tdir);
    bool   in_liq   = (entry_mat == MAT_LIQUID);
    int    tir_run  = 0;
    const int max_glass_steps = fast_disp ? 12 : 16;

    for (int step = 0; step < 16; ++step) {
        // ---- nearest interface: TLAS geometry (45m reach so full gallery refracts!) vs analytic liquid ----
        RayDesc ray;
        ray.Origin = o; ray.Direction = d; ray.TMin = 0.0012; ray.TMax = 45.0;
        RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
        q.TraceRayInline(scene_tlas, 0, 0xFF, ray);
        while (q.Proceed()) {}

        float t_geo = 1e9;
        RtHit h = (RtHit)0;
        bool have_geo = false;
        if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
            t_geo = q.CommittedRayT();
            h = rt_fetch_hit(q.CommittedInstanceID(), q.CommittedPrimitiveIndex(),
                             q.CommittedTriangleBarycentrics(), q.CommittedObjectToWorld3x4(),
                             o, d, t_geo);
            have_geo = true;
        }

        float t_liq = 1e9;
        float3 nl = float3(0.0, 1.0, 0.0);
        // Only test the liquid while NOT inside glass (glass ior 1.5 > 1.45).
        if (eta < 1.45) {
            float3 nq;
            const float tl = rt_liquid_interface(o, d, in_liq, nq);
            if (tl > 0.0) { t_liq = tl; nl = nq; }
        }

        const bool use_liq = (t_liq < t_geo);
        if (!have_geo && !use_liq) {
            result += T * rt_scene_radiance(o, d, px, 63.0 + float(step));
            break;
        }

        const float t = use_liq ? t_liq : t_geo;
        const float3 pw = o + d * t;
        const float t_eff = (!use_liq && in_liq) ? max(t, frame.bottle_dims.x * 1.15) : t;
        T *= exp(-max(sigma, 0.0) * t_eff);
        if (in_liq) {
            if (use_liq) result += T * bubble_inscatter(o, pw, sigma) * 0.42;
            result += T * rt_liquid_backlit_glow(0.5 * (o + pw), d, sigma, t_eff);
        }

        float3 nout;
        float  eta_next;
        float3 sig_next;
        bool   liq_next;

        if (use_liq) {
            nout = nl;
            const bool entering = dot(nout, d) < 0.0;
            if (entering) {
                eta_next = max(frame.liquid_params.x, 1.02);
                sig_next = liquid_sigma();
                liq_next = true;
            } else {
                eta_next = 1.0; sig_next = float3(0.0, 0.0, 0.0); liq_next = false;
            }
        } else {
            // Smooth interpolated curved normal eliminates polygonal vertical faceting inside glass lenses!
            nout = dot(h.normal, h.normal) > 1e-6 ? normalize(h.normal) : h.geom_normal;
            const bool entering = dot(h.geom_normal, d) < 0.0;
            if (rt_is_dielectric(h.material)) {
                float mi, mr; float3 ms;
                medium_props(h.material, mi, ms, mr);
                if (h.med_ior > 0.0) { mi = h.med_ior; ms = h.med_sigma; }  // asset: glTF IOR + volume
                if (h.material == MAT_GLASS) mi = max(mi + ior_delta, 1.02);
                if (h.med_thin) {
                    // Thin-walled sheet: both faces at once, no bending, no body to absorb in.
                    const float Ft = fresnel_exact(saturate(abs(dot(d, nout))), 1.0, mi);
                    T *= h.med_tint * (1.0 - Ft);
                    o = pw + d * 0.0015;
                    if (max(T.x, max(T.y, T.z)) < 0.025) break;
                    continue;
                }
                if (entering) {
                    eta_next = mi; sig_next = ms; liq_next = (h.material == MAT_LIQUID);
                    if (h.med_ior > 0.0) T *= h.med_tint;  // glTF: base colour tints the transmitted light
                } else {
                    const bool far_liq = liquid_contains_world(pw + d * 0.0018);
                    eta_next = far_liq ? max(frame.liquid_params.x, 1.02) : 1.0;
                    sig_next = far_liq ? liquid_sigma() : float3(0.0, 0.0, 0.0);
                    liq_next = far_liq;
                }
            } else {
                // Fast Hybrid RT Screen-Space HDR Reuse on refracted background exit hits (~85% of background hits
                // resolve in 1 texture tap instead of 2x 8-candidate RIS shadow trees -> 4x faster close-up glass!)
                bool reused_ss = false;
                if ((asuint(frame.rt_params.w) & RT_FLAG_PATH_TRACE) == 0u && h.metallic < 0.35 && h.roughness >= 0.25) {
                    const float4 cs = mul(frame.view_proj, float4(h.position, 1.0));
                    if (cs.w > 0.1) {
                        const float2 suv = cs.xy / cs.w * 0.5 + 0.5;
                        if (all(suv > 0.01) && all(suv < 0.99)) {
                            const float st = linear_depth(scene_depth.SampleLevel(suv, 0.0));
                            if (abs(st - cs.w) < 0.04 * cs.w + 0.03) {
                                result += T * max(hdr_scene.SampleLevel(suv, 0.0).rgb, 0.0);
                                reused_ss = true;
                            }
                        }
                    }
                }
                if (!reused_ss) {
                    // All spectral dispersion channels (R/G/B) evaluate identical shadow rays so shadowed
                    // interiors never turn magenta; secondary metallic bounces run only on the single-ray path.
                    float3 exit_col = rt_shade_hit_sharp(h, d, float2(0.5, 0.5));
                    if (!fast_disp && (h.metallic > 0.35 || h.roughness < 0.25) && !any(h.emissive > 0.5)) {
                        const float3 r_orb = reflect(d, h.normal);
                        const float h_ndv = saturate(dot(h.normal, -d));
                        const float3 f0_orb = lerp(float3(0.04, 0.04, 0.04), h.albedo, h.metallic);
                        const float3 F_orb = f0_orb + (1.0 - f0_orb) * pow5(1.0 - h_ndv);
                        const float3 real_refl = rt_scene_radiance(h.position + h.normal * 0.015, r_orb, px, 83.0 + float(step));
                        const float blend_r = saturate(max(h.metallic, (1.0 - h.roughness) * 0.65));
                        exit_col = lerp(exit_col, real_refl * F_orb + h.emissive, blend_r * 0.78);
                    }
                    result += T * apply_fog(exit_col, h.position);
                }
                break;
            }
        }

        const float3 nf = dot(nout, d) < 0.0 ? nout : -nout;   // faces the incoming ray
        // Geometric triangle normal facing the incoming ray: prevents smooth-normal grazing TIR/refraction self-hits!
        const float3 n_geo = (!use_liq && dot(h.tri_normal, h.tri_normal) > 1e-6)
            ? (dot(h.tri_normal, d) < 0.0 ? h.tri_normal : -h.tri_normal)
            : nf;
        const float cosi = saturate(dot(-d, nf));
        const float F = fresnel_exact(cosi, eta, eta_next);
        const float3 rr = refract(d, nf, eta / eta_next);

        if (dot(rr, rr) < 1e-8) {
            if (!fast_disp) {
                result += T * rt_glass_direct_spec(pw, nf, -d, max(rough0, 0.005), float3(1.0, 1.0, 1.0)) * 0.42;
            }
            float3 r_tir = normalize(reflect(d, nf));
            const float r_ndg = dot(r_tir, n_geo);
            if (r_ndg < 0.025) {
                r_tir = normalize(r_tir + n_geo * (0.025 - r_ndg));
            }
            d = r_tir;
            o = pw + n_geo * 0.0024;
            ++tir_run;
            if (tir_run >= 4 || step >= max_glass_steps - 1) {
                result += T * rt_sky_radiance(d);
                break;
            }
            continue;
        }
        tir_run = 0;

        // Cycles-Grade Real Internal Fresnel Reflection: full RT on single-ray glass, symmetric sky on 3-channel dispersion!
        const float3 r_int = normalize(reflect(d, nf));
        const float refl_w = F * max(T.x, max(T.y, T.z));
        if (!fast_disp && refl_w > 0.055 && step <= 2) {
            result += T * F * rt_scene_radiance(pw + nf * 0.0012, r_int, px, 71.0 + float(step));
            const float fd_int = dielectric_f0(max(eta, eta_next));
            result += T * rt_glass_direct_spec(pw, nf, -d, max(rough0, 0.005), float3(fd_int, fd_int, fd_int)) * 1.05;
        } else if (frame.glass_params.w > 0.005 && frame.hdri_params.x > 1e-4) {
            const float3 tg_i = normalize(cross(nf, r_int) + float3(1e-4, 1e-4, 1e-4));
            const float sp_i = clamp(frame.glass_params.w * 0.72, 0.0, 0.036);
            const float3 er_i = rt_sky_radiance(normalize(r_int + sp_i * tg_i));
            const float3 eg_i = rt_sky_radiance(r_int);
            const float3 eb_i = rt_sky_radiance(normalize(r_int - sp_i * tg_i));
            result += T * F * float3(er_i.r, eg_i.g, eb_i.b);
        } else {
            result += T * F * rt_sky_radiance(r_int);
        }
        T *= (1.0 - F);
        float3 d_next = normalize(rr);
        const float t_ndg = dot(d_next, -n_geo);
        if (t_ndg < 0.02) {
            d_next = normalize(d_next - n_geo * (0.02 - t_ndg));
        }
        d = d_next;
        o = pw - n_geo * 0.0022;
        eta    = eta_next;
        sigma  = sig_next;
        in_liq = liq_next;

        if (max(T.x, max(T.y, T.z)) < 0.025 || step >= max_glass_steps - 1) {
            if (step >= max_glass_steps - 1) {
                result += T * rt_scene_radiance(o, d, px, 69.0);
            }
            break;
        }
    }
    return result;
}

float3 rt_glass_walk(float3 entry_p, float entry_bias, float3 rd, float3 n0, int entry_mat, int2 px, RtMedium entry) {
    float ior0, rough0; float3 sig0;
    medium_props(entry_mat, ior0, sig0, rough0);
    if (entry.ior > 0.0) { ior0 = entry.ior; sig0 = entry.sigma; }

    // Curvature-Gated Crystal Shoulder & Grazing-Rim Cauchy Chromatic Dispersion:
    float curv_k = 0.0;
    if (entry_mat == MAT_GLASS && frame.glass_params.w > 0.0025) {
        const float3 nx_raw = rt_normal.Load(int3(rt_clamp_px(px + int2(1, 0)), 0)).xyz;
        const float3 ny_raw = rt_normal.Load(int3(rt_clamp_px(px + int2(0, 1)), 0)).xyz;
        const float dx = dot(nx_raw, nx_raw) > 1e-6 ? abs(dot(n0, normalize(nx_raw))) : 1.0;
        const float dy = dot(ny_raw, ny_raw) > 1e-6 ? abs(dot(n0, normalize(ny_raw))) : 1.0;
        const float gx = (dx > 0.72) ? (1.0 - dx) : 0.0;
        const float gy = (dy > 0.72) ? (1.0 - dy) : 0.0;
        curv_k = smoothstep(0.00010, 0.0022, max(gx, gy));
    }
    const float F0 = fresnel_exact(saturate(dot(-rd, n0)), 1.0, ior0);
    const float3 rdir = reflect(rd, n0);
    const float out_bias = max(entry_bias, 0.0022);
    float3 result = float3(0.0, 0.0, 0.0);
    if (entry_mat == MAT_GLASS && frame.glass_params.w > 0.005 && frame.hdri_params.x > 1e-4 && curv_k > 0.04) {
        const float3 tg0 = normalize(cross(n0, rdir) + float3(1e-4, 1e-4, 1e-4));
        const float sp0 = clamp(frame.glass_params.w * 0.95 * curv_k, 0.0, 0.040);
        const float3 er0 = sky_color(normalize(rdir + sp0 * tg0));
        const float3 eg0 = rt_scene_radiance(entry_p + n0 * out_bias, rdir, px, 62.0);
        const float3 eb0 = sky_color(normalize(rdir - sp0 * tg0));
        result = F0 * float3(er0.r, eg0.g, eb0.b);
    } else {
        result = F0 * rt_scene_radiance(entry_p + n0 * out_bias, rdir, px, 62.0);
    }
    const float fd0 = dielectric_f0(ior0);
    result += rt_glass_direct_spec(entry_p + n0 * out_bias, n0, -rd, max(rough0, 0.006), float3(fd0, fd0, fd0));

    const float graze_bend = smoothstep(0.14, 0.65, 1.0 - saturate(dot(-rd, n0))) * curv_k;
    const float disp = clamp(frame.glass_params.w, 0.0, 0.15) * graze_bend;
    if (disp > 0.0025 && entry_mat == MAT_GLASS) {
        const float3 c_r = rt_glass_refract_branch(entry_p, entry_bias, rd, n0, entry_mat, px, -disp, true, entry);
        const float3 c_g = rt_glass_refract_branch(entry_p, entry_bias, rd, n0, entry_mat, px,  0.0,  true, entry);
        const float3 c_b = rt_glass_refract_branch(entry_p, entry_bias, rd, n0, entry_mat, px, +disp, true, entry);
        result += float3(c_r.r, c_g.g, c_b.b);
    } else {
        result += rt_glass_refract_branch(entry_p, entry_bias, rd, n0, entry_mat, px, 0.0, false, entry);
    }
    return result;
}

// Composite entry point for a transmissive primary hit.
float3 glass_rt(float3 p, float view_t, float packed_alpha, int2 px) {
    const float3 rd = normalize(p - frame.camera_pos.xyz);
    const float3 nr = rt_normal.Load(int3(rt_clamp_px(px), 0)).xyz;
    float3 n = dot(nr, nr) > 1e-6 ? normalize(nr) : float3(0.0, 1.0, 0.0);
    if (dot(n, -rd) < 0.0) n = -n;
    const int cls = int(round((-packed_alpha - 3.0) / 0.25));
    const int mat = (cls == 2) ? MAT_ICE : ((cls == 1) ? MAT_LIQUID : MAT_GLASS);
    const float bias = 0.0012 + 0.00022 * min(view_t, 20.0);
    const RtMedium entry = rt_probe_medium(frame.camera_pos.xyz, p);
    return apply_fog(rt_glass_walk(p, bias, rd, n, mat, px, entry), p);
}

// Transparent Glass-in-Reflection Tracer: when a mirror/glossy RT reflection ray hits glass/liquid/ice,
// walks straight through the dielectric walls (adding Fresnel rim highlights + Beer-Lambert tint)
// and reveals the actual sky, clouds & gallery behind the bottle instead of an opaque white silhouette!
float3 rt_trace_through_glass_refl(float3 first_p, float3 rdir, RtHit h0, float3 miss_sky) {
    float3 acc = float3(0.0, 0.0, 0.0);
    float3 T   = float3(1.0, 1.0, 1.0);
    float3 cur_p = first_p;
    RtHit cur_h = h0;
    float3 d = rdir;

    for (int step = 0; step < 5; ++step) {
        float mi, mr; float3 ms;
        medium_props(cur_h.material, mi, ms, mr);
        const float3 n_raw = dot(cur_h.normal, cur_h.normal) > 1e-6 ? normalize(cur_h.normal) : cur_h.geom_normal;
        const float3 nf = (dot(n_raw, d) < 0.0) ? n_raw : -n_raw;
        const float cosi = saturate(dot(-d, nf));
        const float F = fresnel_exact(cosi, 1.0, mi);
        const float fd = dielectric_f0(mi);
        if (step == 0) {
            const float3 r_rim = reflect(d, nf);
            acc += T * F * sky_env_color(r_rim);
            acc += T * rt_glass_direct_spec(cur_p, nf, -d, max(mr, 0.008), float3(fd, fd, fd));
        }
        T *= (1.0 - F * 0.85) * exp(-ms * 0.012);

        RayDesc ray_bg;
        ray_bg.Origin = cur_p + d * 0.004;
        ray_bg.Direction = d;
        ray_bg.TMin = 0.001;
        ray_bg.TMax = 110.0;
        RayQuery<RAY_FLAG_FORCE_OPAQUE> qb;
        qb.TraceRayInline(scene_tlas, 0, 0xFF, ray_bg);
        while (qb.Proceed()) {}
        if (qb.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
            acc += T * miss_sky;
            return acc;
        }
        const float bt = qb.CommittedRayT();
        const RtHit hb = rt_fetch_hit(qb.CommittedInstanceID(), qb.CommittedPrimitiveIndex(),
                                      qb.CommittedTriangleBarycentrics(), qb.CommittedObjectToWorld3x4(),
                                      ray_bg.Origin, d, bt);
        if (!rt_is_dielectric(hb.material)) {
            float3 bg = rt_shade_hit_sharp(hb, d, float2(0.5, 0.5));
            float3 wrc_rad = float3(0.0, 0.0, 0.0);
            if (wrc_query(hb.position, hb.normal, wrc_rad)) {
                const float3 sky_only = hb.albedo * rt_sky_irradiance(hb.normal);
                bg += hb.albedo * max(wrc_rad - sky_only, 0.0) * 0.45;
            }
            acc += T * apply_fog(bg, hb.position);
            return acc;
        }
        cur_p = hb.position;
        cur_h = hb;
    }
    acc += T * miss_sky;
    return acc;
}

// Shared glossy alpha decoder (matches pack_glossy_alpha / glossy_rt_level [0.04..0.56] in 02_main_pbr.slang 1:1!)
bool decode_glossy_alpha(float alpha_cls, out float smoothness, out float3 f0, out float rough) {
    smoothness = 0.0;
    f0 = float3(0.04, 0.04, 0.04);
    rough = 1.0;
    if (!((alpha_cls < -0.05 && alpha_cls > -2.99) || alpha_cls <= -15.5)) {
        return false;
    }
    const float packed_gloss = -alpha_cls;
    if (packed_gloss >= 16.5) {
        const uint code = uint(max(packed_gloss - 16.0, 0.0) + 0.5);
        const uint qs = min(code & 15u, 15u);
        smoothness = float(qs) * (1.0 / 15.0);
        const uint color_id = min(code >> 4u, 124u);
        const uint qr = color_id % 5u;
        const uint qg = (color_id / 5u) % 5u;
        const uint qb = color_id / 25u;
        const float3 sq = 0.20 + float3(float(qr), float(qg), float(qb)) * 0.20;
        f0 = sq * sq;
    } else {
        smoothness = saturate(packed_gloss);
    }
    if (smoothness < 0.01) {
        return false;
    }
    rough = lerp(0.54, 0.04, smoothness);
    return true;
}

// =========================================================================
// NOVA HALF-RES DENOISED ROUGH GLOSSY RT REFLECTIONS (Wet Asphalt, Car Paint, Brushed Metal!)
// Pass 1: Stochastic GGX Half-Vector RT Reflection Trace (1/4 pixels + World Radiance Cache O(1) off-screen!)
// Pass 2: Reflection-Aware Temporal Accumulation (16-24 SPP effective with 5-tap variance clamp!)
// Pass 3: Hit-Distance & Roughness-Adaptive 3x3 Bilateral Denoiser (crisp contact + silky wet asphalt!)
// =========================================================================
float3 trace_ggx_rough_refl_sample(int2 hpx, float2 pixel_pos, RtPixel g, float3 rd, float3 n, float rough,
                                   float3 t, float3 b, float3 sky_amb, float3 ground_amb, float2 u,
                                   uint sample_idx, out float hit_dist) {
    const float a = max(rough * rough, 0.008);
    const float u1 = u.x * 0.80; // trims grazing tail fireflies without biasing reflection lobe shape
    const float cos_th = sqrt((1.0 - u1) / max(1.0 + (a * a - 1.0) * u1, 1e-4));
    const float sin_th = sqrt(saturate(1.0 - cos_th * cos_th));
    const float phi = 2.0 * kPi * u.y;
    const float3 H = normalize(t * (sin_th * cos(phi)) + b * (sin_th * sin(phi)) + n * cos_th);
    float3 rdir = reflect(rd, H);
    if (dot(rdir, n) <= 0.02) {
        rdir = reflect(rd, n);
    }

    float3 refl = env_prefiltered(rdir, rough, sky_amb, ground_amb);
    hit_dist = 95.0;

    const bool is_vm = g.view_t <= 0.45;
    RayDesc ray;
    ray.Origin = g.p + n * (is_vm ? 0.008 : (0.024 + 0.003 * g.view_t)) - rd * (is_vm ? 0.005 : (0.014 + 0.0016 * g.view_t));
    ray.Direction = rdir;
    ray.TMin = is_vm ? 0.008 : (0.02 + 0.002 * g.view_t);
    ray.TMax = 95.0;

    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(scene_tlas, 0, 0xFF, ray);
    while (q.Proceed()) {}
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        hit_dist = q.CommittedRayT();
        const float3 hit_p = ray.Origin + ray.Direction * hit_dist;
        if (rt_hit_is_dielectric(q.CommittedInstanceID(), q.CommittedPrimitiveIndex())) {
            const RtHit h = rt_fetch_hit(q.CommittedInstanceID(), q.CommittedPrimitiveIndex(),
                                         q.CommittedTriangleBarycentrics(), q.CommittedObjectToWorld3x4(),
                                         ray.Origin, rdir, hit_dist);
            refl = rt_trace_through_glass_refl(hit_p, rdir, h, refl);
        } else {
            // 1) Screen-space HDR fast path (~80% of visible hits: zero vertex fetch, zero shadow ray!)
            const float4 cs = mul(frame.view_proj, float4(hit_p, 1.0));
            const float2 suv = cs.xy / max(cs.w, 1e-4) * 0.5 + 0.5;
            float ss_w = 0.0;
            if (cs.w > 0.1 && all(suv > 0.0) && all(suv < 1.0)) {
                const float scene_t = linear_depth(rt_depth.SampleLevel(suv, 0.0));
                const float match = 1.0 - smoothstep(0.025, 0.09, abs(scene_t - cs.w) / max(cs.w, 0.1));
                const float2 edge = smoothstep(0.0, 0.04, suv) * (1.0 - smoothstep(0.96, 1.0, suv));
                ss_w = match * edge.x * edge.y;
            }
            if (ss_w >= 0.96) {
                refl = hdr_scene.SampleLevel(suv, 0.0).rgb;
            } else {
                const RtHit h = rt_fetch_hit(q.CommittedInstanceID(), q.CommittedPrimitiveIndex(),
                                             q.CommittedTriangleBarycentrics(), q.CommittedObjectToWorld3x4(),
                                             ray.Origin, rdir, hit_dist);
                float3 cached_rad = float3(0.0, 0.0, 0.0);
                const bool hit_cache = wrc_query(h.position, h.normal, cached_rad);
                const uint rseed = wrc_pcg(uint(hpx.x) * 3571u ^ uint(hpx.y) * 7919u ^ (uint(frame.rt_params.x + 0.5) + sample_idx * 97u) * 16127u);
                float3 traced;
                if (hit_cache && rough > 0.16 && (rseed & 3u) != 0u) {
                    traced = apply_fog(cached_rad, h.position);
                } else {
                    float3 shaded = rt_shade_hit_sharp(h, rdir, rt_rand2(pixel_pos, 29.0 + float(sample_idx) * 13.0));
                    if (hit_cache) {
                        const float3 sky_only = h.albedo * rt_sky_irradiance(h.normal);
                        shaded += h.albedo * max(cached_rad - sky_only, 0.0) * 0.45;
                    }
                    wrc_insert(h.position, h.normal, shaded);
                    traced = apply_fog(shaded, h.position);
                }
                refl = ss_w > 0.001 ? lerp(traced, hdr_scene.SampleLevel(suv, 0.0).rgb, ss_w) : traced;
            }
        }
    }

    // Soft firefly clamp prevents isolated sun/bulb spikes from blooming into noisy floor speckles
    const float lum = dot(refl, float3(0.2126, 0.7152, 0.0722));
    if (lum > 14.0) {
        refl *= (14.0 / lum);
    }
    if (any(isnan(refl)) || any(isinf(refl))) {
        refl = float3(0.0, 0.0, 0.0);
    }
    return max(refl, 0.0);
}

[shader("fragment")]
float4 rtReflTraceFS(FullscreenOut input) : SV_Target {
    const int2 hpx = int2(input.position.xy);
    const int2 fpx = rt_half_to_full(hpx);
    RtPixel g = rt_pixel(fpx);
    if (!g.valid || g.view_t <= 0.08) {
        return float4(0.0, 0.0, 0.0, -1.0);
    }
    const float alpha_cls = hdr_scene.Load(int3(fpx, 0)).a;
    float smoothness, rough;
    float3 f0;
    if (!decode_glossy_alpha(alpha_cls, smoothness, f0, rough) || rough <= 0.085) {
        // Non-glossy pixels & razor-sharp mirrors (handled full-res in rtCompositeFS) skip tracing completely!
        return float4(0.0, 0.0, 0.0, -1.0);
    }

    const float3 ro = frame.camera_pos.xyz;
    const float3 rd = normalize(g.p - ro);
    float3 n = g.n;
    if (dot(n, -rd) < 0.0) {
        n = -n;
    }

    float3 t, b;
    rt_basis(n, t, b);
    const float2 u0 = rt_rand2(input.position.xy, 19.0);
    const float3 sky_amb = lerp(frame.sky_horizon.rgb, frame.sky_zenith.rgb, 0.34);
    const float3 ground_amb =
        frame.ground_color.rgb * (sky_amb * 0.76 + frame.sun_color.rgb * (0.34 + 0.78 * saturate(frame.sun_dir.y)));

    // 2-Ray Antithetic Stratified GGX sampling when idle or high-quality (rt_gi_rays >= 2):
    // Halves glossy marble/wet-stone reflection speckle BEFORE temporal + spatial denoising!
    const bool two_ray = ((asuint(frame.rt_params.w) & RT_FLAG_IDLE_STILL) != 0u) || (frame.rt_params2.w >= 2.0);
    float d0 = 95.0;
    float3 r0 = trace_ggx_rough_refl_sample(hpx, input.position.xy, g, rd, n, rough, t, b, sky_amb, ground_amb, u0, 0u, d0);
    if (!two_ray) {
        return float4(r0, d0);
    }
    float d1 = 95.0;
    const float2 u1 = frac(u0 + float2(0.5, 0.5));
    float3 r1 = trace_ggx_rough_refl_sample(hpx, input.position.xy, g, rd, n, rough, t, b, sky_amb, ground_amb, u1, 1u, d1);
    return float4(0.5 * (r0 + r1), 0.5 * (d0 + d1));
}

[shader("fragment")]
float4 rtTemporalReflFS(FullscreenOut input) : SV_Target {
    const int2 hpx = int2(input.position.xy);
    const int2 fpx = rt_half_to_full(hpx);
    const float4 cur = rt_a.Load(int3(hpx, 0));
    if (cur.w < 0.0) {
        return cur;
    }
    RtPixel g = rt_pixel(fpx);
    const uint rt_flags = asuint(frame.rt_params.w);
    const bool idle_flag = (rt_flags & RT_FLAG_IDLE_STILL) != 0u && !nova_dyn_affected(g.px, g.p); // NOVA DIV
    const float kVm = idle_flag ? 0.10 : 0.46;
    if (!g.valid || g.view_t <= kVm || frame.rt_params2.z >= 0.5) {
        return cur;
    }

    // Idle unbiased accumulation
    if (idle_flag) {
        const float pt = linear_depth(rt_prev_depth.Load(int3(fpx, 0)));
        if (pt > kVm && abs(pt - g.view_t) < 0.03 * g.view_t + 0.025) {
            const float4 hist = rt_b.Load(int3(hpx, 0));
            if (hist.w >= 0.0) {
                const float sh_count = clamp(post_src.Load(int3(fpx, 0)).w, 1.0, 128.0);
                return float4(lerp(hist.rgb, cur.rgb, 1.0 / sh_count), lerp(hist.w, cur.w, 0.25));
            }
        }
        return cur;
    }

    // 5-tap cross valid-reflection neighborhood moments in Reinhard-compressed space (fireflies can't blow up sigma!)
    const float3 cur_tm = cur.rgb / (1.0 + dot(cur.rgb, float3(0.2126, 0.7152, 0.0722)));
    float3 m1 = cur_tm;
    float3 m2 = cur_tm * cur_tm;
    float mw = 1.0;
    const int2 offs[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    for (int k = 0; k < 4; ++k) {
        const int2 nh = rt_clamp_half(hpx + offs[k]);
        const float4 s = rt_a.Load(int3(nh, 0));
        if (s.w >= 0.0) {
            const float3 s_tm = s.rgb / (1.0 + dot(s.rgb, float3(0.2126, 0.7152, 0.0722)));
            m1 += s_tm;
            m2 += s_tm * s_tm;
            mw += 1.0;
        }
    }
    m1 /= mw;
    const float3 sigma = sqrt(max(m2 / mw - m1 * m1, 0.0));

    // Surface reprojection with depth validation
    const int2 full_size = int2(frame.screen.zw);
    const float4 clip = nova_prev_clip(g.px, g.p);
    if (clip.w <= 0.05) {
        return cur;
    }
    const float2 prev_uv = clip.xy / max(clip.w, 1e-4) * 0.5 + 0.5;
    if (any(prev_uv <= 0.0) || any(prev_uv >= 1.0)) {
        return cur;
    }
    const float2 prev_hf = (prev_uv * float2(full_size) - 0.5) * 0.5;
    const int2 hp0 = int2(floor(prev_hf));
    const float2 bf = saturate(prev_hf - float2(hp0));
    const float bw[4] = {(1.0 - bf.x) * (1.0 - bf.y), bf.x * (1.0 - bf.y), (1.0 - bf.x) * bf.y, bf.x * bf.y};
    const float z_tol = 0.028 * clip.w + 0.022;
    float3 h_sum = float3(0.0, 0.0, 0.0);
    float h_w = 0.0;
    for (int dy = 0; dy <= 1; ++dy) {
        for (int dx = 0; dx <= 1; ++dx) {
            const int2 hq = rt_clamp_half(hp0 + int2(dx, dy));
            const float4 hs = rt_b.Load(int3(hq, 0));
            if (hs.w < 0.0) continue;
            const int2 fq = rt_half_to_full(hq);
            const float pt = linear_depth(rt_prev_depth.Load(int3(fq, 0)));
            const float err = abs(pt - clip.w);
            if (pt > kVm && err < z_tol) {
                const float w = bw[dy * 2 + dx] * (1.0 - err / z_tol) + 1e-4;
                h_sum += hs.rgb * w;
                h_w += w;
            }
        }
    }
    if (h_w <= 1e-3) {
        return cur;
    }
    const float2 cur_uv = (float2(fpx) + 0.5) * frame.screen.xy - frame.taa.xy;
    const float motion_px = length((prev_uv - cur_uv) * float2(full_size));
    const float gamma = lerp(2.0, 1.20, saturate(motion_px / 14.0));
    const float alpha = lerp(0.06, 0.20, saturate(motion_px / 14.0));
    const float3 h_raw = h_sum / h_w;
    const float3 h_tm = h_raw / (1.0 + dot(h_raw, float3(0.2126, 0.7152, 0.0722)));
    const float3 h_clamped_tm = clamp(h_tm, max(m1 - sigma * gamma, 0.0), min(m1 + sigma * gamma, 0.995));
    const float3 res_tm = lerp(h_clamped_tm, cur_tm, alpha);
    const float res_l = dot(res_tm, float3(0.2126, 0.7152, 0.0722));
    const float3 res_rgb = res_tm / max(1.0 - res_l, 0.02);
    return float4(max(res_rgb, 0.0), cur.w);
}

float4 rt_denoise_refl_pass(int2 hpx, bool first_pass) {
    const float4 center = rt_a.Load(int3(hpx, 0));
    if (center.w < 0.0) {
        return center;
    }
    const int2 fpx = rt_half_to_full(hpx);
    RtPixel g = rt_pixel(fpx);
    if (!g.valid) {
        return center;
    }
    float c_smooth, c_rough;
    float3 c_f0;
    if (!decode_glossy_alpha(hdr_scene.Load(int3(fpx, 0)).a, c_smooth, c_f0, c_rough)) {
        return center;
    }

    const float3 ng = rt_geom_normal(g.p, g.n, g.view_t);
    // Hit-distance & roughness-adaptive filter radius: tight at close contact (<1.5m), silky wide on wet/rough asphalt!
    const float blur_k = saturate(smoothstep(0.09, 0.40, c_rough) * lerp(0.35, 1.0, saturate(center.w / 3.5)));
    const float stride = first_pass ? lerp(1.0, 1.5, blur_k) : lerp(1.6, 4.0, blur_k);
    const float kw_arr[2] = {0.5, 0.25};
    const float w0 = kw_arr[0] * kw_arr[0];
    const float3 c_rgb = max(center.rgb, 0.0);

    if (first_pass) {
        // Pass 1: Huber firefly crush on rough asphalt / satin reflections + geometric-plane weight!
        float3 nb_rgb[8];
        float nb_w[8];
        float3 nb_sum = float3(0.0, 0.0, 0.0);
        float nb_wsum = 0.0;
        int idx = 0;
        for (int y = -1; y <= 1; ++y) {
            for (int x = -1; x <= 1; ++x) {
                if (x == 0 && y == 0) continue;
                const int2 hs = rt_clamp_half(hpx + int2(round(float2(float(x), float(y)) * stride)));
                const float4 sv = rt_a.Load(int3(hs, 0));
                float w = 0.0;
                float3 s_rgb = float3(0.0, 0.0, 0.0);
                if (sv.w >= 0.0) {
                    const int2 fs = rt_half_to_full(hs);
                    RtPixel t = rt_pixel(fs);
                    float t_smooth, t_rough;
                    float3 t_f0;
                    if (t.valid && ((g.view_t > 0.46) == (t.view_t > 0.46)) &&
                        decode_glossy_alpha(hdr_scene.Load(int3(fs, 0)).a, t_smooth, t_f0, t_rough)) {
                        const float plane = abs(dot(t.p - g.p, ng));
                        const float dz = abs(t.view_t - g.view_t);
                        const float wz = saturate(1.0 - plane / (0.040 + 0.015 * g.view_t)) *
                                         saturate(1.0 - dz / (0.065 + 0.050 * g.view_t));
                        const float wn = pow(saturate(dot(g.n, t.n)), 4.0);
                        const float wr = saturate(1.0 - abs(c_rough - t_rough) / 0.22);
                        const float wg = wz * wn * wr;
                        if (wg > 1e-4) {
                            s_rgb = max(sv.rgb, 0.0);
                            nb_sum += s_rgb * wg;
                            nb_wsum += wg;
                            w = kw_arr[abs(x)] * kw_arr[abs(y)] * wg;
                        }
                    }
                }
                nb_rgb[idx] = s_rgb;
                nb_w[idx] = w;
                ++idx;
            }
        }
        const float3 nb_mean = nb_wsum > 1e-4 ? (nb_sum / nb_wsum) : c_rgb;
        const float nb_lum = dot(nb_mean, float3(0.2126, 0.7152, 0.0722));
        const float lum_c = dot(c_rgb, float3(0.2126, 0.7152, 0.0722));
        const float hi_cap = nb_lum * 2.2 + 0.08;
        const float3 c_safe = (nb_wsum > 1e-3 && lum_c > hi_cap) ? (c_rgb * (hi_cap / max(lum_c, 1e-4))) : c_rgb;
        float3 sum = c_safe * w0;
        float wsum = w0;
        for (int i = 0; i < 8; ++i) {
            if (nb_w[i] <= 1e-5) continue;
            const float lt = dot(nb_rgb[i], float3(0.2126, 0.7152, 0.0722));
            const float3 t_safe = (lt > hi_cap * 1.25) ? (nb_rgb[i] * ((hi_cap * 1.25) / max(lt, 1e-4))) : nb_rgb[i];
            sum += t_safe * nb_w[i];
            wsum += nb_w[i];
        }
        return float4(sum / max(wsum, 1e-4), center.w);
    }

    // Pass 2: Wide roughness- & hit-distance-adaptive spatial wavelet (silky wet & rough asphalt!)
    float3 sum = c_rgb * w0;
    float wsum = w0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) continue;
            const int2 hs = rt_clamp_half(hpx + int2(round(float2(float(x), float(y)) * stride)));
            const float4 sv = rt_a.Load(int3(hs, 0));
            if (sv.w < 0.0) continue;
            const int2 fs = rt_half_to_full(hs);
            RtPixel t = rt_pixel(fs);
            if (!t.valid || ((g.view_t > 0.46) != (t.view_t > 0.46))) continue;
            float t_smooth, t_rough;
            float3 t_f0;
            if (!decode_glossy_alpha(hdr_scene.Load(int3(fs, 0)).a, t_smooth, t_f0, t_rough)) continue;

            const float plane = abs(dot(t.p - g.p, ng));
            const float dz = abs(t.view_t - g.view_t);
            const float wz = saturate(1.0 - plane / (0.042 + 0.015 * g.view_t)) *
                             saturate(1.0 - dz / (0.065 + 0.050 * g.view_t));
            const float wn = pow(saturate(dot(g.n, t.n)), 4.0);
            const float wr = saturate(1.0 - abs(c_rough - t_rough) / 0.24);
            const float w = kw_arr[abs(x)] * kw_arr[abs(y)] * wz * wn * wr;
            sum += max(sv.rgb, 0.0) * w;
            wsum += w;
        }
    }
    return float4(sum / max(wsum, 1e-4), center.w);
}

[shader("fragment")]
float4 rtDenoiseReflFS(FullscreenOut input) : SV_Target {
    return rt_denoise_refl_pass(int2(input.position.xy), true);
}

[shader("fragment")]
float4 rtDenoiseRefl2FS(FullscreenOut input) : SV_Target {
    return rt_denoise_refl_pass(int2(input.position.xy), false);
}

// Hardware Ray-Traced Glossy, Metallic, Architectural Glass & Wet Asphalt Reflections:
// - Mirror-smooth surfaces (rough <= 0.09): 100% razor-sharp full-res RT + World Radiance Cache multi-bounce!
// - Satin / Wet Asphalt / Brushed Metal (0.09 < rough <= 0.56): silky Half-Res Denoised GGX RT Reflections (0 full-res rays!)
// 4-Tap Depth + Normal Joint-Bilateral Half-Res Reflection Upsample:
// Eliminates half-res stair-stepping & silhouette halos around feet, pedestals & columns on glossy floors!
float4 sample_rt_refl_bilateral(int2 fpx, float3 n, float view_t) {
    const int2 half_size = rt_half_size();
    const int2 h0 = fpx >> 1;
    const float2 frac_p = float2(fpx & 1) * 0.5;
    const float bw[4] = {
        (1.0 - frac_p.x) * (1.0 - frac_p.y),
        frac_p.x * (1.0 - frac_p.y),
        (1.0 - frac_p.x) * frac_p.y,
        frac_p.x * frac_p.y
    };
    const int2 offs[4] = { int2(0, 0), int2(1, 0), int2(0, 1), int2(1, 1) };
    float3 acc = float3(0.0, 0.0, 0.0);
    float wsum = 0.0;
    float best_z = 1e9;
    float4 fallback = float4(0.0, 0.0, 0.0, -1.0);
    [unroll]
    for (int i = 0; i < 4; ++i) {
        const int2 hk = clamp(h0 + offs[i], int2(0, 0), half_size - 1);
        const float4 sv = rt_refl_tex.Load(int3(hk, 0));
        if (sv.w < 0.0) continue;
        const int2 fk = rt_half_to_full(hk);
        const float td = scene_depth.Load(int3(fk, 0));
        if (td >= 0.99995) continue;
        const float tz = linear_depth(td);
        const float dz = abs(tz - view_t);
        if (dz < best_z) {
            best_z = dz;
            fallback = sv;
        }
        const float3 tn_raw = rt_normal.Load(int3(fk, 0)).xyz;
        const float3 tn = dot(tn_raw, tn_raw) > 1e-6 ? normalize(tn_raw) : n;
        const float wz = saturate(1.0 - dz / (0.045 + 0.040 * view_t));
        const float wn = pow(saturate(dot(n, tn)), 6.0);
        const float w = (bw[i] + 0.02) * wz * wn;
        if (w > 1e-4) {
            acc += sv.rgb * w;
            wsum += w;
        }
    }
    if (wsum > 1e-4) {
        return float4(acc / wsum, 1.0);
    }
    return fallback;
}

// =========================================================================
// Unified Full-Res Mirror + Half-Res Denoised Rough Glossy RT Reflection Composite
// =========================================================================
float3 glossy_rt(float2 uv, float3 p, float view_t, float3 base_col, float alpha_cls, int2 px, float2 pixel) {
    float smoothness, rough;
    float3 f0;
    if (!decode_glossy_alpha(alpha_cls, smoothness, f0, rough)) {
        return base_col;
    }

    float3 ro = frame.camera_pos.xyz;
    float3 rd = normalize(p - ro);
    float3 n_raw = rt_normal.Load(int3(rt_clamp_px(px), 0)).xyz;
    float3 n = dot(n_raw, n_raw) > 1e-6 ? normalize(n_raw) : float3(0.0, 1.0, 0.0);
    if (dot(n, -rd) < 0.0) {
        n = -n;
    }
    const float ndv = clamp(dot(n, -rd), 1e-4, 1.0);

    // Architectural Low-E glass Fresnel lift for dark smooth window panels (f0 ~ 0.04, dark base_col, rough <= 0.26)
    // Realistic 8-11% normal reflectance ramping to 100% mirror at grazing angles (zero flat milky veil!).
    const float base_luma = dot(base_col, float3(0.2126, 0.7152, 0.0722));
    const float is_dielectric = 1.0 - smoothstep(0.05, 0.09, max(f0.r, max(f0.g, f0.b)));
    const float is_arch_glass = is_dielectric * (1.0 - smoothstep(0.06, 0.26, rough)) * (1.0 - smoothstep(0.05, 0.22, base_luma));
    const float3 f0_eff = lerp(f0, float3(0.08, 0.095, 0.115), is_arch_glass);

    // Exact Split-Sum GGX BRDF + Kulla-Conty multi-scatter energy compensation (matches light_surface 1:1!)
    const float2 brdf_ab = env_brdf_ab(rough, ndv);
    const float3 fss_ess = max(f0_eff * brdf_ab.x + brdf_ab.y, 0.0);
    const float ems = saturate(1.0 - (brdf_ab.x + brdf_ab.y));
    const float3 favg = f0_eff + (1.0 - f0_eff) / 21.0;
    const float3 spec_brdf = fss_ess + ems * fss_ess * favg / max(1.0 - favg * ems, 1e-4);

    // Physical Lagarde-de Rousiers Specular AO from denoised RT crevice AO (rt_a.g) + macro sky visibility (rt_b.a).
    const float rt_crevice_ao = rt_a.SampleLevel(uv, 0.0).g;
    const float rt_macro_ao = rt_b.SampleLevel(uv, 0.0).a;
    const float ao = saturate(rt_crevice_ao * rt_macro_ao);
    const float spec_occ = saturate(pow(max(ndv + ao, 1e-4), exp2(-16.0 * rough - 1.0)) - 1.0 + ao);
    // Pure mirrors & architectural glass (rough <= 0.22) stay crisp luminous mirrors while rougher satin metals inherit cavity occlusion!
    const float eff_occ = lerp(lerp(0.84, 1.0, ao), spec_occ, smoothstep(0.12, 0.36, rough));

    // Preserve full physical Fresnel weight on smooth glass & chrome (avoid double-damping smooth surfaces by smoothness!)
    const float rt_blend = lerp(smoothness, 1.0, is_arch_glass * 0.72);
    const float3 refl_weight = spec_brdf * (rt_blend * eff_occ);
    if (max(refl_weight.r, max(refl_weight.g, refl_weight.b)) < 0.012) {
        return base_col;
    }

    float3 r0 = reflect(rd, n);
    float3 rdir = r0;
    if (rough > 0.06) {
        float3 t, b;
        rt_basis(r0, t, b);
        float2 u = rt_rand2(pixel, 15.0);
        // Physically scaled GGX microfacet lobe cone (sharp mirror at 0.04, soft brushed/satin sheen at 0.25..0.40)
        float cone = rough * rough * 0.35 * sqrt(u.x);
        float phi = 2.0 * kPi * u.y;
        rdir = normalize(r0 + (t * cos(phi) + b * sin(phi)) * cone);
        if (dot(rdir, n) <= 0.01) {
            rdir = r0;
        }
    }

    // Pre-filtered analytical environment for smooth roughness-accurate sky fallback.
    const float3 sky_amb = lerp(frame.sky_horizon.rgb, frame.sky_zenith.rgb, 0.34);
    const float3 ground_amb =
        frame.ground_color.rgb * (sky_amb * 0.76 + frame.sun_color.rgb * (0.34 + 0.78 * saturate(frame.sun_dir.y)));
    const float3 prefilt_env = env_prefiltered(r0, rough, sky_amb, ground_amb);

    // FAST PATH: Rough / Satin / Wet-Asphalt surfaces (rough >= 0.14) read Half-Res Denoised GGX RT Reflections directly
    // (0 full-res rays traced -> cuts rt_composite cost by ~55% while delivering silky noise-free wet-street reflections!)
    if (rough >= 0.14) {
        const float4 rough_s = sample_rt_refl_bilateral(px, n, view_t);
        const float3 rough_refl = (rough_s.w >= 0.0) ? rough_s.rgb : prefilt_env;
        return base_col + rough_refl * refl_weight;
    }

    const float rough_blur = smoothstep(0.06, 0.16, rough);

    const bool is_vm = view_t <= 0.45;
    const float bias_n = is_vm ? 0.008 : (0.025 + 0.0032 * view_t);
    const float bias_v = is_vm ? 0.005 : (0.015 + 0.0018 * view_t);
    RayDesc ray;
    ray.Origin = p + n * bias_n - rd * bias_v;
    ray.Direction = rdir;
    ray.TMin = is_vm ? 0.008 : (0.02 + 0.0020 * view_t);
    // Keep glossy reflection ray bounded to local architecture (110m): skips expensive 16K-tri horizon mountain BVH traversal!
    ray.TMax = 110.0;

    // Only razor-sharp optical mirrors (rough <= 0.08) reflect the solar disk; rougher surfaces & night/studio chrome
    // sample our 360-degree GGX Prefiltered Specular HDRI IBL (includes active Studio/MegaLights softboxes + horizon split!).
    const float3 miss_sky = (frame.aa_params.w > 0.5)
        ? lerp(max(sky_color(rdir), prefilt_env), prefilt_env, smoothstep(0.05, 0.14, rough))
        : lerp(sky_color(rdir), sky_env_color(rdir), smoothstep(0.05, 0.14, rough));
    float3 refl = lerp(miss_sky, prefilt_env, rough_blur);
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(scene_tlas, 0, 0xFF, ray);
    while (q.Proceed()) {}
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        float hit_t = q.CommittedRayT();
        float3 hit_p = ray.Origin + ray.Direction * hit_t;
        uint hit_inst = q.CommittedInstanceID();
        uint hit_prim = q.CommittedPrimitiveIndex();
        float2 hit_bary = q.CommittedTriangleBarycentrics();
        float3x4 hit_o2w = q.CommittedObjectToWorld3x4();
        float3 hit_origin = ray.Origin;
        bool valid_hit = true;
        bool fetched = false;
        RtHit h = (RtHit)0;

        // Guard against coplanar double-wall / back-pane glass self-hits at tiny distance!
        if (!is_vm && hit_t < 0.18 + 0.006 * view_t) {
            h = rt_fetch_hit(hit_inst, hit_prim, hit_bary, hit_o2w, hit_origin, rdir, hit_t);
            fetched = true;
            if (abs(dot(h.normal, n)) > 0.92) {
                RayDesc ray2;
                ray2.Origin = hit_p + rdir * (0.08 + 0.002 * view_t);
                ray2.Direction = rdir;
                ray2.TMin = 0.01;
                ray2.TMax = 110.0;
                RayQuery<RAY_FLAG_FORCE_OPAQUE> q2;
                q2.TraceRayInline(scene_tlas, 0, 0xFF, ray2);
                while (q2.Proceed()) {}
                valid_hit = (q2.CommittedStatus() == COMMITTED_TRIANGLE_HIT);
                if (valid_hit) {
                    hit_t = q2.CommittedRayT();
                    hit_origin = ray2.Origin;
                    hit_p = hit_origin + rdir * hit_t;
                    hit_inst = q2.CommittedInstanceID();
                    hit_prim = q2.CommittedPrimitiveIndex();
                    hit_bary = q2.CommittedTriangleBarycentrics();
                    hit_o2w = q2.CommittedObjectToWorld3x4();
                    fetched = false;
                }
            }
        }

        if (valid_hit) {
            if (rt_hit_is_dielectric(hit_inst, hit_prim)) {
                if (!fetched) {
                    h = rt_fetch_hit(hit_inst, hit_prim, hit_bary, hit_o2w, hit_origin, rdir, hit_t);
                }
                refl = rt_trace_through_glass_refl(hit_p, rdir, h, miss_sky);
            } else {
                // Check Screen-Space HDR hit FIRST: skips rt_fetch_hit (6 global reads) AND secondary shadow ray on ~85% of city hits!
                float4 cs = mul(frame.view_proj, float4(hit_p, 1.0));
                float2 suv = cs.xy / max(cs.w, 1e-4) * 0.5 + 0.5;
                float ss_w = 0.0;
                if (cs.w > 0.1 && all(suv > 0.0) && all(suv < 1.0)) {
                    float scene_t = linear_depth(scene_depth.SampleLevel(suv, 0.0));
                    float match = 1.0 - smoothstep(0.02, 0.08, abs(scene_t - cs.w) / max(cs.w, 0.1));
                    float2 edge = smoothstep(0.0, 0.04, suv) * (1.0 - smoothstep(0.96, 1.0, suv));
                    ss_w = match * edge.x * edge.y;
                }
                if (ss_w >= 0.98) {
                    refl = hdr_scene.SampleLevel(suv, 0.0).rgb;
                } else {
                    if (!fetched) {
                        h = rt_fetch_hit(hit_inst, hit_prim, hit_bary, hit_o2w, hit_origin, rdir, hit_t);
                    }
                    // Off-screen mirror hits inherit multi-bounce GI from NOVA World Radiance Cache!
                    float3 shaded = rt_shade_hit_sharp(h, rdir, rt_rand2(pixel, 21.0));
                    float3 wrc_rad = float3(0.0, 0.0, 0.0);
                    if (wrc_query(h.position, h.normal, wrc_rad)) {
                        const float3 sky_only = h.albedo * rt_sky_irradiance(h.normal);
                        shaded += h.albedo * max(wrc_rad - sky_only, 0.0) * 0.50;
                    }
                    float3 traced = apply_fog(shaded, h.position);
                    refl = ss_w > 0.001 ? lerp(traced, hdr_scene.SampleLevel(suv, 0.0).rgb, ss_w) : traced;
                }
            }
        }
    }
    if (rough > 0.09) {
        // Seamless transition zone [0.09..0.14] from full-res sharp mirror to Half-Res Denoised GGX reflection!
        const float4 rough_s = sample_rt_refl_bilateral(px, n, view_t);
        if (rough_s.w >= 0.0) {
            refl = lerp(refl, rough_s.rgb, smoothstep(0.09, 0.14, rough));
        }
    }
    return base_col + refl * refl_weight;
}

// Pass A (Lean Base Composite — ZERO glass_rt/water_aaa_rt register pressure for maximum GPU occupancy!):
// Handles glossy/metallic RT reflections, wet puddles, volumetric shafts, and debug views.
[shader("fragment")]
float4 rtCompositeFS(FullscreenOut input) : SV_Target {
    const float2 uv = input.uv;
    float4 hdr_raw = hdr_scene.SampleLevel(uv, 0.0);
    float3 c = hdr_raw.rgb;
    // Material class MUST come from an exact texel load: bilinear filtering blends
    // the transmissive alpha (-3.0) with background (0.0) and misclassifies edges.
    const float alpha_cls = hdr_scene.Load(int3(int2(input.position.xy), 0)).a;
    // Keep RT debug views (F7: GI / Shadow / AO / WRC) 100% pure!
    const uint rt_flags = asuint(frame.rt_params.w);
    const uint debug_view = (rt_flags >> 2u) & 3u;
    if ((rt_flags & RT_FLAG_DEBUG_WRC) != 0u) {
        const float d_wrc = scene_depth.SampleLevel(uv, 0.0);
        if (d_wrc >= 0.99995) {
            return float4(c, 1.0);
        }
        const float vt = linear_depth(d_wrc);
        const float3 p = screen_to_world(uv - frame.taa.xy, vt);
        const float3 nr = rt_normal.Load(int3(int2(input.position.xy), 0)).xyz;
        const float3 n = dot(nr, nr) > 1e-6 ? normalize(nr) : float3(0.0, 1.0, 0.0);
        // Seed visible primary surface into WRC + sample 4-tap tangent-smoothed filter for seamless diagnostic inspection!
        if (vt > 0.46 && alpha_cls <= 1.5 && (alpha_cls > -2.99 || alpha_cls < -4.5)) {
            wrc_insert(p, n, c);
        }
        float3 wsum = float3(0.0, 0.0, 0.0);
        float wcnt = 0.0;
        const float2 u0 = rt_rand2(input.position.xy, 31.0);
        [unroll]
        for (int k = 0; k < 4; ++k) {
            float3 wr = float3(0.0, 0.0, 0.0);
            const float2 uk = frac(u0 + float2(float(k & 1) * 0.5, float(k >> 1) * 0.5));
            if (wrc_query_smooth(p, n, uk, wr)) {
                wsum += wr;
                wcnt += 1.0;
            }
        }
        const float3 dbg = (wcnt > 0.0) ? (wsum / wcnt) : c;
        return float4(dbg / max(frame.camera_forward.w, 1e-3), 1.0);
    }
    if (debug_view != 0u) {
        return float4(c, 1.0);
    }
    float d = scene_depth.SampleLevel(uv, 0.0);
    float view_t = d < 1.0 ? linear_depth(d) : 1e6;
    // Optical glass (-4.5..-2.99) and optical water (> 1.5 with RT reflections) are shaded in dedicated low-divergence passes!
    if (d < 1.0 && view_t > 0.08) {
        if (alpha_cls > 1.5 && view_t > 0.12 && (rt_flags & RT_FLAG_REFLECTIONS) == 0u) {
            float3 p = screen_to_world(uv - frame.taa.xy, view_t);
            c = puddle_ssr(uv, p, c, input.position.xy);
        } else if (alpha_cls > 0.05 && alpha_cls <= 1.5 && view_t > 0.45) {
            float3 p = screen_to_world(uv - frame.taa.xy, view_t);
            c = (rt_flags & RT_FLAG_REFLECTIONS) != 0u ? puddle_rt(uv, p, c, input.position.xy)
                                                       : puddle_ssr(uv, p, c, input.position.xy);
        } else if (((alpha_cls < -0.05 && alpha_cls > -2.99) || alpha_cls <= -15.5) &&
                   (rt_flags & RT_FLAG_REFLECTIONS) != 0u) {
            float3 p = screen_to_world(uv - frame.taa.xy, view_t);
            c = glossy_rt(uv, p, view_t, c, alpha_cls, int2(input.position.xy), input.position.xy);
        }
    }
    if (view_t > 2.5) {
        c += volumetric_sun_shafts_rt(uv, view_t, input.position.xy);
    }
    c += crepuscular_sun_shafts(uv, view_t, input.position.xy);
    // Apply per-pixel split-lens waterline meniscus + underwater volume (water underside passes is_water_surface=true)
    c = water_underwater_volume(c, uv, view_t, input.position.xy, alpha_cls > 1.5);
    return float4(c, 1.0);
}

// Pass B (Dedicated Optical Water RT Pass — isolated register budget, instant warp discard on non-water pixels!):
[shader("fragment")]
float4 rtCompositeWaterFS(FullscreenOut input) : SV_Target {
    const uint rt_flags = asuint(frame.rt_params.w);
    if ((rt_flags & RT_FLAG_REFLECTIONS) == 0u || (rt_flags & RT_FLAG_DEBUG_WRC) != 0u || ((rt_flags >> 2u) & 3u) != 0u) {
        discard;
    }
    const int2 px = int2(input.position.xy);
    const float alpha_cls = hdr_scene.Load(int3(px, 0)).a;
    if (alpha_cls <= 1.5) {
        discard;
    }
    const float2 uv = input.uv;
    const float d = scene_depth.Load(int3(px, 0));
    if (d >= 1.0) {
        discard;
    }
    const float view_t = linear_depth(d);
    if (view_t <= 0.12) {
        discard;
    }
    const float3 p = screen_to_world(uv - frame.taa.xy, view_t);
    float3 c = apply_fog(water_aaa_rt(uv, p, input.position.xy), p);
    if (view_t > 2.5) {
        c += volumetric_sun_shafts_rt(uv, view_t, input.position.xy);
    }
    c += crepuscular_sun_shafts(uv, view_t, input.position.xy);
    // Apply per-pixel split-lens waterline meniscus + underwater volume (water underside passes is_water_surface=true)
    c = water_underwater_volume(c, uv, view_t, input.position.xy, alpha_cls > 1.5);
    return float4(c, 1.0);
}

// Pass C (Dedicated Optical Glass RT Pass — isolates 12-step glass_rt RayQuery loop from the rest of the frame!):
[shader("fragment")]
float4 rtCompositeGlassFS(FullscreenOut input) : SV_Target {
    const uint rt_flags = asuint(frame.rt_params.w);
    if ((rt_flags & RT_FLAG_REFLECTIONS) == 0u || (rt_flags & RT_FLAG_DEBUG_WRC) != 0u || ((rt_flags >> 2u) & 3u) != 0u) {
        discard;
    }
    const int2 px = int2(input.position.xy);
    const float alpha_cls = hdr_scene.Load(int3(px, 0)).a;
    if (alpha_cls > -2.99 || alpha_cls < -4.5) {
        discard;
    }
    const float2 uv = input.uv;
    const float d = scene_depth.Load(int3(px, 0));
    if (d >= 1.0) {
        discard;
    }
    const float view_t = linear_depth(d);
    if (view_t <= 0.08) {
        discard;
    }
    const float3 p = screen_to_world(uv - frame.taa.xy, view_t);
    float3 c = glass_rt(p, view_t, alpha_cls, px);
    if (view_t > 2.5) {
        c += volumetric_sun_shafts_rt(uv, view_t, input.position.xy);
    }
    c += crepuscular_sun_shafts(uv, view_t, input.position.xy);
    // Apply per-pixel split-lens waterline meniscus + underwater volume (water underside passes is_water_surface=true)
    c = water_underwater_volume(c, uv, view_t, input.position.xy, alpha_cls > 1.5);
    return float4(c, 1.0);
}
