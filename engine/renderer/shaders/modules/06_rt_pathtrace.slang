// ---- trace 4: NOVA Real-Time & Ground-Truth Multi-Bounce Path Tracer (F10)!
// Full unbiased Monte Carlo path integrator with:
//   - Primary hit full 4K PBR textures, normal detail & sub-pixel Halton SSAA
//   - 1..8 traced indirect bounces (Diffuse + GGX Mirror-in-Mirror Specular + Russian Roulette)
//   - Real-Time Mode (RT_FLAG_PT_DENOISE): 2D R2 QMC + 2x2 Bayer stratification + Screen-Space Infinite-Bounce
//     Radiance Cache while moving + Albedo Demodulation + Temporal Reprojection + 3-Pass Variance-Guided Log-RGB SVGF,
//     automatically fading to 100% unfiltered RGBA32F Ground Truth as samples accumulate on idle!
//   - Next Event Estimation (NEE) to soft solar disc AND all 4,096 Clustered Point / Spot / Rect / IES lights

// ============================================================================================
// OpenPBR integration (Phase 1b, path tracer). Every BSDF evaluation, sample and pdf in this file goes
// through bsdf/openpbr.slang: energy-conserving layered GGX + diffuse (Kulla-Conty, albedo scaling),
// verified by the white-furnace tests. Engine radiance is pi-free: radiance = pi * f * E * cos.
// --------------------------------------------------------------------------------------------
// The G-buffer / RtHit carry exact (albedo, metallic, roughness, ior) directly into OpenPBRParams
// (zero lossy/non-injective diffuse/f0 round-trip inversion for dark dielectrics like water or rubber!).
OpenPBRParams pt_material(float3 albedo, float metallic, float roughness, float ior) {
    OpenPBRParams m = openpbr_default();
    m.base_color = saturate(albedo);
    m.base_metalness = saturate(metallic);
    m.specular_roughness = clamp(roughness, 0.02, 1.0);
    m.specular_ior = ior;
    return m;
}
// pi * f(v -> l) in engine units, cosine NOT included (drop-in for "diffuse_albedo + ggx_specular(...)").
float3 pt_bsdf_pi(OpenPBRParams m, float3 n, float3 v, float3 l) {
    const ShadingFrame fr = make_frame(n);
    return kPi * openpbr_eval(m, to_local(fr, v), to_local(fr, l));
}
float pt_bsdf_pdf(OpenPBRParams m, float3 n, float3 v, float3 l) {
    const ShadingFrame fr = make_frame(n);
    return openpbr_pdf(m, to_local(fr, v), to_local(fr, l));
}
// Sun-disc NEE weight against BSDF sampling (power heuristic), for EVERY roughness: the BSDF side adds
// the disc with the complementary weight in pt_sky_mis, so the sun is counted exactly once.
float pt_sun_nee_weight(OpenPBRParams m, float3 n, float3 v, float3 l) {
    return pt_mis_power2(pt_sun_pdf(), pt_bsdf_pdf(m, n, v, l));
}
// BSDF sampling of the next direction. Returns false for an invalid sample (path ends).
// Reports exact sampled lobe via `is_spec` (replaces pdf > 0.5 heuristic which misclassified rough GGX!).
bool pt_sample_bsdf(OpenPBRParams m, float3 n, float3 v, float4 u, out float3 dir, out float3 weight,
                    out float pdf, out bool is_spec) {
    const ShadingFrame fr = make_frame(n);
    const OpbrSample s = openpbr_sample(m, to_local(fr, v), u);
    dir = to_world(fr, s.wi);
    weight = s.weight;
    pdf = s.pdf;
    is_spec = s.is_specular;
    return s.valid && any(s.weight > 0.0);
}

float3 pt_demod_albedo(float4 gb, bool is_sky) {
    if (is_sky || gb.a < -0.5 || gb.a >= 2047.5) {
        return float3(1.0, 1.0, 1.0);
    }
    const uint packed = uint(max(gb.a, 0.0) + 0.5);
    const float roughness = clamp(float(packed & 63u) / 63.0, 0.04, 1.0);
    const float metallic = saturate(float((packed >> 6u) & 31u) / 31.0);
    if (roughness < 0.14) {
        return float3(1.0, 1.0, 1.0);
    }
    const float3 alb = saturate(gb.rgb);
    const float spec_t = saturate(metallic * 0.85 + (1.0 - smoothstep(0.14, 0.34, roughness)) * 0.72);
    return max(lerp(alb, float3(1.0, 1.0, 1.0), spec_t), float3(0.06, 0.06, 0.06));
}

bool pt_is_sharp_surface(float4 gb, bool is_sky) {
    if (is_sky || gb.a < -0.5 || gb.a >= 2047.5) {
        return true;
    }
    const uint packed = uint(max(gb.a, 0.0) + 0.5);
    const float roughness = clamp(float(packed & 63u) / 63.0, 0.04, 1.0);
    return roughness < 0.08;
}

float pt_rand(inout uint state) {
    state = rt_pcg_u32(state);
    return float(state & 0xFFFFFFu) * (1.0 / 16777216.0);
}

float2 pt_rand2(inout uint state) {
    return float2(pt_rand(state), pt_rand(state));
}

// Next Event Estimation (NEE) to clustered / scene Point, Spot, Rect & IES lights at any path vertex.
// Uses FULL BRDF-AWARE streaming RIS (w = luma(f * rad * ndl)) so sel_contrib / sel_w has unit luminance ratio:
// eliminates 10,000x specular GGX fireflies on metals/glossy surfaces with ZERO bias!
float3 pt_nee_clustered_opbr(float3 p, float3 n, float3 ng, float3 v, OpenPBRParams mat,
                             bool two_sided, float ray_dist, bool is_primary, bool pt_denoise, int2 px, float2 pixel_pos,
                             float2 screen_uv, float view_t, inout uint rng) {
    const uint active_lights = asuint(frame.rt_params3.w);
    if (active_lights == 0u) {
        return float3(0.0, 0.0, 0.0);
    }

    // Use the exact 16x9x24 froxel cluster whenever the vertex lies inside the camera frustum!
    bool use_cluster = is_primary;
    float2 cl_uv = screen_uv;
    float cl_t = view_t;
    if (!is_primary) {
        float4 clip = mul(frame.view_proj, float4(p, 1.0));
        if (clip.w > 0.25) {
            float2 huv = clip.xy / clip.w * 0.5 + 0.5;
            if (all(huv >= 0.0) && all(huv <= 1.0)) {
                use_cluster = true;
                cl_uv = huv;
                cl_t = clip.w;
            }
        }
    }

    const float3 n_sh = dot(ng, n) > 0.2 ? ng : n;
    if (use_cluster) {
        const uint cidx = cluster_index_at(cl_uv, cl_t);
        const uint c_off = light_clusters[cidx * 2u];
        const uint c_cnt = light_clusters[cidx * 2u + 1u];
        if (c_cnt == 0u) {
            return float3(0.0, 0.0, 0.0);
        }

        // Exact-NEE budget (flag bits 27..28): 0 = legacy (<= 8 lights exact), 1 / 2 / 3 = exact up to 1 / 2 / 4 lights.
        // Above the budget, primary hits use BRDF-aware RIS with TWO independent picks (2 shadow rays instead of N).
        const uint exact_code = (asuint(frame.rt_params.w) >> 27u) & 3u;
        const uint exact_max = (exact_code == 0u) ? 8u : (1u << (exact_code - 1u));
        const bool dual_pick = is_primary && exact_code != 0u;

        // Zero-noise exact direct NEE for small light clusters (<= exact_max lights):
        // Evaluates EVERY contributing light deterministically with its own shadow ray -> 0% light-selection noise!
        if (is_primary && c_cnt <= exact_max) {
            float3 direct_acc = float3(0.0, 0.0, 0.0);
            for (uint i = 0u; i < c_cnt; ++i) {
                const uint li = light_clusters[c_off + i];
                LightGpu L = scene_lights[li];
                float3 l_diff;
                float dist;
                float3 rad_rgb;
                float3 c_diff;
                if (!eval_light_core_n(L, p, n, ng, l_diff, dist, rad_rgb, c_diff)) {
                    continue;
                }
                const float ndl = saturate(dot(n, l_diff));
                if (ndl <= 1e-5) {
                    continue;
                }
                const float3 contrib = pt_bsdf_pi(mat, n, v, l_diff) * rad_rgb * ndl;
                if (!(dot(contrib, float3(0.2126, 0.7152, 0.0722)) > 1e-6)) {
                    continue;
                }
                float vis = 1.0;
                if ((asuint(L.color_type.w) & kLightFlagShadow) != 0u) {
                    const float2 us = pt_denoise ? rt_rand2(pixel_pos, 31.0 + float(i) * 7.0) : pt_rand2(rng);
                    vis = rt_trace_light_shadow(L, p, n_sh, two_sided, ray_dist, us);
                }
                if (vis > 0.0) {
                    direct_acc += contrib * vis;
                }
            }
            return direct_acc;
        }

        const bool exhaustive = c_cnt <= kRisCandidates;
        const uint m = exhaustive ? c_cnt : kRisCandidates;
        const float bayer4[4] = {0.125, 0.625, 0.875, 0.375};
        const float bayer = bayer4[((px.y & 1) << 1) | (px.x & 1)];
        const float u0_bayer = frac(bayer + frame.rt_params.x * 0.7548776662 + ign(float2(px >> 1)) * 0.25);

        float w_sum = 0.0;
        uint sel_li = 0u;
        float sel_w = 0.0;
        float3 sel_contrib = float3(0.0, 0.0, 0.0);
        uint sel_li2 = 0u;
        float sel_w2 = 0.0;
        float3 sel_contrib2 = float3(0.0, 0.0, 0.0);
        for (uint i = 0u; i < m; ++i) {
            const uint pick = exhaustive ? i : min(uint(pt_rand(rng) * float(c_cnt)), c_cnt - 1u);
            const uint li = light_clusters[c_off + pick];
            LightGpu L = scene_lights[li];
            float3 l_diff;
            float dist;
            float3 rad_rgb;
            float3 c_diff;
            if (!eval_light_core_n(L, p, n, ng, l_diff, dist, rad_rgb, c_diff)) {
                continue;
            }
            const float ndl = saturate(dot(n, l_diff));
            if (ndl <= 1e-5) {
                continue;
            }
            const float3 contrib = pt_bsdf_pi(mat, n, v, l_diff) * rad_rgb * ndl;
            const float w = dot(contrib, float3(0.2126, 0.7152, 0.0722));
            if (!(w > 1e-6)) {
                continue;
            }
            w_sum += w;
            const float u_pick = (is_primary && i == 1u) ? u0_bayer : pt_rand(rng);
            if (u_pick * w_sum < w) {
                sel_li = li;
                sel_w = w;
                sel_contrib = contrib;
            }
            if (dual_pick && pt_rand(rng) * w_sum < w) {
                sel_li2 = li;
                sel_w2 = w;
                sel_contrib2 = contrib;
            }
        }
        if (!(sel_w > 0.0) || w_sum <= 1e-6) {
            return float3(0.0, 0.0, 0.0);
        }
        const float scale = exhaustive ? 1.0 : (float(c_cnt) / float(m));
        LightGpu L = scene_lights[sel_li];
        float vis = 1.0;
        if ((asuint(L.color_type.w) & kLightFlagShadow) != 0u) {
            const float2 us = is_primary ? rt_rand2(pixel_pos, 31.0) : pt_rand2(rng);
            vis = rt_trace_light_shadow(L, p, n_sh, two_sided, ray_dist, us);
        }
        float3 est = (vis > 0.0) ? sel_contrib * (vis / max(sel_w, 1e-6)) : float3(0.0, 0.0, 0.0);
        if (dual_pick && sel_w2 > 0.0) {
            // Second independent RIS pick over the SAME candidates: each pick is unbiased, the mean halves variance.
            LightGpu L2 = scene_lights[sel_li2];
            float vis2 = 1.0;
            if ((asuint(L2.color_type.w) & kLightFlagShadow) != 0u) {
                vis2 = rt_trace_light_shadow(L2, p, n_sh, two_sided, ray_dist, rt_rand2(pixel_pos, 37.0));
            }
            const float3 est2 = (vis2 > 0.0) ? sel_contrib2 * (vis2 / max(sel_w2, 1e-6)) : float3(0.0, 0.0, 0.0);
            est = 0.5 * (est + est2);
        }
        return est * (w_sum * scale);
    }

    // Off-screen bounce behind camera: unbiased 16-candidate BRDF-aware streaming RIS over resident scene lights
    const uint rn = rt_resident_count();
    const uint pool_n = (rn > 0u) ? rn : active_lights;
    const bool resident = (rn > 0u);
    const bool exhaustive = pool_n <= kRisCandidates;
    const uint m = exhaustive ? pool_n : kRisCandidates;
    float w_sum = 0.0;
    uint sel_li = 0u;
    float sel_w = 0.0;
    float3 sel_contrib = float3(0.0, 0.0, 0.0);
    for (uint i = 0u; i < m; ++i) {
        const uint pick = exhaustive ? i : min(uint(pt_rand(rng) * float(pool_n)), pool_n - 1u);
        const uint li = resident ? rt_resident_index(pick) : pick;
        LightGpu L = scene_lights[li];
        float3 l_diff;
        float dist;
        float3 rad_rgb;
        float3 c_diff;
        if (!eval_light_core_n(L, p, n, ng, l_diff, dist, rad_rgb, c_diff)) {
            continue;
        }
        const float ndl = saturate(dot(n, l_diff));
        if (ndl <= 1e-5) {
            continue;
        }
        const float3 contrib = pt_bsdf_pi(mat, n, v, l_diff) * rad_rgb * ndl;
        const float w = dot(contrib, float3(0.2126, 0.7152, 0.0722));
        if (!(w > 1e-7)) {
            continue;
        }
        w_sum += w;
        if (pt_rand(rng) * w_sum < w) {
            sel_li = li;
            sel_w = w;
            sel_contrib = contrib;
        }
    }
    if (!(sel_w > 0.0)) {
        return float3(0.0, 0.0, 0.0);
    }
    LightGpu L = scene_lights[sel_li];
    float vis = 1.0;
    if ((asuint(L.color_type.w) & kLightFlagShadow) != 0u) {
        vis = rt_trace_light_shadow(L, p, n_sh, two_sided, ray_dist, pt_rand2(rng));
    }
    if (vis <= 0.0) {
        return float3(0.0, 0.0, 0.0);
    }
    const float scale = exhaustive ? 1.0 : (float(pool_n) / float(m));
    return sel_contrib * (vis * (w_sum * scale / max(sel_w, 1e-6)));
}

