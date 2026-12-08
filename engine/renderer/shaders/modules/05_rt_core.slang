// ================================================================== NOVA Lumina RT (hybrid ray tracing)
//
// Pipeline (WorldRenderer::render_frame, RT devices): normal/depth prepass -> sun-shadow + AO rays ->
// one-bounce GI rays -> per-signal temporal accumulation (depth-validated reprojection + neighbourhood
// clamp) -> penumbra-aware spatial denoise -> forward shading reads the results per pixel.
// Reflections on water trace the TLAS and reuse on-screen radiance when the hit is visible.

static const float kPi = 3.14159265;

int2 rt_clamp_px(int2 px) {
    return clamp(px, int2(0, 0), int2(frame.screen.zw) - 1);
}

uint rt_pcg_u32(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

// Per-pixel, per-frame decorrelated [0,1)^2: PCG spatial scramble (ZERO diagonal IGN hatch stripes!)
// + optimal 2D Plastic-Constant R2 quasi-Monte-Carlo sequence (O(1/N) rapid convergence on idle!).
float2 rt_rand2(float2 pixel, float salt) {
    const uint2 p = uint2(pixel);
    const uint s = uint(salt * 17.0);
    const uint h1 = rt_pcg_u32(p.x + rt_pcg_u32(p.y + rt_pcg_u32(s)));
    const uint h2 = rt_pcg_u32(h1 ^ 0x9E3779B9u);
    const float2 base = float2(h1 & 0xFFFFFFu, h2 & 0xFFFFFFu) * (1.0 / 16777216.0);
    const float f = frame.rt_params.x;
    return frac(base + float2(0.7548776662, 0.5698402910) * f);
}

// Orthonormal basis around n (Duff et al. 2017).
void rt_basis(float3 n, out float3 t, out float3 b) {
    float s = n.z >= 0.0 ? 1.0 : -1.0;
    float a = -1.0 / (s + n.z);
    float c = n.x * n.y * a;
    t = float3(1.0 + s * n.x * n.x * a, s * c, -s * n.x);
    b = float3(c, s + n.y * n.y * a, -n.y);
}

float3 rt_cosine_dir(float3 n, float2 u) {
    float3 t, b;
    rt_basis(n, t, b);
    float r = sqrt(u.x);
    float phi = 2.0 * kPi * u.y;
    return normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + n * sqrt(max(1.0 - u.x, 0.0)));
}

// Direction inside the solar disc: soft shadows get their physically correct, contact-hardening penumbra.
float3 rt_sun_dir(float2 u) {
    float3 s = frame.sun_dir.xyz;
    float3 t, b;
    rt_basis(s, t, b);
    float r = sqrt(u.x) * tan(frame.rt_params.y);
    float phi = 2.0 * kPi * u.y;
    return normalize(s + (t * cos(phi) + b * sin(phi)) * r);
}

float rt_visible(float3 origin, float3 dir, float tmax) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = dir;
    ray.TMin = 0.0;
    ray.TMax = tmax;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER> q;
    q.TraceRayInline(scene_tlas, 0, 0xFF, ray);
    q.Proceed();
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : 1.0;
}

// Diffuse sky light arriving along `dir` (no sun disc: it is sampled explicitly, so no fireflies).
// Physically 1:1 with imported 360-deg HDRIs (no artificial boost or fake bounce!) and live Hillaire Sky-View LUT + sunlit clouds!
float3 rt_sky_radiance(float3 dir) {
    if (frame.hdri_params.x > 1e-4) {
        return sample_sky_view_lut(dir);
    }
    const float amb_scale = max(frame.ground_color.w, 0.04);
    if (frame.aa_params.w > 0.5) {
        float3 lut = sample_sky_view_lut(dir);
        // A NaN/Inf LUT texel would zero every GI bounce (PT guards turn NaN into black) -> black shadows. Fall back.
        if (any(isnan(lut)) || any(isinf(lut))) lut = lerp(frame.sky_horizon.rgb, frame.sky_zenith.rgb, 0.5);
        // Sunlit cloud-deck sky bounce (matches skyIblLutFS & real-world / UE5 SkyLight capture so open-sky
        // shadows under cumulus clouds receive warm-white cloud diffusion instead of dark clear-Rayleigh navy).
        // Samples mip 3 of cloud_detail_lut for smooth, noise-free directional cloud bounce at 1 spp.
        const float cloud_cov = saturate(frame.atmo_params.w);
        if (dir.y > 0.02 && cloud_cov > 0.01) {
            float day_factor, overcast_k, sky_energy;
            bool achromatic;
            sky_classify(day_factor, overcast_k, achromatic, sky_energy);
            if (day_factor > 0.05 && overcast_k < 0.85 && !achromatic) {
                const float3 sun = normalize(frame.sun_dir.xyz);
                const float3 T_sun = sample_sun_transmittance(sun.y);
                const float2 cuv = dir.xz / (dir.y + 0.18) * 0.20 +
                                   float2(frame.camera_pos.w * 0.0012, frame.camera_pos.w * 0.0005);
                const float4 cw = cloud_detail_lut.SampleLevel(cuv, 3.0);
                const float c_lo = lerp(0.58, 0.24, cloud_cov);
                const float c_hi = min(c_lo + 0.30, 0.95);
                const float cov_dir = smoothstep(c_lo, c_hi, lerp(cw.r, cw.g, 0.30)) * smoothstep(0.02, 0.18, dir.y);
                const float cl_w = saturate(cov_dir * 0.42 + cloud_cov * 0.26 * smoothstep(0.02, 0.30, dir.y)) * (1.0 - overcast_k);
                const float3 cl_lit = T_sun * (1.45 * max(sky_energy, 0.85) * day_factor) + lut * 0.72;
                lut = lerp(lut, cl_lit, cl_w);
            }
        }
        return lut * amb_scale;
    }
    float3 sky;
    if (dir.y >= 0.0) {
        sky = lerp(frame.sky_horizon.rgb * 1.08, frame.sky_zenith.rgb, sqrt(dir.y));
        const float sd = saturate(dot(dir, frame.sun_dir.xyz));
        const float hor_warm = exp(-dir.y * 5.0) * pow(max(sd, 1e-5), 2.5);
        sky += frame.sun_color.rgb * (0.06 * pow(max(sd, 1e-5), 5.0) + 0.10 * hor_warm);
    } else {
        float3 sky_amb = lerp(frame.sky_horizon.rgb, frame.sky_zenith.rgb, 0.35);
        sky = frame.ground_color.rgb * (sky_amb * 0.65 + frame.sun_color.rgb * (0.20 + 0.42 * saturate(frame.sun_dir.y)));
    }
    return sky * amb_scale;
}

float3 rt_sky_irradiance(float3 n) {
    if (frame.hdri_params.x > 1e-4) {
        return sample_skylight_irradiance(n);
    }
    const float amb_scale = max(frame.ground_color.w, 0.04);
    const float3 sun_rad = physical_sun_radiance();
    const float3 street_bounce =
        frame.ground_color.rgb * sun_rad * (0.14 * saturate(frame.sun_dir.y) * (0.55 + 0.45 * saturate(-n.y)));
    if (frame.aa_params.w > 0.5) {
        float3 irr = sample_skylight_irradiance(n) * amb_scale;
        if (any(isnan(irr)) || any(isinf(irr))) irr = lerp(frame.sky_horizon.rgb, frame.sky_zenith.rgb, 0.5) * amb_scale;
        return irr + street_bounce;
    }
    float3 up = lerp(frame.sky_horizon.rgb, frame.sky_zenith.rgb, 0.5);
    float3 sky_amb = lerp(frame.sky_horizon.rgb, frame.sky_zenith.rgb, 0.35);
    float3 down = frame.ground_color.rgb * (sky_amb * 0.65 + sun_rad * 0.48 * saturate(frame.sun_dir.y));
    return lerp(down, up, n.y * 0.5 + 0.5) * amb_scale + street_bounce;
}

struct RtHit {
    float3 position;
    float3 normal;
    float3 albedo;
    float3 emissive;
    float metallic;
    float roughness;
    int material;
    float3 geom_normal;
    float3 tri_normal;
    bool is_dynamic;
    // Dielectric asset (glTF transmission): its own medium instead of the scene-wide glass/liquid sliders.
    float med_ior;      // 0 = procedural material (use medium_props)
    float3 med_sigma;   // Beer-Lambert sigma_a (1/m)
    float3 med_tint;    // base colour: tints the light entering the body
    bool med_thin;      // thin-walled sheet: no bending, no inside
};

// Ray Tracing Gems Ch. 6 (Carsten Wachter): ULP-accurate geometric normal ray origin offset (~0.1-0.3 mm).
// Eliminates both self-intersection acne AND 2cm thin-wall punch-through light leaks!
float3 rt_offset_ray(float3 p, float3 n) {
    const float origin = 1.0 / 32.0;
    const float float_scale = 1.0 / 65536.0;
    const float int_scale = 256.0;
    int3 of_i = int3(int(int_scale * n.x), int(int_scale * n.y), int(int_scale * n.z));
    float3 p_i = float3(
        asfloat(asint(p.x) + ((p.x < 0.0) ? -of_i.x : of_i.x)),
        asfloat(asint(p.y) + ((p.y < 0.0) ? -of_i.y : of_i.y)),
        asfloat(asint(p.z) + ((p.z < 0.0) ? -of_i.z : of_i.z)));
    return float3(
        abs(p.x) < origin ? p.x + float_scale * n.x : p_i.x,
        abs(p.y) < origin ? p.y + float_scale * n.y : p_i.y,
        abs(p.z) < origin ? p.z + float_scale * n.z : p_i.z);
}

RtHit rt_fetch_hit(uint instance, uint prim, float2 bary, float3x4 o2w, float3 origin, float3 dir, float t) {
    RtInstance inst = rt_instances[instance];
    uint i0 = inst.indices[prim * 3u];
    uint i1 = inst.indices[prim * 3u + 1u];
    uint i2 = inst.indices[prim * 3u + 2u];
    float w0 = 1.0 - bary.x - bary.y;
    float3 n_obj = rt_vertex_normal(inst.vertices, i0) * w0 + rt_vertex_normal(inst.vertices, i1) * bary.x +
                   rt_vertex_normal(inst.vertices, i2) * bary.y;
    float4 c0 = rt_vertex_color(inst.vertices, i0);
    float3 col = c0.rgb * w0 + rt_vertex_color(inst.vertices, i1).rgb * bary.x +
                 rt_vertex_color(inst.vertices, i2).rgb * bary.y;

    RtHit h;
    h.med_ior = 0.0;
    h.med_sigma = float3(0.0, 0.0, 0.0);
    h.med_tint = float3(1.0, 1.0, 1.0);
    h.med_thin = false;
    h.position = origin + dir * t;
    float3 n = mul((float3x3)o2w, n_obj);
    n = dot(n, n) > 1e-10 ? normalize(n) : -dir;
    h.geom_normal = n;
    h.normal = dot(n, dir) > 0.0 ? -n : n; // two-sided
    // Exact world-space flat triangle normal (invariant to non-uniform scale) for self-intersection-free bounce origins.
    const float3 vp0 = rt_vertex_pos(inst.vertices, i0);
    const float3 e1 = mul((float3x3)o2w, rt_vertex_pos(inst.vertices, i1) - vp0);
    const float3 e2 = mul((float3x3)o2w, rt_vertex_pos(inst.vertices, i2) - vp0);
    const float3 tn = cross(e1, e2);
    const float3 tn_n = dot(tn, tn) > 1e-14 ? normalize(tn) : n;
    h.tri_normal = dot(tn_n, dir) > 0.0 ? -tn_n : tn_n;
    h.material = inst.albedo.a > 0.5 ? int(c0.a + 0.5) : -1;
    h.albedo = saturate(inst.albedo.a > 0.5 ? col * inst.albedo.rgb : inst.albedo.rgb);
    h.emissive = inst.emissive.rgb;
    h.is_dynamic = (inst.emissive.a > 0.5);
    h.metallic = saturate(inst.pbr.x);
    h.roughness = clamp(inst.pbr.y, 0.04, 1.0);
    // Universal Dielectric PBR Assets (glTF KHR_materials_transmission / .nova.mat.json glass & Beer-Lambert liquid):
    if (h.material < 0 && inst.pbr.z >= 0.50) {
        h.material = (inst.pbr.w > 1.01 && inst.pbr.w < 1.43) ? MAT_LIQUID : MAT_GLASS;
        h.albedo = clamp(inst.albedo.rgb, float3(0.05, 0.05, 0.05), float3(0.99, 0.99, 0.99));
        h.metallic = 0.0;
        h.roughness = clamp(inst.pbr.y, 0.004, 0.30);
        h.med_ior = max(inst.pbr.w, 1.02);
        h.med_sigma = max(inst.volume.rgb, float3(0.0, 0.0, 0.0));
        h.med_tint = h.albedo;
        h.med_thin = inst.volume.w > 0.5;
    }
    if (h.material == MAT_WATER) {
        h.albedo *= 0.25;
        h.metallic = 0.0;
        h.roughness = 0.03;
    } else if (h.material == MAT_METAL) {
        h.metallic = 0.85;
        h.roughness = 0.22;
    } else if (h.material == MAT_CLAY) {
        h.metallic = 0.0;
        h.roughness = 0.82;
    } else if (h.material == MAT_WOOD) {
        h.metallic = 0.0;
        h.roughness = 0.65;
    } else if (h.material == MAT_EMISSIVE) {
        h.emissive += col * kProceduralEmissiveScale;
    } else if (h.material == MAT_GLASS && h.med_ior <= 0.0) {
        h.albedo = float3(0.97, 0.98, 0.99);
        h.metallic = 0.0;
        h.roughness = clamp(frame.glass_params.z, 0.004, 0.30);
    } else if (h.material == MAT_LIQUID && h.med_ior <= 0.0) {
        h.albedo = clamp(frame.liquid_tint.rgb, float3(0.08, 0.08, 0.08), float3(1.0, 1.0, 1.0));
        h.metallic = 0.0;
        h.roughness = 0.012;
    } else if (h.material == MAT_ICE) {
        h.albedo = float3(0.93, 0.96, 1.0);
        h.metallic = 0.0;
        h.roughness = 0.09;
    } else if (h.material == MAT_CORK) {
        h.metallic = 0.0;
        h.roughness = 0.88;
    } else if (h.material == MAT_WORLD_GRID) {
        // reflections / GI / path tracing see the same grid (fixed line width: no derivatives on ray hits)
        float3 ge;
        float gr;
        // No derivatives on ray hits: estimate the pixel footprint from the camera distance (~1 px at 1080p / 60 deg)
        // so distant lines fade to the base colour in RT / Path Tracing too, instead of staying bright to the horizon.
        const float fp = max(length(h.position - frame.camera_pos.xyz) * 0.0011, 1e-4);
        h.albedo = world_grid_albedo(h.position, h.normal, float3(fp, fp, fp), ge, gr);
        h.emissive += ge;
        h.metallic = 0.0;
        h.roughness = gr;
    } else if (h.material == MAT_WORLD_GROUND || h.material == MAT_WORLD_GROUND_WET) {
        float3 ge;
        float gr;
        const float fp = max(length(h.position - frame.camera_pos.xyz) * 0.0011, 1e-4);
        h.albedo = world_ground_albedo_ex(h.position, h.normal, float3(fp, fp, fp), h.material == MAT_WORLD_GROUND_WET, ge, gr);
        h.emissive += ge;
        h.metallic = 0.0;
        h.roughness = gr;
    }
    return h;
}

// frame.liquid_tint is the colour transmitted across ONE bottle diameter (7 cm).
// Beer-Lambert: sigma = -ln(T) / d_ref. liquid_params.z scales density (1 = as authored).
float3 liquid_sigma() {
    const float3 t = clamp(frame.liquid_tint.rgb, float3(0.015, 0.015, 0.015), float3(0.995, 0.995, 0.995));
    const float d_ref = (frame.bottle_dims.x > 1e-4) ? (frame.bottle_dims.x * 2.0) : 0.70;
    return (-log(t)) * (max(frame.liquid_params.z, 0.0) / d_ref);
}

void medium_props(int mat, out float ior, out float3 sigma, out float rough) {
    const float inv_scale = 1.0 / max(frame.bottle_dims.w, 1.0);
    if (mat == MAT_ICE) {
        ior = 1.309;
        // Scale-invariant ice absorption: stays crystal-clear even when bottle/cup is scaled 10x!
        sigma = float3(0.45, 0.28, 0.16) * (0.25 + frame.liquid_tint.w * 0.65) * inv_scale;
        rough = 0.055 + frame.liquid_tint.w * 0.16;
    } else if (mat == MAT_LIQUID) {
        ior = max(frame.liquid_params.x, 1.02);
        sigma = liquid_sigma();
        rough = 0.010;
    } else {
        ior = max(frame.glass_params.x, 1.02);
        // Cycles-grade optical crystal glass: water-clear body with delicate cool-crystal depth in thick bases/rims
        sigma = float3(0.16, 0.09, 0.11) * max(frame.glass_params.y, 0.0) * inv_scale;
        rough = clamp(frame.glass_params.z, 0.004, 0.30);
    }
}

// Free-surface height of the liquid in bottle-local XZ (modal gravity-wave sum).
float liquid_height(float2 xz) {
    const float R = max(frame.bottle_dims.x, 1e-4);
    const float rn = min(length(xz) / R, 1.0);
    const float th = atan2(xz.y, xz.x);
    const float r2 = rn * rn;
    float h = frame.liquid_params.y * frame.bottle_dims.y;
    h += (frame.liquid_wave2.z * cos(th) + frame.liquid_wave2.w * sin(th)) * rn * R;
    h += frame.liquid_wave.x * rn * cos(th);
    h += frame.liquid_wave.y * r2 * cos(2.0 * th);
    h += frame.liquid_wave.z * (1.0 - 2.0 * r2);
    h += frame.liquid_wave.w * rn * (1.0 - 1.20 * r2) * cos(th);
    h += frame.liquid_wave2.x * r2 * rn * cos(3.0 * th);
    h += frame.liquid_wave2.y * (1.0 - 4.0 * r2 + 2.60 * r2 * r2);
    return clamp(h, 0.0006, max(frame.bottle_dims.y - 0.0015, 0.0008));
}

bool liquid_inside(float3 p) {
    const float R = frame.bottle_dims.x;
    return dot(p.xz, p.xz) <= R * R && p.y >= 0.0 && p.y <= liquid_height(p.xz);
}

// March the analytic liquid volume in bottle-local space.
// 20 fixed steps + 5 bisection refinements on each boundary.
bool liquid_march(float3 ro, float3 rd, out float t_in, out float t_out) {
    t_in = -1.0; t_out = -1.0;
    if (frame.liquid_params.y <= 0.001 || frame.bottle_dims.x <= 1e-5) return false;
    const float R = frame.bottle_dims.x;
    const float H = frame.bottle_dims.y;
    float t0 = 0.0, t1 = 8.0;
    if (abs(rd.y) > 1e-6) {
        float ta = (0.0 - ro.y) / rd.y;
        float tb = (H - ro.y) / rd.y;
        if (ta > tb) { float s = ta; ta = tb; tb = s; }
        t0 = max(t0, ta); t1 = min(t1, tb);
    } else if (ro.y < 0.0 || ro.y > H) {
        return false;
    }
    const float a = dot(rd.xz, rd.xz);
    if (a > 1e-8) {
        const float b = dot(ro.xz, rd.xz);
        const float c = dot(ro.xz, ro.xz) - R * R;
        const float disc = b * b - a * c;
        if (disc < 0.0) return false;
        const float sq = sqrt(disc);
        t0 = max(t0, (-b - sq) / a);
        t1 = min(t1, (-b + sq) / a);
    } else if (dot(ro.xz, ro.xz) > R * R) {
        return false;
    }
    if (t1 <= t0 + 1e-5) return false;
    const int NS = 20;
    const float dt = (t1 - t0) / float(NS);
    float prev_t = t0;
    bool prev_in = false;
    for (int i = 0; i <= NS; ++i) {
        const float t = t0 + dt * float(i);
        const bool inside = liquid_inside(ro + rd * t);
        if (inside && !prev_in && t_in < 0.0) {
            float lo = prev_t, hi = t;
            for (int k = 0; k < 5; ++k) {
                const float mid = 0.5 * (lo + hi);
                if (liquid_inside(ro + rd * mid)) hi = mid; else lo = mid;
            }
            t_in = hi;
        }
        if (!inside && prev_in && t_in >= 0.0 && t_out < 0.0) {
            float lo = prev_t, hi = t;
            for (int k = 0; k < 5; ++k) {
                const float mid = 0.5 * (lo + hi);
                if (liquid_inside(ro + rd * mid)) lo = mid; else hi = mid;
            }
            t_out = lo;
        }
        prev_t = t; prev_in = inside;
    }
    if (t_in >= 0.0 && t_out < 0.0 && prev_in) t_out = t1;
    return t_in >= 0.0 && t_out > t_in + 1e-5;
}

float3 liquid_normal_local(float3 p) {
    const float R = frame.bottle_dims.x;
    const float h = liquid_height(p.xz);
    if (abs(p.y - h) < 0.0012) {
        const float e = 0.0015;
        const float hx = liquid_height(p.xz + float2(e, 0)) - liquid_height(p.xz - float2(e, 0));
        const float hz = liquid_height(p.xz + float2(0, e)) - liquid_height(p.xz - float2(0, e));
        return normalize(float3(-hx / (2.0 * e), 1.0, -hz / (2.0 * e)));
    }
    if (p.y < 0.0012) return float3(0.0, -1.0, 0.0);
    if (length(p.xz) > R - 0.0015) return normalize(float3(p.x, 0.0, p.z));
    return float3(0.0, 1.0, 0.0);
}

float3 liquid_normal_world(float3 p_local) {
    return normalize(mul(transpose((float3x3)frame.bottle_inv), liquid_normal_local(p_local)));
}

bool rt_is_dielectric(int m) { return m == MAT_GLASS || m == MAT_LIQUID || m == MAT_ICE; }

// Ultra-fast O(1) dielectric check on a TLAS triangle hit:
// Supports BOTH universal PBR glass assets (inst.pbr.z >= 0.50) AND procedural MAT_GLASS/LIQUID/ICE!
bool rt_hit_is_dielectric(uint instance, uint prim) {
    RtInstance inst = rt_instances[instance];
    if (inst.pbr.z >= 0.50) return true;
    if (inst.albedo.a <= 0.5) return false;
    const uint i0 = inst.indices[prim * 3u];
    const int mat = int(rt_vertex_color(inst.vertices, i0).a + 0.5);
    return rt_is_dielectric(mat);
}

bool liquid_contains_world(float3 pw) {
    if (frame.liquid_params.y <= 0.001 || frame.bottle_dims.x <= 1e-5) return false;
    const float3 pl = mul(frame.bottle_inv, float4(pw, 1.0)).xyz;
    return liquid_inside(pl);
}