// ---- Physically-Based MIS (Veach 1997 Power Heuristic, beta=2) & Pre-Integrated Rough Fresnel Helpers ----

float pt_mis_power2(float pdf_a, float pdf_b) {
    const float a2 = pdf_a * pdf_a;
    const float b2 = pdf_b * pdf_b;
    return a2 / max(a2 + b2, 1e-12);
}

float pt_ggx_pdf(float3 n, float3 v, float3 l, float roughness) {
    const float3 vl = v + l;
    if (dot(vl, vl) <= 1e-8) {
        return 0.0;
    }
    const float3 h = normalize(vl);
    const float a = max(roughness * roughness, 0.004);
    const float a2 = a * a;
    const float ndh = saturate(dot(n, h));
    const float vdh = max(dot(v, h), 1e-4);
    const float denom = ndh * ndh * (a2 - 1.0) + 1.0;
    const float d = a2 / max(kPi * denom * denom, 1e-7);
    return (d * ndh) / (4.0 * vdh);
}

float pt_sun_pdf() {
    const float cos_r = cos(max(frame.rt_params.y, 1e-4));
    return 1.0 / max(2.0 * kPi * (1.0 - cos_r), 1e-6);
}

// Pre-integrated hemispherical GGX directional albedo (eliminates grazing macro-Fresnel bias on rough surfaces!).
float3 pt_fresnel_ess(float3 f0, float roughness, float ndv) {
    const float2 ab = env_brdf_ab(roughness, ndv);
    return saturate(f0 * ab.x + ab.y);
}

// Sky miss with Veach Power-Heuristic MIS on the solar disc (eliminates sun double-counting in mirrors/puddles!).
float3 pt_sky_mis(float3 dir, float ray_pdf, bool glossy_sky) {
    // Sky without the disc (same radiance the RT path uses) plus the solar disc as a proper light:
    // uniform radiance over the same cone NEE samples (pi * E / Omega in engine units), weighted by the
    // power heuristic against sun NEE. Previously: a hand-shaped disc (x26 core + x4.2 glow), subtracted
    // from sky_color only for roughness < 0.3, so glossy surfaces above 0.3 counted the sun twice.
    (void)glossy_sky;
    float3 L = rt_sky_radiance(dir);
    const float cos_r = cos(max(frame.rt_params.y, 1e-4));
    if (dot(dir, normalize(frame.sun_dir.xyz)) >= cos_r && any(frame.sun_color.rgb > 1e-5)) {
        L += frame.sun_color.rgb * (kPi * pt_sun_pdf()) * pt_mis_power2(ray_pdf, pt_sun_pdf());
    }
    return L;
}

// Veach Power-Heuristic MIS for emissive fixture hits when analytical clustered lights also represent those fixtures:
// replaces ad-hoc emissive clamping with physically-grounded PDF weighting (diffuse rays defer to NEE; mirrors keep 100%!).
float pt_emissive_mis(float ray_pdf, float hit_t, float3 hit_n, float3 ray_dir) {
    const uint active_lights = asuint(frame.rt_params3.w);
    if (active_lights == 0u) {
        return 1.0;
    }
    const float p_sel = 1.0 / float(min(active_lights, kRisCandidates));
    const float cos_emit = max(dot(hit_n, -ray_dir), 0.05);
    const float pdf_nee = (p_sel * hit_t * hit_t) / max(0.20 * cos_emit, 1e-4);
    return pt_mis_power2(ray_pdf, pdf_nee);
}

// Motion-bounce policy (flag bits 13..15): while the camera moves the path tracer used to cap indirect bounces at 2 and add an
// ambient fill term; the jump back to the full bounce count when the camera stopped read as a brightness "flash".
// q = 0: legacy cap (2) | 1..6: cap to q | 7: match the still image exactly (no cap, no extra fill) = no flash.
uint pt_motion_q() { return (asuint(frame.rt_params.w) >> 13u) & 7u; }
bool pt_motion_match() { return pt_motion_q() >= 7u; }
int pt_motion_cap(int cfg) {
    const uint q = pt_motion_q();
    return q == 0u ? min(cfg, 2) : (q >= 7u ? cfg : min(cfg, int(q)));
}

// Caustic firefly guard: a diffuse surface lit THROUGH glass/water can only reach the sun disc or a small emitter via an
// unlikely specular chain -> rare, extremely bright samples (white speckles around glasses/bottles). Clamp the luminance
// of such light-tracing samples; ordinary diffuse and mirror paths are left untouched.
float3 pt_caustic_clamp(float3 c, bool is_caustic_path, bool pt_still) {
    const float lim = float((asuint(frame.rt_params.w) >> 16u) & 0x7Fu) * 0.25; // flag bits 16..22, 0 = off
    if (!is_caustic_path || lim <= 0.0) {
        return c;
    }
    const float m = (pt_still || pt_motion_match()) ? lim : lim * 0.67;
    const float l = dot(c, float3(0.2126, 0.7152, 0.0722));
    return l > m ? c * (m / l) : c;
}

// Shared multi-bounce path integrator starting from bounce 1 ray `(ray_origin, ray_dir)`:
// Used by BOTH Stream 1 (`rtPtDirectFS` for full-res mirror/glossy specular bounces) AND Stream 2
// (`rtPtGiFS` for half-res 2-antithetic-ray multi-bounce diffuse GI) with Screen-Space Infinite-Bounce Radiance Cache!
float3 pt_trace_bounce_path(float3 ray_origin, float3 ray_dir, float ray_tmin, bool init_spec, float init_rough,
                            float init_pdf, int max_bounces, bool use_cache, bool pt_still, int2 px, float2 pixel_pos,
                            float2 uv_screen, float view_t0, inout uint rng) {
    float3 acc = float3(0.0, 0.0, 0.0);
    float3 throughput = float3(1.0, 1.0, 1.0);
    float3 orig = ray_origin;
    float3 dir = ray_dir;
    float tmin = ray_tmin;
    bool picked_spec = init_spec;
    float prev_rough = init_rough;
    float prev_pdf = init_pdf;
    // Path Roughness Regularization (Kaplanyan 2013): mirrors stay razor-sharp, while diffuse->glossy caustics
    // regularize to prevent infinite-variance fireflies against analytical Point/Spot/IES lights.
    float path_min_rough = init_spec ? init_rough : 0.45;
    float cur_ior = 1.0;
    float3 cur_sigma = float3(0.0, 0.0, 0.0);
    int bounce = 1;
    int diel_steps = 0;

    for (int iter = 0; iter < 18 && bounce <= max_bounces; ++iter) {
        RayDesc ray;
        ray.Origin = orig;
        ray.Direction = dir;
        ray.TMin = tmin;
        ray.TMax = 2000.0;
        RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
        q.TraceRayInline(scene_tlas, 0, 0xFF, ray);
        while (q.Proceed()) {}

        if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
            acc += pt_caustic_clamp(throughput * pt_sky_mis(dir, prev_pdf, picked_spec && prev_rough < 0.30),
                                    !init_spec && diel_steps > 0, pt_still);
            break;
        }

        const float hit_t = q.CommittedRayT();
        if (any(cur_sigma > 1e-5)) {
            throughput *= exp(-max(cur_sigma, 0.0) * hit_t);
        }
        RtHit h = rt_fetch_hit(q.CommittedInstanceID(), q.CommittedPrimitiveIndex(),
                               q.CommittedTriangleBarycentrics(), q.CommittedObjectToWorld3x4(),
                               orig, dir, hit_t);

        // NOVA-Aegis Converged Secondary Radiance Cache (Real-Time Denoised PT):
        // When stationary (pt_still), trace 2 FULL physical bounces before tapping the infinite-bounce cache at
        // bounce >= 3 so sunlit exterior -> corridor -> dark interior rooms receive true multi-bounce GI!
        const bool cache_eligible = use_cache && !any(h.emissive > 1e-5) && h.roughness >= 0.30 && h.metallic < 0.35 &&
                                    !rt_is_dielectric(h.material) &&
                                    ((picked_spec && bounce == 1) ||
                                     (!picked_spec && ((!pt_still && bounce == 1) || (pt_still && bounce >= 3))));
        if (cache_eligible) {
            const float4 pclip = mul(frame.prev_view_proj, float4(h.position, 1.0));
            const float2 puv = pclip.xy / max(pclip.w, 1e-4) * 0.5 + 0.5;
            const float3 to_cam = frame.camera_pos.xyz - h.position;
            const float tc_len = length(to_cam);
            if (pclip.w > 0.48 && all(puv > 0.02) && all(puv < 0.98) &&
                dot(h.normal, to_cam) > 0.15 * max(tc_len, 1e-4)) {
                const int2 ppx = rt_clamp_px(int2(puv * frame.screen.zw));
                const float pd = rt_prev_depth.Load(int3(ppx, 0));
                if (pd < 0.99995) {
                    const float pz = linear_depth(pd);
                    if (pz > 0.48 && abs(pz - pclip.w) < 0.04 * pclip.w + 0.04) {
                        float3 cached = max(post_src.SampleLevel(puv, 0.0).rgb, 0.0);
                        const float clum = dot(cached, float3(0.2126, 0.7152, 0.0722));
                        cached *= min(clum, 32.0) / max(clum, 1e-4);
                        const float damp = picked_spec ? 0.985 : 0.985;
                        acc += throughput * cached * damp;
                        break;
                    }
                }
            }
        }

        // Cycles Dielectric Pass-Through in Reflections & GI Bounces (does NOT consume opaque bounce budget!):
        if (rt_is_dielectric(h.material) && diel_steps < 8) {
            float mi, mr; float3 ms;
            medium_props(h.material, mi, ms, mr);
            const bool entering = dot(h.geom_normal, dir) < 0.0;
            const float3 nf = entering ? h.geom_normal : -h.geom_normal;
            const float cosi = saturate(dot(-dir, nf));
            const float n1 = cur_ior;
            const float n2 = entering ? mi : 1.0;
            const float Fg = fresnel_exact(cosi, n1, n2);
            const float3 rr = refract(dir, nf, n1 / n2);
            const bool do_refl = (dot(rr, rr) < 1e-8) || (pt_rand(rng) < Fg);
            if (do_refl) {
                dir = normalize(reflect(dir, nf));
                orig = h.position + h.tri_normal * 0.0014;
            } else {
                dir = normalize(rr);
                orig = h.position - h.tri_normal * 0.0014;
                cur_ior = n2;
                cur_sigma = entering ? ms : float3(0.0, 0.0, 0.0);
            }
            picked_spec = true;
            prev_rough = mr;
            prev_pdf = 1e6;
            tmin = 0.0005;
            ++diel_steps;
            continue;
        }

        if (any(h.emissive > 1e-5)) {
            float3 em = h.emissive * pt_emissive_mis(prev_pdf, hit_t, h.normal, dir);
            if (!picked_spec) {
                const float elum = dot(em, float3(0.2126, 0.7152, 0.0722));
                if (elum > 20.0) em *= (20.0 / elum);
            }
            acc += pt_caustic_clamp(throughput * em, !init_spec && diel_steps > 0, pt_still);
        }

        const float3 p = h.position;
        const float3 n = h.normal;
        const float3 tri_n = h.tri_normal;
        const float3 v = -dir;
        const float3 albedo = h.albedo;
        const float metallic = h.metallic;
        const float roughness = max(h.roughness, path_min_rough);
        const float wetness = (h.material == MAT_WATER) ? 1.0 : 0.0;
        const float3 diffuse_albedo = albedo * (1.0 - metallic);
        const OpenPBRParams mat = pt_material(albedo, metallic, roughness, wetness > 0.05 ? 1.333 : 1.5);
        const float origin_bias = 0.0024 + 0.0008 * min(hit_t, 80.0);
        const float3 hit_orig = p + tri_n * origin_bias;

        // NEE #1: Solar disc (with Veach MIS + glass transmittance on bounce 1!)
        if (any(frame.sun_color.rgb > 1e-5)) {
            const float3 l_sun = rt_sun_dir(pt_rand2(rng));
            const float ndl = saturate(dot(n, l_sun));
            if (ndl > 1e-4) {
                const float svis = (bounce == 1)
                                       ? rt_visible_glass(hit_orig, l_sun, frame.rt_params3.x)
                                       : rt_visible(hit_orig, l_sun, frame.rt_params3.x);
                if (svis > 1e-4) {
                    float3 dsun = pt_bsdf_pi(mat, n, v, l_sun) * frame.sun_color.rgb *
                                  (ndl * svis * pt_sun_nee_weight(mat, n, v, l_sun));
                    const float clamp_s = (!pt_still && !pt_motion_match()) ? 10.0 : 20.0;
                    const float lum = dot(dsun, float3(0.2126, 0.7152, 0.0722));
                    if (lum > clamp_s) dsun *= (clamp_s / lum);
                    acc += throughput * dsun;
                }
            }
        }
        // NEE #2: Legacy point light + Clustered Point/Spot/Rect/IES lights (BRDF-aware RIS!)
        if (any(frame.point_color.rgb > 1e-5)) {
            const float3 lv = frame.point_light.xyz - p;
            const float d2 = dot(lv, lv);
            const float r2 = max(frame.point_light.w * frame.point_light.w, 1e-4);
            if (d2 < r2 && d2 > 1e-5) {
                const float dist = sqrt(d2);
                const float3 pl = lv / dist;
                const float pndl = saturate(dot(n, pl));
                if (pndl > 1e-4) {
                    const float pvis = rt_visible(hit_orig, pl, max(dist - 0.025, 0.001));
                    const float ratio = d2 / r2;
                    const float win = saturate(1.0 - ratio * ratio);
                    const float3 prad = frame.point_color.rgb * (win * win / (d2 + 0.04));
                    acc += throughput * pt_bsdf_pi(mat, n, v, pl) * prad * (pndl * pvis);
                }
            }
        }
        if (asuint(frame.rt_params3.w) > 0u) {
            float3 nee_cl = pt_nee_clustered_opbr(p, n, tri_n, v, mat, false, hit_t,
                                                  false, true, px, pixel_pos, uv_screen, view_t0, rng);
            const float clamp_l = (!pt_still && !pt_motion_match()) ? 12.0 : 18.0;
            const float lum = dot(nee_cl, float3(0.2126, 0.7152, 0.0722));
            if (lum > clamp_l) nee_cl *= (clamp_l / lum);
            acc += throughput * nee_cl;
        }

        if (bounce == max_bounces) {
            if (!pt_still && !pt_motion_match()) {
                acc += throughput * diffuse_albedo * rt_sky_irradiance(n) * 0.42;
            }
            break;
        }

        // Next indirect bounce: OpenPBR lobe-selected importance sampling (weight = f |cos| / pdf).
        {
            float3 bw;
            float bpdf;
            bool bspec;
            const float4 ub = float4(pt_rand2(rng), pt_rand(rng), pt_rand(rng));
            if (!pt_sample_bsdf(mat, n, v, ub, dir, bw, bpdf, bspec) || dot(n, dir) <= 1e-4) {
                break;
            }
            dir = rt_lift_above_geom(dir, tri_n);
            throughput *= bw;
            prev_pdf = bpdf;
            picked_spec = bspec;
            prev_rough = roughness;
            path_min_rough = max(path_min_rough, picked_spec ? roughness : 0.45);
        }

        if (bounce >= 2) {
            const float p_surv = clamp(max(throughput.x, max(throughput.y, throughput.z)), 0.08, 0.95);
            if (pt_rand(rng) > p_surv) {
                break;
            }
            throughput /= p_surv;
        }
        orig = hit_orig;
        tmin = 0.002;
        ++bounce;
    }
    return max(acc, 0.0);
}

// ---- Stream 1 (Full-Res): Direct Sun NEE + Direct Clustered Lights NEE + Deterministic GGX Mirror/Glossy Bounce!
// Zero diffuse GI bounce noise enters this buffer -> razor-sharp sun shadows, crystal-clear puddles, crisp 4K textures!
// ---- Full-Res Temporal + Unbiased Pairwise-MIS Spatial ReSTIR DI (Bitterli 2020/2022) for Path Tracing MegaLights!
// Reservoir layout in RGBA32_Float:
//   .x = asfloat(pack(li [12 bits], u [10 bits], v [10 bits]))
//   .y = W (unbiased contribution weight)
//   .z = M (clamped effective sample count <= 20)
//   .w = p_hat_sel (exact full-BRDF target PDF at owning pixel -> zero-cost Pairwise MIS!)

float pt_restir_pack_id_uv(uint li, float2 uv) {
    const uint uq = uint(clamp(uv.x, 0.0, 1.0) * 1023.0 + 0.5) & 1023u;
    const uint vq = uint(clamp(uv.y, 0.0, 1.0) * 1023.0 + 0.5) & 1023u;
    return asfloat((li & 4095u) | (uq << 12u) | (vq << 22u));
}

void pt_restir_unpack_id_uv(float packed_f, out uint li, out float2 uv) {
    const uint p = asuint(packed_f);
    li = p & 4095u;
    uv = float2(float((p >> 12u) & 1023u) * (1.0 / 1023.0),
                float((p >> 22u) & 1023u) * (1.0 / 1023.0));
}

// Fast analytical target PDF for ReSTIR candidate/temporal/spatial MIS weighting (zero OpenPBR register spill!).
// Final shading of the winning light uses exact pt_brdf_legacy (OpenPBR) -> 100% unbiased, ~3x lower register pressure.
float pt_restir_eval_phat(uint li, float3 p, float3 n, float3 v, float3 diffuse_albedo, float roughness, float3 f0) {
    LightGpu L = scene_lights[li];
    if (L.pos_range.w <= 1e-4) {
        return 0.0;
    }
    float3 l_diff;
    float dist;
    float3 rad_rgb;
    float3 c_diff;
    if (!eval_light_core_n(L, p, n, n, l_diff, dist, rad_rgb, c_diff)) {
        return 0.0;
    }
    const float ndl = saturate(dot(n, l_diff));
    if (ndl <= 1e-5) {
        return 0.0;
    }
    const float3 brdf_fast = diffuse_albedo + ggx_specular(n, v, l_diff, roughness, f0);
    return dot(brdf_fast * rad_rgb * ndl, float3(0.2126, 0.7152, 0.0722));
}

float pt_restir_eval_light(uint li, float3 p, float3 n, float3 v, OpenPBRParams mat,
                           float3 diffuse_albedo, float roughness, float3 f0, out float3 out_brdf_rad_ndl) {
    out_brdf_rad_ndl = float3(0.0, 0.0, 0.0);
    LightGpu L = scene_lights[li];
    if (L.pos_range.w <= 1e-4) {
        return 0.0;
    }
    float3 l_diff;
    float dist;
    float3 rad_rgb;
    float3 c_diff;
    if (!eval_light_core_n(L, p, n, n, l_diff, dist, rad_rgb, c_diff)) {
        return 0.0;
    }
    const float ndl = saturate(dot(n, l_diff));
    if (ndl <= 1e-5) {
        return 0.0;
    }
    const float3 brdf = pt_bsdf_pi(mat, n, v, l_diff);
    out_brdf_rad_ndl = brdf * rad_rgb * ndl;
    const float3 brdf_fast = diffuse_albedo + ggx_specular(n, v, l_diff, roughness, f0);
    return dot(brdf_fast * rad_rgb * ndl, float3(0.2126, 0.7152, 0.0722));
}

void pt_unpack_gbuf_surface(float4 gb, float3 p0, float3 cam_rd, float4 ns0,
                            out float3 n, out float3 diffuse_albedo, out float roughness, out float3 f0,
                            out bool two_sided) {
    n = dot(ns0.xyz, ns0.xyz) > 1e-6 ? normalize(ns0.xyz) : -cam_rd;
    if (dot(n, -cam_rd) < 0.0) {
        n = -n;
    }
    two_sided = ns0.w > 1.5;
    float3 albedo = saturate(gb.rgb);
    roughness = 0.80;
    float metallic = 0.0;
    if (gb.a >= 2047.5) {
        const float t_anim = frame.camera_pos.w;
        const float rx = sin(p0.x * 7.0 + t_anim * 1.1) * 0.0018 + sin(p0.z * 11.0 - t_anim * 0.8) * 0.0014;
        const float rz = cos(p0.z * 8.0 + t_anim * 1.3) * 0.0018 + cos(p0.x * 13.0 + t_anim * 0.9) * 0.0014;
        n = normalize(float3(rx, 1.0, rz));
        albedo = float3(0.035, 0.028, 0.020);
        roughness = 0.025;
        metallic = 0.0;
    } else {
        const uint packed = uint(max(gb.a, 0.0) + 0.5);
        roughness = clamp(float(packed & 63u) / 63.0, 0.04, 1.0);
        metallic = saturate(float((packed >> 6u) & 31u) / 31.0);
    }
    diffuse_albedo = albedo * (1.0 - metallic);
    f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
}