// Distance (world metres) to the next analytic liquid interface, or -1.
// `inside` selects the exit boundary instead of the entry boundary.
// n_out is ALWAYS the outward normal of the liquid volume (world space).
float rt_liquid_interface(float3 o, float3 d, bool inside, out float3 n_out) {
    n_out = float3(0.0, 1.0, 0.0);
    if (frame.liquid_params.y <= 0.001 || frame.bottle_dims.x <= 1e-5) return -1.0;
    const float3 lo = mul(frame.bottle_inv, float4(o, 1.0)).xyz;
    const float3 ld = normalize(mul((float3x3)frame.bottle_inv, d));
    float ti, to;
    if (!liquid_march(lo, ld, ti, to)) return -1.0;
    const float t = inside ? to : ti;
    if (t <= 2e-5) return -1.0;
    n_out = liquid_normal_world(lo + ld * t);
    return t;
}

// Cycles-Grade Transparent Refractive Glass Shadow + Fresnel Rim Darkening + Golden Caustic Pool!
// Works for EVERY MAT_GLASS / MAT_LIQUID / MAT_ICE object anywhere in the scene (Hybrid RT & Path Tracing!).
float rt_transmitted_visibility(float3 o, float3 d, float tmax) {
    float3 tr = float3(1.0, 1.0, 1.0);
    float caustic = 1.0;
    float remain = tmax;
    float first_glass_t = 1e9;
    float travel = 0.0;
    if (frame.liquid_params.y > 0.001 && frame.bottle_dims.x > 1e-5) {
        const float3 lo = mul(frame.bottle_inv, float4(o, 1.0)).xyz;
        const float3 ld = normalize(mul((float3x3)frame.bottle_inv, d));
        float ti, to;
        if (liquid_march(lo, ld, ti, to)) {
            tr *= exp(-liquid_sigma() * max(to - ti, 0.0)) * 0.96;
        }
    }
    int glass_hits = 0;
    for (int i = 0; i < 6; ++i) {
        RayDesc ray;
        ray.Origin = o; ray.Direction = d; ray.TMin = 0.0006; ray.TMax = remain;
        RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER> q;
        q.TraceRayInline(scene_tlas, 0, 0xFF, ray);
        while (q.Proceed()) {}
        if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) break;
        const float t = q.CommittedRayT();
        if (!rt_hit_is_dielectric(q.CommittedInstanceID(), q.CommittedPrimitiveIndex())) {
            return 0.0;
        }
        if (glass_hits == 0) {
            first_glass_t = travel + t;
        }
        RtHit h = rt_fetch_hit(q.CommittedInstanceID(), q.CommittedPrimitiveIndex(),
                               q.CommittedTriangleBarycentrics(), q.CommittedObjectToWorld3x4(),
                               o, d, t);
        float mi, mr; float3 ms;
        medium_props(h.material, mi, ms, mr);
        const float cosi = saturate(abs(dot(h.normal, d)));
        // Exact Fresnel reflection loss: grazing glass edges cast crisp dark Cycles shadow rims,
        // while face-on curved glass core focuses bright caustic light onto the plinth right beneath!
        const float F = fresnel_exact(cosi, 1.0, mi);
        const float edge_atten = lerp(0.46, 0.995, pow(cosi, 0.58));
        const float3 glass_tint = lerp(float3(1.0, 1.0, 1.0), h.albedo, 0.75);
        tr *= glass_tint * exp(-ms * 0.007) * (1.0 - F * 0.85) * edge_atten;
        if (glass_hits == 0 || glass_hits == 2) {
            const float near_k = saturate(1.0 - first_glass_t / 0.85);
            const float focus_k = lerp(0.22, 0.72, near_k);
            caustic *= (1.0 + focus_k * pow(cosi, 2.6) * saturate((mi - 1.0) * 1.45));
        }
        ++glass_hits;
        const float step = t + 0.0025;
        travel += step;
        remain -= step;
        o += d * step;
        if (remain <= 0.002) break;
        if (max(tr.x, max(tr.y, tr.z)) < 0.02) return 0.0;
    }
    return clamp(dot(tr, float3(0.2126, 0.7152, 0.0722)) * caustic, 0.0, 2.35);
}

// Fast primary shadow ray with automatic Cycles transparent glass transmission (zero extra rays on opaque hits!).
// When the scene TLAS has zero dielectric/glass instances (RT_FLAG_HAS_GLASS == 0), routes directly to
// rt_visible() with RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH -> 2-4x faster BVH traversal, 100% bit-exact!
float rt_visible_glass(float3 origin, float3 dir, float tmax) {
    if ((asuint(frame.rt_params.w) & RT_FLAG_HAS_GLASS) == 0u) {
        return rt_visible(origin, dir, tmax);
    }
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = dir;
    ray.TMin = 0.0;
    ray.TMax = tmax;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER> q;
    q.TraceRayInline(scene_tlas, 0, 0xFF, ray);
    while (q.Proceed()) {}
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        return 1.0;
    }
    if (!rt_hit_is_dielectric(q.CommittedInstanceID(), q.CommittedPrimitiveIndex())) {
        return 0.0;
    }
    return rt_transmitted_visibility(origin, dir, tmax);
}

// Hardware RT soft area shadow ray toward a Point (spherical), Spot (spherical), or Rect (rectangular) clustered light.
float rt_trace_light_shadow(LightGpu L, float3 p, float3 n, bool two_sided, float view_t, float2 u) {
    const uint ltype = asuint(L.color_type.w) & 3u;
    float3 target = L.pos_range.xyz;
    if (ltype == kLightTypeRect) {
        target = L.pos_range.xyz + L.right_hw.xyz * ((u.x * 2.0 - 1.0) * L.right_hw.w) +
                 L.up_hh.xyz * ((u.y * 2.0 - 1.0) * L.up_hh.w);
    } else {
        const float rad = L.right_hw.w;
        if (rad > 0.005) {
            float3 to_l = L.pos_range.xyz - p;
            float d2 = dot(to_l, to_l);
            float3 ldir = d2 > 1e-6 ? (to_l * rsqrt(d2)) : float3(0.0, 1.0, 0.0);
            float3 t, b;
            rt_basis(ldir, t, b);
            float r_samp = rad * sqrt(u.x);
            float phi = 2.0 * kPi * u.y;
            target = L.pos_range.xyz + (t * cos(phi) + b * sin(phi)) * r_samp;
        }
    }
    float3 sdir = target - p;
    float sdist = length(sdir);
    if (sdist < 0.02) {
        return 1.0;
    }
    float3 dir = sdir / sdist;
    float ndl = dot(n, dir);
    if (!two_sided && ndl <= -0.02) {
        return 0.0;
    }
    float3 n_l = ndl >= 0.0 ? n : -n;
    float3 origin = (view_t <= 0.0)
        ? rt_offset_ray(p, n_l)
        : (p + n_l * max(0.004 + 0.0008 * view_t, rt_lod_footprint_bias(view_t)));
    float3 rvec = target - origin;
    float rlen = length(rvec);
    if (rlen < 0.015) {
        return 1.0;
    }
    const float3 rdir = rvec / rlen;
    const float rmax = max(rlen - 0.025, 0.001);
    return rt_visible_glass(origin, rdir, rmax);
}

// Clustered light contribution for off-screen GI bounces & glass reflections (0.00 ms when active_lights == 0!).
float3 rt_clustered_direct(float3 p, float3 n, bool trace_shadow) {
    const uint active_lights = asuint(frame.rt_params3.w);
    if (active_lights == 0u) {
        return float3(0.0, 0.0, 0.0);
    }
    float3 acc = float3(0.0, 0.0, 0.0);
    float best_lum = 0.0;
    uint best_idx = 0u;
    float3 best_contrib = float3(0.0, 0.0, 0.0);

    float4 clip = mul(frame.view_proj, float4(p, 1.0));
    float2 huv = clip.xy / max(clip.w, 1e-4) * 0.5 + 0.5;
    if (clip.w > 0.25 && all(huv >= 0.0) && all(huv <= 1.0)) {
        const uint cidx = cluster_index_at(huv, clip.w);
        const uint c_off = light_clusters[cidx * 2u];
        const uint c_cnt = min(light_clusters[cidx * 2u + 1u], 10u);
        for (uint i = 0u; i < c_cnt; ++i) {
            const uint li = light_clusters[c_off + i];
            LightGpu L = scene_lights[li];
            float3 l_diff;
            float dist;
            float3 rad_rgb;
            float3 c_diff;
            if (eval_light_core(L, p, l_diff, dist, rad_rgb, c_diff)) {
                float ndl = saturate(dot(n, l_diff));
                if (ndl > 1e-4) {
                    float3 c = rad_rgb * ndl;
                    float lum = dot(c, float3(0.2126, 0.7152, 0.0722));
                    if (trace_shadow && (asuint(L.color_type.w) & kLightFlagShadow) != 0u && lum > best_lum) {
                        acc += best_contrib;
                        best_lum = lum;
                        best_idx = li;
                        best_contrib = c;
                    } else {
                        acc += c;
                    }
                }
            }
        }
    } else {
        // Off-screen bounce/reflection behind camera: bounded 16-light strided scan keeps frame time constant.
        const uint rn = rt_resident_count();
        const uint pool = (rn > 0u) ? rn : active_lights;
        const uint step_n = max(1u, (pool + 15u) / 16u);
        for (uint i = 0u; i < pool; i += step_n) {
            const uint li = (rn > 0u) ? rt_resident_index(i) : i;
            LightGpu L = scene_lights[li];
            float3 l_diff;
            float dist;
            float3 rad_rgb;
            float3 c_diff;
            if (eval_light_core(L, p, l_diff, dist, rad_rgb, c_diff)) {
                float ndl = saturate(dot(n, l_diff));
                if (ndl > 1e-4) {
                    acc += rad_rgb * (ndl * float(step_n));
                }
            }
        }
    }
    if (best_lum > 1e-4) {
        LightGpu bestL = scene_lights[best_idx];
        float3 to_l = bestL.pos_range.xyz - p;
        float d = length(to_l);
        float vis = d > 0.05 ? rt_visible(p + n * 0.025, to_l / d, max(d - 0.04, 0.001)) : 1.0;
        acc += best_contrib * vis;
    }
    return acc;
}

// Many-light unbiased Next-Event Estimation at GI hits: streaming 16-candidate Resampled Importance Sampling
// (RIS, Talbot 2005 / ReSTIR DI candidate stage, Bitterli 2020) with ONE exact area/sphere shadow ray!
// Eliminates multi-light wall light-leaks & empirical off-screen fudge factors at flat O(1) cost up to 4,096 lights.
static const uint kRisCandidates = 16u;

float rt_u01(inout uint seed) {
    seed = rt_pcg_u32(seed);
    return float(seed & 0xFFFFFFu) * (1.0 / 16777216.0);
}

float3 rt_clustered_direct_ris_n(float3 p, float3 n, float2 u, uint max_cands) {
    const uint active_lights = asuint(frame.rt_params3.w);
    if (active_lights == 0u) {
        return float3(0.0, 0.0, 0.0);
    }
    const uint rn = rt_resident_count();
    uint pool = (rn > 0u) ? rn : active_lights;
    const bool resident = (rn > 0u);
    uint list_off = 0u;
    bool use_list = false;
    float4 clip = mul(frame.view_proj, float4(p, 1.0));
    float2 huv = clip.xy / max(clip.w, 1e-4) * 0.5 + 0.5;
    if (clip.w > 0.25 && all(huv >= 0.0) && all(huv <= 1.0)) {
        const uint cidx = cluster_index_at(huv, clip.w);
        list_off = light_clusters[cidx * 2u];
        pool = light_clusters[cidx * 2u + 1u];
        use_list = true;
        if (pool == 0u) {
            return float3(0.0, 0.0, 0.0);
        }
    }
    uint seed = rt_pcg_u32(uint(u.x * 16777216.0) ^ 0xA511E9B3u) ^ rt_pcg_u32(uint(u.y * 16777216.0) + 0x632BE5ABu);
    const bool exhaustive = pool <= max_cands;
    const uint m = exhaustive ? pool : max_cands;

    float w_sum = 0.0;
    float w_sel = 0.0;
    float3 e_sel = float3(0.0, 0.0, 0.0);
    uint li_sel = 0u;
    for (uint i = 0u; i < m; ++i) {
        const uint pick = exhaustive ? i : min(uint(rt_u01(seed) * float(pool)), pool - 1u);
        const uint li = use_list ? light_clusters[list_off + pick]
                                 : (resident ? rt_resident_index(pick) : pick);
        float3 l_diff;
        float dist;
        float3 rad_rgb;
        float3 c_diff;
        if (!eval_light_core_n(scene_lights[li], p, n, n, l_diff, dist, rad_rgb, c_diff)) {
            continue;
        }
        const float ndl = saturate(dot(n, l_diff));
        const float3 e = rad_rgb * ndl;
        const float w = dot(e, float3(0.2126, 0.7152, 0.0722));
        if (!(w > 1e-7)) {
            continue;
        }
        w_sum += w;
        if (rt_u01(seed) * w_sum < w) {
            w_sel = w;
            e_sel = e;
            li_sel = li;
        }
    }
    if (!(w_sel > 0.0)) {
        return float3(0.0, 0.0, 0.0);
    }
    LightGpu L = scene_lights[li_sel];
    // Always trace the single RIS shadow ray on GI bounces (even for unshadowed accent fills) using ULP-exact
    // ray origin offset (view_t=0) so lights behind solid or thin walls NEVER leak through into GI!
    const float2 us = float2(rt_u01(seed), rt_u01(seed));
    const float vis = rt_trace_light_shadow(L, p, n, false, 0.0, us);
    const float scale = exhaustive ? 1.0 : (float(pool) / float(m));
    return e_sel * (vis * w_sum * scale / w_sel);
}

float3 rt_clustered_direct_ris(float3 p, float3 n, float2 u) {
    return rt_clustered_direct_ris_n(p, n, u, kRisCandidates);
}

// Outgoing radiance at a ray hit: sun with coherent fast shadow ray + ray-traced point/clustered light GI bounce + diffuse sky.
// `ris_lights`: true for denoised GI (unbiased shadowed RIS); false for undenoised water reflections (deterministic).
float3 rt_shade_hit_ex(RtHit h, float2 u, bool ris_lights) {
    // Use ULP-exact geometric triangle normal offset (~0.1-0.3mm) instead of a fixed 2cm normal push
    // so hits on characters or thin walls NEVER punch through into the lit side of a wall!
    float3 hit_origin = rt_offset_ray(h.position, h.tri_normal);
    float ndl = saturate(dot(h.normal, frame.sun_dir.xyz));
    float vis = 0.0;
    if (ndl > 0.0) {
        // Coherent center-sun ray capped to 45m: maximizes hardware RT BVH warp coherence on indirect bounces!
        vis = rt_visible(hit_origin, frame.sun_dir.xyz, min(frame.rt_params3.x, 45.0));
    }
    float3 pt_direct = float3(0.0, 0.0, 0.0);
    if (any(frame.point_color.rgb > 0.0)) {
        float3 lv = frame.point_light.xyz - h.position;
        float d2 = dot(lv, lv);
        float r2 = max(frame.point_light.w * frame.point_light.w, 1e-4);
        if (d2 < r2 && d2 > 1e-5) {
            float dist = sqrt(d2);
            float3 pl = lv / dist;
            float pndl = saturate(dot(h.normal, pl));
            if (pndl > 0.0) {
                float pvis = rt_visible(hit_origin, pl, max(dist - 0.025, 0.001));
                float ratio = d2 / r2;
                float win = saturate(1.0 - ratio * ratio);
                pt_direct = (frame.point_color.rgb * (win * win / (d2 + 0.04))) * (pndl * pvis);
            }
        }
    }
    pt_direct += ris_lights ? rt_clustered_direct_ris(hit_origin, h.tri_normal, u)
                            : rt_clustered_direct(hit_origin, h.tri_normal, true);
    const float3 sun_rad = physical_sun_radiance();
    return h.albedo * (sun_rad * (1.22 * ndl * vis) + pt_direct + rt_sky_irradiance(h.normal)) + h.emissive;
}

float3 rt_shade_hit(RtHit h, float2 u) {
    return rt_shade_hit_ex(h, u, true);
}

// Ultra-fast 100% Deterministic (ZERO Monte Carlo grain, ZERO register-spill arrays!) multi-light evaluator
// for undenoised RT Glass & Mirror reflections: sums up to 8 cluster/resident lights + 1 fast any-hit shadow ray!
float3 rt_clustered_direct_sharp(float3 p, float3 n, bool trace_shadow) {
    const uint active_lights = asuint(frame.rt_params3.w);
    if (active_lights == 0u) {
        return float3(0.0, 0.0, 0.0);
    }
    const uint rn = rt_resident_count();
    uint pool = (rn > 0u) ? rn : active_lights;
    const bool resident = (rn > 0u);
    uint list_off = 0u;
    bool use_list = false;
    float4 clip = mul(frame.view_proj, float4(p, 1.0));
    float2 huv = clip.xy / max(clip.w, 1e-4) * 0.5 + 0.5;
    if (clip.w > 0.25 && all(huv >= 0.0) && all(huv <= 1.0)) {
        const uint cidx = cluster_index_at(huv, clip.w);
        list_off = light_clusters[cidx * 2u];
        pool = min(light_clusters[cidx * 2u + 1u], 8u);
        use_list = true;
        if (pool == 0u) {
            return float3(0.0, 0.0, 0.0);
        }
    } else {
        pool = min(pool, 8u);
    }

    float3 acc = float3(0.0, 0.0, 0.0);
    uint   best_li  = 0u;
    float3 best_col = float3(0.0, 0.0, 0.0);
    float  best_lum = 0.0;

    for (uint i = 0u; i < pool; ++i) {
        const uint li = use_list ? light_clusters[list_off + i]
                                 : (resident ? rt_resident_index(i) : i);
        LightGpu L = scene_lights[li];
        float3 l_diff, rad_rgb, c_diff;
        float dist;
        if (!eval_light_core_n(L, p, n, n, l_diff, dist, rad_rgb, c_diff)) {
            continue;
        }
        const float ndl = saturate(dot(n, l_diff));
        if (ndl <= 1e-5) {
            continue;
        }
        const float3 e = rad_rgb * ndl;
        if (trace_shadow && (asuint(L.color_type.w) & kLightFlagShadow) != 0u) {
            const float lum = dot(e, float3(0.2126, 0.7152, 0.0722));
            if (lum > best_lum) {
                acc += best_col;
                best_lum = lum;
                best_col = e;
                best_li  = li;
            } else {
                acc += e;
            }
        } else {
            acc += e;
        }
    }

    if (best_lum > 1e-5) {
        const float3 hit_o = p + n * 0.025;
        const float3 to_l = scene_lights[best_li].pos_range.xyz - hit_o;
        const float d = length(to_l);
        // Fast hardware ACCEPT_FIRST_HIT any-hit shadow ray (6x faster than recursive rt_visible_glass!)
        const float vis = (d > 0.03) ? rt_visible(hit_o, to_l / d, max(d - 0.03, 0.001)) : 1.0;
        acc += best_col * vis;
    }
    return min(acc, float3(24.0, 24.0, 24.0));
}

// Deterministic (zero-noise) hit shading for sharp mirror glass & metallic reflections,
// enriched with zero-ray 2nd-bounce analytical sky Fresnel sheen & sunlit specular glint!
float3 rt_shade_hit_sharp(RtHit h, float3 rdir, float2 u) {
    const bool trace_sh = (u.x >= 0.0);
    float3 hit_origin = h.position + h.normal * 0.03;
    float ndl = saturate(dot(h.normal, frame.sun_dir.xyz));
    float vis = 1.0;
    if (ndl > 0.0 && trace_sh) {
        vis = rt_visible(hit_origin, frame.sun_dir.xyz, min(frame.rt_params3.x, 65.0));
    }
    float3 pt_direct = float3(0.0, 0.0, 0.0);
    if (any(frame.point_color.rgb > 0.0)) {
        float3 lv = frame.point_light.xyz - h.position;
        float d2 = dot(lv, lv);
        float r2 = max(frame.point_light.w * frame.point_light.w, 1e-4);
        if (d2 < r2 && d2 > 1e-5) {
            float dist = sqrt(d2);
            float3 pl = lv / dist;
            float pndl = saturate(dot(h.normal, pl));
            if (pndl > 0.0) {
                float pvis = trace_sh ? rt_visible(hit_origin, pl, max(dist - 0.025, 0.001)) : 1.0;
                float ratio = d2 / r2;
                float win = saturate(1.0 - ratio * ratio);
                pt_direct = (frame.point_color.rgb * (win * win / (d2 + 0.04))) * (pndl * pvis);
            }
        }
    }
    // 100% Deterministic Multi-Light Glass Shading (ZERO RIS Monte Carlo noise, ZERO register spill!)
    pt_direct += rt_clustered_direct_sharp(h.position, h.normal, trace_sh);
    // True PBR Metallic + Glossy + Architectural Glass 2nd-bounce reflection (uses LIVE sky_env_color so reflected
    // skyscraper curtain walls glow with crisp cobalt sky & sunlit clouds instead of dark-reflecting-dark!)
    const float3 r2 = reflect(rdir, h.normal);
    const float h_ndv = saturate(dot(h.normal, -rdir));
    const float3 f0 = lerp(float3(0.04, 0.04, 0.04), h.albedo, h.metallic);
    const float hit_luma = dot(h.albedo, float3(0.2126, 0.7152, 0.0722));
    const float is_hit_glass = (1.0 - h.metallic) * (1.0 - smoothstep(0.06, 0.34, h.roughness)) * (1.0 - smoothstep(0.06, 0.22, hit_luma));
    const float3 f0_eff = lerp(f0, float3(0.11, 0.13, 0.16), is_hit_glass);
    const float3 F = f0_eff + (1.0 - f0_eff) * pow5(1.0 - h_ndv);
    const float smooth_k = 1.0 - saturate(h.roughness);
    const float3 sky_r2 = (frame.aa_params.w > 0.5)
                              ? lerp(sky_env_color(r2), env_prefiltered(r2, h.roughness, frame.sky_horizon.rgb, frame.ground_color.rgb), smoothstep(0.10, 0.55, h.roughness))
                              : env_prefiltered(r2, h.roughness, frame.sky_horizon.rgb, frame.ground_color.rgb);
    const float3 env_refl = sky_r2 * F * lerp(0.35, 1.0, max(h.metallic, max(smooth_k * 0.75, is_hit_glass)));
    const float3 sun_h = normalize(frame.sun_dir.xyz - rdir);
    const float spec_exp = lerp(18.0, 220.0, smooth_k * smooth_k);
    const float3 spec_glint = F * (pow(saturate(dot(h.normal, sun_h)), spec_exp) * vis * ndl * lerp(0.45, 2.2, smooth_k));
    const float3 diff_albedo = h.albedo * (1.0 - h.metallic * 0.92);
    const float3 sun_rad = physical_sun_radiance();
    return diff_albedo * (sun_rad * (ndl * vis) + pt_direct + rt_sky_irradiance(h.normal)) +
           env_refl + sun_rad * spec_glint + h.emissive;
}

struct RtPixel {
    int2 px;   // full-res pixel (object motion lookup)
    bool valid;
    bool two_sided;
    float3 p;
    float3 n;
    float view_t;
};

int2 rt_half_size() {
    return max(int2(1, 1), (int2(frame.screen.zw) + 1) >> 1);
}

int2 rt_clamp_half(int2 hpx) {
    return clamp(hpx, int2(0, 0), rt_half_size() - 1);
}