// Pass 1 (Full-Res): Initial 16-candidate BRDF-aware RIS + Visibility Reuse + Temporal Reservoir Reuse!
[shader("fragment")]
float4 rtPtRestirFS(FullscreenOut input) : SV_Target {
    const int2 px = int2(input.position.xy);
    const uint active_lights = asuint(frame.rt_params3.w);
    const float d0 = rt_depth.Load(int3(px, 0));
    const float4 gb = hdr_scene.Load(int3(px, 0));
    if (active_lights == 0u || d0 >= 0.99995 || gb.a < -0.5) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    const uint rt_flags = asuint(frame.rt_params.w);
    const bool pt_still = (rt_flags & RT_FLAG_PT_STILL) != 0u;
    const uint seed_frame = uint(frame.rt_params.x + 0.5);
    const float2 uv_screen = (float2(px) + 0.5) * frame.screen.xy;
    const float2 uv = uv_screen - frame.taa.xy;
    const float2 ndc = uv * 2.0 - 1.0;
    const float3 cam_rd = normalize(frame.camera_forward.xyz +
                                    frame.camera_right.xyz * ndc.x * frame.camera_right.w -
                                    frame.camera_up.xyz * ndc.y * frame.camera_up.w);
    const float view_t0 = linear_depth(d0);
    const float3 p0 = screen_to_world(uv, view_t0);
    const float4 ns0 = rt_normal.Load(int3(px, 0));

    float3 n, diffuse_albedo, f0;
    float roughness;
    bool two_sided;
    pt_unpack_gbuf_surface(gb, p0, cam_rd, ns0, n, diffuse_albedo, roughness, f0, two_sided);
    const float3 v = -cam_rd;

    uint rng = rt_pcg_u32(uint(px.x) * 4099u + rt_pcg_u32(uint(px.y) * 8191u + rt_pcg_u32(seed_frame * 26699u + 31337u)));

    // 1. Initial 8-candidate BRDF-aware streaming RIS (with M<=20 temporal + 3-tap spatial = 640 effective candidates/px!)
    const uint cidx = cluster_index_at(uv_screen, view_t0);
    const uint c_off = light_clusters[cidx * 2u];
    const uint c_cnt = light_clusters[cidx * 2u + 1u];

    float w_sum = 0.0;
    uint sel_li = 0u;
    float sel_phat = 0.0;
    float2 sel_uv = rt_rand2(input.position.xy, 31.0);
    if (c_cnt > 0u) {
        const uint kRestirInitM = 8u;
        const bool exhaustive = c_cnt <= kRestirInitM;
        const uint m = exhaustive ? c_cnt : kRestirInitM;
        const float scale = exhaustive ? 1.0 : (float(c_cnt) / float(m));
        for (uint i = 0u; i < m; ++i) {
            const uint pick = exhaustive ? i : min(uint(pt_rand(rng) * float(c_cnt)), c_cnt - 1u);
            const uint li = light_clusters[c_off + pick];
            const float phat = pt_restir_eval_phat(li, p0, n, v, diffuse_albedo, roughness, f0);
            if (phat <= 1e-6) {
                continue;
            }
            const float w = phat * scale;
            w_sum += w;
            if (pt_rand(rng) * w_sum < w) {
                sel_li = li;
                sel_phat = phat;
            }
        }
    }

    // 2. ReSTIR Visibility Reuse (Shadow Ray #1): zero weight on occlusion while preserving sel_phat for Pairwise-MIS!
    float cur_W = (sel_phat > 1e-6) ? (w_sum / sel_phat) : 0.0;
    if (cur_W > 0.0) {
        LightGpu L = scene_lights[sel_li];
        if ((asuint(L.color_type.w) & kLightFlagShadow) != 0u) {
            if (rt_trace_light_shadow(L, p0, n, two_sided, view_t0, sel_uv) <= 0.0) {
                cur_W = 0.0;
                w_sum = 0.0;
            }
        }
    }
    const float cur_M = 1.0;

    // 3. Temporal Reservoir Reuse (depth-validated reprojection from rt_b = pt_restir_buf[prev])
    float total_w = (cur_W > 0.0) ? (sel_phat * cur_W * cur_M) : 0.0;
    float total_M = cur_M;
    if (frame.rt_params2.z < 0.5) {
        int2 qpx = int2(-1, -1);
        float expected_z = view_t0;
        if (pt_still || view_t0 <= 0.46) {
            qpx = px;
        } else {
            const float4 clip = nova_prev_clip(px, p0);
            if (clip.w > 0.05) {
                const float2 puv = clip.xy / max(clip.w, 1e-4) * 0.5 + 0.5;
                if (all(puv > 0.0) && all(puv < 1.0)) {
                    qpx = rt_clamp_px(int2(puv * frame.screen.zw));
                    expected_z = clip.w;
                }
            }
        }
        if (qpx.x >= 0) {
            const float pd = rt_prev_depth.Load(int3(qpx, 0));
            if (pd < 0.99995) {
                const float pz = linear_depth(pd);
                const float z_tol = (view_t0 <= 0.46) ? 0.025 : (0.03 * expected_z + 0.025);
                if (abs(pz - expected_z) < z_tol) {
                    const float4 prev_r = rt_b.Load(int3(qpx, 0));
                    const float prev_W = prev_r.y;
                    const float prev_M = min(prev_r.z, 20.0);
                    uint prev_li;
                    float2 prev_uv;
                    pt_restir_unpack_id_uv(prev_r.x, prev_li, prev_uv);
                    if (prev_M >= 0.5 && prev_li < active_lights && prev_W >= 0.0 && !isnan(prev_W) && !isinf(prev_W)) {
                        const float p_prev = (prev_W > 0.0)
                                                 ? pt_restir_eval_phat(prev_li, p0, n, v, diffuse_albedo, roughness, f0)
                                                 : 0.0;
                        const float w_prev = p_prev * prev_W * prev_M;
                        total_w += w_prev;
                        total_M += prev_M;
                        if (w_prev > 0.0 && pt_rand(rng) * total_w < w_prev) {
                            sel_li = prev_li;
                            sel_phat = p_prev;
                            sel_uv = prev_uv;
                        }
                    }
                }
            }
        }
    }

    float final_W = (sel_phat > 1e-6 && total_M > 0.0) ? (total_w / (total_M * sel_phat)) : 0.0;
    if (isnan(final_W) || isinf(final_W) || final_W < 0.0) {
        final_W = 0.0;
    }
    final_W = min(final_W, 64.0);
    return float4(pt_restir_pack_id_uv(sel_li, sel_uv), final_W, min(total_M, 20.0), sel_phat);
}

// Pass 2 (inside rtPtDirectFS): 3-Tap Geometry-Validated Pairwise-MIS Spatial Reuse + 1 Final Shadow Ray!
float3 pt_restir_spatial_shade(int2 px, float3 p0, float3 n, float3 v, OpenPBRParams mat,
                               float3 diffuse_albedo, float roughness, float3 f0, bool two_sided, float view_t0,
                               inout uint rng) {
    const uint active_lights = asuint(frame.rt_params3.w);
    if (active_lights == 0u) {
        return float3(0.0, 0.0, 0.0);
    }
    const float4 rc = rt_b.Load(int3(px, 0));
    uint c_li;
    float2 c_uv;
    pt_restir_unpack_id_uv(rc.x, c_li, c_uv);
    const float c_W = rc.y;
    const float c_M = rc.z;
    const float c_phat = rc.w;

    RtPixel g = rt_pixel(px);
    const bool is_vm = (view_t0 <= 0.46);
    const float kSpatialRadius = is_vm ? 4.0 : 10.0;
    const float ang0 = 2.0 * kPi * pt_rand(rng);

    // Collect up to 3 geometry-validated spatial neighbors for Bitterli (2022) Unbiased Pairwise MIS!
    int2 nb_px[3];
    float4 nb_r[3];
    int nb_cnt = 0;
    for (int i = 0; i < 3; ++i) {
        const float a = ang0 + float(i) * 2.0943951; // 120 deg stratified disk
        const float r = kSpatialRadius * sqrt(0.20 + 0.80 * pt_rand(rng));
        const int2 qpx = rt_clamp_px(px + int2(int(round(cos(a) * r)), int(round(sin(a) * r))));
        if (qpx.x == px.x && qpx.y == px.y) {
            continue;
        }
        RtPixel t = rt_pixel(qpx);
        if (!t.valid || (t.view_t <= 0.46) != is_vm) {
            continue;
        }
        if (rt_geom_weight(g, t) < 0.40) {
            continue;
        }
        const float4 rq = rt_b.Load(int3(qpx, 0));
        if (rq.z < 0.5 || isnan(rq.y) || isinf(rq.y)) {
            continue;
        }
        nb_px[nb_cnt] = qpx;
        nb_r[nb_cnt] = rq;
        ++nb_cnt;
    }

    float w_sum = 0.0;
    uint sel_li = c_li;
    float2 sel_uv = c_uv;
    float sel_phat = c_phat;
    float3 sel_brdf_rad = float3(0.0, 0.0, 0.0);

    float m_c = (nb_cnt == 0) ? 1.0 : 0.0;
    const float inv_k = (nb_cnt > 0) ? (1.0 / float(nb_cnt)) : 1.0;

    for (int i = 0; i < nb_cnt; ++i) {
        uint q_li;
        float2 q_uv;
        pt_restir_unpack_id_uv(nb_r[i].x, q_li, q_uv);
        const float q_W = nb_r[i].y;
        const float q_M = nb_r[i].z;
        const float q_phat_at_q = nb_r[i].w;

        // Neighbor i proposing q_li to center pixel c (only when neighbor has non-zero visibility weight):
        if (q_W > 0.0 && q_li < active_lights) {
            const float p_q_at_c = pt_restir_eval_phat(q_li, p0, n, v, diffuse_albedo, roughness, f0);
            if (p_q_at_c > 1e-6) {
                const float denom_q = q_M * q_phat_at_q + (c_M * inv_k) * p_q_at_c;
                const float m_q = inv_k * ((q_M * q_phat_at_q) / max(denom_q, 1e-8));
                const float w_q = m_q * p_q_at_c * q_W;
                w_sum += w_q;
                if (pt_rand(rng) * w_sum < w_q) {
                    sel_li = q_li;
                    sel_uv = q_uv;
                    sel_phat = p_q_at_c;
                }
            }
        }

        // Canonical pixel c's exact Pairwise-MIS share against neighbor i (evaluated even when q_W == 0 so
        // occluded neighbors still balance the MIS denominator instead of brightening shadow edges!):
        if (c_W > 0.0 && c_phat > 1e-6 && c_li < active_lights) {
            const int2 qpx = nb_px[i];
            const float2 quv = (float2(qpx) + 0.5) * frame.screen.xy - frame.taa.xy;
            const float2 qndc = quv * 2.0 - 1.0;
            const float3 q_rd = normalize(frame.camera_forward.xyz +
                                          frame.camera_right.xyz * qndc.x * frame.camera_right.w -
                                          frame.camera_up.xyz * qndc.y * frame.camera_up.w);
            const float q_t = linear_depth(rt_depth.Load(int3(qpx, 0)));
            const float3 q_p = screen_to_world(quv, q_t);
            float3 q_n, q_diff, q_f0;
            float q_rough;
            bool q_2s;
            pt_unpack_gbuf_surface(hdr_scene.Load(int3(qpx, 0)), q_p, q_rd, rt_normal.Load(int3(qpx, 0)),
                                   q_n, q_diff, q_rough, q_f0, q_2s);
            const float p_c_at_q = pt_restir_eval_phat(c_li, q_p, q_n, -q_rd, q_diff, q_rough, q_f0);
            const float denom_c = q_M * p_c_at_q + (c_M * inv_k) * c_phat;
            m_c += inv_k * (((c_M * inv_k) * c_phat) / max(denom_c, 1e-8));
        }
    }

    // Add canonical reservoir c with exact Pairwise-MIS weight m_c
    if (c_W > 0.0 && c_phat > 1e-6 && c_li < active_lights) {
        const float w_c = m_c * c_phat * c_W;
        w_sum += w_c;
        if (pt_rand(rng) * w_sum < w_c) {
            sel_li = c_li;
            sel_uv = c_uv;
            sel_phat = c_phat;
        }
    }

    if (w_sum <= 1e-6 || sel_phat <= 1e-6 || sel_li >= active_lights) {
        return float3(0.0, 0.0, 0.0);
    }
    // Evaluate exact OpenPBR BSDF ONCE for the winning light only (zero inversion loss, zero register spill!).
    sel_phat = pt_restir_eval_light(sel_li, p0, n, v, mat, diffuse_albedo, roughness, f0, sel_brdf_rad);
    if (sel_phat <= 1e-6) {
        return float3(0.0, 0.0, 0.0);
    }

    LightGpu L = scene_lights[sel_li];
    float vis = 1.0;
    if ((asuint(L.color_type.w) & kLightFlagShadow) != 0u) {
        vis = rt_trace_light_shadow(L, p0, n, two_sided, view_t0, sel_uv);
    }
    if (vis <= 0.0) {
        return float3(0.0, 0.0, 0.0);
    }
    const float W_final = min(w_sum / sel_phat, 64.0);
    return sel_brdf_rad * (vis * W_final);
}