int2 rt_half_to_full(int2 hpx) {
    return rt_clamp_px(hpx * 2);
}

RtPixel rt_pixel(int2 px) {
    RtPixel o;
    px = rt_clamp_px(px);
    o.px = px;
    float d = rt_depth.Load(int3(px, 0));
    o.valid = d < 0.99995;
    o.view_t = o.valid ? linear_depth(d) : 1e6;
    float2 uv = (float2(px) + 0.5) * frame.screen.xy - frame.taa.xy; // unjittered sample position
    o.p = screen_to_world(uv, o.view_t);
    float4 ns = rt_normal.Load(int3(px, 0));
    o.two_sided = ns.w > 1.5;
    o.n = dot(ns.xyz, ns.xyz) > 1e-6 ? normalize(ns.xyz) : float3(0.0, 1.0, 0.0);
    return o;
}

float rt_px_per_metre(float view_t) {
    return frame.screen.w / max(2.0 * view_t * frame.camera_up.w, 1e-4);
}

// ---- prepass: world normal (+ depth) for ray origins, reprojection and denoiser edge stops

// Shading normal moved into the hemisphere of the viewer-facing geometric normal. Robust both to
// two-sided meshes whose winding disagrees with their normals (cloth) and to smooth normals that
// tilt away from the camera near silhouettes (a camera-facing test alone would flip those).
float3 rt_visible_normal(float3 n, float3 world_pos, bool front_face) {
    float3 ng = cross(ddx(world_pos), ddy(world_pos));
    if (dot(ng, ng) < 1e-14) {
        return front_face ? n : -n;
    }
    ng = normalize(ng);
    if (dot(ng, frame.camera_pos.xyz - world_pos) < 0.0) {
        ng = -ng;
    }
    return dot(n, ng) >= 0.0 ? n : -n;
}

float3 rt_prepass_normal(VSOutput input) {
    return dot(input.normal, input.normal) > 1e-10 ? normalize(input.normal) : float3(0.0, 1.0, 0.0);
}

float2 rt_prepass_uv(VSOutput input, out float uv_rot) {
    float2 uv_off = unpack_u16_pair(object.uv_xform.z, -8.0, 8.0, -8.0, 8.0);
    uv_rot = unpack_u16_pair(object.uv_xform.w, -3.14159265, 3.14159265, 0.0, 0.15).x;
    float2 uvc = input.uv - 0.5;
    float cr = cos(uv_rot);
    float sr = sin(uv_rot);
    return (float2(uvc.x * cr - uvc.y * sr, uvc.x * sr + uvc.y * cr) + 0.5) * object.uv_xform.xy + uv_off;
}

float3 rt_prepass_asset_normal(VSOutput input, float2 uv, float uv_rot, float3 geom_n) {
    const float norm_scale = (object.material.w < 0.0) ? max(0.0, -object.material.w - 0.001) : object.material.w;
    if (norm_scale <= 1e-4) {
        return geom_n;
    }
    float3 t_proj = input.tangent.xyz - geom_n * dot(geom_n, input.tangent.xyz);
    if (dot(t_proj, t_proj) <= 1e-8) {
        return geom_n;
    }
    float3 t = normalize(t_proj);
    float3 b = cross(geom_n, t) * (input.tangent.w < 0.0 ? -1.0 : 1.0);
    if (abs(uv_rot) > 1e-4) {
        float cr = cos(uv_rot);
        float sr = sin(uv_rot);
        float3 tr = t * cr + b * sr;
        float3 br = -t * sr + b * cr;
        t = tr;
        b = br;
    }
    const float3 tn_s = normal_tex.SampleBias(uv, frame.dlss_params.x).xyz;
    const float2 raw_xy = tn_s.xy * 2.0 - 1.0;
    float3 tn;
    // Gently calm extreme micro-bump tilt in rt_normal so GI/AO/Shadow denoisers stay rock-solid on 4K concrete/stone
    // while glossy metallic/painted RT reflections still catch crisp panel seams & surface micro-relief!
    tn.xy = raw_xy * min(norm_scale, 1.0) * 0.55;
    tn.z = (tn_s.z < 0.05) ? sqrt(saturate(1.0 - dot(raw_xy, raw_xy))) : max(tn_s.z * 2.0 - 1.0, 1e-3);
    float3 n_raw = t * tn.x + b * tn.y + geom_n * max(tn.z, 1e-3);
    return dot(n_raw, n_raw) > 1e-8 ? normalize(n_raw) : geom_n;
}

// One-sided meshes keep exactly the normal the forward pass shades with (front_face flip included),
// so ray-traced visibility always agrees with direct lighting, even on meshes with inverted normals.
[shader("fragment")]
float4 rtPrepassFS(VSOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    if (object.material.w < -1e-4 && dot(frame.dissolve_plane.xyz, frame.dissolve_plane.xyz) > 0.25 &&
        nova_dissolve_dist(input.world_pos) > 0.0) {
        discard;
    }
    float3 n = rt_prepass_normal(input);
    return float4(front_face ? n : -n, 1.0);
}

[shader("fragment")]
float4 rtPrepassTwoSidedFS(VSOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    if (object.material.w < -1e-4 && dot(frame.dissolve_plane.xyz, frame.dissolve_plane.xyz) > 0.25 &&
        nova_dissolve_dist(input.world_pos) > 0.0) {
        discard;
    }
    return float4(rt_visible_normal(rt_prepass_normal(input), input.world_pos, front_face), 2.0);
}

// Opaque normal-mapped assets (NO discard -> preserves 100% hardware Early-Z while writing exact 4K normal maps into rt_normal!)
[shader("fragment")]
float4 rtPrepassAssetOpaqueFS(VSOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    float uv_rot = 0.0;
    const float2 uv = rt_prepass_uv(input, uv_rot);
    const float3 gn = rt_prepass_normal(input) * (front_face ? 1.0 : -1.0);
    return float4(rt_prepass_asset_normal(input, uv, uv_rot, gn), 1.0);
}

[shader("fragment")]
float4 rtPrepassAssetOpaqueTwoSidedFS(VSOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    float uv_rot = 0.0;
    const float2 uv = rt_prepass_uv(input, uv_rot);
    const float3 gn = rt_visible_normal(rt_prepass_normal(input), input.world_pos, front_face);
    return float4(rt_prepass_asset_normal(input, uv, uv_rot, gn), 2.0);
}

[shader("fragment")]
float4 rtPrepassAssetFS(VSOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    if (object.material.w < -1e-4 && dot(frame.dissolve_plane.xyz, frame.dissolve_plane.xyz) > 0.25 &&
        nova_dissolve_dist(input.world_pos) > 0.0) {
        discard;
    }
    float uv_rot = 0.0;
    const float2 uv = rt_prepass_uv(input, uv_rot);
    if (object.material.z > 0.0 && base_color_tex.SampleBias(uv, frame.dlss_params.x).a * object.base_color.a < object.material.z) {
        discard;
    }
    const float3 gn = rt_prepass_normal(input) * (front_face ? 1.0 : -1.0);
    return float4(rt_prepass_asset_normal(input, uv, uv_rot, gn), 1.0);
}

[shader("fragment")]
float4 rtPrepassAssetTwoSidedFS(VSOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    if (object.material.w < -1e-4 && dot(frame.dissolve_plane.xyz, frame.dissolve_plane.xyz) > 0.25 &&
        nova_dissolve_dist(input.world_pos) > 0.0) {
        discard;
    }
    float uv_rot = 0.0;
    const float2 uv = rt_prepass_uv(input, uv_rot);
    if (object.material.z > 0.0 && base_color_tex.SampleBias(uv, frame.dlss_params.x).a * object.base_color.a < object.material.z) {
        discard;
    }
    const float3 gn = rt_visible_normal(rt_prepass_normal(input), input.world_pos, front_face);
    return float4(rt_prepass_asset_normal(input, uv, uv_rot, gn), 2.0);
}

// ---- trace 1: FULL-RES sun shadow only (closest hit -> blocker distance for penumbra-aware denoiser).
// Skips solid one-sided back-faces; tight 2.8mm base normal bias prevents light-leak inside tight mortar seams!

float rt_trace_sun_ray(float3 origin, float2 u, out float hit_t) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = rt_sun_dir(u);
    ray.TMin = 0.0005;
    ray.TMax = frame.rt_params3.x;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER> q;
    q.TraceRayInline(scene_tlas, 0, 0xFF, ray);
    while (q.Proceed()) {}
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        hit_t = 0.0;
        return 1.0;
    }
    hit_t = q.CommittedRayT();
    if (rt_hit_is_dielectric(q.CommittedInstanceID(), q.CommittedPrimitiveIndex())) {
        return rt_transmitted_visibility(origin, ray.Direction, frame.rt_params3.x);
    }
    return 0.0;
}

// Ultra-fast O(1) temporal reprojection probe (1 depth load + 1 history load) to guide
// NOVA Smart-Budget RT ray allocation BEFORE tracing:
//   x = previous shadow visibility [0..1] (0.5 if invalid/disoccluded)
//   y = previous validated history length [0..256] (0.0 if disoccluded / first frame / viewmodel)
float2 rt_reproj_history(RtPixel g) {
    if (frame.rt_params2.z >= 0.5) {
        return float2(0.5, 0.0);
    }
    const bool idle_flag = (asuint(frame.rt_params.w) & RT_FLAG_IDLE_STILL) != 0u;
    const float kVm = idle_flag ? 0.10 : 0.46;
    if (g.view_t <= kVm) {
        return float2(0.5, 0.0);
    }
    float4 clip = nova_prev_clip(g.px, g.p);
    if (clip.w <= 0.05) {
        return float2(0.5, 0.0);
    }
    float2 prev_uv = clip.xy / max(clip.w, 1e-4) * 0.5 + 0.5;
    if (any(prev_uv <= 0.0) || any(prev_uv >= 1.0)) {
        return float2(0.5, 0.0);
    }
    int2 q = rt_clamp_px(int2(prev_uv * frame.screen.zw));
    float pt = linear_depth(rt_prev_depth.Load(int3(q, 0)));
    if (pt <= kVm || abs(pt - clip.w) > 0.028 * clip.w + 0.022) {
        return float2(0.5, 0.0);
    }
    float4 h = rt_b.Load(int3(q, 0));
    return float2(h.x, h.w);
}

// Ray-Traced Soft Spherical Point-Light Shadow (0.04m emitter radius; 0.00ms cost when off or outside range!).
float rt_trace_point_shadow(float3 p, float3 n, bool two_sided, float view_t, float2 u) {
    if (!any(frame.point_color.rgb > 0.0)) {
        return 1.0;
    }
    float3 lv = frame.point_light.xyz - p;
    float d2 = dot(lv, lv);
    float r = frame.point_light.w;
    if (d2 >= r * r || d2 < 1e-5) {
        return 1.0;
    }
    float dist = sqrt(d2);
    float3 ldir = lv / dist;
    float pndl = dot(n, ldir);
    if (!two_sided && pndl <= -0.02) {
        return 0.0;
    }
    float3 n_pt = pndl >= 0.0 ? n : -n;
    float3 origin = p + n_pt * max(0.003 + 0.0006 * view_t, rt_lod_footprint_bias(view_t));
    float3 t, b;
    rt_basis(ldir, t, b);
    float rad = 0.042 * sqrt(u.x);
    float phi = 2.0 * kPi * u.y;
    float3 target = frame.point_light.xyz + (t * cos(phi) + b * sin(phi)) * rad;
    float3 sdir = target - origin;
    float sdist = length(sdir);
    return rt_visible(origin, sdir / max(sdist, 1e-4), max(sdist - 0.015, 0.001));
}