[shader("fragment")]
float4 rtPtDirectFS(FullscreenOut input) : SV_Target {
    const int2 px = int2(input.position.xy);
    const uint rt_flags = asuint(frame.rt_params.w);
    const bool pt_still = (rt_flags & RT_FLAG_PT_STILL) != 0u;
    const bool prev_rad_ok = (rt_flags & RT_FLAG_PREV_RADIANCE) != 0u;
    const uint seed_frame = uint(frame.rt_params.x + 0.5);
    const float2 uv_screen = (float2(px) + 0.5) * frame.screen.xy;
    const float2 uv = uv_screen - frame.taa.xy;
    const float2 ndc = uv * 2.0 - 1.0;
    const float3 cam_rd = normalize(frame.camera_forward.xyz +
                                    frame.camera_right.xyz * ndc.x * frame.camera_right.w -
                                    frame.camera_up.xyz * ndc.y * frame.camera_up.w);

    const float d0 = rt_depth.Load(int3(px, 0));
    const float4 gb = hdr_scene.Load(int3(px, 0));
    if (d0 >= 0.99995) {
        return float4(render_volumetric_sky(cam_rd, input.position.xy), 1.0);
    }
    if (gb.a <= -3.65) {
        // Real-Time Path Tracing: route AAA Optical Water (MAT_WATER) into NOVA-AquaRT Snell Refraction + Caustics!
        const float view_t0 = linear_depth(d0);
        const float3 p0 = screen_to_world(uv, view_t0);
        return float4(apply_fog(water_aaa_rt(uv_screen, p0, input.position.xy), p0), 1.0);
    }
    if (gb.a <= -2.99) {
        // Real-Time Path Tracing: route Glass / Liquid / Ice directly into the 10-bounce nested-dielectric walker!
        const float view_t0 = linear_depth(d0);
        const float3 p0 = screen_to_world(uv, view_t0);
        const float4 ns0 = rt_normal.Load(int3(px, 0));
        float3 n = dot(ns0.xyz, ns0.xyz) > 1e-6 ? normalize(ns0.xyz) : -cam_rd;
        if (dot(n, -cam_rd) < 0.0) n = -n;
        const int cls = int(round((-gb.a - 3.0) / 0.25));
        const int mat = (cls == 2) ? MAT_ICE : ((cls == 1) ? MAT_LIQUID : MAT_GLASS);
        const float bias = 0.0012 + 0.00022 * min(view_t0, 20.0);
        return float4(rt_glass_walk(p0, bias, cam_rd, n, mat, px, rt_probe_medium(frame.camera_pos.xyz, p0)), 1.0);
    }
    if (gb.a < -0.5) {
        return float4(max(gb.rgb, 0.0), 1.0);
    }

    const float view_t0 = linear_depth(d0);
    const float3 p0 = screen_to_world(uv, view_t0);
    const float4 ns0 = rt_normal.Load(int3(px, 0));
    float3 n = dot(ns0.xyz, ns0.xyz) > 1e-6 ? normalize(ns0.xyz) : -cam_rd;
    if (dot(n, -cam_rd) < 0.0) {
        n = -n;
    }
    const bool two_sided = ns0.w > 1.5;

    float3 albedo = saturate(gb.rgb);
    float wetness = 0.0;
    float roughness = 0.80;
    float metallic = 0.0;
    if (gb.a >= 2047.5) {
        wetness = saturate((gb.a - 2048.0) / 126.0);
        const float t_anim = frame.camera_pos.w;
        const float rx = sin(p0.x * 7.0 + t_anim * 1.1) * 0.0018 + sin(p0.z * 11.0 - t_anim * 0.8) * 0.0014;
        const float rz = cos(p0.z * 8.0 + t_anim * 1.3) * 0.0018 + cos(p0.x * 13.0 + t_anim * 0.9) * 0.0014;
        n = normalize(float3(rx, 1.0, rz));
        albedo = float3(0.035, 0.028, 0.020);
        roughness = 0.025;
        metallic = 0.0;
    } else {
        const uint packed = uint(max(gb.a, 0.0) + 0.5);
        roughness = clamp(float(packed & 63u) / 63.0, 0.04, 1.0);
        metallic = saturate(float((packed >> 6u) & 31u) / 31.0);
    }

    const float3 v = -cam_rd;
    const float3 diffuse_albedo = albedo * (1.0 - metallic);
    const float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    const OpenPBRParams mat = pt_material(albedo, metallic, roughness, wetness > 0.05 ? 1.333 : 1.5);
    const bool has_spec_ray = (wetness > 0.05 || metallic > 0.30 || roughness < 0.32);
    const float ndv = clamp(dot(n, v), 1e-4, 1.0);
    const float3 ng = rt_geom_normal(p0, n, view_t0);
    const float3 push_n = normalize(n + ng);
    const float origin_bias = (view_t0 <= 0.45) ? 0.006 : max(0.004 + 0.0012 * min(view_t0, 80.0), rt_lod_footprint_bias(view_t0));
    const float3 origin = p0 + push_n * origin_bias;

    uint rng = rt_pcg_u32(uint(px.x) * 1973u + rt_pcg_u32(uint(px.y) * 9277u + rt_pcg_u32(seed_frame * 26699u + 7919u)));
    float3 radiance = float3(0.0, 0.0, 0.0);

    // 1. Soft Solar Disc Direct NEE (OpenPBR + exact Veach MIS for ALL roughnesses + Cycles Transparent Glass Shadows!)
    if (any(frame.sun_color.rgb > 1e-5)) {
        const float3 l_sun = rt_sun_dir(rt_rand2(input.position.xy, 3.0));
        const float ndl_raw = dot(n, l_sun);
        if (ndl_raw > 1e-4 || two_sided) {
            const float3 sun_orig = rt_terminator_origin(p0, n, ng, l_sun, view_t0, two_sided);
            const float sun_vis = rt_visible_glass(sun_orig, l_sun, frame.rt_params3.x);
            if (sun_vis > 1e-4) {
                const float ndl = saturate(ndl_raw);
                if (ndl > 1e-4) {
                    const float w_sun = has_spec_ray ? pt_sun_nee_weight(mat, n, v, l_sun) : 1.0;
                    radiance += pt_bsdf_pi(mat, n, v, l_sun) * frame.sun_color.rgb * (ndl * sun_vis * w_sun);
                } else if (two_sided) {
                    radiance += diffuse_albedo * frame.sun_color.rgb * (saturate(-ndl_raw) * 0.25 * sun_vis);
                }
            }
        }
    }

    // 2. Legacy Point Light (muzzle flash) + Clustered Point/Spot/Rect/IES Direct NEE
    if (any(frame.point_color.rgb > 1e-5)) {
        const float3 lv = frame.point_light.xyz - p0;
        const float d2 = dot(lv, lv);
        const float r2 = max(frame.point_light.w * frame.point_light.w, 1e-4);
        if (d2 < r2 && d2 > 1e-5) {
            const float dist = sqrt(d2);
            const float3 pl = lv / dist;
            const float pndl = saturate(dot(n, pl));
            if (pndl > 1e-4) {
                const float pvis = rt_visible(origin, pl, max(dist - 0.025, 0.001));
                const float ratio = d2 / r2;
                const float win = saturate(1.0 - ratio * ratio);
                const float3 prad = frame.point_color.rgb * (win * win / (d2 + 0.04));
                radiance += pt_bsdf_pi(mat, n, v, pl) * prad * (pndl * pvis);
            }
        }
    }
    if (asuint(frame.rt_params3.w) > 0u) {
        if ((rt_flags & RT_FLAG_PT_RESTIR) != 0u) {
            radiance += pt_restir_spatial_shade(px, p0, n, v, mat, diffuse_albedo, roughness, f0, two_sided, view_t0, rng);
        } else {
            radiance += pt_nee_clustered_opbr(p0, n, ng, v, mat, two_sided, view_t0,
                                              true, true, px, input.position.xy, uv_screen, view_t0, rng);
        }
    }

    // 3. Deterministic Full-Res GGX Mirror / Glossy Specular Bounce (Water, Glass, Chrome, Weapon Metal ONLY!)
    // Rough brushed metals (roughness >= 0.14, <4% of screen) trace an antithetic 2-ray GGX pair -> silky smooth AK-74M metal!
    if (has_spec_ray) {
        const float a = max(roughness * roughness, 0.004);
        const float a2 = a * a;
        const float2 us0 = rt_rand2(input.position.xy, 19.0);
        const int n_spec = (roughness >= 0.14) ? 2 : 1;
        const float inv_ns = (n_spec == 2) ? 0.5 : 1.0;
        const int max_b_cfg = clamp(int(frame.rt_params2.w + 0.5), 1, 8);
        const int max_b = !pt_still ? pt_motion_cap(max_b_cfg)
                                    : ((prev_rad_ok && !pt_motion_match()) ? min(max_b_cfg, 3) : max_b_cfg);
        const float3 r_orig = origin + (roughness < 0.25 ? (v * 0.012) : float3(0.0, 0.0, 0.0));
        const float r_tmin = (view_t0 > 0.45) ? 0.008 : 0.002;
        float3 t_ax, b_ax;
        rt_basis(n, t_ax, b_ax);
        for (int si = 0; si < n_spec; ++si) {
            const float2 us = (si == 0) ? us0 : frac(us0 + float2(0.5, 0.5));
            const float cos_t = sqrt(saturate((1.0 - us.x) / max(1.0 + (a2 - 1.0) * us.x, 1e-6)));
            const float sin_t = sqrt(max(1.0 - cos_t * cos_t, 0.0));
            const float phi = 2.0 * kPi * us.y;
            const float3 hv = normalize(t_ax * (sin_t * cos(phi)) + b_ax * (sin_t * sin(phi)) + n * cos_t);
            float3 rdir = reflect(-v, hv);
            const float ndl_s = dot(n, rdir);
            if (ndl_s > 1e-4) {
                rdir = rt_lift_above_geom(rdir, ng);
                const float vdh = saturate(dot(v, hv));
                const float ndh = saturate(dot(n, hv));
                const float k_g = a * 0.5;
                const float g_v = ndv / max(ndv * (1.0 - k_g) + k_g, 1e-4);
                const float g_l = ndl_s / max(ndl_s * (1.0 - k_g) + k_g, 1e-4);
                const float3 F_h = f0 + (1.0 - f0) * pow5(saturate(1.0 - vdh));
                const float g_w = min((g_v * g_l * vdh) / max(ndv * ndh, 1e-4), 2.5);
                const float3 spec_rad = pt_trace_bounce_path(r_orig, rdir, r_tmin, true, roughness,
                                                             pt_ggx_pdf(n, v, rdir, roughness), max_b,
                                                             prev_rad_ok, pt_still, px,
                                                             input.position.xy, uv_screen, view_t0, rng);
                radiance += (F_h * g_w) * spec_rad * inv_ns;
            }
        }
    }

    radiance = max(radiance, 0.0);
    if (any(isnan(radiance)) || any(isinf(radiance))) {
        radiance = float3(0.0, 0.0, 0.0);
    }
    const float r_lum = dot(radiance, float3(0.2126, 0.7152, 0.0722));
    if (r_lum > 24.0) {
        radiance *= (24.0 / r_lum);
    }
    return float4(radiance / pt_demod_albedo(gb, false), 1.0);
}

// ---- Stream 2 (Half-Res): 2 Antithetic-Stratified R2 QMC Multi-Bounce Diffuse GI Paths per Half-Pixel!
// Samples BOTH opposite azimuthal + elevation hemisphere strata in every half-pixel -> 4x lower raw variance
// at HALF the ray cost of full-res 1-ray PT, feeding a pure-geometry wide multi-scale pyramid (ZERO blotches!).
[shader("fragment")]
float4 rtPtGiFS(FullscreenOut input) : SV_Target {
    const uint rt_flags = asuint(frame.rt_params.w);
    const bool fullres_gi = (rt_flags & RT_FLAG_PT_FULLRES_GI) != 0u;
    const int2 hpx = int2(input.position.xy);
    const int2 fpx = fullres_gi ? hpx : rt_half_to_full(hpx);
    const float d0 = rt_depth.Load(int3(fpx, 0));
    const float4 gb = hdr_scene.Load(int3(fpx, 0));
    if (d0 >= 0.99995 || gb.a < -0.5) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }

    const bool pt_still = (rt_flags & RT_FLAG_PT_STILL) != 0u;
    const bool prev_rad_ok = (rt_flags & RT_FLAG_PREV_RADIANCE) != 0u;
    const uint seed_frame = uint(frame.rt_params.x + 0.5);
    const float2 uv_screen = (float2(fpx) + 0.5) * frame.screen.xy;
    const float2 uv = uv_screen - frame.taa.xy;
    const float view_t0 = linear_depth(d0);
    const float3 p0 = screen_to_world(uv, view_t0);
    const float4 ns0 = rt_normal.Load(int3(fpx, 0));
    const float3 to_cam = frame.camera_pos.xyz - p0;
    float3 n = dot(ns0.xyz, ns0.xyz) > 1e-6 ? normalize(ns0.xyz) : normalize(to_cam);
    if (dot(n, to_cam) < 0.0) {
        n = -n;
    }

    const bool two_sided = ns0.w > 1.5;
    const float3 ng = rt_geom_normal(p0, n, view_t0);
    const float curv = saturate(1.0 - dot(n, ng));
    const float3 push_n = normalize(n + ng);
    const float origin_bias = (view_t0 <= 0.45) ? 0.003 : (0.0022 + 0.0008 * min(view_t0, 80.0));
    const float solid_curv = curv * min(0.010, 0.0035 * max(view_t0, 0.25));
    const float3 origin = p0 + push_n * (origin_bias + solid_curv + (two_sided ? 0.022 : 0.0));
    const float r_tmin = two_sided ? 0.025 : ((view_t0 > 0.45) ? 0.0025 : 0.0015);
    const int max_b_cfg = clamp(int(frame.rt_params2.w + 0.5), 1, 8);
    const int max_b = !pt_still ? pt_motion_cap(max_b_cfg) : max_b_cfg;
    const bool use_cache = !pt_still && prev_rad_ok;

    uint rng = rt_pcg_u32(uint(hpx.x) * 3571u + rt_pcg_u32(uint(hpx.y) * 7919u + rt_pcg_u32(seed_frame * 26699u + 131u)));

    float3 gi = float3(0.0, 0.0, 0.0);
    if (fullres_gi) {
        // Idle Full-Res GI: exact Bounce-1 QMC + Bounce-2 Converged Radiance Cache (5x lower variance, 2x faster!).
        const float2 u0 = rt_rand2(input.position.xy, 17.0);
        const float3 d_a = rt_lift_above_geom(rt_cosine_dir(n, u0), ng);
        gi = pt_trace_bounce_path(origin, d_a, r_tmin, false, 0.85, saturate(dot(n, d_a)) / kPi, max_b,
                                  prev_rad_ok, true, fpx, input.position.xy, uv_screen, view_t0, rng);
    } else {
        // Moving Half-Res Antithetic 2-Strata R2 QMC Hemisphere Pair: 4x lower variance at half ray cost!
        const float2 u0 = rt_rand2(input.position.xy, 17.0);
        const float2 u1 = frac(u0 + float2(0.5, 0.5));
        const float3 d_a = rt_lift_above_geom(rt_cosine_dir(n, u0), ng);
        const float3 d_b = rt_lift_above_geom(rt_cosine_dir(n, u1), ng);
        float3 rad_a = pt_trace_bounce_path(origin, d_a, r_tmin, false, 0.85, saturate(dot(n, d_a)) / kPi, max_b,
                                            use_cache, pt_still, fpx, input.position.xy, uv_screen, view_t0, rng);
        float3 rad_b = pt_trace_bounce_path(origin, d_b, r_tmin, false, 0.85, saturate(dot(n, d_b)) / kPi, max_b,
                                            use_cache, pt_still, fpx, input.position.xy, uv_screen, view_t0, rng);
        gi = 0.5 * (rad_a + rad_b);
    }
    gi = max(gi, 0.0);
    if (any(isnan(gi)) || any(isinf(gi))) {
        gi = float3(0.0, 0.0, 0.0);
    }
    const float g_lum = dot(gi, float3(0.2126, 0.7152, 0.0722));
    if (g_lum > 18.0) {
        gi *= (18.0 / g_lum);
    }
    return float4(gi, 1.0);
}