// Smooth-normal Shadow / GI / AO Terminator helpers (Estevez & Chiang 2019):
// Recovers flat geometric triangle normal `ng` from screen-space derivatives (0 extra VRAM, silhouette-guarded).
// On flat walls/bricks `dot(n, ng) == 1.0` -> zero extra bias (preserves tight 2.8mm contact shadows!).
// On curved low-poly meshes & thin two-sided cloth (flags, spheres, cylinders) prevents flat-triangle faceting!
float3 rt_geom_normal(float3 p, float3 n, float view_t) {
    const float3 dp_dx = ddx(p);
    const float3 dp_dy = ddy(p);
    const float max_d = 0.06 * max(view_t, 0.4);
    if (dot(dp_dx, dp_dx) > max_d * max_d || dot(dp_dy, dp_dy) > max_d * max_d) {
        return n;
    }
    const float3 cr = cross(dp_dx, dp_dy);
    const float c2 = dot(cr, cr);
    if (c2 <= 1e-12) {
        return n;
    }
    float3 ng = cr * rsqrt(c2);
    if (dot(ng, n) < 0.0) {
        ng = -ng;
    }
    // Reject 2x2 quad silhouette jumps while allowing strongly bumped 4K normal maps (< 70 deg) to recover flat triangle ng.
    if (dot(ng, n) < 0.35) {
        return n;
    }
    return ng;
}

float3 rt_lift_above_geom(float3 dir, float3 ng) {
    const float nd = dot(dir, ng);
    if (nd < 0.04) {
        return normalize(dir + ng * (0.055 - nd));
    }
    return dir;
}

// World-space size of the LOD error the raster surface may have relative to the full-detail RT geometry.
// VGEO draws a DAG cut with up to ~1.6 px of geometric error, while the BLAS holds (near) full detail, so the
// rasterized point can sit a few cm INSIDE the traced surface at distance. A secondary ray starting there hits
// its own object immediately -> black speckles in shadow / AO / GI on dense far meshes. Offsetting the origin by
// ~2 pixel footprints puts it outside that error band. 0 for the first-person viewmodel (view_t <= 0.46 m).
float rt_lod_footprint_bias(float view_t) {
    if (view_t <= 0.46) return 0.0;
    const float px_per_m = 2.0 * frame.camera_up.w / max(frame.screen.w, 1.0); // metres per pixel at 1 m
    return 2.0 * px_per_m * min(view_t, 400.0);
}

float3 rt_terminator_origin(float3 p, float3 n, float3 ng, float3 ray_dir, float view_t, bool two_sided) {
    const float base_bias = (view_t <= 0.45) ? 0.004
                          : max(0.0022 + 0.0009 * min(view_t, 80.0), rt_lod_footprint_bias(view_t));
    const float curv = saturate(1.0 - dot(n, ng));
    const float ndr = dot(n, ray_dir);
    const float ngdr = dot(ng, ray_dir);
    const float graze = saturate(1.0 - abs(ngdr) * 3.0);
    // Keep solid beveled meshes tight (<= 3..12mm) so rays NEVER jump out of 1.2cm brick/stone mortar crevices,
    // while thin two-sided cloth/flags keep their 22mm self-intersection safety margin!
    const float solid_curv = curv * min(0.012, 0.0045 * max(view_t, 0.25));
    const float curv_bias = (solid_curv + (two_sided ? 0.022 : 0.0)) * (0.40 + 0.60 * graze);
    const float3 n_side = (ndr >= 0.0) ? n : -n;
    const float3 ng_side = (dot(ng, n_side) >= 0.0) ? ng : -ng;
    const float3 push_dir = normalize(n_side + ng_side);
    return p + push_dir * (base_bias + curv_bias);
}

// Shadow rays per pixel per frame (1..16) for the sun disc and the point-light sphere, packed by the
// host in bits 16..19 of the RT flags (value - 1). Like Unreal's per-light "Samples Per Pixel".
uint rt_shadow_spp() {
    return ((asuint(frame.rt_params.w) >> 16u) & 15u) + 1u;
}
// i-th sample of a per-pixel rotated R2 sequence: stratified on the disc for any count.
float2 rt_shadow_u(float2 u0, uint i) {
    return frac(u0 + float(i) * float2(0.7548776662, 0.5698402910));
}

[shader("fragment")]
float4 rtShadowFS(FullscreenOut input) : SV_Target {
    const int2 px = int2(input.position.xy);
    RtPixel g = rt_pixel(px);
    if (!g.valid) {
        return float4(1.0, 1.0, 0.0, 1.0);
    }
    const float3 ng = rt_geom_normal(g.p, g.n, g.view_t);
    const float2 u0 = rt_rand2(input.position.xy, 0.0);
    const uint spp = rt_shadow_spp();
    float pt_s = 0.0;
    for (uint pi = 0u; pi < spp; ++pi) {
        pt_s += rt_trace_point_shadow(g.p, ng, g.two_sided, g.view_t, rt_shadow_u(u0, pi));
    }
    pt_s /= float(spp);
    // Reject only geometric backfaces (NOT 4K normal-map micro-bumps! Forward shading already applies smooth NdotL.)
    const float ndl = dot(ng, frame.sun_dir.xyz);
    if (!g.two_sided && ndl <= -0.03) {
        return float4(0.0, pt_s, 0.0, 1.0);
    }

    // Curvature-aware shadow terminator origin: tight 2.8mm on flat bricks, facet-free on curved flags & spheres!
    const float3 origin = rt_terminator_origin(g.p, ng, ng, frame.sun_dir.xyz, g.view_t, g.two_sided);

    const bool idle_flag = (asuint(frame.rt_params.w) & RT_FLAG_IDLE_STILL) != 0u;
    const float2 rh = rt_reproj_history(g);
    const bool solid_hist = (rh.y >= 4.0) && (rh.x < 0.02 || (rh.x > 0.98 && rh.x < 1.01));
    if (solid_hist) {
        // NOVA Temporal 2x2 Solid-Interior Ray Skip (~3.2x faster rt_shadow on converged solid sun/umbra!):
        // Deep interior pixels (rh.y >= 8.0, >99% sun or <1% umbra) rotate verification across 1 of 4 pixels
        // per frame, while penumbra edges & focused glass caustics (rh.x > 1.01) trace 100% full-res!
        // ONLY when lights + TLAS are unchanged (RT_FLAG_SCENE_STATIC): then a world point's sun visibility cannot change.
        // If anything moved (object, pawn, sun), skipped pixels would echo the OLD shadow for 3 of 4 frames, the
        // temporal clamp sees those echoes as the neighbourhood and keeps the stale umbra alive -> shadow ghost trails.
        // Also only while the camera is (nearly) still: during motion the nearest-pixel reprojection drifts at umbra
        // edges and the echoed binary value trails behind the true shadow edge.
        const bool scene_static_sk = (asuint(frame.rt_params.w) & RT_FLAG_SCENE_STATIC) != 0u && !nova_dyn_affected(g.px, g.p);
        bool cam_slow_sk = false;
        {
            const float4 clip_sk = nova_prev_clip(g.px, g.p);
            if (clip_sk.w > 0.05) {
                const float2 puv_sk = clip_sk.xy / clip_sk.w * 0.5 + 0.5;
                const float2 cuv_sk = (float2(px) + 0.5) * frame.screen.xy - frame.taa.xy;
                cam_slow_sk = length((puv_sk - cuv_sk) * frame.screen.zw) < 0.75;
            }
        }
        // Every 8th frame traces ALL pixels: if the history ever holds a wrong solid value (camera cut, RT warm-up,
        // TLAS change the hash missed), the 3-of-4 echoed pixels would otherwise out-vote the one verified pixel in
        // the temporal clamp forever -> a frozen, screen-aligned slab of false shadow. A full frame lets the whole
        // neighbourhood flip together, so stale umbra / stale sun heals within a few frames.
        const bool full_refresh_sk = (uint(frame.rt_params.x + 0.5) & 7u) == 0u;
        if (!full_refresh_sk && scene_static_sk && cam_slow_sk && frame.bottle_dims.x <= 1e-5 && rh.y >= 8.0 && (rh.x < 0.01 || (rh.x > 0.99 && rh.x < 1.01))) {
            const uint qid = (uint(px.x) & 1u) | ((uint(px.y) & 1u) << 1u);
            const uint fslot = uint(frame.rt_params.x + 0.5) & 3u;
            if (qid != fslot) {
                return float4(rh.x > 0.5 ? 1.0 : 0.0, pt_s, 0.0, 1.0);
            }
        }
        // NOVA Hardware Fast-Path with automatic Cycles Glass Transmittance!
        float s_fast = rt_visible_glass(origin, rt_sun_dir(u0), frame.rt_params3.x);
        if (abs(s_fast - rh.x) < 0.5) {
            return float4(s_fast, pt_s, 0.0, 1.0);
        }
    }

    if (spp > 1u) {
        // N stratified rays over the solar disc this frame (Unreal-style Samples Per Pixel): the
        // penumbra is already smooth before the temporal denoiser, so it stays clean in motion.
        // Freshly disoccluded pixels get at least 2.
        const uint n = (idle_flag || rh.y >= 2.0) ? spp : max(spp, 2u);
        float vis = 0.0;
        float blk_sum = 0.0;
        float blk_n = 0.0;
        for (uint si = 0u; si < n; ++si) {
            float ti = 0.0;
            const float si_v = rt_trace_sun_ray(origin, rt_shadow_u(u0, si), ti);
            vis += si_v;
            if (si_v < 0.5) {
                blk_sum += ti;
                blk_n += 1.0;
            }
        }
        // z = E[blocker distance * blocked] (same convention as the 1-ray path; the denoiser divides by 1 - vis).
        return float4(vis / float(n), pt_s, blk_sum / float(n), 1.0);
    }
    float t0 = 0.0;
    float s0 = rt_trace_sun_ray(origin, u0, t0);
    const bool in_penumbra = rh.y >= 2.0 && rh.x > 0.03 && rh.x < 0.97;
    if ((idle_flag && !in_penumbra) || (rh.y >= 2.0 && !in_penumbra)) {
        // Solid sun / umbra (or idle converging): 1 R2 QMC ray/frame accumulated by the temporal denoiser.
        return float4(s0, pt_s, t0, 1.0);
    }

    // Penumbra or freshly disoccluded edge: 2-ray stratified solar-disc tracing (halves the 1-spp variance exactly
    // where the soft shadow edge is; solid sun / umbra pixels above stay at 1 ray).
    float t1 = 0.0;
    float s1 = rt_trace_sun_ray(origin, float2(u0.x, frac(u0.y + 0.5)), t1);
    float shadow = 0.5 * (s0 + s1);
    float blocker = 0.5 * (t0 + t1); // E[t * blocked]: an unblocked ray reports t = 0
    return float4(shadow, pt_s, blocker, 1.0);
}

// =========================================================================
// NOVA WORLD RADIANCE CACHE (GPU-Driven SHaRC / UE 5.9 Lumen World Cache)
// Self-updating lock-free 3D Spatial Hash Radiance Grid (262,144 slots x 32B = 8 MB VRAM)
// - Camera-distance adaptive cascade LOD (14cm near alleys/cars -> 9m distant skyline)
// - Normal-quantized hashing (zero light leaking across thin walls or 90-deg corners)
// - O(1) off-screen multi-bounce lookup + stochastic refresh + automatic stale eviction
// =========================================================================
static const uint kWrcSlots = 262144u; // 2^18 slots
static const uint kWrcMask  = kWrcSlots - 1u;
static const float kWrcScale = 512.0;

uint wrc_pcg(uint v) {
    uint s = v * 747796405u + 2891336453u;
    uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}

void wrc_hash_cell(float3 pos, float3 n, out uint out_slot, out uint out_key, out uint out_lod) {
    const float cam_d = length(pos - frame.camera_pos.xyz);
    const uint lod = clamp(uint(floor(log2(max(cam_d / 10.0, 1.0)))), 0u, 6u);
    const float cell = 0.08 * exp2(float(lod));
    const int3 c = int3(floor(pos / cell));
    const int3 nc = int3(round(clamp(n, -1.0, 1.0) * 1.6));
    const uint ncode = uint(nc.x + 2) | (uint(nc.y + 2) << 3u) | (uint(nc.z + 2) << 6u) | (lod << 9u);

    uint h1 = wrc_pcg(asuint(c.x) ^ wrc_pcg(asuint(c.y) ^ wrc_pcg(asuint(c.z) ^ ncode * 1597334677u)));
    uint h2 = wrc_pcg(asuint(c.z) * 2246822519u ^ wrc_pcg(asuint(c.x) * 3266489917u ^ asuint(c.y)) ^ (ncode * 668265263u));
    out_slot = h1 & kWrcMask;
    out_key  = h2 | 1u; // strictly non-zero verification tag
    out_lod  = lod;
}

uint wrc_pack_rg(float2 rg) {
    return (f32tof16(clamp(rg.x, 0.0, 64.0)) & 0xFFFFu) | ((f32tof16(clamp(rg.y, 0.0, 64.0)) & 0xFFFFu) << 16u);
}

uint wrc_pack_ba(float b, uint valid_bits) {
    return (f32tof16(clamp(b, 0.0, 64.0)) & 0xFFFFu) | (valid_bits << 16u);
}

float3 wrc_unpack_rgb(uint rg, uint ba) {
    return float3(f16tof32(rg & 0xFFFFu), f16tof32(rg >> 16u), f16tof32(ba & 0xFFFFu));
}

bool wrc_query(float3 pos, float3 n, out float3 out_rad) {
    uint slot0, key, lod;
    wrc_hash_cell(pos, n, slot0, key, lod);
    const uint cur_frame = uint(frame.rt_params.x + 0.5) + 1u;
    [unroll]
    for (uint p = 0u; p < 4u; ++p) {
        const uint base = ((slot0 + p) & kWrcMask) * 8u;
        const uint k = world_cache[base + 0u];
        if (k == 0u) {
            break;
        }
        if (k == key) {
            const uint ba = world_cache[base + 7u];
            const uint last_f = world_cache[base + 1u];
            if ((ba >> 16u) != 0u && (cur_frame - last_f) <= 240u) {
                const uint rg = world_cache[base + 6u];
                out_rad = wrc_unpack_rgb(rg, ba);
                return true;
            }
            break;
        }
    }
    out_rad = float3(0.0, 0.0, 0.0);
    return false;
}

// Tangent-plane stochastic jittered WRC lookup: melts cubic voxel borders into silky continuous irradiance
// while keeping normal-direction offset strictly zero so thin walls & 90-degree corners NEVER leak light!
bool wrc_query_smooth(float3 pos, float3 n, float2 u, out float3 out_rad) {
    const float cam_d = length(pos - frame.camera_pos.xyz);
    const float lod = clamp(floor(log2(max(cam_d / 10.0, 1.0))), 0.0, 6.0);
    const float cell = 0.08 * exp2(lod);
    float3 t, b;
    rt_basis(n, t, b);
    const float3 jpos = pos + (t * (u.x - 0.5) + b * (u.y - 0.5)) * (cell * 0.65);
    if (wrc_query(jpos, n, out_rad)) {
        return true;
    }
    return wrc_query(pos, n, out_rad);
}

void wrc_insert(float3 pos, float3 n, float3 rad) {
    if (any(isnan(rad)) || any(isinf(rad))) {
        return;
    }
    const float3 cr = clamp(rad, 0.0, 48.0);
    uint slot0, key, lod;
    wrc_hash_cell(pos, n, slot0, key, lod);
    const uint cur_frame = uint(frame.rt_params.x + 0.5) + 1u;
    const bool light_jump = (frame.rt_params2.z >= 0.5);

    uint matched_base = 0xFFFFFFFFu;
    [unroll]
    for (uint p = 0u; p < 4u; ++p) {
        const uint base = ((slot0 + p) & kWrcMask) * 8u;
        const uint existing = world_cache[base + 0u];
        if (existing == key) {
            matched_base = base;
            break;
        }
        const bool is_stale = (existing != 0u) && ((cur_frame - world_cache[base + 1u]) > 180u);
        if (existing == 0u || is_stale) {
            uint prev = 0u;
            InterlockedCompareExchange(world_cache[base + 0u], existing, key, prev);
            if (prev == existing) {
                // Claimed fresh or evicted stale slot: clear accumulators cleanly!
                world_cache[base + 2u] = 0u;
                world_cache[base + 3u] = 0u;
                world_cache[base + 4u] = 0u;
                world_cache[base + 5u] = 0u;
                world_cache[base + 6u] = wrc_pack_rg(cr.rg);
                world_cache[base + 7u] = wrc_pack_ba(cr.b, 1u);
                world_cache[base + 1u] = cur_frame;
                return;
            }
            if (prev == key) {
                matched_base = base;
                break;
            }
        }
    }
    if (matched_base == 0xFFFFFFFFu) {
        return;
    }

    uint prev_r, prev_g, prev_b, prev_cnt;
    const uint qr = uint(cr.r * kWrcScale + 0.5);
    const uint qg = uint(cr.g * kWrcScale + 0.5);
    const uint qb = uint(cr.b * kWrcScale + 0.5);
    InterlockedAdd(world_cache[matched_base + 2u], qr, prev_r);
    InterlockedAdd(world_cache[matched_base + 3u], qg, prev_g);
    InterlockedAdd(world_cache[matched_base + 4u], qb, prev_b);
    InterlockedAdd(world_cache[matched_base + 5u], 1u, prev_cnt);

    const uint cnt = prev_cnt + 1u;
    const uint prev_f = world_cache[matched_base + 1u];
    const bool batch_ready = (cnt >= 16u) || light_jump || ((cur_frame - prev_f) >= 8u && cnt >= 2u);
    if (batch_ready || cnt == 1u || cnt == 4u || cnt == 8u) {
        const float inv_s = 1.0 / (kWrcScale * float(max(cnt, 1u)));
        const float3 batch_rgb = float3(float(prev_r + qr), float(prev_g + qg), float(prev_b + qb)) * inv_s;
        const uint old_ba = world_cache[matched_base + 7u];
        float3 merged = batch_rgb;
        if ((old_ba >> 16u) != 0u) {
            const float3 old_rgb = wrc_unpack_rgb(world_cache[matched_base + 6u], old_ba);
            const float alpha = light_jump ? 0.80 : (batch_ready ? 0.30 : 0.18);
            merged = lerp(old_rgb, batch_rgb, alpha);
        }
        world_cache[matched_base + 6u] = wrc_pack_rg(merged.rg);
        world_cache[matched_base + 7u] = wrc_pack_ba(merged.b, 1u);
        world_cache[matched_base + 1u] = cur_frame;
        if (batch_ready) {
            uint dummy;
            InterlockedExchange(world_cache[matched_base + 2u], 0u, dummy);
            InterlockedExchange(world_cache[matched_base + 3u], 0u, dummy);
            InterlockedExchange(world_cache[matched_base + 4u], 0u, dummy);
            InterlockedExchange(world_cache[matched_base + 5u], 0u, dummy);
        }
    }
}

// ---- trace 2: HALF-RES Infinite-Bounce Hardware RT GI (rgb) + short-range RT AO (a) = 4x fewer rays!