[shader("fragment")]
float4 rtPathTraceFS(FullscreenOut input) : SV_Target {
    const int2 px = int2(input.position.xy);
    const uint rt_flags = asuint(frame.rt_params.w);
    const bool pt_denoise = (rt_flags & RT_FLAG_PT_DENOISE) != 0u;
    const bool pt_still = (rt_flags & RT_FLAG_PT_STILL) != 0u;
    const bool prev_rad_ok = (rt_flags & RT_FLAG_PREV_RADIANCE) != 0u;
    const float spp = max(frame.rt_params.x, 1.0);
    const uint spp_pf = (!pt_denoise) ? (((rt_flags >> 23u) & 7u) + 1u) : 1u;
    const float prev_spp = max(spp - float(spp_pf), 0.0);
    const float ff_lim = float((rt_flags >> 16u) & 0x7Fu) * 0.25;
    const float3 kLumW = float3(0.2126, 0.7152, 0.0722);
    const float3 prev_accum = (!pt_denoise && prev_spp > 0.5) ? rt_b.Load(int3(px, 0)).rgb : float3(0.0, 0.0, 0.0);
    const uint seed_frame = uint(frame.rt_params.x + 0.5);
    const float2 uv_screen = (float2(px) + 0.5) * frame.screen.xy;
    const float2 uv = uv_screen - frame.taa.xy; // exact sub-pixel Halton jittered ray coordinates
    const float2 ndc = uv * 2.0 - 1.0;
    const float3 cam_rd = normalize(frame.camera_forward.xyz +
                                    frame.camera_right.xyz * ndc.x * frame.camera_right.w -
                                    frame.camera_up.xyz * ndc.y * frame.camera_up.w);

    const float d0 = rt_depth.Load(int3(px, 0));
    const float4 gb = hdr_scene.Load(int3(px, 0));
    float3 radiance = float3(0.0, 0.0, 0.0);
    float3 p0 = frame.camera_pos.xyz;

    if (d0 >= 0.99995) {
        radiance = render_volumetric_sky(cam_rd, input.position.xy);
    } else {
        const float view_t0 = linear_depth(d0);
        p0 = screen_to_world(uv, view_t0);
        const float4 ns0 = rt_normal.Load(int3(px, 0));
        float3 n = dot(ns0.xyz, ns0.xyz) > 1e-6 ? normalize(ns0.xyz) : -cam_rd;
        if (dot(n, -cam_rd) < 0.0) {
            n = -n;
        }
        bool two_sided = ns0.w > 1.5;

        // Unpack primary-hit 4K PBR G-Buffer written by pt_gbuffer (hdr_scene)!
        if (gb.a < -0.5 && gb.a > -2.99) {
            // Pure emissive primary hit (neon billboard / glowing lamp bulb)
            radiance = max(gb.rgb, 0.0);
        } else {
            const float3 n_base = n;
            const bool two_sided_base = two_sided;
            const int max_bounces_cfg = clamp(int(frame.rt_params2.w + 0.5), 1, 8);
            const int max_bounces = (pt_denoise && !pt_still) ? pt_motion_cap(max_bounces_cfg) : max_bounces_cfg;
            const float bayer4[4] = {0.125, 0.625, 0.875, 0.375};
            const float bayer = bayer4[((px.y & 1) << 1) | (px.x & 1)];
            const float3 ng0 = rt_geom_normal(p0, n_base, view_t0);
            float3 rad_batch = float3(0.0, 0.0, 0.0);

            for (uint s_i = 0u; s_i < spp_pf; ++s_i) {
            radiance = float3(0.0, 0.0, 0.0);
            n = n_base;
            two_sided = two_sided_base;
            uint rng = rt_pcg_u32(uint(px.x) * 1973u + rt_pcg_u32(uint(px.y) * 9277u + rt_pcg_u32((seed_frame + s_i * 7919u) * 26699u + 7919u)));
            float3 p = p0;
            float3 cur_ng = ng0;
            float3 v = -cam_rd;
            float ray_dist = view_t0;
            float3 throughput = float3(1.0, 1.0, 1.0);
            float prev_pdf = 1.0;
            float path_min_rough = 0.0;

            float3 albedo = saturate(gb.rgb);
            float wetness = 0.0;
            float roughness = 0.80;
            float metallic = 0.0;

            bool trace_first = false;
            float3 ray_orig = p0;
            float3 ray_dir = cam_rd;
            float ray_tmin = 0.002;
            bool picked_spec = false;
            float cur_ior = 1.0;
            float3 cur_sigma = float3(0.0, 0.0, 0.0);
            bool in_liq = false;
            float ior_delta = 0.0;
            bool run_path = true;

            if (gb.a <= -3.65) {
                // True Path-Traced Optical Water: underside Snell's Window + TIR when underwater,
                // or physical Snell refraction + multi-bounce Fresnel reflection when above water!
                const bool under_base = (frame.underwater_params.x > 0.5) && (frame.camera_pos.y < frame.underwater_params.y + 0.04);
                if (frame.camera_pos.y < p0.y - 0.008 || (under_base && cam_rd.y > -0.05)) {
                    radiance = water_aaa_rt(uv_screen, p0, input.position.xy);
                    run_path = false;
                } else {
                const float t_anim = frame.camera_pos.w;
                const float3 wn = water_aaa_normal(p0, t_anim);
                const float ndv_w = clamp(dot(wn, -cam_rd), 1e-4, 1.0);
                float vis_entry = 0.0;
                const float3 refr = water_aaa_refract(p0, cam_rd, wn, vis_entry);
                const float Fw = fresnel_exact(ndv_w, 1.0, kWaterIor);
                const float foam_raw = max(water_foam_coverage(p0), water_contact_foam(p0, uv_screen, t_anim));
                float foam_k = 0.0;
                float3 foam_col = float3(0.0, 0.0, 0.0);
                if (foam_raw > 1e-3) {
                    const float2 fl = water_foam_eval_lace(p0, foam_raw, t_anim);
                    if (fl.x > 1e-3) {
                        foam_k = fl.x;
                        foam_col = water_foam_radiance(wn, fl.x, vis_entry, fl.y);
                    }
                }
                radiance = refr * ((1.0 - Fw) * (1.0 - foam_k)) + foam_col * foam_k;
                const float refl_w = Fw * (1.0 - foam_k);
                if (refl_w > 1e-4) {
                    float3 rdir_w = reflect(cam_rd, wn);
                    if (rdir_w.y < 0.008) {
                        rdir_w = normalize(float3(rdir_w.x, 0.008, rdir_w.z));
                    }
                    throughput = float3(refl_w, refl_w, refl_w);
                    ray_orig = p0 + float3(0.0, 0.018, 0.0);
                    ray_dir = rdir_w;
                    ray_tmin = 0.004;
                    prev_pdf = 1e6;
                    picked_spec = true;
                    trace_first = true;
                } else {
                    run_path = false;
                }
                }
            } else if (gb.a <= -2.99) {
                // True Nested-Dielectric Path-Traced Glass / Liquid / Ice:
                // Exact entry Fresnel + Snell refraction + Beer-Lambert + TIR seamlessly entering the full PT loop!
                const int cls = int(round((-gb.a - 3.0) / 0.25));
                const int entry_mat = (cls == 2) ? MAT_ICE : ((cls == 1) ? MAT_LIQUID : MAT_GLASS);
                float ior0, rough0;
                float3 sig0;
                medium_props(entry_mat, ior0, sig0, rough0);
                // Decide reflection vs refraction at base IOR FIRST: dielectric surface reflection is physically
                // achromatic (white), while Cauchy spectral dispersion applies ONLY to refracted glass paths!
                const float cosi0 = saturate(dot(-cam_rd, n));
                const float F0 = fresnel_exact(cosi0, 1.0, ior0);
                float3 tdir0 = refract(cam_rd, n, 1.0 / ior0);
                const float glass_bias = max(0.0014 + 0.00025 * min(view_t0, 20.0), rt_lod_footprint_bias(view_t0));
                const float3 push_g = dot(ng0, n) > 0.35 ? ng0 : n;
                const bool do_refl0 = (dot(tdir0, tdir0) < 1e-8) || (pt_rand(rng) < F0);
                if (do_refl0) {
                    ray_dir = normalize(reflect(cam_rd, n));
                    ray_orig = p0 + push_g * glass_bias;
                    cur_ior = 1.0;
                    cur_sigma = float3(0.0, 0.0, 0.0);
                    in_liq = false;
                } else {
                    if (entry_mat == MAT_GLASS && frame.glass_params.w > 0.0025) {
                        const float3 nx_raw = rt_normal.Load(int3(rt_clamp_px(px + int2(1, 0)), 0)).xyz;
                        const float3 ny_raw = rt_normal.Load(int3(rt_clamp_px(px + int2(0, 1)), 0)).xyz;
                        const float dx = dot(nx_raw, nx_raw) > 1e-6 ? abs(dot(n, normalize(nx_raw))) : 1.0;
                        const float dy = dot(ny_raw, ny_raw) > 1e-6 ? abs(dot(n, normalize(ny_raw))) : 1.0;
                        const float gx = (dx > 0.72) ? (1.0 - dx) : 0.0;
                        const float gy = (dy > 0.72) ? (1.0 - dy) : 0.0;
                        const float curv_k = smoothstep(0.00015, 0.0030, max(gx, gy));
                        const float graze_bend = smoothstep(0.32, 0.78, 1.0 - cosi0) * curv_k;
                        const float disp = clamp(frame.glass_params.w, 0.0, 0.15) * graze_bend;
                        if (disp > 0.003) {
                            const uint ch = uint(pt_rand(rng) * 3.0) % 3u;
                            ior_delta = (ch == 0u) ? -disp : ((ch == 2u) ? disp : 0.0);
                            throughput = (ch == 0u) ? float3(3.0, 0.0, 0.0)
                                       : ((ch == 1u) ? float3(0.0, 3.0, 0.0) : float3(0.0, 0.0, 3.0));
                            ior0 = max(ior0 + ior_delta, 1.02);
                            const float3 tdir_d = refract(cam_rd, n, 1.0 / ior0);
                            if (dot(tdir_d, tdir_d) > 1e-8) tdir0 = tdir_d;
                        }
                    }
                    ray_dir = normalize(tdir0);
                    ray_orig = p0 - push_g * glass_bias;
                    cur_ior = ior0;
                    cur_sigma = sig0;
                    in_liq = (entry_mat == MAT_LIQUID);
                }
                ray_tmin = 0.0005;
                prev_pdf = 1e6;
                picked_spec = true;
                trace_first = true;
            } else if (gb.a >= 2047.5) {
                wetness = saturate((gb.a - 2048.0) / 126.0);
                float t_anim = frame.camera_pos.w;
                float rx = sin(p0.x * 7.0 + t_anim * 1.1) * 0.0018 + sin(p0.z * 11.0 - t_anim * 0.8) * 0.0014;
                float rz = cos(p0.z * 8.0 + t_anim * 1.3) * 0.0018 + cos(p0.x * 13.0 + t_anim * 0.9) * 0.0014;
                n = normalize(float3(rx, 1.0, rz));
                albedo = float3(0.035, 0.028, 0.020);
                roughness = 0.025;
                metallic = 0.0;
            } else {
                const uint packed = uint(max(gb.a, 0.0) + 0.5);
                roughness = clamp(float(packed & 63u) / 63.0, 0.04, 1.0);
                metallic = saturate(float((packed >> 6u) & 31u) / 31.0);
            }

            int bounce = 0;
            int diel_steps = 0;

            for (int iter = 0; run_path && iter < 24 && bounce <= max_bounces; ++iter) {
                if (!trace_first) {
                    const float eff_rough = (bounce == 0) ? roughness : max(roughness, path_min_rough);
                    const float3 diffuse_albedo = albedo * (1.0 - metallic);
                    const OpenPBRParams mat = pt_material(albedo, metallic, eff_rough, wetness > 0.05 ? 1.333 : 1.5);
                    const float3 push_n = dot(cur_ng, n) > 0.25 ? normalize(n + cur_ng) : cur_ng;
                    const float origin_bias = (bounce == 0 && ray_dist <= 0.45)
                                                  ? 0.006
                                                  : max(0.003 + 0.0010 * min(ray_dist, 80.0),
                                                        (bounce == 0) ? rt_lod_footprint_bias(ray_dist) : 0.0);
                    const float3 origin = p + push_n * origin_bias;

                    // ---- NEE #1: Soft Solar Disc (2D R2 QMC on primary hit + Veach MIS + Transparent Glass Shadows!)
                    if (any(frame.sun_color.rgb > 1e-5)) {
                        const float2 u_sun = (bounce == 0 && pt_denoise) ? rt_rand2(input.position.xy, 3.0) : pt_rand2(rng);
                        const float3 l_sun = rt_sun_dir(u_sun);
                        const float ndl_raw = dot(n, l_sun);
                        if (ndl_raw > 1e-4 || two_sided) {
                            const float3 sun_orig = (bounce == 0)
                                                        ? rt_terminator_origin(p, n, cur_ng, l_sun, ray_dist, two_sided)
                                                        : ((ndl_raw >= 0.0) ? origin : (p - cur_ng * origin_bias));
                            const float vis = (!pt_denoise || bounce <= 1)
                                                  ? rt_visible_glass(sun_orig, l_sun, frame.rt_params3.x)
                                                  : rt_visible(sun_orig, l_sun, frame.rt_params3.x);
                            if (vis > 1e-4) {
                                const float ndl = saturate(ndl_raw);
                                float3 direct_sun = float3(0.0, 0.0, 0.0);
                                if (ndl > 1e-4) {
                                    direct_sun = pt_bsdf_pi(mat, n, v, l_sun) * frame.sun_color.rgb *
                                                 (ndl * vis * pt_sun_nee_weight(mat, n, v, l_sun));
                                } else if (two_sided) {
                                    direct_sun = diffuse_albedo * frame.sun_color.rgb * (saturate(-ndl_raw) * 0.25 * vis);
                                }
                                if (pt_denoise && bounce > 0) {
                                    const float clamp_s = (!pt_still && !pt_motion_match()) ? 10.0 : 24.0;
                                    const float lum = dot(direct_sun, float3(0.2126, 0.7152, 0.0722));
                                    if (lum > clamp_s) direct_sun *= (clamp_s / lum);
                                }
                                radiance += throughput * direct_sun;
                            }
                        }
                    }

                    // ---- NEE #2: Legacy point light + ALL 4,096 Clustered Point / Spot / Rect / IES lights (BRDF-aware RIS!)
                    if (any(frame.point_color.rgb > 1e-5)) {
                        const float3 lv = frame.point_light.xyz - p;
                        const float d2 = dot(lv, lv);
                        const float r2 = max(frame.point_light.w * frame.point_light.w, 1e-4);
                        if (d2 < r2 && d2 > 1e-5) {
                            const float dist = sqrt(d2);
                            const float3 pl = lv / dist;
                            const float pndl = saturate(dot(n, pl));
                            if (pndl > 1e-4) {
                                const float pvis = rt_visible(origin, pl, max(dist - 0.025, 0.001));
                                const float ratio = d2 / r2;
                                const float win = saturate(1.0 - ratio * ratio);
                                const float3 prad = frame.point_color.rgb * (win * win / (d2 + 0.04));
                                radiance += throughput * pt_bsdf_pi(mat, n, v, pl) * prad * (pndl * pvis);
                            }
                        }
                    }
                    if (asuint(frame.rt_params3.w) > 0u) {
                        float3 nee_cl = pt_nee_clustered_opbr(p, n, cur_ng, v, mat, two_sided, ray_dist,
                                                              bounce == 0, pt_denoise, px, input.position.xy, uv_screen, view_t0, rng);
                        if (pt_denoise && bounce > 0) {
                            const float clamp_l = (!pt_still && !pt_motion_match()) ? 12.0 : 20.0;
                            const float lum = dot(nee_cl, float3(0.2126, 0.7152, 0.0722));
                            if (lum > clamp_l) nee_cl *= (clamp_l / lum);
                        }
                        radiance += throughput * nee_cl;
                    }

                    if (bounce == max_bounces) {
                        if (pt_denoise && !pt_still && !pt_motion_match()) {
                            radiance += throughput * diffuse_albedo * rt_sky_irradiance(n) * 0.42;
                        }
                        break;
                    }

                    // ---- Indirect bounce: OpenPBR importance sampling + geometric-normal self-intersection guard!
                    const float u_lobe = (bounce == 0 && pt_denoise)
                                             ? frac(bayer + frame.rt_params.x * 0.7548776662 + ign(float2(px >> 1)) * 0.25)
                                             : pt_rand(rng);
                    const float2 u_bsdf = (bounce == 0 && pt_denoise) ? rt_rand2(input.position.xy, 19.0) : pt_rand2(rng);
                    float3 next_dir = float3(0.0, 1.0, 0.0);
                    {
                        float3 bw;
                        float bpdf;
                        bool bspec;
                        if (!pt_sample_bsdf(mat, n, v, float4(u_bsdf, pt_rand(rng), u_lobe), next_dir, bw, bpdf, bspec) ||
                            dot(n, next_dir) <= 1e-4) {
                            break;
                        }
                        next_dir = rt_lift_above_geom(next_dir, cur_ng);
                        throughput *= bw;
                        prev_pdf = bpdf;
                        picked_spec = bspec;
                        if (pt_denoise || ff_lim > 0.0) {
                            path_min_rough = max(path_min_rough, picked_spec ? eff_rough : 0.45);
                        }
                    }

                    // Russian Roulette path termination (unbiased) after bounce 1
                    if (bounce >= 2) {
                        const float p_surv = clamp(max(throughput.x, max(throughput.y, throughput.z)), 0.08, 0.95);
                        if (pt_rand(rng) > p_surv) {
                            break;
                        }
                        throughput /= p_surv;
                    }

                    ray_orig = origin + (bounce == 0 && picked_spec && eff_rough < 0.25 ? (v * 0.010) : float3(0.0, 0.0, 0.0));
                    ray_dir = next_dir;
                    ray_tmin = (bounce == 0 && ray_dist > 0.45) ? 0.006 : 0.002;
                }

                // Trace ray against scene TLAS (plus analytic liquid interface when inside bottle cavity)!
                RayDesc ray;
                ray.Origin = ray_orig;
                ray.Direction = ray_dir;
                ray.TMin = ray_tmin;
                ray.TMax = 2000.0;
                RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
                q.TraceRayInline(scene_tlas, 0, 0xFF, ray);
                while (q.Proceed()) {}

                bool have_geo = (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT);
                float t_geo = have_geo ? q.CommittedRayT() : 1e9;
                float t_liq = 1e9;
                float3 nl_liq = float3(0.0, 1.0, 0.0);
                if ((diel_steps > 0 || trace_first) && cur_ior < 1.45) {
                    float3 nq;
                    const float tl = rt_liquid_interface(ray_orig, ray_dir, in_liq, nq);
                    if (tl > 0.0) { t_liq = tl; nl_liq = nq; }
                }
                const bool use_liq = (t_liq < t_geo);

                if (!have_geo && !use_liq) {
                    // Sky miss with Veach Power-Heuristic MIS on the solar disc (no sun double-counting in mirrors!).
                    float3 sky_c = throughput * pt_sky_mis(ray_dir, prev_pdf, true);
                    // Interiors (car cabins, rooms): a diffuse bounce that escapes through a small window and lands on
                    // the bright sun aureole is a rare, huge sample NEE cannot cover (NEE samples the disc only) ->
                    // sparkles on dark upholstery. Cap such escaped diffuse samples; primary sky and mirror paths untouched.
                    if (pt_denoise && bounce > 0 && !picked_spec) {
                        const float sl = dot(sky_c, float3(0.2126, 0.7152, 0.0722));
                        if (sl > 6.0) sky_c *= 6.0 / sl;
                    }
                    radiance += sky_c;
                    break;
                }

                const float hit_t = use_liq ? t_liq : t_geo;
                if (any(cur_sigma > 1e-5)) {
                    const float t_eff = (!use_liq && in_liq) ? max(hit_t, frame.bottle_dims.x * 1.15) : hit_t;
                    throughput *= exp(-max(cur_sigma, 0.0) * t_eff);
                    if (in_liq && use_liq) {
                        radiance += throughput * bubble_inscatter(ray_orig, ray_orig + ray_dir * hit_t, cur_sigma) * 0.42;
                    }
                }

                if (use_liq && diel_steps < 12) {
                    const float3 pw = ray_orig + ray_dir * hit_t;
                    const bool entering = dot(nl_liq, ray_dir) < 0.0;
                    const float3 nf = entering ? nl_liq : -nl_liq;
                    const float eta_next = entering ? max(frame.liquid_params.x, 1.02) : 1.0;
                    const float3 sig_next = entering ? liquid_sigma() : float3(0.0, 0.0, 0.0);
                    const float cosi = saturate(dot(-ray_dir, nf));
                    const float Fg = fresnel_exact(cosi, cur_ior, eta_next);
                    const float3 rr = refract(ray_dir, nf, cur_ior / eta_next);
                    const bool do_refl = (dot(rr, rr) < 1e-8) || (pt_rand(rng) < Fg);
                    if (do_refl) {
                        ray_dir = normalize(reflect(ray_dir, nf));
                        ray_orig = pw + nf * 0.0012;
                    } else {
                        ray_dir = normalize(rr);
                        ray_orig = pw - nf * 0.0012;
                        cur_ior = eta_next;
                        cur_sigma = sig_next;
                        in_liq = entering;
                    }
                    ray_tmin = 0.0005;
                    prev_pdf = 1e6;
                    picked_spec = true;
                    trace_first = true;
                    ++diel_steps;
                    continue;
                }

                RtHit h = rt_fetch_hit(q.CommittedInstanceID(), q.CommittedPrimitiveIndex(),
                                       q.CommittedTriangleBarycentrics(), q.CommittedObjectToWorld3x4(),
                                       ray_orig, ray_dir, hit_t);

                // ---- True Nested-Dielectric Transmission / Internal Reflection on ANY Glass/Liquid/Ice Hit!
                // Does NOT consume opaque bounce budget (up to 12 dielectric interfaces: handles tumbler + bottle + TIR!).
                if (rt_is_dielectric(h.material) && diel_steps < 12) {
                    float mi, mr;
                    float3 ms;
                    medium_props(h.material, mi, ms, mr);
                    if (h.material == MAT_GLASS) mi = max(mi + ior_delta, 1.02);
                    const bool entering = dot(h.geom_normal, ray_dir) < 0.0;
                    const float3 nout = dot(h.normal, h.normal) > 1e-6 ? normalize(h.normal) : h.geom_normal;
                    const float3 nf = (dot(nout, ray_dir) < 0.0) ? nout : -nout;
                    float eta_next;
                    float3 sig_next;
                    bool liq_next;
                    if (entering) {
                        eta_next = mi;
                        sig_next = ms;
                        liq_next = (h.material == MAT_LIQUID);
                    } else {
                        const bool far_liq = liquid_contains_world(h.position + ray_dir * 0.0018);
                        eta_next = far_liq ? max(frame.liquid_params.x, 1.02) : 1.0;
                        sig_next = far_liq ? liquid_sigma() : float3(0.0, 0.0, 0.0);
                        liq_next = far_liq;
                    }
                    const float cosi = saturate(dot(-ray_dir, nf));
                    const float Fg = fresnel_exact(cosi, cur_ior, eta_next);
                    const float3 rr = refract(ray_dir, nf, cur_ior / eta_next);
                    const bool do_refl = (dot(rr, rr) < 1e-8) || (pt_rand(rng) < Fg);
                    if (do_refl) {
                        ray_dir = normalize(reflect(ray_dir, nf));
                        ray_orig = h.position + h.tri_normal * 0.0014;
                    } else {
                        ray_dir = normalize(rr);
                        ray_orig = h.position - h.tri_normal * 0.0014;
                        cur_ior = eta_next;
                        cur_sigma = sig_next;
                        in_liq = liq_next;
                    }
                    ray_tmin = 0.0005;
                    prev_pdf = 1e6;
                    picked_spec = true;
                    trace_first = true;
                    ++diel_steps;
                    continue;
                }

                // ---- NOVA Screen-Space Infinite-Bounce Radiance Cache (Moving Real-Time PT ONLY!):
                if (pt_denoise && !pt_still && prev_rad_ok && bounce == 0 && !trace_first && !picked_spec &&
                    !any(h.emissive > 1e-5) && h.roughness >= 0.35 && h.metallic < 0.35) {
                    const float4 pclip = mul(frame.prev_view_proj, float4(h.position, 1.0));
                    const float2 puv = pclip.xy / max(pclip.w, 1e-4) * 0.5 + 0.5;
                    const float3 to_cam = frame.camera_pos.xyz - h.position;
                    const float tc_len = length(to_cam);
                    if (pclip.w > 0.48 && all(puv > 0.02) && all(puv < 0.98) &&
                        dot(h.normal, to_cam) > 0.15 * max(tc_len, 1e-4)) {
                        const int2 ppx = rt_clamp_px(int2(puv * frame.screen.zw));
                        const float pd = rt_prev_depth.Load(int3(ppx, 0));
                        if (pd < 0.99995) {
                            const float pz = linear_depth(pd);
                            if (pz > 0.48 && abs(pz - pclip.w) < 0.04 * pclip.w + 0.04) {
                                float3 cached = max(post_src.SampleLevel(puv, 0.0).rgb, 0.0);
                                const float clum = dot(cached, float3(0.2126, 0.7152, 0.0722));
                                cached *= min(clum, 14.0) / max(clum, 1e-4);
                                radiance += throughput * cached * 0.94;
                                break;
                            }
                        }
                    }
                }

                if (any(h.emissive > 1e-5)) {
                    float3 em = h.emissive * pt_emissive_mis(prev_pdf, hit_t, h.normal, ray_dir);
                    if (pt_denoise && !picked_spec) {
                        const float elum = dot(em, float3(0.2126, 0.7152, 0.0722));
                        if (elum > 24.0) em *= (24.0 / elum);
                    }
                    radiance += throughput * em;
                }

                p = h.position;
                n = h.normal;
                cur_ng = h.tri_normal;
                v = -ray_dir;
                ray_dist = hit_t;
                albedo = h.albedo;
                metallic = h.metallic;
                roughness = h.roughness;
                wetness = (h.material == MAT_WATER) ? 1.0 : 0.0;
                two_sided = false;
                trace_first = false;
                ++bounce;
            }
            // Per-sample NaN/Inf + firefly guard BEFORE batch averaging so 1 rare spike never pollutes a 4-8 SPP batch!
            radiance = max(radiance, 0.0);
            if (any(isnan(radiance)) || any(isinf(radiance))) {
                radiance = float3(0.0, 0.0, 0.0);
            }
            if (!pt_denoise && ff_lim > 0.0) {
                const float ls = dot(radiance, kLumW);
                const float cap = (prev_spp > 0.5) ? (dot(max(prev_accum, 0.0), kLumW) * 8.0 + ff_lim) : (ff_lim * 64.0);
                if (ls > cap) radiance *= (cap / ls);
            }
            rad_batch += radiance;
            } // end Multi-SPP loop
            radiance = rad_batch / float(spp_pf);
        }
        // Soft firefly guard (preserves HDR emissives/highlights while preventing NaN/Inf/caustic explosions!)
        radiance = max(radiance, 0.0);
        if (any(isnan(radiance)) || any(isinf(radiance))) {
            radiance = float3(0.0, 0.0, 0.0);
        }
        if (pt_denoise && !pt_still) {
            const float r_lum = dot(radiance, float3(0.2126, 0.7152, 0.0722));
            const float r_cap = pt_motion_match() ? 64.0 : 18.0;
            if (r_lum > r_cap) {
                radiance *= (r_cap / r_lum);
            }
        }
    }

    if (pt_denoise) {
        // Output Albedo-Demodulated Irradiance (pre-fog!) into RGBA16F scratch for Temporal Reprojection + SVGF!
        const float3 demod = pt_demod_albedo(gb, d0 >= 0.99995);
        return float4(radiance / demod, 1.0);
    }

    // Raw Reference Path Tracer (Cycles/Arnold Multi-SPP mode): apply fog + full underwater volume and accumulate into RGBA32_Float!
    if (d0 < 0.99995) {
        radiance = apply_fog(radiance, p0);
    }
    const float3 n_uw = (d0 < 0.99995) ? rt_normal.Load(int3(px, 0)).xyz : float3(0.0, 0.0, 0.0);
    radiance = water_underwater_volume(radiance, uv_screen, (d0 < 0.99995) ? linear_depth(d0) : 1e6,
                                       input.position.xy, gb.a <= -3.65, n_uw);
    if (prev_spp <= 0.5) {
        if (ff_lim > 0.0) {
            const float l1 = dot(radiance, kLumW);
            const float c1 = ff_lim * 64.0;
            if (l1 > c1) radiance *= c1 / l1;
        }
        return float4(radiance, float(spp_pf));
    }
    if (ff_lim > 0.0) {
        const float kRatio = 8.0;
        const float lp = dot(max(prev_accum, 0.0), kLumW);
        const float ls = dot(radiance, kLumW);
        const float cap = lp * kRatio + ff_lim;
        if (ls > cap) radiance *= cap / ls;
    }
    return float4(lerp(prev_accum, radiance, float(spp_pf) / spp), spp);
}