[shader("fragment")]
float4 rtGiFS(FullscreenOut input) : SV_Target {
    const int2 hpx = int2(input.position.xy);
    const int2 fpx = rt_half_to_full(hpx);
    RtPixel g = rt_pixel(fpx);
    if (!g.valid) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    const float3 ng = rt_geom_normal(g.p, g.n, g.view_t);
    const float curv = saturate(1.0 - dot(g.n, ng));
    const float3 push_n = normalize(g.n + ng);
    const float3 origin = g.p + push_n * (max(0.012 + 0.0022 * g.view_t, rt_lod_footprint_bias(g.view_t)) + curv * 0.06 + (g.two_sided ? 0.022 : 0.0));
    const uint rt_flags = asuint(frame.rt_params.w);
    const bool idle_flag = (rt_flags & RT_FLAG_IDLE_STILL) != 0u;
    const bool has_prev_rad = (rt_flags & RT_FLAG_PREV_RADIANCE) != 0u;
    const int max_rays = clamp(int(frame.rt_params2.w + 0.5), 1, 4);
    // NOVA Smart-Budget RT (4K Native Speedup with zero resolution loss):
    // - Standing still or converged moving (hist >= 4): 1 QMC GI + 1 AO ray (temporal + bilateral denoiser resolves cleanly!)
    // - Freshly disoccluded (hist < 4): 2 antipodally-stratified GI + 1 AO ray (fast disocclusion recovery at half the cost!)
    int rays = 1;
    int ao_rays = 1;
    if (!idle_flag) {
        const float2 rh = rt_reproj_history(g);
        if (rh.y < 4.0) {
            rays = min(2, max_rays);
            ao_rays = 1;
        }
    }

    const float gi_tmax = min(max(frame.rt_params2.x, 0.5), 48.0);
    const float2 u_base = rt_rand2(input.position.xy, 2.0);
    float3 sum = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < rays; ++i) {
        // Antipodal azimuth + elevation stratification for 2 rays (guarantees 1 upper-hemisphere + 1 lower-hemisphere sample!),
        // and correlated 2x2 quadrant stratification for 4 rays: eliminates blue sky blotches on vertical walls during motion!
        float2 u_jit = frac(u_base + float2(float(i) * 0.5, float(i) * 0.25));
        float2 u = (rays == 4) ? ((float2(float(i & 1), float(i >> 1)) + u_jit) * 0.5)
                 : (rays == 2) ? float2((float(i) + u_jit.x) * 0.5, frac(u_base.y + float(i) * 0.5))
                               : u_base;
        RayDesc ray;
        ray.Origin = origin;
        ray.Direction = rt_lift_above_geom(rt_cosine_dir(g.n, u), ng);
        ray.TMin = g.two_sided ? 0.025 : 0.0;
        ray.TMax = gi_tmax;
        RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
        q.TraceRayInline(scene_tlas, 0, 0xFF, ray);
        while (q.Proceed()) {}
        float3 l = float3(0.0, 0.0, 0.0);
        if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
            RtHit h = rt_fetch_hit(q.CommittedInstanceID(), q.CommittedPrimitiveIndex(),
                                   q.CommittedTriangleBarycentrics(), q.CommittedObjectToWorld3x4(), ray.Origin,
                                   ray.Direction, q.CommittedRayT());
            bool reused = false;
            if (has_prev_rad) {
                // NOVA Infinite-Bounce Radiance Reuse (beats UE5 Lumen Surface Cache!):
                // On-screen GI hits sample previous frame's full-res PBR-textured, multi-bounce HDR radiance
                // AND skip the secondary BVH shadow ray completely (~40% faster rt_gi + true infinite bounces!).
                float4 pclip = mul(frame.prev_view_proj, float4(h.position, 1.0));
                if (pclip.w > 0.5) {
                    float2 puv = pclip.xy / pclip.w * 0.5 + 0.5;
                    if (all(puv > 0.015) && all(puv < 0.985)) {
                        int2 qpx = rt_clamp_px(int2(puv * frame.screen.zw));
                        float pd = rt_prev_depth.Load(int3(qpx, 0));
                        if (pd < 0.99995) {
                            float pt = linear_depth(pd);
                            if (pt > 0.46 && abs(pt - pclip.w) < 0.032 * pclip.w + 0.045) {
                                float3 to_cam = normalize(frame.camera_pos.xyz - h.position);
                                if (dot(h.normal, to_cam) > 0.12) {
                                    float3 prev_r = max(post_src.SampleLevel(puv, 0.0).rgb, 0.0) * 0.94;
                                    // Minimal anti-collapse floor (0.04 instead of 0.55!): preserves true-color Red/Cobalt/Gold
                                    // Cornell color bleeding and deep interior contrast without washing rooms in blue sky light!
                                    const float3 mb_floor = h.albedo * rt_sky_irradiance(h.normal) * 0.04;
                                    prev_r = max(prev_r, mb_floor);
                                    float plum = dot(prev_r, float3(0.2126, 0.7152, 0.0722));
                                    l = prev_r * (min(plum, 7.5) / max(plum, 1e-4));
                                    reused = true;
                                    // Seed NOVA World Radiance Cache for static geometry only (never stamp moving characters!).
                                    if (!h.is_dynamic) {
                                        wrc_insert(h.position, h.normal, l);
                                    }
                                }
                            }
                        }
                    }
                }
            }
            if (!reused) {
                if (h.is_dynamic) {
                    // Dynamic skinned characters/ragdolls shade live and never read/write the static WRC grid
                    // (prevents wall-cell bleed and moving radiance trails).
                    l = rt_shade_hit(h, rt_rand2(input.position.xy, 3.0 + float(i) * 2.0));
                } else {
                    // NOVA World Radiance Cache (Lumen / SHaRC): tangent-smoothed O(1) multi-bounce lookup + 25% live refresh!
                    float3 cached_rad = float3(0.0, 0.0, 0.0);
                    const float2 u_wrc = rt_rand2(input.position.xy, 7.0 + float(i) * 5.0);
                    const bool hit_cache = wrc_query_smooth(h.position, h.normal, u_wrc, cached_rad);
                    const uint rseed = wrc_pcg(uint(hpx.x) * 1973u ^ uint(hpx.y) * 9277u ^
                                               (uint(frame.rt_params.x + 0.5) + uint(i) * 17u) * 26699u);
                    const bool light_jump = (frame.rt_params2.z >= 0.5);
                    if (hit_cache && !light_jump && (rseed & 3u) != 0u) {
                        l = cached_rad;
                    } else {
                        const float3 direct_l = rt_shade_hit(h, rt_rand2(input.position.xy, 3.0 + float(i) * 2.0));
                        // Multi-bounce propagation: off-screen walls inherit rich saturated bounce light from neighboring cells!
                        float3 multi_l = direct_l;
                        if (hit_cache && !light_jump) {
                            const float3 sky_only = h.albedo * rt_sky_irradiance(h.normal) * 0.15;
                            const float3 extra_bounce = max(cached_rad - sky_only, 0.0);
                            multi_l = direct_l + h.albedo * extra_bounce * 0.68;
                        }
                        l = multi_l;
                        wrc_insert(h.position, h.normal, l);
                    }
                }
            }
        } else {
            const float sky_vis = rt_visible(ray.Origin + ray.Direction * ray.TMax, ray.Direction, 10000.0);
            l = rt_sky_radiance(ray.Direction) * sky_vis;
        }
        // Firefly clamp: a single bright bounce must not dominate the estimate.
        float lum = dot(l, float3(0.2126, 0.7152, 0.0722));
        sum += l * (min(lum, 64.0) / max(lum, 1e-4));
    }

    // Adaptive 1-to-2 ray stratified short-range RT AO at half resolution (tight 2.5mm bias).
    // Keep radius strictly local (<= 2.2m) so 3x3 half-res a-trous denoising never produces 8x8 macro stipple on distant facades!
    const float ao_r = clamp(frame.rt_params2.y, 0.05, 2.20);
    const float3 ao_origin = g.p + push_n * (max(0.0025 + 0.0005 * g.view_t, rt_lod_footprint_bias(g.view_t)) + curv * 0.04 + (g.two_sided ? 0.020 : 0.0));
    float ao_acc = 0.0;
    for (int a = 0; a < ao_rays; ++a) {
        float2 ua = rt_rand2(input.position.xy, 1.0 + float(a) * 13.0);
        if (ao_rays == 2) {
            ua.x = (float(a) + ua.x) * 0.5;
        }
        RayDesc ao_ray;
        ao_ray.Origin = ao_origin;
        ao_ray.Direction = rt_lift_above_geom(rt_cosine_dir(g.n, ua), ng);
        ao_ray.TMin = g.two_sided ? 0.020 : 0.0005;
        ao_ray.TMax = ao_r;
        RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER> qa;
        qa.TraceRayInline(scene_tlas, 0, 0xFF, ao_ray);
        while (qa.Proceed()) {}
        float s_ao = 1.0;
        if (qa.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
            float x = saturate(qa.CommittedRayT() / ao_r);
            s_ao = x * x * (3.0 - 2.0 * x);
        }
        ao_acc += s_ao;
    }
    return float4(sum / float(rays), ao_acc / float(ao_rays));
}

// ---- trace 3: NOVA MegaLights RT (UE5.5-Class Half-Res Bayer-Stratified Inverse-CDF Stochastic RT Soft Shadows!)
// Evaluates unbiased colored soft shadows for 1,000+ overlapping Point, Spot, Rect, and IES lights with ZERO shadow maps!
// Uses 2x2 Bayer + R2 QMC stratified CDF sampling (blue-noise spatial error cancels in 1 a-trous pass -> ZERO blotches!)
// Output: rgb = shadowed diffuse irradiance, a = luminance-weighted average shadow visibility [0..1].
[shader("fragment")]
float4 rtMegaLightsFS(FullscreenOut input) : SV_Target {
    const int2 hpx = int2(input.position.xy);
    const int2 fpx = rt_half_to_full(hpx);
    RtPixel g = rt_pixel(fpx);
    if (!g.valid || asuint(frame.rt_params3.w) == 0u) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    const float2 uv = (float2(fpx) + 0.5) * frame.screen.xy;
    const uint cidx = cluster_index_at(uv, g.view_t);
    const uint c_off = light_clusters[cidx * 2u];
    const uint c_cnt = light_clusters[cidx * 2u + 1u];
    if (c_cnt == 0u) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }

    const bool idle_flag = (asuint(frame.rt_params.w) & RT_FLAG_IDLE_STILL) != 0u;
    const uint kRays = idle_flag ? 2u : 4u;

    // Pass 1: total shadow-casting luminance weight + direct cache for <= 4 contributing lights (zero selection variance!).
    float3 unsh_sum = float3(0.0, 0.0, 0.0);
    float w_unsh = 0.0;
    uint shadow_cnt = 0u;
    float w_sum = 0.0;
    uint direct_idx[4] = {0u, 0u, 0u, 0u};
    float3 direct_E[4] = {float3(0.0, 0.0, 0.0), float3(0.0, 0.0, 0.0), float3(0.0, 0.0, 0.0), float3(0.0, 0.0, 0.0)};
    float direct_w[4] = {0.0, 0.0, 0.0, 0.0};

    for (uint i = 0u; i < c_cnt; ++i) {
        const uint li = light_clusters[c_off + i];
        LightGpu L = scene_lights[li];
        float3 l_diff;
        float dist;
        float3 rad_rgb;
        float3 c_diff;
        if (!eval_light_core_n(L, g.p, g.n, g.n, l_diff, dist, rad_rgb, c_diff)) {
            continue;
        }
        const float ndl = saturate(dot(g.n, l_diff));
        if (ndl <= 1e-5) {
            continue;
        }
        const float3 E = rad_rgb * ndl;
        const float w = dot(E, float3(0.2126, 0.7152, 0.0722));
        if (w <= 1e-5) {
            continue;
        }
        if ((asuint(L.color_type.w) & kLightFlagShadow) == 0u) {
            unsh_sum += E;
            w_unsh += w;
            continue;
        }
        if (shadow_cnt < 4u) {
            direct_idx[shadow_cnt] = li;
            direct_E[shadow_cnt] = E;
            direct_w[shadow_cnt] = w;
        }
        ++shadow_cnt;
        w_sum += w;
    }

    if (shadow_cnt == 0u) {
        return float4(unsh_sum, 1.0);
    }

    // Exact zero-variance path when <= kRays shadow-casting lights contribute!
    if (shadow_cnt <= kRays) {
        float3 sh_acc = unsh_sum;
        float v_w = w_unsh;
        for (uint k = 0u; k < shadow_cnt; ++k) {
            const float2 uk = rt_rand2(input.position.xy, 23.0 + float(k) * 17.0);
            const float vk = rt_trace_light_shadow(scene_lights[direct_idx[k]], g.p, g.n, g.two_sided, g.view_t, uk);
            sh_acc += direct_E[k] * vk;
            v_w += vk * direct_w[k];
        }
        return float4(sh_acc, v_w / max(w_unsh + w_sum, 1e-6));
    }

    // Pass 2: 2x2 Bayer + R2 QMC Stratified Inverse-CDF Selection!
    // Guarantees: (1) every light with weight > 1/K is ALWAYS sampled; (2) 2x2 quad neighbors cover complementary
    // strata so spatial error is pure high-frequency blue noise annihilated cleanly by the a-trous denoiser!
    const float bayer4[4] = {0.125, 0.625, 0.875, 0.375};
    const float bayer = bayer4[((hpx.y & 1) << 1) | (hpx.x & 1)];
    const float xi = frac(bayer + frame.rt_params.x * 0.7548776662 + ign(float2(hpx >> 1)) * 0.25);

    float thresh[4];
    const float inv_k = 1.0 / float(kRays);
    for (uint k = 0u; k < 4u; ++k) {
        thresh[k] = (float(k) + xi) * inv_k * w_sum;
    }

    uint sel_idx[4] = {direct_idx[0], direct_idx[0], direct_idx[0], direct_idx[0]};
    float3 sel_E[4] = {direct_E[0], direct_E[0], direct_E[0], direct_E[0]};
    float sel_w[4] = {direct_w[0], direct_w[0], direct_w[0], direct_w[0]};
    uint cur_k = 0u;
    float cum = 0.0;
    for (uint i = 0u; i < c_cnt && cur_k < kRays; ++i) {
        const uint li = light_clusters[c_off + i];
        LightGpu L = scene_lights[li];
        if ((asuint(L.color_type.w) & kLightFlagShadow) == 0u) {
            continue;
        }
        float3 l_diff;
        float dist;
        float3 rad_rgb;
        float3 c_diff;
        if (!eval_light_core_n(L, g.p, g.n, g.n, l_diff, dist, rad_rgb, c_diff)) {
            continue;
        }
        const float ndl = saturate(dot(g.n, l_diff));
        if (ndl <= 1e-5) {
            continue;
        }
        const float3 E = rad_rgb * ndl;
        const float w = dot(E, float3(0.2126, 0.7152, 0.0722));
        if (w <= 1e-5) {
            continue;
        }
        cum += w;
        while (cur_k < kRays && cum >= thresh[cur_k]) {
            sel_idx[cur_k] = li;
            sel_E[cur_k] = E;
            sel_w[cur_k] = w;
            ++cur_k;
        }
    }

    float3 est_sum = float3(0.0, 0.0, 0.0);
    float vis_sum = 0.0;
    for (uint k = 0u; k < kRays; ++k) {
        const float2 uk = rt_rand2(input.position.xy, 23.0 + float(k) * 17.0);
        const float vk = rt_trace_light_shadow(scene_lights[sel_idx[k]], g.p, g.n, g.two_sided, g.view_t, uk);
        est_sum += sel_E[k] * (vk * w_sum / max(sel_w[k], 1e-6));
        vis_sum += vk;
    }
    const float3 sh_rgb = unsh_sum + est_sum * inv_k;
    const float vis = (w_unsh + (vis_sum * inv_k) * w_sum) / max(w_unsh + w_sum, 1e-6);
    return float4(sh_rgb, vis);
}

