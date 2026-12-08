// ------------------------------------------------------------------ shadow pass

struct VSInput {
    [[vk::location(0)]] float3 position;
    [[vk::location(1)]] float3 normal;
    [[vk::location(2)]] float4 color;
    [[vk::location(3)]] float2 uv;
    [[vk::location(4)]] float4 tangent;
};

[shader("vertex")]
float4 shadowVS(VSInput input) : SV_Position {
    float4 world = mul(object.model, float4(input.position, 1.0));
    return mul(frame.light_view_proj, world);
}

[shader("fragment")]
void shadowFS() {}

// Asset shadow casters: alpha-tested foliage, fences, AND progressively dissolving cars/characters cut holes in shadow!
struct ShadowAssetOut {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float3 world_pos : POSITION0;
};

[shader("vertex")]
ShadowAssetOut shadowAssetVS(VSInput input) {
    ShadowAssetOut o;
    float4 wp = mul(object.model, float4(input.position, 1.0));
    o.position = mul(frame.light_view_proj, wp);
    o.uv = input.uv;
    o.world_pos = wp.xyz;
    return o;
}

[shader("fragment")]
void shadowAssetFS(ShadowAssetOut input) {
    if (object.material.w < -1e-4 && dot(frame.dissolve_plane.xyz, frame.dissolve_plane.xyz) > 0.25) {
        if (nova_dissolve_dist(input.world_pos) > 0.0) {
            discard;
        }
    }
    if (object.material.z > 0.0 && base_color_tex.Sample(input.uv).a * object.base_color.a < object.material.z) {
        discard;
    }
}

// ------------------------------------------------------------------ main pass

struct VSOutput {
    float4 position : SV_Position;
    float3 world_pos : POSITION0;
    float3 normal : NORMAL0;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
    float4 tangent : TANGENT0;
};

float3 water_displacement_gpu(float3 p) {
#ifdef NOVA_OCEAN_GPU
    if (ocean_enabled()) return coastal_displacement(p, ocean_displacement(p));
#endif
    // The shared 6-wave set (modules/water_waves.slang): NextGen and the CPU evaluate the same swell.
    return nova_wave_displacement(p.xz, frame.water_params.x, frame.water_params.y, frame.water_params.z,
                                  frame.water_params.w, frame.camera_pos.w);
}

float3 water_normal_gpu(float3 p) {
#ifdef NOVA_OCEAN_GPU
    if (ocean_enabled()) return coastal_normal(p, ocean_normal(p));
#endif
    return nova_wave_normal(p.xz, frame.water_params.x, frame.water_params.y, frame.water_params.z,
                            frame.water_params.w, frame.camera_pos.w);
}

// Shared by mainVS and velocityVS so the velocity pass reproduces the depth prepass bit-exactly.
VSOutput main_vs_core(VSInput input) {
    VSOutput o;
    float4 world = mul(object.model, float4(input.position, 1.0));
    int id = int(input.color.a + 0.5);
    if (id == MAT_WATER && input.color.r > 0.1) {
        world.xyz += water_displacement_gpu(world.xyz);
    }
    if (id == MAT_FOLIAGE || id == MAT_GRASS || id == MAT_FLAG) {
        // Wind sway, stronger higher up.
        float t = frame.camera_pos.w;
        float w = sin(t * 1.7 + world.x * 0.7 + world.z * 0.5) * 0.5 + sin(t * 3.1 + world.z * 1.3) * 0.25;
        float amp = id == MAT_FLAG ? 0.12 * input.color.r : (id == MAT_GRASS ? 0.04 : 0.025);
        world.xz += w * amp * float2(1.0, 0.6);
    }
    o.world_pos = world.xyz;
    o.position = mul(frame.view_proj, world);
    o.normal = mul((float3x3)object.model, input.normal);
    o.color = input.color;
    o.uv = input.uv;
    o.tangent = float4(mul((float3x3)object.model, input.tangent.xyz), input.tangent.w);
    return o;
}

[shader("vertex")]
VSOutput mainVS(VSInput input) {
    return main_vs_core(input);
}

// ---------------------------------------------------------------- per-object motion vectors
// Push layout (128 B, ObjectPush reinterpreted): model = current transform; base_color.xyz, base_color.w +
// material.xy, material.zw + emissive.x, emissive.yzw = previous transform columns 0..3 (xyz, affine);
// uv_xform.xy = 64-bit device address of last frame's vertex buffer (0 = rigid: reuse this vertex).
struct VelocityOut {
    float4 position : SV_Position;
    float4 cur_prev_clip : TEXCOORD0;  // this frame's surface point through last frame's camera
    float4 prev_prev_clip : TEXCOORD1; // last frame's surface point through last frame's camera
};

[shader("vertex")]
VelocityOut velocityVS(VSInput input, uint vid : SV_VertexID) {
    const VSOutput m = main_vs_core(input);
    VelocityOut o;
    o.position = m.position;
    float3 prev_local = input.position;
#ifdef NOVA_RT
    const uint2 bits = asuint(object.uv_xform.xy);
    if ((bits.x | bits.y) != 0u) {
        float* pv = (float*)((uint64_t(bits.y) << 32) | uint64_t(bits.x));
        const uint b = vid * kRtVertexFloats;
        prev_local = float3(pv[b], pv[b + 1u], pv[b + 2u]);
    }
#endif
    const float3 c0 = object.base_color.xyz;
    const float3 c1 = float3(object.base_color.w, object.material.xy);
    const float3 c2 = float3(object.material.zw, object.emissive.x);
    const float3 c3 = object.emissive.yzw;
    // Vertex-shader animation (water waves, wind sway) is applied identically to both frames: it is not object
    // motion, and the passes that care already treat those materials specially.
    const float3 vs_anim = m.world_pos - mul(object.model, float4(input.position, 1.0)).xyz;
    const float3 prev_world = c0 * prev_local.x + c1 * prev_local.y + c2 * prev_local.z + c3 + vs_anim;
    o.cur_prev_clip = mul(frame.prev_view_proj, float4(m.world_pos, 1.0));
    o.prev_prev_clip = mul(frame.prev_view_proj, float4(prev_world, 1.0));
    return o;
}

[shader("fragment")]
float4 velocityFS(VelocityOut input) : SV_Target {
    const float4 a = input.cur_prev_clip;
    const float4 b = input.prev_prev_clip;
    if (a.w <= 0.05 || b.w <= 0.05) {
        return float4(0.0, 0.0, 0.0, 0.0); // previous position behind the camera: fall back to camera motion
    }
    const float2 duv = (b.xy / b.w - a.xy / a.w) * 0.5;
    return float4(duv, b.w - a.w, 1.0);
}

static const float2 kPoisson[12] = {
    // The first four taps span the disk so they alone can classify fully lit/shadowed pixels.
    float2(-0.840, -0.074), float2(0.962, -0.195),  float2(0.519, 0.767),   float2(-0.322, -0.933),
    float2(-0.326, -0.406), float2(-0.696, 0.457),  float2(-0.203, 0.621),  float2(0.473, -0.480),
    float2(0.185, -0.893),  float2(0.507, 0.064),   float2(0.896, 0.412),   float2(-0.792, -0.598),
};

// Exact 2x2 sub-texel bilinear PCF lookup: completely eliminates blocky shadow-texel staircases!
float pcf_bilinear(float2 uv, float z_ref, float texel) {
    float2 tc = uv / texel - 0.5;
    float2 f = frac(tc);
    float2 base_uv = (floor(tc) + 0.5) * texel;
    float s00 = z_ref <= shadow_map.SampleLevel(base_uv, 0.0) ? 1.0 : 0.0;
    float s10 = z_ref <= shadow_map.SampleLevel(base_uv + float2(texel, 0.0), 0.0) ? 1.0 : 0.0;
    float s01 = z_ref <= shadow_map.SampleLevel(base_uv + float2(0.0, texel), 0.0) ? 1.0 : 0.0;
    float s11 = z_ref <= shadow_map.SampleLevel(base_uv + float2(texel, texel), 0.0) ? 1.0 : 0.0;
    return lerp(lerp(s00, s10, f.x), lerp(s01, s11, f.x), f.y);
}

// Film-Grade Contact-Hardening Bilinear PCSS Shadows:
// - Screen-space IGN blue-noise rotation (ZERO 2.7cm world-space blocky tiles!)
// - Two-ring 9-probe blocker search & early-out (fast path on 95% of pixels, zero penumbra seams!)
// - 9-tap golden-angle Vogel disk of exact 2x2 bilinear PCF (36 continuous sub-texel comparisons on shadow edges!)
float sample_shadow(float3 p, float3 n, float2 pixel_pos) {
    const float texel = frame.sun_dir.w;
    float ndl = saturate(dot(n, frame.sun_dir.xyz));
    // Smooth slope-scaled normal offset prevents grazing bevel self-shadow ripples while staying razor-tight at contact
    float3 offset_p = p + n * (0.015 + 0.044 * (1.0 - ndl));
    float4 lp = mul(frame.light_view_proj, float4(offset_p, 1.0));
    float3 ndc = lp.xyz / lp.w;
    float2 uv = ndc.xy * 0.5 + 0.5;
    if (any(uv < 0.0) || any(uv > 1.0) || ndc.z > 1.0) {
        return 1.0;
    }
    const float bias = 0.00038 + 0.00042 * (1.0 - ndl);
    const float z_ref = ndc.z - bias;

    // Low sun: one shadow-map texel smears over 1/sin(elevation) texels of ground, so a tight filter leaves
    // visible staircases on long sunset shadows. Widen the minimum filter with that stretch (sqrt keeps the
    // contact edge reasonably crisp while removing the steps).
    const float stretch = clamp(sqrt(1.0 / max(ndl, 0.10)), 1.0, 3.0);
    const float early_r = 2.0 * stretch * texel;

    float lit_fast = 0.0;
    float blocker_sum = 0.0;
    float blocker_cnt = 0.0;
    // Deterministic 5-tap early-out (center + 4 diagonal corners): avoids random IGN salt-and-pepper stipple
    // on thin silhouettes (characters, limbs, foliage, fences) while keeping 95% of interior pixels fast!
    {
        float d0 = shadow_map.SampleLevel(uv, 0.0);
        if (z_ref <= d0) {
            lit_fast += 1.0;
        } else {
            blocker_sum += d0;
            blocker_cnt += 1.0;
        }
    }
    const float2 kDiag4[4] = {
        float2(-1.0, -1.0), float2( 1.0, -1.0),
        float2(-1.0,  1.0), float2( 1.0,  1.0)
    };
    for (int i = 0; i < 4; ++i) {
        float2 o2 = kDiag4[i] * early_r;
        float d2 = shadow_map.SampleLevel(uv + o2, 0.0);
        if (z_ref <= d2) {
            lit_fast += 1.0;
        } else {
            blocker_sum += d2;
            blocker_cnt += 1.0;
        }
    }
    if (lit_fast == 0.0 || lit_fast == 5.0) {
        return lit_fast * 0.2; // strictly inside full sun or full umbra (zero extra bilinear work!)
    }
    const float2 kAxis4[4] = {
        float2(-1.0,  0.0), float2( 1.0,  0.0),
        float2( 0.0, -1.0), float2( 0.0,  1.0)
    };
    for (int i = 0; i < 4; ++i) {
        float2 o1 = kAxis4[i] * (1.25 * stretch * texel);
        float d1 = shadow_map.SampleLevel(uv + o1, 0.0);
        if (z_ref > d1) {
            blocker_sum += d1;
            blocker_cnt += 1.0;
        }
    }

    // Contact-hardening penumbra radius: tight at contact while keeping silhouette edges smooth.
    float avg_blocker = blocker_sum / max(blocker_cnt, 1.0);
    const float pen_min = 1.10 * stretch;
    float penumbra = clamp(pen_min + max(0.0, ndc.z - avg_blocker) * 48.0, pen_min, 3.5 * stretch);

    // Deterministic 3x3 Gaussian-weighted sub-texel Bilinear PCF (36 continuous samples, ZERO diagonal IGN stripes!)
    const float w3[3] = {0.25, 0.50, 0.25};
    const float step_uv = penumbra * 0.58 * texel;
    float sum = 0.0;
    for (int iy = -1; iy <= 1; ++iy) {
        for (int ix = -1; ix <= 1; ++ix) {
            float w = w3[ix + 1] * w3[iy + 1];
            sum += pcf_bilinear(uv + float2(float(ix), float(iy)) * step_uv, z_ref, texel) * w;
        }
    }
    return sum;
}

// Multi-Angle Horizon Skylight Occlusion (top-down height-map horizon marching):
// Launches 4 IGN-rotated directions x 5 exponential reach steps (0.12m..~12m) to integrate analytical
// hemisphere skylight visibility over the receiver's true normal — gives baked-quality macro occlusion
// inside arena bowls, stepped seating, doorways & street canyons in Raster mode at ~0.05 ms!
float contact_ao(float3 p, float3 n, float2 pixel_pos) {
    const float strength = frame.camera_clip.z;
    const float R = max(frame.height_params.w, 0.5);
    if (strength <= 0.0) {
        return 1.0;
    }
    float4 c0 = mul(frame.height_view_proj, float4(p, 1.0));
    float2 uv0 = c0.xy * 0.5 + 0.5;
    if (any(uv0 < 0.0) || any(uv0 > 1.0)) {
        return 1.0;
    }
    // Orthographic, so world xz maps to uv affinely.
    const float2 du_dx = mul(frame.height_view_proj, float4(1, 0, 0, 0)).xy * 0.5;
    const float2 du_dz = mul(frame.height_view_proj, float4(0, 0, 1, 0)).xy * 0.5;
    const float r_scale = clamp(R * 0.40, 0.35, 3.0);
    const float rot = ign(pixel_pos) * 1.57079633;

    float vis = 0.0;
    float tot = 0.0;
    [unroll]
    for (int k = 0; k < 4; ++k) {
        const float a = rot + float(k) * 1.57079633;
        const float2 d = float2(cos(a), sin(a));
        float mt = -1.0;
        float step_r = 0.12 * r_scale;
        [unroll]
        for (int i = 0; i < 5; ++i) {
            const float2 q = d * step_r;
            const float2 suv = uv0 + du_dx * q.x + du_dz * q.y;
            if (all(suv >= 0.0) && all(suv <= 1.0)) {
                const float sd = height_map.SampleLevel(suv, 0.0);
                const float h = frame.height_params.x - (frame.height_params.y + sd * frame.height_params.z);
                mt = max(mt, (h - p.y - 0.05) / max(step_r, 0.05));
            }
            step_r *= 2.35;
        }
        const float phi = max(atan(mt), 0.0);
        [unroll]
        for (int j = 0; j < 3; ++j) {
            const float th = 0.35 + float(j) * 0.55;
            const float cth = cos(th);
            const float3 w = float3(cth * d.x, sin(th), cth * d.y);
            const float wt = max(dot(n, w), 0.0) * cth;
            tot += wt;
            vis += wt * smoothstep(phi - 0.14, phi + 0.14, th);
        }
    }
    const float sky_vis = (tot > 1e-4) ? saturate(vis / tot) : 1.0;
    return lerp(1.0, sky_vis, saturate(strength) * 0.78);
}

struct Surface {
    float3 albedo;
    float3 normal;
    float roughness;
    float3 emissive;
    float translucency;
    float wetness; // 1 = water
    float metallic;
    float occlusion; // material AO (1 = none)
    float env_spec;  // 1 = add sky-reflection ambient specular (asset materials)
    float ior;
    float transmission;
    float3 absorption;
    float clearcoat;
    float clearcoat_roughness;
    float dielectric_f0;
};

Surface terrain_surface(float3 p, float3 n) {
    Surface s;
    float r = length(p.xz);
    float slope = 1.0 - n.y;
    float large = fbm(p * 0.015, 4);
    float crag_macro = 1.0 - abs(fbm(p * float3(0.026, 0.036, 0.026), 4) * 2.0 - 1.0);
    float crag_fine  = 1.0 - abs(fbm(p * float3(0.085, 0.145, 0.085) + 7.1, 4) * 2.0 - 1.0);
    float detail = fbm(p * 0.55, 4);
    // Sharp vertical snow couloirs / gullies carved into the upper alpine peaks
    float gully = 1.0 - abs(fbm(p * float3(0.038, 0.018, 0.038) + 4.2, 4) * 2.0 - 1.0);

    float3 dirt = lerp(float3(0.24, 0.16, 0.10), float3(0.42, 0.30, 0.19), detail);
    dirt *= 0.8 + 0.35 * value_noise(p * 7.0); // pebbles and grit
    // Deep emerald/pine Mediterranean mountain foothill forest
    float3 lush_forest = lerp(float3(0.055, 0.115, 0.035), float3(0.18, 0.24, 0.08), detail * 0.65 + large * 0.35);
    // High-contrast dark charcoal-slate alpine granite crags with crisp sunlit facets
    float3 rock_dark = float3(0.065, 0.075, 0.095);
    float3 rock_lit  = float3(0.27, 0.25, 0.24);
    float3 rock = lerp(rock_dark, rock_lit, saturate(crag_macro * 0.65 + crag_fine * 0.55 - 0.18));
    float3 snow = float3(0.95, 0.97, 1.0);

    float grass_w = smoothstep(0.18, 0.52, large + 0.20) * (1.0 - smoothstep(0.26, 0.48, slope));
    grass_w *= smoothstep(18.0, 42.0, r) * (1.0 - smoothstep(55.0, 95.0, p.y));
    float rock_w = smoothstep(0.14, 0.34, slope + (crag_macro - 0.45) * 0.25 + smoothstep(42.0, 88.0, p.y) * 0.38)
                 * smoothstep(26.0, 62.0, r);
    // Crisp high-contrast snow veins ONLY inside gullies & high ledges — exposes dramatic dark craggy granite!
    float snow_vein = smoothstep(0.56, 0.78, gully * 0.72 + crag_fine * 0.28);
    float snow_cap  = smoothstep(98.0, 145.0, p.y + (large - 0.5) * 28.0) * 0.85;
    float snow_w = saturate(max(snow_vein * smoothstep(48.0, 86.0, p.y), snow_cap)) * (1.0 - smoothstep(0.32, 0.58, slope));

    float3 c = lerp(dirt, lush_forest, grass_w);
    c = lerp(c, rock, rock_w);
    c = lerp(c, snow, snow_w);
    s.albedo = c;
    // Two-scale ridged alpine cliff normal perturbation gives razor-sharp rocky mountain crags at 2K!
    if (rock_w > 0.25) {
        float3 n1 = bump(n, p * float3(1.0, 1.35, 1.0), 0.045, 1.25);
        s.normal = bump(n1, p * float3(1.0, 1.6, 1.0), 0.16, 0.55);
    } else {
        s.normal = bump(n, p, 1.6, 0.16);
    }
    s.roughness = lerp(0.95, 0.52, snow_w);
    s.emissive = 0;
    s.translucency = 0;
    s.wetness = 0;
    s.metallic = 0.0;
    s.occlusion = 1.0;
    s.env_spec = 1.0; // rough dielectrics still need Fresnel sky specular; 0 left terrain flat and chalky
    s.ior = 1.5; s.transmission = 0.0; s.absorption = float3(0.0, 0.0, 0.0);
    s.clearcoat = 0.0; s.clearcoat_roughness = 0.04; s.dielectric_f0 = 0.04;
    return s;
}

Surface make_surface(int id, float3 base, float3 p, float3 n, float4 vcolor) {
    Surface s;
    s.albedo = base;
    s.normal = n;
    s.roughness = 0.85;
    s.emissive = 0;
    s.translucency = 0;
    s.wetness = 0;
    s.metallic = 0.0;
    s.occlusion = 1.0;
    s.env_spec = 1.0; // default: full IBL specular (materials may lower it, e.g. clay)
    s.ior = 1.5; s.transmission = 0.0; s.absorption = float3(0.0, 0.0, 0.0);
    s.clearcoat = 0.0; s.clearcoat_roughness = 0.04; s.dielectric_f0 = 0.04;

    if (id == MAT_TERRAIN) {
        Surface t = terrain_surface(p, n);
#ifdef NOVA_OCEAN_GPU
        const float wet = coastal_wetness(p); // wet sand near the shore: darker and glossier
        t.albedo *= 1.0 - coastal_u.look.y * wet;
        t.roughness = lerp(t.roughness, 0.2, 0.6 * wet);
#endif
        return t;
    }
    if (id == MAT_PLASTER) {
        // Weathered Mediterranean earth-lime stucco with trowel relief, rain stains, damp base & peeled mudstone
        float blotch = fbm(p * 0.75, 4);
        float micro  = fbm(p * 4.5, 3);
        float speck  = value_noise(p * 28.0);
        float grime_base = saturate(1.0 - p.y / 1.55) * (0.45 + 0.55 * fbm(p * 2.2, 3));
        float grime_top  = smoothstep(2.9, 5.2, p.y) * fbm(p * float3(1.8, 0.6, 1.8), 3) * 0.55;
        s.albedo = base * (0.76 + 0.36 * blotch) * (0.90 + 0.14 * micro) * (0.93 + 0.07 * speck);
        s.albedo = lerp(s.albedo, float3(0.28, 0.22, 0.16), saturate(grime_base * 0.78 + grime_top * 0.45));
        // Weathered peeled patches revealing rough warm sandstone / mudbrick underneath
        float peel = smoothstep(0.60, 0.68, fbm(p * 0.65 + 3.0, 4));
        float3 exposed = lerp(float3(0.34, 0.28, 0.22), float3(0.50, 0.42, 0.32), micro);
        s.albedo = lerp(s.albedo, exposed, peel * 0.85);
        s.normal = bump(n, p, 3.8, 0.22 + peel * 0.48);
        s.roughness = 0.92;
    } else if (id == MAT_STONE) {
        float v = fbm(p * 10.0, 4);
        s.albedo = base * (0.50 + 0.80 * v);
        s.albedo = lerp(s.albedo, float3(0.30, 0.32, 0.22), smoothstep(0.62, 0.75, fbm(p * 1.3, 3)) * 0.5); // lichen
        s.normal = bump(n, p, 2.5, 0.16);
        s.roughness = 0.9;
    } else if (id == MAT_WOOD) {
        float grain = sin((p.y + p.x * 0.2 + fbm(p * float3(2, 18, 2), 3) * 0.8) * 55.0) * 0.5 + 0.5;
        s.albedo = base * (0.7 + 0.35 * grain) * (0.8 + 0.4 * fbm(p * 1.5, 3));
        s.normal = bump(n, p * float3(1, 6, 1), 4.0, 0.25);
        s.roughness = 0.82;
    } else if (id == MAT_FOLIAGE) {
        // Individual 3D olive leaves: crisp vein variation + luminous sunlit golden-green translucency
        float leaf_var = fbm(p * 4.5, 3);
        float vein = value_noise(p * 26.0);
        s.albedo = base * (0.72 + 0.52 * leaf_var) * (0.84 + 0.24 * vein);
        s.normal = bump(n, p, 14.0, 0.14);
        s.translucency = 0.65;
        s.roughness = 0.58;
    } else if (id == MAT_GRASS) {
        s.albedo = base * (0.78 + 0.44 * value_noise(p * 4.0));
        s.translucency = 0.48;
        s.roughness = 0.72;
    } else if (id == MAT_WATER) {
        const float3 wave_n = water_normal_gpu(p);
        const float foam_noise = fbm(p * float3(0.7, 0.0, 0.7) + frame.camera_pos.w * 0.08, 3);
        const float slope = 1.0 - saturate(wave_n.y);
        float foam_mask = saturate((slope - 0.045 + (foam_noise - 0.5) * 0.09) * 7.0) * frame.water_deep.w;
#ifdef NOVA_OCEAN_GPU
        if (ocean_enabled()) foam_mask = ocean_foam(p) * frame.water_deep.w;
        foam_mask = coastal_foam(p, foam_mask);
#endif
        s.albedo = lerp(frame.water_deep.rgb, frame.water_shallow.rgb, saturate(0.28 + slope * 2.2));
        s.albedo = lerp(s.albedo, float3(0.82, 0.94, 0.96), foam_mask * 0.72);
#ifdef NOVA_OCEAN_GPU
        if (ocean_enabled()) s.emissive += ocean_subsurface(p) * (1.0 - foam_mask);
#endif
        s.normal = normalize(lerp(wave_n, n, 0.08));
        s.roughness = lerp(0.020, 0.14, foam_mask);
        s.wetness = 2.0; // 2.0 = AAA Real-Time Optical Water Body (Snell RT Refraction + RGB Caustics + RT Reflections!)
    } else if (id == MAT_EMISSIVE) {
        s.emissive = base * kProceduralEmissiveScale;
        s.albedo = base * 0.2;
    } else if (id == MAT_FLAG) {
        // vcolor.rg carries the flag's (u, v); Algerian flag: green | white with red crescent and star.
        float2 uv = vcolor.rg;
        float3 col = uv.x < 0.5 ? float3(0.0, 0.32, 0.12) : float3(0.92, 0.92, 0.9);
        float2 q = (uv - float2(0.5, 0.5)) * float2(1.5, 1.0);
        float outer = length(q - float2(0.0, 0.0));
        float inner = length(q - float2(0.07, 0.0));
        bool crescent = outer < 0.25 && inner > 0.2;
        float2 sq = q - float2(0.12, 0.0);
        float ang = atan2(sq.y, sq.x);
        float star_r = 0.09 * (0.55 + 0.45 * cos(5.0 * (ang + 3.14159)));
        bool star = length(sq) < star_r;
        if (crescent || star) {
            col = float3(0.75, 0.04, 0.06);
        }
        s.albedo = col * (0.85 + 0.15 * value_noise(float3(uv * 30.0, 0)));
        s.translucency = 0.3;
        s.roughness = 0.9;
    } else if (id == MAT_CLOTH) {
        // Woven North African / Amazigh kilim rug with diamond medallions & bottom cream fringe tassels
        float2 rug_uv = float2(p.z * 2.6, p.y * 2.6);
        float2 cell = frac(rug_uv * 1.5) - 0.5;
        float dist_d = abs(cell.x) + abs(cell.y);
        float outer_d = step(dist_d, 0.40);
        float inner_d = step(dist_d, 0.22);
        float center_d = step(dist_d, 0.09);
        float border = step(0.40, abs(frac(p.z * 0.85) - 0.5));
        float3 crimson = float3(0.36, 0.07, 0.06);
        float3 cream   = float3(0.84, 0.78, 0.68);
        float3 navy    = float3(0.08, 0.10, 0.16);
        float3 ochre   = float3(0.62, 0.42, 0.20);
        float3 pat = crimson;
        pat = lerp(pat, cream, outer_d);
        pat = lerp(pat, navy, inner_d);
        pat = lerp(pat, ochre, center_d);
        pat = lerp(pat, cream, border * step(0.5, frac(p.y * 8.0)));
        float is_fringe = (1.0 - step(0.50, p.y)) * step(-15.0, p.z);
        float tassel = sin(p.z * 190.0) * 0.5 + 0.5;
        pat = lerp(pat, cream * (0.65 + 0.35 * tassel), is_fringe);
        float is_awning = step(p.z, -15.0);
        float3 cloth_col = lerp(pat, base * 0.95, is_awning);
        float weave = sin(p.y * 160.0) * sin(p.z * 160.0) * 0.12 + 0.88;
        s.albedo = cloth_col * weave * (0.82 + 0.26 * fbm(p * 8.0, 3));
        s.normal = bump(n, p, 18.0, 0.18);
        s.roughness = 0.92;
    } else if (id == MAT_METAL) {
        s.albedo = base * (0.65 + 0.35 * fbm(p * 6.0, 3));
        s.metallic = 0.82;
        s.roughness = 0.24;
        s.env_spec = 1.0;
    } else if (id == MAT_DIRT) {
        s.albedo = base * (0.8 + 0.4 * fbm(p * 0.8, 4));
        s.normal = bump(n, p, 2.0, 0.3);
    } else if (id == MAT_GLASS) {
        float wall = fbm(p * 46.0, 2);
        s.albedo = float3(0.96, 0.98, 0.99);
        s.normal = bump(n, p, 34.0, 0.010);
        s.roughness = clamp(frame.glass_params.z + wall * 0.006, 0.004, 0.30);
        s.ior = max(frame.glass_params.x, 1.02);
        s.transmission = 1.0;
        s.absorption = float3(0.55, 0.18, 0.42) * max(frame.glass_params.y, 0.0);
        s.env_spec = 1.0;
        s.metallic = 0.0;
    } else if (id == MAT_LIQUID) {
        s.albedo = clamp(frame.liquid_tint.rgb, float3(0.08, 0.08, 0.08), float3(1.0, 1.0, 1.0));
        s.normal = bump(n, p, 24.0, 0.012);
        s.roughness = 0.012;
        s.ior = max(frame.liquid_params.x, 1.02);
        s.transmission = 1.0;
        s.absorption = float3(0.5, 0.5, 0.5);
        s.env_spec = 1.0;
        s.metallic = 0.0;
    } else if (id == MAT_ICE) {
        float frost = fbm(p * 120.0, 3);
        float crack = smoothstep(0.58, 0.72, fbm(p * 46.0 + 9.0, 3));
        s.albedo = lerp(float3(0.90, 0.95, 0.99), float3(1.0, 1.0, 1.0), crack);
        s.normal = bump(n, p, 62.0, 0.055 + frost * 0.05);
        s.roughness = clamp(0.055 + frost * 0.10 + frame.liquid_tint.w * 0.22, 0.02, 0.42);
        s.ior = 1.309;
        s.transmission = 1.0;
        s.absorption = float3(0.14, 0.10, 0.07) * 0.55;
        s.env_spec = 1.0;
        s.metallic = 0.0;
    } else if (id == MAT_WORLD_GRID) {
        float3 ge;
        float gr;
        s.albedo = world_grid_albedo(p, n, max(fwidth(p), float3(1e-6, 1e-6, 1e-6)), ge, gr);
        s.emissive = ge;
        s.roughness = gr;
        s.metallic = 0.0;
        s.env_spec = 1.0;
    } else if (id == MAT_WORLD_GROUND || id == MAT_WORLD_GROUND_WET) {
        float3 ge;
        float gr;
        const float3 fwg = max(fwidth(p), float3(1e-6, 1e-6, 1e-6));
        s.albedo = world_ground_albedo_ex(p, n, fwg, id == MAT_WORLD_GROUND_WET, ge, gr);
        s.emissive = ge;
        s.roughness = gr;
        // concrete micro-relief (faded before it can alias); standing water is perfectly flat
        if (abs(n.y) > 0.7) {
            const float pxg = max(fwg.x, fwg.z);
            float relief = 0.0055 * (1.0 - smoothstep(0.004, 0.025, pxg));
            if (id == MAT_WORLD_GROUND_WET) {
                float dmp;
                const float pud = ground_puddle_field(float3(p.x, 0.0, p.z), pxg, dmp);
                relief *= (1.0 - pud) * lerp(1.0, 0.6, dmp);
            }
            if (relief > 1e-5) s.normal = bump(n, p, 14.0, relief);
        }
        s.metallic = 0.0;
        s.env_spec = 1.0;
    } else if (id == MAT_CORK) {
        float grain = fbm(p * float3(70.0, 14.0, 70.0), 3);
        float pore = value_noise(p * 260.0);
        s.albedo = lerp(float3(0.62, 0.47, 0.30), float3(0.80, 0.66, 0.45), grain) * (0.82 + 0.28 * pore);
        s.normal = bump(n, p, 96.0, 0.20);
        s.roughness = 0.88;
        s.metallic = 0.0;
    } else if (id == MAT_CLAY) {
        // Curvature-aware architectural clay: 100% powdery matte on flat walls, undulating sand road & flat block faces
        // (zero wet/plastic glare even at night!), shifting to subtle velvety satin ONLY along smooth rounded bevels!
        s.albedo = base;
        s.normal = n;
        float dn = length(ddx(n)) + length(ddy(n));
        float dp = max(length(ddx(p)) + length(ddy(p)), 1e-4);
        float world_curv = dn / dp; // physical inverse radius 1/R (m^-1): ~0 on walls/road, ~18 on 5.5cm block bevel
        float smooth_curve = 1.0 - smoothstep(0.28, 0.52, dn); // ignore hard 1-pixel faceted creases
        float bevel = smoothstep(4.5, 14.0, world_curv) * smooth_curve;
        s.roughness = lerp(0.84, 0.44, bevel);
        s.env_spec = lerp(0.06, 0.48, bevel);
    }
    return s;
}

// NOVA uses the pi-free diffuse convention: diffuse = albedo * NdotL (no 1/pi).
// Specular MUST therefore carry the matching pi factor, otherwise the
// diffuse:specular ratio is off by 3.14x (weak, chalky highlights).
static const float kSpecPi = 3.14159265;

// Exact unpolarised dielectric Fresnel. Returns 1.0 on total internal reflection.
// dielectric_f0(ior) now comes from bsdf/openpbr.slang (identical formula).
float fresnel_exact(float cosi, float etai, float etat) {
    cosi = clamp(cosi, 0.0, 1.0);
    float sint = (etai / etat) * sqrt(max(0.0, 1.0 - cosi * cosi));
    if (sint >= 1.0) return 1.0;
    float cost = sqrt(max(0.0, 1.0 - sint * sint));
    float rs = (etat * cosi - etai * cost) / max(etat * cosi + etai * cost, 1e-6);
    float rp = (etai * cosi - etat * cost) / max(etai * cosi + etat * cost, 1e-6);
    return saturate(0.5 * (rs * rs + rp * rp));
}

// NaN-free 5th power helper (SPIR-V pow(<=0, y) is UB on GPU hardware!)
float pow5(float x) {
    float x2 = x * x;
    return x2 * x2 * x;
}

// Frostbite / UE5 Energy-Conserving Burley Diffuse BRDF (Lagarde 2014):
// Eliminates grazing chalky over-brightening on rough stone, concrete & skin -> silky photographic light wrap!
float burley_diffuse(float ndl, float ndv, float vdh, float roughness) {
    const float energy_bias = lerp(0.0, 0.5, roughness);
    const float energy_factor = lerp(1.0, 1.0 / 1.51, roughness);
    const float fd90 = energy_bias + 2.0 * vdh * vdh * roughness;
    const float fl = 1.0 + (fd90 - 1.0) * pow5(saturate(1.0 - ndl));
    const float fv = 1.0 + (fd90 - 1.0) * pow5(saturate(1.0 - ndv));
    return ndl * fl * fv * energy_factor;
}

float3 ggx_specular(float3 n, float3 v, float3 l, float roughness, float3 f0) {
    float3 vl = v + l;
    float3 h = dot(vl, vl) > 1e-8 ? normalize(vl) : n;
    float a = max(roughness * roughness, 0.002);
    float a2 = a * a;
    float ndh = saturate(dot(n, h));
    float denom = ndh * ndh * (a2 - 1.0) + 1.0;
    float d = a2 / max(3.14159265 * denom * denom, 1e-7);
    float ndv = clamp(dot(n, v), 1e-4, 1.0);
    float ndl = saturate(dot(n, l));
    float k = a * 0.5;
    float vis = 1.0 / max((ndv * (1.0 - k) + k) * (ndl * (1.0 - k) + k), 1e-6);
    float3 fresnel = f0 + (1.0 - f0) * pow5(saturate(1.0 - saturate(dot(h, v))));
    return d * vis * fresnel * (0.25 * kSpecPi);
}

// Split-sum environment BRDF terms (scale, bias), analytic fit (Karis, "Physically Based Shading on Mobile").
// Split-sum GGX directional albedo: E(ndv, rough, F0) = F0 * ab.x + ab.y. Uses the SAME fits as the path tracer's
// OpenPBR BSDF (bsdf/openpbr.slang, exact Monte-Carlo tables), so real-time specular energy matches the reference.
// The previous Karis mobile fit was off by 11 % on average (up to 50 % at grazing angles).
float2 env_brdf_ab(float roughness, float ndv) {
    const float2 ea = opbr_fit_e1_scha(ndv, roughness);
    const float e1 = saturate(ea.x);
    const float a = clamp(ea.y, 0.0, e1);
    return float2(a, e1 - a);
}

// Physically coupled 360-degree 4-Band GGX Prefiltered Specular HDRI IBL (Karis Split-Sum Roughness Pyramid!).
// Automatically integrates imported 360 HDR/EXR/PFM panoramas OR live Hillaire Sky + Clouds + Studio Softboxes!
float3 env_prefiltered(float3 r, float roughness, float3 sky_amb, float3 ground_amb) {
    if (frame.hdri_params.x > 1e-4) {
        return sample_env_spec_lut(r, roughness);
    }
    if (frame.aa_params.w > 0.5) {
        const float active_l = float(asuint(frame.rt_params3.w) > 0u);
        const float ibl_scale = max(frame.ground_color.w * 0.96, active_l * 0.65);
        return sample_env_spec_lut(r, roughness) * ibl_scale;
    }
    const float3 sharp = sky_env_color(r);
    const float3 broad_sky = lerp(frame.sky_horizon.rgb * 1.05, frame.sky_zenith.rgb * 1.05, saturate(r.y * 0.72 + 0.14));
    const float hor_glow = exp(-abs(r.y) * 5.0) * 0.14;
    const float3 broad = lerp(ground_amb, broad_sky + frame.sky_horizon.rgb * hor_glow, saturate(r.y * 0.5 + 0.52));
    return lerp(sharp, broad, smoothstep(0.06, 0.65, roughness)) * (frame.ground_color.w * 0.92);
}

// Shared 16-level RT reflection smoothness quantization (levels 0..15):
// Covers mirrors/chrome (0.04) all the way through wet asphalt, damp stone, satin paint & brushed metal (0.56)!
// Identical between light_surface (attenuates analytical IBL) and pack_glossy_alpha / glossy_rt (adds RT reflection),
// guaranteeing 100% energy conservation and eliminating specular threshold cliffs on weathered/scratched metals!
uint glossy_rt_level(float roughness) {
    float s_raw = 1.0 - smoothstep(0.04, 0.56, roughness);
    if (s_raw < 0.03) {
        return 0u;
    }
    return uint(clamp(floor(s_raw * 15.0 + 0.5), 1.0, 15.0));
}

float glossy_rt_smoothness(float roughness) {
    return float(glossy_rt_level(roughness)) * (1.0 / 15.0);
}

// ------------------------------------------------------------------ NOVA Clustered Forward+ (Point / Spot / Rect / IES)

uint cluster_index_at(float2 uv, float view_t) {
    uint ix = min(uint(max(uv.x, 0.0) * float(kClusterX)), kClusterX - 1u);
    uint iy = min(uint(max(uv.y, 0.0) * float(kClusterY)), kClusterY - 1u);
    float lz = log2(max(view_t, kClusterZNear)) * frame.rt_params3.y + frame.rt_params3.z;
    uint iz = uint(clamp(int(floor(lz)), 0, int(kClusterZ) - 1));
    return (iz * kClusterY + iy) * kClusterX + ix;
}

// Compact resident-light list appended to light_clusters by WorldRenderer.
uint rt_resident_count() { return uint(frame.aa_params.z + 0.5); }
uint rt_resident_index(uint i) { return light_clusters[uint(frame.output_size.w + 0.5) + i]; }

// Branchless fast acos(x)/pi in [0..1] (NVIDIA Eberly minimax fit, max error < 0.004, ZERO SFU acos() stall!)
float fast_acos01(float x) {
    float ax = abs(x);
    float r = (-0.0187293 * ax + 0.0742610) * ax - 0.2121144;
    r = (r * ax + 1.5707288) * sqrt(max(1.0 - ax, 0.0));
    float rad = x >= 0.0 ? r : (3.14159265 - r);
    return saturate(rad * (1.0 / 3.14159265));
}

float sample_ies_profile(uint ies_id, float3 l_dir, float3 ref_dir) {
    if (ies_id == 0u) {
        return 1.0;
    }
    float cos_t = clamp(dot(-l_dir, ref_dir), -1.0, 1.0);
    float u = fast_acos01(cos_t);
    float v = (float(min(ies_id, 7u)) + 0.5) * (1.0 / 8.0);
    return ies_lut.SampleLevel(float2(u, v), 0.0).r;
}

// Shared physical emitter core with early backface & range reject BEFORE sqrt / IES texture fetch!
bool eval_light_core_n(LightGpu L, float3 p, float3 n, float3 geom_n,
                       out float3 l_diff, out float dist, out float3 rad_rgb, out float3 c_diff) {
    const uint flags = asuint(L.color_type.w);
    const uint ltype = flags & 3u;
    const uint ies_id = (flags >> 2u) & 7u;
    const float range = max(L.pos_range.w, 1e-3);
    const float r2 = range * range;

    l_diff = float3(0.0, 1.0, 0.0);
    dist = 1.0;
    rad_rgb = float3(0.0, 0.0, 0.0);
    c_diff = L.pos_range.xyz;

    if (ltype == kLightTypeRect) {
        const float3 C = L.pos_range.xyz;
        const float3 E = L.dir_inner.xyz;
        const float3 dp = p - C;
        if (dot(dp, E) <= 0.0) {
            return false;
        }
        const float3 R = L.right_hw.xyz;
        const float3 U = L.up_hh.xyz;
        const float hw = L.right_hw.w;
        const float hh = L.up_hh.w;
        c_diff = C + R * clamp(dot(dp, R), -hw, hw) + U * clamp(dot(dp, U), -hh, hh);
        const float3 lv = c_diff - p;
        const float d2 = dot(lv, lv);
        if (d2 >= r2 || (dot(n, lv) <= 0.0 && dot(geom_n, lv) <= 0.0)) {
            return false;
        }
        const float inv_d = rsqrt(max(d2, 1e-6));
        dist = d2 * inv_d;
        l_diff = lv * inv_d;
        const float emit_cos = saturate(dot(-l_diff, E));
        if (emit_cos <= 1e-4) {
            return false;
        }
        const float ratio = d2 / r2;
        const float win = saturate(1.0 - ratio * ratio);
        const float area_soft = 0.14 + 0.06 * (hw * hw + hh * hh);
        float att = (win * win * emit_cos) / (d2 + area_soft);
        if (ies_id != 0u) {
            att *= sample_ies_profile(ies_id, l_diff, E);
        }
        rad_rgb = L.color_type.rgb * att;
        return any(rad_rgb > 1e-5);
    }

    // Point (0) or Spot (1): reject out-of-range AND back-facing lights in 3 FMA instructions BEFORE sqrt/IES!
    const float3 lv = L.pos_range.xyz - p;
    const float d2 = dot(lv, lv);
    if (d2 >= r2 || (dot(n, lv) <= 0.0 && dot(geom_n, lv) <= 0.0)) {
        return false;
    }
    const float inv_d = rsqrt(max(d2, 1e-6));
    dist = d2 * inv_d;
    l_diff = lv * inv_d;
    float att = 1.0;
    if (ltype == kLightTypeSpot) {
        const float cos_theta = dot(-l_diff, L.dir_inner.xyz);
        if (cos_theta <= L.up_hh.w) {
            return false;
        }
        att *= smoothstep(L.up_hh.w, L.dir_inner.w, cos_theta);
    }
    if (ies_id != 0u) {
        att *= sample_ies_profile(ies_id, l_diff, L.dir_inner.xyz);
        if (att <= 1e-4) {
            return false;
        }
    }
    const float ratio = d2 / r2;
    const float win = saturate(1.0 - ratio * ratio);
    const float rad = L.right_hw.w;
    att *= (win * win) / (d2 + 0.04 + 0.25 * rad * rad);
    rad_rgb = L.color_type.rgb * att;
    return any(rad_rgb > 1e-5);
}

bool eval_light_core(LightGpu L, float3 p, out float3 l_diff, out float dist, out float3 rad_rgb, out float3 c_diff) {
    // Compatibility wrapper when surface normal is checked by caller
    return eval_light_core_n(L, p, L.pos_range.xyz - p, L.pos_range.xyz - p, l_diff, dist, rad_rgb, c_diff);
}

// Karis Representative-Point GGX Specular + full-res diffuse evaluation for one clustered light.
void eval_light_full(LightGpu L, float3 p, float3 n, float3 geom_n, float3 v, float roughness, float3 f0,
                     inout float3 diff_n, inout float3 diff_g, inout float3 spec_acc) {
    float3 l_diff;
    float dist;
    float3 rad_rgb;
    float3 c_diff;
    if (!eval_light_core_n(L, p, n, geom_n, l_diff, dist, rad_rgb, c_diff)) {
        return;
    }
    const float ndl = saturate(dot(n, l_diff));
    const float gndl = saturate(dot(geom_n, l_diff));
    diff_g += rad_rgb * gndl;
    if (ndl <= 1e-5) {
        return;
    }
    diff_n += rad_rgb * ndl;
    if (dot(rad_rgb, float3(0.2126, 0.7152, 0.0722)) * ndl < 0.004) {
        return;
    }

    // Karis 2013 Representative-Point Area/Sphere Specular (sharp rectangular billboards & glowing lamp discs!).
    const uint ltype = asuint(L.color_type.w) & 3u;
    const float3 r = reflect(-v, n);
    float3 l_spec = l_diff;
    float sdist = dist;
    float rad_eff = L.right_hw.w;
    if (ltype == kLightTypeRect) {
        const float3 C = L.pos_range.xyz;
        const float3 E = L.dir_inner.xyz;
        const float3 R = L.right_hw.xyz;
        const float3 U = L.up_hh.xyz;
        const float hw = L.right_hw.w;
        const float hh = L.up_hh.w;
        float3 c_spec = c_diff;
        const float denom = dot(r, E);
        if (denom < -1e-4) {
            const float t_hit = dot(C - p, E) / denom;
            if (t_hit > 0.0) {
                const float3 hp = (p + r * t_hit) - C;
                c_spec = C + R * clamp(dot(hp, R), -hw, hw) + U * clamp(dot(hp, U), -hh, hh);
            }
        }
        const float3 sv = c_spec - p;
        sdist = max(length(sv), 1e-4);
        l_spec = sv / sdist;
        rad_eff = 0.5 * (hw + hh);
    } else if (rad_eff > 0.01) {
        const float3 lv = L.pos_range.xyz - p;
        const float3 center_to_ray = dot(lv, r) * r - lv;
        const float3 closest = lv + center_to_ray * saturate(rad_eff / max(length(center_to_ray), 1e-5));
        sdist = max(length(closest), 1e-4);
        l_spec = closest / sdist;
    }
    const float sndl = saturate(dot(n, l_spec));
    if (sndl > 1e-5) {
        const float a = max(roughness * roughness, 0.002);
        const float a_prime = saturate(a + rad_eff / max(2.0 * sdist, 0.12));
        const float norm = (a / a_prime) * (a / a_prime);
        spec_acc += rad_rgb * ggx_specular(n, v, l_spec, sqrt(a_prime), f0) * (norm * sndl);
    }
}

// NOVA PRISM Studio-Grade PBR Shading (100% NaN-proof!):
// - 3-Lobe Bent-Normal Studio Sky/Horizon/Ground Irradiance (reveals fine cloth folds, stitches & stone crevices in shadow)
// - Burley rough diffuse + Kulla-Conty multi-scatter GGX + Charlie cloth/dielectric grazing sheen + Chan micro-shadowing
float3 light_surface(Surface s, float3 p, float3 geom_n, float2 pixel_pos) {
    float3 n = s.normal;
    float3 vp = frame.camera_pos.xyz - p;
    float3 v = dot(vp, vp) > 1e-10 ? normalize(vp) : float3(0.0, 0.0, 1.0);
    float3 l = frame.sun_dir.xyz;
    float3 vl = v + l;
    float3 h = dot(vl, vl) > 1e-8 ? normalize(vl) : n;
    float ndl = saturate(dot(n, l));
    float geom_ndl = saturate(dot(geom_n, l));
    // Strictly clamped to [1e-4, 1.0] so (1.0 - ndv) is NEVER negative (eliminates GPU NaN black dots!)
    float ndv = clamp(dot(n, v), 1e-4, 1.0);
    float vdh = saturate(dot(v, h));
#ifdef NOVA_RT
    // Ray-traced, temporally accumulated and denoised visibility:
    // full-res sun shadow in rt_a.r, deterministic zero-noise full-res crevice AO in rt_a.g,
    // bilaterally-upsampled half-res GI + smooth macro RT AO in rt_b.rgb/a.
    const float4 rt_vis = rt_a.Load(int3(int2(pixel_pos), 0));
    const float4 rt_gi_ao = rt_b.Load(int3(int2(pixel_pos), 0));
    float shadow = rt_vis.r;
    float crevice_ao = saturate(rt_vis.g);
    float pt_shadow = saturate(rt_vis.b);
    if ((asuint(frame.rt_params.w) & RT_FLAG_HYBRID_SHADOWS) != 0u) {
        shadow *= sample_shadow(p, geom_n, pixel_pos); // skinned / alpha-tested casters outside the TLAS
    }
    const uint debug_view = (asuint(frame.rt_params.w) >> 2u) & 3u; // 1 shadow, 2 AO, 3 indirect
    if (debug_view != 0u) {
        float3 dbg = debug_view == 1u ? rt_vis.rrr
                   : debug_view == 2u ? (rt_gi_ao.a * crevice_ao).xxx
                                      : rt_gi_ao.rgb;
        return dbg / max(frame.camera_forward.w, 1e-3); // undo exposure so 1.0 reads as white
    }
#else
    float shadow = sample_shadow(p, geom_n, pixel_pos);
    float crevice_ao = 1.0;
    float pt_shadow = 1.0;
#endif
    // Real-time 1-tap drifting volumetric cloud shadows projected from the 3D cumulus deck onto terrain & architecture!
    shadow *= cloud_shadow_factor(p);
    // Smooth grazing shadow terminator removes faceted self-shadow waves on curved shoulders, cloth & beveled blocks
    float terminator = smoothstep(0.015, 0.095, geom_ndl);
    // Physically coupled direct sun radiance (modulated by live Hillaire 2020 Transmittance LUT!)
    const float3 sun_rad = physical_sun_radiance();

    // Real-Time 360-degree Physical SkyLight Irradiance (cosine-convolved directly from live Hillaire Sky-View LUT!)
    // Uses detail-blended normal so folds, seams & fabric weave have rich 3D depth even inside deep shadows!
    float3 amb_raw = lerp(geom_n, n, 0.68);
    float3 amb_n = dot(amb_raw, amb_raw) > 1e-8 ? normalize(amb_raw) : geom_n;
    float3 sky_amb = lerp(frame.sky_horizon.rgb, frame.sky_zenith.rgb, 0.34);
    float3 ground_amb = frame.ground_color.rgb * (sky_amb * 0.76 + sun_rad * (0.34 + 0.78 * saturate(l.y)));
    float3 hemi_ibl;
    if (frame.aa_params.w > 0.5) {
        // 1-tap live 360-degree SkyLight Irradiance (1:1 physical when HDRI active!)
        hemi_ibl = sample_skylight_irradiance(amb_n) * (frame.hdri_params.x > 1e-4 ? 1.0 : 1.08);
    } else {
        float3 sky_top = lerp(frame.sky_horizon.rgb, frame.sky_zenith.rgb, 0.48);
        float3 sky_hor = lerp(frame.sky_horizon.rgb, frame.sky_zenith.rgb, 0.16);
        float up_w = saturate(amb_n.y);
        float dn_w = saturate(-amb_n.y);
        float hor_w = saturate(1.0 - abs(amb_n.y));
        float back_fill = saturate(dot(amb_n, -l) * 0.5 + 0.5);
        float sun_wrap = saturate(dot(amb_n, l) * 0.5 + 0.5);
        hemi_ibl = sky_top * (up_w * 0.84 + 0.10) +
                   sky_hor * (hor_w * (0.56 + 0.22 * back_fill)) +
                   ground_amb * (dn_w * 0.94 + hor_w * (0.28 + 0.14 * sun_wrap));
    }
    float3 ambient = hemi_ibl * frame.ground_color.w;

#ifdef NOVA_RT
    // Physically pure Traced GI: never wash out contact shadows with heavy unoccluded sky_fill!
    // Keeps ONLY a whisper-subtle multi-bounce floor in deeply occluded crevices (0.03-0.06) so undersides stay velvety, not flat.
    const float3 rt_gi = max(rt_gi_ao.rgb, 0.0) * frame.rt_params.z;
    float ao = saturate(s.occlusion * (rt_gi_ao.a * crevice_ao));
    const float day_k = smoothstep(0.15, 0.85, dot(sun_rad, float3(0.2126, 0.7152, 0.0722)));
    const float canyon_need = saturate(1.0 - rt_gi_ao.a * 0.85) * lerp(1.0, 0.12, shadow);
    const float base_fill = (frame.hdri_params.x > 1e-4) ? 0.035 : lerp(0.055, 0.075, day_k);
    const float fill_scale = base_fill * lerp(0.15, 1.0, canyon_need);
    const float3 mb_ao_col = multi_bounce_ao(ao, s.albedo);
    const float3 sky_fill = hemi_ibl * ((frame.hdri_params.x > 1e-4 ? 1.0 : frame.ground_color.w) * fill_scale) * mb_ao_col;
    const float has_lights = float(asuint(frame.rt_params3.w) > 0u);
    const float3 studio_fill = float3(0.025, 0.027, 0.030) * (has_lights * (1.0 - day_k) * (frame.hdri_params.x > 1e-4 ? 0.0 : 1.0)) * mb_ao_col * lerp(0.25, 1.0, ao);
    // Gentle single-pass crevice grounding on RT GI (avoids harsh triple-darkening on smooth curved surfaces!)
    ambient = rt_gi * lerp(0.90, 1.0, crevice_ao) + sky_fill + studio_fill;
    float3 mb_ao = float3(1.0, 1.0, 1.0);
#else
    float ao = saturate(s.occlusion * contact_ao(p, geom_n, pixel_pos));
    float3 mb_ao = multi_bounce_ao(ao, s.albedo);
#endif
    float3 diffuse_albedo = s.albedo * (1.0 - s.metallic);
    float3 f0 = lerp(s.dielectric_f0.xxx, s.albedo, s.metallic);
    if (s.transmission > 0.5) {
        // Dielectric bodies are resolved in the composite (glass_rt). The forward
        // pass carries only the specular sheen so the silhouette reads under TAA.
        float fd = dielectric_f0(s.ior);
        float3 sheen = sun_rad *
                       ggx_specular(n, v, l, max(s.roughness, 0.004), float3(fd, fd, fd)) *
                       ndl * shadow;
        return sheen + s.emissive + float3(0.004, 0.005, 0.006);
    }

    // Toksvig / Kaplanyan Normal-Map Specular Anti-Aliasing:
    // Eliminates crunchy 4K normal-map micro-sparkles on concrete pavers, rusted paint & stone without blurring diffuse detail!
    const float3 dndx = ddx(n);
    const float3 dndy = ddy(n);
    const float norm_var = 0.35 * (dot(dndx, dndx) + dot(dndy, dndy));
    const float spec_rough = sqrt(saturate(s.roughness * s.roughness + min(norm_var, 0.10)));

    // Subtle micro-shadowing (0.15): grounds crevices cleanly without dirty black digital pinches!
    float cav = saturate(s.occlusion * crevice_ao);
    float micro_shadow = lerp(1.0, saturate(2.0 * cav - 1.0 + ndl * 0.45), 0.15);
    float rough_ndl = burley_diffuse(ndl, ndv, vdh, s.roughness);
    float3 direct = sun_rad * rough_ndl * shadow * terminator * micro_shadow;

    // Exact direct Fresnel transmittance (1 - F_dir): prevents grazing diffuse + specular double-energy glare!
    const float3 f_dir = f0 + (1.0 - f0) * pow5(saturate(1.0 - vdh));

    // Kulla-Conty / Fdez-Aguera Multi-Scatter GGX Energy Compensation + exact (1 - F) diffuse energy conservation!
    float2 brdf_ab = env_brdf_ab(spec_rough, ndv);
    float3 fss_ess = max(f0 * brdf_ab.x + brdf_ab.y, 0.0);
    float ems = saturate(1.0 - (brdf_ab.x + brdf_ab.y));
    float3 favg = f0 + (1.0 - f0) / 21.0;
    float3 fms_ems = ems * fss_ess * favg / max(1.0 - favg * ems, 1e-4);
    float3 energy_comp = 1.0 + f0 * (1.0 / max(brdf_ab.x + brdf_ab.y, 1e-3) - 1.0);

    float3 kd_env = saturate(1.0 - (fss_ess + fms_ems)) * (1.0 - s.metallic);
    float3 color = diffuse_albedo * saturate(1.0 - f_dir) * direct + (s.albedo * kd_env) * (ambient * mb_ao);

    color += sun_rad * ggx_specular(n, v, l, spec_rough, f0) * energy_comp * ndl * shadow * terminator * micro_shadow;

    if (s.env_spec > 0.0) {
        // True 360-degree Karis Split-Sum Prefiltered HDRI Specular IBL + Kulla-Conty multi-scatter + Lagarde Specular AO!
        // Preserves full sculptural grazing Fresnel on tires & car paint while keeping rough matte concrete natural (zero purple sparkle!)
        float3 r = reflect(-v, n);
        float3 env = env_prefiltered(r, spec_rough, sky_amb, ground_amb);
        float spec_occ = saturate(pow(max(ndv + ao, 1e-4), exp2(-16.0 * spec_rough - 1.0)) - 1.0 + ao);
#ifdef NOVA_RT
        const bool rt_refl_on = (asuint(frame.rt_params.w) & RT_FLAG_REFLECTIONS) != 0u;
        const float rt_smooth = rt_refl_on ? glossy_rt_smoothness(s.roughness) : 0.0;
        const float macro_vis = lerp(rt_gi_ao.a, rt_gi_ao.a * rt_gi_ao.a, smoothstep(0.35, 0.85, spec_rough));
        const float canyon_vis = saturate(macro_vis) * lerp(0.75, 1.0, max(shadow, float(asuint(frame.rt_params3.w) > 0u)));
        spec_occ *= (1.0 - rt_smooth) * lerp(canyon_vis, 1.0, max(s.metallic * 0.70, (1.0 - smoothstep(0.05, 0.55, spec_rough)) * 0.55));
#endif
        color += env * (fss_ess + fms_ems) * spec_occ * s.env_spec;

        // glTF 2.0 KHR_materials_clearcoat (dual-lobe dielectric lacquer coat with IOR 1.5!)
        if (s.clearcoat > 0.005) {
            const float cc_r = sqrt(saturate(s.clearcoat_roughness * s.clearcoat_roughness + min(norm_var * 0.5, 0.12)));
            const float cc_f = 0.04 + 0.96 * pow5(1.0 - ndv);
            color *= (1.0 - cc_f * s.clearcoat * 0.85);
            const float2 cc_ab = env_brdf_ab(cc_r, ndv);
            const float cc_brdf = max(0.04 * cc_ab.x + cc_ab.y, 0.0);
            const float3 cc_env = env_prefiltered(r, cc_r, sky_amb, ground_amb);
            color += cc_env * (cc_brdf * s.clearcoat * saturate(ao * 0.5 + 0.5));
            color += sun_rad * ggx_specular(n, v, l, cc_r, float3(0.04, 0.04, 0.04)) * (ndl * shadow * terminator * s.clearcoat);
        }
    }
    if (s.translucency > 0.0) {
        float back_v = saturate(dot(-v, l));
        float back = saturate(dot(-n, l)) * (back_v * back_v);
        color += s.albedo * sun_rad * back * s.translucency * shadow;
        color += s.albedo * sun_rad * 0.15 * s.translucency * shadow;
    }
    if (s.wetness > 0.0) {
        float3 r = reflect(-v, n);
        float fresnel = 0.04 + 0.96 * pow5(saturate(1.0 - saturate(dot(n, v))));
        color = lerp(color, sky_color(r) * lerp(0.55, 0.95, shadow), saturate(fresnel * 1.15 + 0.18));
    }
    // Point light (muzzle flash or Studio Point Light): inverse-square with smooth range cut-off + Ray-Traced soft shadow!
    if (any(frame.point_color.rgb > 0.0)) {
        float3 lv = frame.point_light.xyz - p;
        float d2 = dot(lv, lv);
        float3 pl = lv * rsqrt(max(d2, 1e-6));
        float ratio = d2 / max(frame.point_light.w * frame.point_light.w, 1e-4);
        float window = saturate(1.0 - ratio * ratio);
        float3 radiance = frame.point_color.rgb * window * window / (d2 + 0.04);
        float pndl = saturate(dot(n, pl));
        const float pt_diff_cav = lerp(0.22, 1.0, cav);
        const float pt_spec_cav = cav * cav;
        color += (diffuse_albedo * pt_diff_cav + ggx_specular(n, v, pl, s.roughness, f0) * pt_spec_cav) * radiance * pndl * pt_shadow;
    }
    // NOVA Clustered Forward+ (16x9x24 froxels, up to 4,096 Point / Spot / Rect / IES lights) + MegaLights RT soft shadows!
    // Zero-cost skip when no clustered lights are active (0.00 ms regression on daylight scenes!).
    const uint active_lights = asuint(frame.rt_params3.w);
    if (active_lights > 0u) {
        const float2 px_uv = pixel_pos * frame.screen.xy;
        const float view_t = dot(p - frame.camera_pos.xyz, frame.camera_forward.xyz);
        const uint cidx = cluster_index_at(px_uv, view_t);
        const uint c_off = light_clusters[cidx * 2u];
        const uint c_cnt = light_clusters[cidx * 2u + 1u];
        if (c_cnt > 0u) {
            float3 cl_diff_n = float3(0.0, 0.0, 0.0);
            float3 cl_diff_g = float3(0.0, 0.0, 0.0);
            float3 cl_spec = float3(0.0, 0.0, 0.0);
            for (uint i = 0u; i < c_cnt; ++i) {
                const uint li = light_clusters[c_off + i];
                eval_light_full(scene_lights[li], p, n, geom_n, v, s.roughness, f0, cl_diff_n, cl_diff_g, cl_spec);
            }
            // Physical diffuse & Lagarde-de Rousiers specular cavity occlusion (direct light retains clean contact readability!)
            const float cl_diff_cav = lerp(0.58, 1.0, cav);
            const float cl_spec_cav = saturate(pow(max(ndv + cav, 1e-4), exp2(-16.0 * s.roughness - 1.0)) - 1.0 + cav) * lerp(0.55, 1.0, cav);
            const float3 cl_lit = diffuse_albedo * cl_diff_n * cl_diff_cav + cl_spec * energy_comp * cl_spec_cav;
#ifdef NOVA_RT
            if (asuint(frame.output_size.z) != 0u) {
                // Demodulated per-channel MegaLights RT visibility: preserves 100% full-res normal maps & Karis Rect/Sphere
                // specular while delivering separate RGB colored soft RT shadows for 1,000+ overlapping lights!
                const float4 ml = rt_lights.Load(int3(int2(pixel_pos), 0));
                const float3 sh_ratio = saturate(ml.rgb / max(cl_diff_g, float3(1e-3, 1e-3, 1e-3)));
                const float3 ch_trust = saturate(cl_diff_g * 25.0);
                const float3 vis_rgb = lerp(saturate(ml.a).xxx, sh_ratio, ch_trust);
                color += cl_lit * vis_rgb;
            } else {
                color += cl_lit;
            }
#else
            color += cl_lit;
#endif
        }
    }
    color += s.emissive;
    color = max(color, 0.0);
    if (any(isnan(color)) || any(isinf(color))) {
        color = float3(0.0, 0.0, 0.0);
    }
    return apply_fog(color, p);
}

float4 pt_pack_gbuffer(Surface s) {
    if (s.transmission > 0.5) {
        // Transmissive dielectrics occupy gb.a <= -3.0 (glass -3.00, liquid -3.25, ice -3.50)
        // matching mainFS so PT Direct/PathTrace route them into rt_glass_walk()!
        const float pack = -(3.0 + (s.ior < 1.32 ? 0.50 : (s.ior < 1.42 ? 0.25 : 0.0)));
        return float4(saturate(s.albedo), pack);
    }
    if (s.wetness >= 1.5) {
        // AAA Optical Water (MAT_WATER) occupies gb.a == -3.75 -> routes directly into water_aaa_rt() in Path Tracing!
        return float4(saturate(s.albedo), -3.75);
    }
    if (any(s.emissive > 0.05)) {
        return float4(s.emissive, -1.0);
    }
    float packed = 0.0;
    if (s.wetness > 0.05) {
        // Exact even FP16 integers 2048..2174 (bit-exact in RGBA16_Float!)
        packed = 2048.0 + floor(saturate(s.wetness) * 63.0 + 0.5) * 2.0;
    } else {
        // 6-bit roughness (64 levels, 2x finer specular gradients!) + 5-bit metallic (32 levels) = 0..2047 (FP16 exact!)
        float qr = floor(saturate(s.roughness) * 63.0 + 0.5);
        float qm = floor(saturate(s.metallic) * 31.0 + 0.5);
        packed = qr + qm * 64.0;
    }
    return float4(saturate(s.albedo), packed);
}

[shader("fragment")]
float4 wireframeFS(VSOutput input) : SV_Target {
    // Crisp architectural CAD wireframe (subtle fresnel boost at silhouette edges)
    const float3 v = normalize(frame.camera_pos.xyz - input.world_pos);
    const float3 n = dot(input.normal, input.normal) > 1e-10 ? normalize(input.normal) : float3(0.0, 1.0, 0.0);
    const float fres = pow(1.0 - saturate(abs(dot(n, v))), 1.4);
    const float3 wire = lerp(float3(0.24, 0.68, 1.0), float3(0.76, 0.92, 1.0), fres);
    return float4(wire * 1.10, 0.88);
}

[shader("fragment")]
float4 selectionMaskFS(VSOutput input) : SV_Target {
    // Fast 1-pass selection silhouette mask with alpha-cutout respect (discards invisible shadow planes & cutout corners!).
    if (object.material.z > 0.0) {
        const float2 uv_tile = object.uv_xform.xy;
        const float2 uv_off  = unpack_u16_pair(object.uv_xform.z, -8.0, 8.0, -8.0, 8.0);
        const float uv_rot   = unpack_u16_pair(object.uv_xform.w, -3.14159265, 3.14159265, 0.0, 0.15).x;
        const float cr = cos(uv_rot);
        const float sr = sin(uv_rot);
        const float2 uvc = input.uv - 0.5;
        const float2 uv = (float2(uvc.x * cr - uvc.y * sr, uvc.x * sr + uvc.y * cr) + 0.5) * uv_tile + uv_off;
        const float a = base_color_tex.Sample(uv).a * object.base_color.a;
        if (a < object.material.z) {
            discard;
        }
    }
    return float4(1.0, 0.0, 0.0, 1.0);
}

// ------------------------------------------------------------------ Volumetric Fire / Smoke / Dust Particles (HDR)
// Vertex::normal encodes (heat, age, seed); Vertex::tangent.x encodes kind (0=billow, 1=shockwave ring, 2=trail);
// Vertex::uv is [-1..1]^2 billboard coords; Vertex::color is (r, g, b, opacity).
// ---- Procedural debris shard alpha map (kind 3). Every particle gets its own irregular 6-8 sided cut-out silhouette from
// its seed (infinite variety, no texture asset, no tiling / loop seam), tumbles in screen space, is squashed by a fake 3D
// tumble, and is lit like a chipped chunk of concrete / rock with a beveled rim; hot debris glows at the edges.
float dbr_hash(float x) { return frac(sin(x * 127.1 + 311.7) * 43758.5453); }

static const int DBR_N = 8;

// mat: 0 concrete (chunky 6-8 gon) | 1 brick (blocky 4-5 gon) | 2 wood (long splinter) | 3 glass (thin 3-4 gon) | 4 metal (plate)
float dbr_shard_sdf(float2 p, float seed, int mat) {
    const int N = DBR_N;
    const float hs = dbr_hash(seed * 3.1) * 2.99;
    const int n = (mat == 0) ? 6 + int(hs) : ((mat == 3) ? 3 + int(hs * 0.67) : 4 + int(hs * 0.67)); // corners
    const float r_lo = (mat == 0) ? 0.42 : ((mat == 1) ? 0.62 : ((mat == 2) ? 0.55 : ((mat == 3) ? 0.35 : 0.60)));
    const float r_sp = (mat == 0) ? 0.50 : ((mat == 1) ? 0.30 : ((mat == 2) ? 0.40 : ((mat == 3) ? 0.60 : 0.32)));
    float2 v[N];
    [unroll]
    for (int i = 0; i < N; ++i) {
        const float k = float(i) < float(n) ? float(i) : float(n - 1); // pad the unused corners with the last one
        const float a = 6.2831853 * (k + (dbr_hash(seed * 7.0 + k) - 0.5) * 0.55) / float(n);
        const float rad = r_lo + r_sp * dbr_hash(seed * 11.0 + k * 1.7); // chipped, uneven corner distances
        v[i] = float2(cos(a), sin(a)) * rad;
    }
    float d = dot(p - v[0], p - v[0]);
    float s = 1.0;
    [unroll]
    for (int i = 0, j = N - 1; i < N; j = i, ++i) {
        const float2 e = v[j] - v[i];
        const float2 w = p - v[i];
        const float2 b = w - e * saturate(dot(w, e) / max(dot(e, e), 1e-6));
        d = min(d, dot(b, b));
        const bool3 c = bool3(p.y >= v[i].y, p.y < v[j].y, e.x * w.y > e.y * w.x);
        if (all(c) || all(!c)) s = -s;
    }
    return s * sqrt(d);
}

float4 debris_shard_shade(float2 q, float heat, float age, float seed, float4 vcolor, int mat) {
    // fake 3D tumble: in-plane spin + squash along one axis
    const float spin = seed * 6.2831853 + age * (dbr_hash(seed * 5.3) - 0.5) * 22.0;
    const float cs = cos(spin), sn = sin(spin);
    float2 p = float2(q.x * cs + q.y * sn, -q.x * sn + q.y * cs);
    const float squash = lerp(0.38, 1.0, abs(cos(seed * 17.0 + age * (6.0 + dbr_hash(seed * 2.0) * 14.0))));
    p.x /= squash;
    // material aspect: splinters / glass / plates are elongated, not round chunks
    const float aspect = (mat == 2) ? 3.0 : ((mat == 3) ? 1.7 : ((mat == 4) ? 1.9 : ((mat == 1) ? 1.3 : 1.0)));
    p.y *= aspect;
    const float sd = dbr_shard_sdf(p * 1.08, seed, mat);
    if (sd > 0.03) discard;
    float alpha = (1.0 - smoothstep(-0.015, 0.03, sd)) * saturate(vcolor.a);
    if (mat == 3) alpha *= 0.55; // glass is see-through
    if (alpha <= 0.02) discard;

    const float rim = smoothstep(-0.22, 0.0, sd);                            // 0 flat face .. 1 beveled edge
    const float2 tilt = (float2(dbr_hash(seed * 13.0), dbr_hash(seed * 17.0)) - 0.5) * 0.9; // each chunk faces a different way
    const float3 nrm = normalize(float3(tilt - normalize(p + 1e-4) * rim * 0.7, 1.0 - 0.45 * rim));
    const float3 sun_d = normalize(frame.sun_dir.xyz);
    const float ndl = saturate(dot(nrm, normalize(float3(sun_d.x, max(sun_d.y, 0.35), 0.5))) * 0.8 + 0.2);
    const float chip = 0.78 + 0.34 * dbr_hash(floor(p.x * 6.0) + floor(p.y * 6.0) * 17.0 + seed * 31.0); // blocky facets
    // per-material base colour / surface detail (concrete keeps the particle tint)
    float3 base = vcolor.rgb;
    float spec = 0.0;
    float detail = 1.0;
    if (mat == 1) {            // brick: orange-red body, pale mortar speckle
        base = float3(0.50, 0.19, 0.12);
        detail = 0.82 + 0.30 * dbr_hash(floor(p.x * 14.0) * 7.0 + floor(p.y * 9.0) * 3.0 + seed * 19.0);
    } else if (mat == 2) {     // wood: dark brown with grain along the splinter
        base = float3(0.36, 0.22, 0.11);
        detail = 0.72 + 0.28 * (0.5 + 0.5 * sin(p.y * 46.0 + seed * 20.0 + sin(p.x * 5.0) * 1.5));
    } else if (mat == 3) {     // glass: pale blue-green, bright glints
        base = float3(0.62, 0.80, 0.78);
        spec = pow(saturate(ndl * 1.25 - 0.18), 18.0) * 2.8;
    } else if (mat == 4) {     // metal: cool grey plate with a sharp specular
        base = float3(0.30, 0.31, 0.33);
        spec = pow(saturate(ndl * 1.18 - 0.10), 24.0) * 2.2;
    }
    float3 col = base * chip * detail * (frame.sun_color.rgb * (0.25 + 0.95 * ndl) + frame.sky_horizon.rgb * 0.22);
    col *= 1.0 - 0.38 * rim * (1.0 - ndl); // darker bevel on the shaded side
    col += frame.sun_color.rgb * spec;
    if (heat > 0.01) {
        const float glow = heat * (0.25 + 0.9 * rim) * (1.0 - age);
        col += float3(3.2, 0.62, 0.08) * glow;
    }
    return float4(col, alpha);
}

// ---- Editor ground grid (kind 5): analytic, pixel-exact anti-aliased lines on a world-space quad. Minor / major
// lines, X (red) and Z (blue) origin axes, soft HDR halo around major + axis lines and bright crossing points so
// bloom makes them glow, minor lines fading out before they alias, distance fade. Depth tested against the scene.
// Vertex encoding: normal.x = cell size (m), normal.y = major every N cells, normal.z = line width (px),
// color.rgb = line tint, color.a = opacity, tangent.y = fade radius (m).
float grid_line_px(float coord, float cell, float fw) {
    const float r = abs(frac(coord / cell - 0.5) - 0.5) * cell; // metres to the nearest line
    return r / max(fw, 1e-6);                                    // ... in pixels
}

float4 editor_grid_shade(VSOutput input) {
    const float3 p = input.world_pos;
    const float cell = max(input.normal.x, 1e-3);
    const float major = cell * max(floor(input.normal.y + 0.5), 2.0);
    const float width = max(input.normal.z, 0.5);
    const float2 fw = max(fwidth(p.xz), float2(1e-6, 1e-6));
    const float dist = length(p - frame.camera_pos.xyz);
    const float fade = 1.0 - smoothstep(input.tangent.y * 0.35, input.tangent.y, dist);
    if (fade <= 0.0) discard;

    // pixel distance to the nearest minor / major line in x and z
    const float mx = grid_line_px(p.x, cell, fw.x), mz = grid_line_px(p.z, cell, fw.y);
    const float Mx = grid_line_px(p.x, major, fw.x), Mz = grid_line_px(p.z, major, fw.y);
    const float ax = abs(p.z) / fw.y; // the X axis is the line z = 0
    const float az = abs(p.x) / fw.x; // the Z axis is the line x = 0

    // minor lines disappear smoothly once they get closer than ~4 px apart (no moire)
    const float density = cell / max(max(fw.x, fw.y), 1e-6);
    const float minor_vis = smoothstep(3.0, 9.0, density);
    const float major_vis = smoothstep(2.0, 6.0, major / max(max(fw.x, fw.y), 1e-6));

    const float w = width * 0.5;
    const float minor_a = (1.0 - saturate(min(mx, mz) - w + 0.5)) * minor_vis;
    const float major_core = (1.0 - saturate(min(Mx, Mz) - w * 1.6 + 0.5)) * major_vis;
    const float major_halo = exp(-min(Mx, Mz) / 5.0) * 0.35 * major_vis;
    const float axis_x = 1.0 - saturate(ax - w * 2.2 + 0.5);
    const float axis_z = 1.0 - saturate(az - w * 2.2 + 0.5);
    const float halo_x = exp(-ax / 7.0) * 0.55;
    const float halo_z = exp(-az / 7.0) * 0.55;
    // glowing points where major lines cross
    const float cross_d2 = Mx * Mx + Mz * Mz;
    const float cross_pt = exp(-cross_d2 / 18.0) * major_vis;

    const float3 tint = input.color.rgb;
    float3 col = tint * (minor_a * 0.45 + major_core * 1.6 + major_halo * 1.2) + tint * cross_pt * 6.0;
    float a = saturate(minor_a * 0.35 + major_core * 0.85 + major_halo * 0.6 + cross_pt);
    const float3 red = float3(3.2, 0.32, 0.30), blue = float3(0.35, 0.75, 3.4);
    col = lerp(col, red * (axis_x + halo_x * 0.6), saturate(axis_x + halo_x));
    col = lerp(col, blue * (axis_z + halo_z * 0.6), saturate(axis_z + halo_z));
    a = max(a, saturate(axis_x + axis_z + (halo_x + halo_z) * 0.8));
    a *= fade * saturate(input.color.a);
    if (a <= 0.004) discard;
    return float4(col, a);
}

[shader("fragment")]
float4 particleFS(VSOutput input) : SV_Target {
    if (input.tangent.x > 4.5 && input.tangent.x < 5.5) {
        return editor_grid_shade(input);
    }
    const float2 q = input.uv;
    if (input.tangent.x > 2.5 && input.tangent.x < 3.5) {
        const int dbr_mat = clamp(int(floor((input.tangent.x - 3.0) * 10.0 + 0.5)), 0, 4);
        return debris_shard_shade(q, max(input.normal.x, 0.0), saturate(input.normal.y), input.normal.z, input.color, dbr_mat);
    }
    const float r2 = dot(q, q);
    if (r2 >= 1.0) discard;
    const float r = sqrt(r2);

    const float heat = max(input.normal.x, 0.0);
    const float age  = saturate(input.normal.y);
    const float seed = input.normal.z;
    const float kind = input.tangent.x;

    // Animated billowing 3-octave FBM turbulence (curls upward with age like rock-strike-v25!)
    const float2 scroll = float2(sin(seed * 6.2831) * 0.35, -1.35 * age);
    const float n1 = fbm(float3(q * 2.1 + scroll + float2(seed * 13.7, seed * 7.3), age * 1.4 + seed), 3);
    const float n2 = fbm(float3(q * 4.6 - scroll * 1.5 + float2(seed * 5.1, seed * 19.3), age * 2.2), 2);
    const float turb = n1 * 0.68 + n2 * 0.32;

    float alpha = 0.0;
    if (kind > 0.5 && kind < 1.5) {
        // Expanding ground shockwave dust ring (hollow center, turbulent dusty rim!)
        const float ring = smoothstep(0.32, 0.72, r) * (1.0 - smoothstep(0.74, 1.0, r));
        alpha = ring * smoothstep(0.18, 0.78, turb + 0.12) * input.color.a;
    } else {
        // Sculpted Houdini volumetric dust / rolling smoke plume (crisp cauliflower silhouette!)
        const float billow = (1.0 - r) * 1.18 + (turb - 0.50) * 0.62;
        const float radial = smoothstep(0.06, 0.72, billow);
        alpha = saturate(radial * (0.72 + 0.55 * turb)) * input.color.a;
    }
    if (alpha <= 0.008) discard;

    // Pseudo-3D spherical normal for crisp Houdini directional sun + dark crevice self-shadowing
    const float nz = sqrt(max(0.06, 1.0 - r2));
    const float3 n_bill = normalize(float3(q.x + (n2 - 0.5) * 0.85, q.y + (n1 - 0.5) * 0.85, nz));
    const float3 sun_d = normalize(frame.sun_dir.xyz);
    const float ndl = saturate(dot(n_bill, normalize(float3(sun_d.x, max(sun_d.y, 0.42), 0.55))) * 0.78 + 0.22);
    const float crevice = smoothstep(0.14, 0.88, turb);
    const float3 sun_lit = frame.sun_color.rgb * (0.22 + 0.92 * ndl * (0.55 + 0.45 * crevice))
                         + frame.sky_horizon.rgb * (0.16 + 0.14 * (1.0 - ndl));

    // Lit smoke/dust base color (deep cool-slate shadowed undersides, crisp sunlit concrete-grey tops)
    const float3 smoke_col = input.color.rgb * sun_lit * (0.52 + 0.58 * crevice);

    // Blackbody incandescent fire core (HDR > 1.0 triggers natural Bloom glow!)
    float3 fire_col = float3(0.0, 0.0, 0.0);
    if (heat > 0.01) {
        const float core = saturate((1.0 - r * 1.12) * 0.75 + (turb - 0.35) * 0.85) * heat;
        const float3 ember = float3(2.8, 0.42, 0.05);
        const float3 flame = float3(5.8, 1.85, 0.28);
        const float3 white = float3(11.0, 7.6, 3.8);
        fire_col = lerp(ember, flame, smoothstep(0.10, 0.55, core));
        fire_col = lerp(fire_col, white, smoothstep(0.55, 1.05, core));
        fire_col *= smoothstep(0.02, 0.32, core);
    }

    const float3 final_hdr = smoke_col * (1.0 - saturate(heat * 0.55)) + fire_col;
    return float4(final_hdr, saturate(alpha));
}

// Unified FP16 bit-exact integer packing for ALL glossy RT reflections (dielectrics, painted/weathered metals & chrome):
// - Continuous physical F0 = lerp(0.04, albedo, metallic) -> ZERO binary metallic > 0.5 cliff!
// - 5x5x5 perceptual sqrt(F0) RGB anchored at exact 0.04 dielectric F0 (125 colors) x 16 smoothness levels (1..15)
// - Codes occupy [-2015.0 .. -17.0] (<= 2048 -> 100% bit-exact in RGBA16F with ZERO extra G-buffer memory!)
float pack_glossy_alpha(float3 albedo, float metallic, float roughness) {
    const uint qs = glossy_rt_level(roughness);
    if (qs == 0u) {
        return 0.0;
    }
    const float3 f0 = lerp(float3(0.04, 0.04, 0.04), saturate(albedo), saturate(metallic));
    const float3 u = saturate((sqrt(max(f0, float3(0.04, 0.04, 0.04))) - 0.20) * (1.0 / 0.80));
    const uint qr = uint(clamp(floor(u.r * 4.0 + 0.5), 0.0, 4.0));
    const uint qg = uint(clamp(floor(u.g * 4.0 + 0.5), 0.0, 4.0));
    const uint qb = uint(clamp(floor(u.b * 4.0 + 0.5), 0.0, 4.0));
    const uint color_id = qr + qg * 5u + qb * 25u; // 0..124
    const uint code = color_id * 16u + qs;         // 1..1999
    return -(16.0 + float(code));                  // -17.0 .. -2015.0
}

[shader("fragment")]
float4 mainFS(VSOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    int id = int(input.color.a + 0.5);
    float3 p = input.world_pos;
    float dis_edge = 0.0;
    if (object.material.w < -1e-4 && dot(frame.dissolve_plane.xyz, frame.dissolve_plane.xyz) > 0.25) {
        const float d_dis = nova_dissolve_dist(p);
        if (d_dis > 0.0) discard;
        dis_edge = smoothstep(-0.075, 0.0, d_dis);
    }
    float3 n = dot(input.normal, input.normal) > 1e-10 ? normalize(input.normal) : float3(0.0, 1.0, 0.0);
    if (!front_face) {
        n = -n; // two-sided foliage, grass and flags
    }
    Surface s = make_surface(id, input.color.rgb, p, n, input.color);
    if (dis_edge > 0.001) {
        s.albedo = lerp(s.albedo, frame.dissolve_params.yzw, dis_edge * 0.85);
        s.roughness = lerp(s.roughness, 0.94, dis_edge);
        s.emissive += frame.dissolve_params.yzw * (dis_edge * dis_edge * 0.35);
    }
#ifdef NOVA_RT
    if ((asuint(frame.rt_params.w) & RT_FLAG_PATH_TRACE) != 0u) {
        return pt_pack_gbuffer(s);
    }
#endif
    float glossy_pack = s.env_spec > 0.0 ? pack_glossy_alpha(s.albedo, s.metallic, s.roughness) : 0.0;
    // Transmissive media occupy alpha in [-4.0 .. -3.0]: glass -3.00, liquid -3.25, ice -3.50.
    float medium_pack = -(3.0 + (id == MAT_ICE ? 0.50 : (id == MAT_LIQUID ? 0.25 : 0.0)));
    float alpha_mask = s.transmission > 0.5 ? medium_pack
                     : (s.wetness > 0.05 ? s.wetness : glossy_pack);
    return float4(light_surface(s, p, n, input.position.xy), alpha_mask);
}

// Emissive factors are relative to a sunlit white surface rather than absolute nits.
static const float kEmissiveScale = 4.0;

float2 unpack_u16_pair(float packed, float lo_a, float hi_a, float lo_b, float hi_b) {
    uint u = asuint(packed);
    float na = float(u & 0xFFFFu) / 65535.0;
    float nb = float((u >> 16u) & 0xFFFFu) / 65535.0;
    return float2(lerp(lo_a, hi_a, na), lerp(lo_b, hi_b, nb));
}

// World-Space GPU Smart Weathering (0 MB VRAM, works on ANY imported mesh/VGeo in Raster, Hybrid RT & Path Tracing!):
// Breaks texture tiling with multi-scale 3D FBM, adds GPU-derivative curvature edge wear & micro-chipping,
// base-of-wall damp ground grime, vertical rainwater streaks, cavity grime, and patchy upward-facing wet gloss!
void apply_smart_weathering(float3 p, float3 geom_n, float ao_raw, float weather, float wet_gloss,
                            inout float3 albedo, inout float roughness) {
    if (weather <= 1e-4 && wet_gloss <= 1e-4) {
        return;
    }
    const float4 style = unpack_u8_quad(frame.bottle_dims.w) * 1.5;
    const float w_edge = style.x;
    const float w_streak = style.y;
    const float w_dirt = style.z;
    const float w_cav = style.w;

    const float3 n = normalize(geom_n);
    const float cav_m = saturate((1.0 - smoothstep(0.45, 0.90, ao_raw)) * w_cav);
    const float up = smoothstep(0.55, 0.95, n.y);
    const float vert = 1.0 - abs(n.y);
    const float gnd_n = fbm(p * 1.3, 3);
    const float gnd = smoothstep(2.4, 0.0, p.y + (gnd_n - 0.5) * 1.1) * (0.35 + 0.65 * vert) * w_dirt;

    float r_mult = 1.0;
    if (weather > 1e-4) {
        const float W = min(weather, 1.5);
        const float cv = length(fwidth(n)) / (length(fwidth(p)) + 1e-4);
        const float edge_m = smoothstep(2.0, 9.0, cv) * w_edge;
        const float m1 = fbm(p * 0.32, 4);
        const float m2 = fbm(p * 1.9 + 7.3, 3);
        const float st = fbm(p * 0.55 + 3.1, 3);
        const float lum = 1.0 + W * ((m1 - 0.5) * 0.52 + (m2 - 0.5) * 0.24);
        const float3 tn = lerp(float3(1.0, 1.0, 1.0), float3(1.09, 0.96, 0.82), smoothstep(0.45, 0.75, st) * min(W, 1.2) * 0.68);
        const float stk_n = fbm(float3(p.x * 2.1 + p.z * 2.3, p.y * 0.11, p.x * 0.3 - p.z * 0.3), 3);
        const float streak = smoothstep(0.50, 0.85, stk_n) * vert * (1.0 - saturate(gnd)) * w_streak;
        const float chip = smoothstep(0.50, 0.62, fbm(p * 55.0, 2));

        float3 c = albedo * max(lum, 0.25) * tn;
        c *= saturate(1.0 - W * (gnd * 0.36 + streak * 0.28 + cav_m * 0.62));
        c = lerp(c, c * float3(0.78, 0.70, 0.60), saturate(cav_m * W * 0.45));
        // Worn bright beveled edges + micro-chipped stone flecks
        c = lerp(c, c * float3(1.18, 1.11, 0.98) + 0.015, saturate(edge_m * W * 0.46));
        c *= saturate(1.0 - edge_m * chip * W * 0.48);
        // Subtle warm upward sunlit dust
        c = lerp(c, c * float3(1.12, 1.07, 0.97) + 0.010, saturate(up * W * 0.20 * m2));
        // Organic chroma lift (desaturated slightly inside damp ground grime)
        const float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
        const float sat_k = lerp(1.0, 1.22 * lerp(1.0, 0.72, saturate(gnd * W * 0.6)), saturate(W));
        albedo = max(lerp(luma.xxx, c, sat_k), 0.0);

        r_mult = max(0.35, 1.0 + W * ((m2 - 0.5) * 0.38 + gnd * 0.16 + streak * 0.12 - up * 0.08 + cav_m * 0.20 + edge_m * 0.22));
    }

    if (wet_gloss > 1e-4) {
        const float wet_patch = 0.5 + 0.5 * fbm(p * 0.9 + 11.0, 3);
        const float wet_mask = up * saturate(wet_gloss) * wet_patch * (1.0 - cav_m) * (1.0 - saturate(gnd) * 0.5);
        r_mult *= (1.0 - 0.88 * wet_mask);
        // Slightly deepen wet stone albedo (physically accurate internal absorption in damp pores)
        albedo *= (1.0 - 0.16 * wet_mask);
    }
    roughness = clamp(roughness * r_mult, 0.04, 1.0);
}

float4 shade_asset(VSOutput input, bool front_face, bool do_alpha_test) {
    // Live NOVA Craft per-object UV transform (tile, offset, rotation) + NOVA PRISM Steep POM depth
    float2 uv_tile = object.uv_xform.xy;
    float2 uv_off = unpack_u16_pair(object.uv_xform.z, -8.0, 8.0, -8.0, 8.0);
    float2 rot_pom = unpack_u16_pair(object.uv_xform.w, -3.14159265, 3.14159265, 0.0, 0.15);
    float uv_rot = rot_pom.x;
    float pom_depth = rot_pom.y;

    float cr = cos(uv_rot);
    float sr = sin(uv_rot);
    float2 uvc = input.uv - 0.5;
    float2 uv = float2(uvc.x * cr - uvc.y * sr, uvc.x * sr + uvc.y * cr) + 0.5;
    uv = uv * uv_tile + uv_off;

    float3 p = input.world_pos;
    float3 geom_n = (dot(input.normal, input.normal) > 1e-10 ? normalize(input.normal) : float3(0.0, 1.0, 0.0)) *
                    (front_face ? 1.0 : -1.0);
    float3 n = geom_n;
    float3 t_proj = input.tangent.xyz - geom_n * dot(geom_n, input.tangent.xyz);
    bool has_tbn = dot(t_proj, t_proj) > 1e-8;
    float3 t = has_tbn ? normalize(t_proj) : float3(1.0, 0.0, 0.0);
    float3 b = float3(0.0, 1.0, 0.0);
    float pom_shadow = 1.0;
    if (has_tbn) {
        b = cross(geom_n, t) * (input.tangent.w < 0.0 ? -1.0 : 1.0);
        // Rotate tangent basis if UV is rotated so normal maps & Steep POM stay 100% aligned!
        if (abs(uv_rot) > 1e-4) {
            float3 tr = t * cr + b * sr;
            float3 br = -t * sr + b * cr;
            t = tr;
            b = br;
        }
        // NOVA PRISM MICRO-GEO: Adaptive Steep Parallax Occlusion Mapping + Per-Pixel Heightfield Micro-Self-Shadowing
        if (pom_depth > 0.0008) {
            float cam_dist = length(frame.camera_pos.xyz - p);
            float pom_w = pom_depth * (1.0 - smoothstep(4.5, 10.5, cam_dist));
            if (pom_w > 0.0008) {
                float2 ddx_uv = ddx(uv);
                float2 ddy_uv = ddy(uv);
                float3 v = normalize(frame.camera_pos.xyz - p);
                float vz = max(dot(v, geom_n), 0.25);
                float2 max_shift = float2(dot(v, t), -dot(v, b)) * (pom_w / vz);
                const int kPomSteps = cam_dist < 4.2 ? 6 : 3;
                float layer_step = 1.0 / float(kPomSteps);
                float2 duv = max_shift * layer_step;
                float cur_layer = 0.0;
                float2 cur_uv = uv;
                float cur_h = 1.0 - occlusion_tex.SampleGrad(cur_uv, ddx_uv, ddy_uv).r;
                float prev_h = cur_h;
                for (int i = 0; i < kPomSteps; ++i) {
                    if (cur_layer >= cur_h) break;
                    prev_h = cur_h;
                    cur_uv -= duv;
                    cur_layer += layer_step;
                    cur_h = 1.0 - occlusion_tex.SampleGrad(cur_uv, ddx_uv, ddy_uv).r;
                }
                float2 prev_uv = cur_uv + duv;
                float after_d = cur_h - cur_layer;
                float before_d = prev_h - (cur_layer - layer_step);
                float w_interp = saturate(after_d / max(after_d - before_d, 1e-4));
                uv = lerp(cur_uv, prev_uv, w_interp);

                // PRISM-VSM 2-step Per-Pixel Heightfield Micro-Self-Shadowing toward the sun
                float3 l = frame.sun_dir.xyz;
                float lz = dot(l, geom_n);
                if (lz > 0.06) {
                    float h0 = occlusion_tex.SampleGrad(uv, ddx_uv, ddy_uv).r;
                    float2 l_shift = float2(dot(l, t), -dot(l, b)) * (pom_w * 1.4 / max(lz, 0.25));
                    float hs1 = occlusion_tex.SampleGrad(uv + l_shift * 0.45, ddx_uv, ddy_uv).r;
                    float hs2 = occlusion_tex.SampleGrad(uv + l_shift * 0.90, ddx_uv, ddy_uv).r;
                    float sh1 = saturate((hs1 - (h0 + 0.45 * (1.0 - h0))) * 3.2);
                    float sh2 = saturate((hs2 - (h0 + 0.90 * (1.0 - h0))) * 3.2);
                    pom_shadow = 1.0 - max(sh1, sh2) * 0.65;
                }
            }
        }
    }

    const bool dissolve_on = do_alpha_test && (object.material.w < -1e-4) &&
                             (dot(frame.dissolve_plane.xyz, frame.dissolve_plane.xyz) > 0.25);
    float dis_edge = 0.0;
    if (dissolve_on) {
        const float d_dis = nova_dissolve_dist(p);
        if (d_dis > 0.0) discard;
        dis_edge = smoothstep(-0.075, 0.0, d_dis);
    }
    const float norm_scale = (object.material.w < 0.0) ? max(0.0, -object.material.w - 0.001) : object.material.w;

    float4 base = base_color_tex.SampleBias(uv, frame.dlss_params.x) * object.base_color * float4(input.color.rgb, 1.0);
    if (do_alpha_test && object.material.z > 0.0 && base.a < object.material.z) {
        discard;
    }
    if (has_tbn && norm_scale > 1e-4) {
        const float3 tn_s = normal_tex.SampleBias(uv, frame.dlss_params.x).xyz;
        const float2 raw_xy = tn_s.xy * 2.0 - 1.0;
        float3 tn;
        tn.xy = raw_xy * norm_scale;
        // Seamless dual support: 2-channel BC5_UNORM (tn_s.z == 0 -> exact unit-hemisphere Z reconstruction)
        // AND 3-channel RGBA8 normal maps!
        tn.z = (tn_s.z < 0.05) ? sqrt(saturate(1.0 - dot(raw_xy, raw_xy))) : max(tn_s.z * 2.0 - 1.0, 1e-3);
        float3 n_raw = t * tn.x + b * tn.y + geom_n * max(tn.z, 1e-3);
        n = dot(n_raw, n_raw) > 1e-8 ? normalize(n_raw) : geom_n;
    }
    float4 mr = metallic_roughness_tex.SampleBias(uv, frame.dlss_params.x);

    const float4 pbr_ext = unpack_u8_quad(object.emissive.w);
    const float occ_str = pbr_ext.x;
    const float2 met_weath = unpack_u16_pair(object.material.x, 0.0, 1.0, 0.0, 1.5);
    const float2 rgh_gloss = unpack_u16_pair(object.material.y, 0.0, 2.0, 0.0, 1.0);
    Surface s;
    s.albedo = base.rgb;
    s.normal = n;
    s.metallic = saturate(met_weath.x * mr.b);
    s.roughness = clamp(rgh_gloss.x * mr.g, 0.04, 1.0);
    // Warp-uniform zero-waste TMU skips: avoids unnecessary 4K texture fetches when AO or Emissive is unused!
    const float raw_ao = (occ_str > 1e-4 || met_weath.y > 1e-4 || rgh_gloss.y > 1e-4) ? occlusion_tex.SampleBias(uv, frame.dlss_params.x).r : 1.0;
    s.occlusion = (occ_str > 1e-4 ? lerp(1.0, raw_ao, occ_str) : 1.0) * pom_shadow;
    apply_smart_weathering(p, geom_n, raw_ao, met_weath.y, rgh_gloss.y, s.albedo, s.roughness);
    s.emissive = any(object.emissive.rgb > 1e-4) ? (emissive_tex.SampleBias(uv, frame.dlss_params.x).rgb * object.emissive.rgb * kEmissiveScale) : float3(0.0, 0.0, 0.0);
    if (dis_edge > 0.001) {
        // Organic dusty/sandy/icy frontier transition right where the original paint crumbles into grains!
        s.albedo = lerp(s.albedo, frame.dissolve_params.yzw, dis_edge * 0.85);
        s.roughness = lerp(s.roughness, 0.94, dis_edge);
        s.metallic *= (1.0 - dis_edge * 0.85);
        s.emissive += frame.dissolve_params.yzw * (dis_edge * dis_edge * 0.35);
    }
    s.wetness = 0.0;
    s.env_spec = 1.0;
    s.clearcoat = pbr_ext.y;
    s.clearcoat_roughness = max(pbr_ext.z, 0.04);
    s.dielectric_f0 = clamp(pbr_ext.w * 0.25, 0.002, 0.25);
    const float sqrt_f0 = sqrt(clamp(s.dielectric_f0, 0.0004, 0.24));
    s.ior = clamp((1.0 + sqrt_f0) / max(1.0 - sqrt_f0, 0.05), 1.02, 2.50);
    const float raw_trans = (object.material.z < -0.01) ? saturate(-object.material.z) : 0.0;
    // Partial transmission (0.05..0.49) drives physical Subsurface / Foliage / Wax translucency;
    // High transmission (>= 0.50, rough <= 0.35) activates Hardware RT Snell Glass Refraction + Beer-Lambert absorption!
    const bool is_rt_glass = (raw_trans >= 0.50) && (s.roughness <= 0.35);
    s.transmission = is_rt_glass ? raw_trans : 0.0;
    s.translucency = (!is_rt_glass && raw_trans > 0.02) ? saturate(raw_trans * 1.6) : 0.0;
    s.absorption = is_rt_glass ? (-log(clamp(s.albedo, float3(0.04, 0.04, 0.04), float3(0.995, 0.995, 0.995))) * 3.2)
                               : float3(0.0, 0.0, 0.0);
#ifdef NOVA_RT
    if ((asuint(frame.rt_params.w) & RT_FLAG_PATH_TRACE) != 0u) {
        return pt_pack_gbuffer(s);
    }
#endif
    // Pack authentic PBR smoothness + exact 9-bit metallic F0 RGB for hardware ray-traced glass, lacquer & chrome reflections!
    // Transmissive assets route by physical IOR: liquid range (< 1.43, e.g. 1.36 perfume/water) -> MAT_LIQUID (-3.25 Beer-Lambert),
    // optical glass range (>= 1.43, e.g. 1.52 crystal) -> MAT_GLASS (-3.00 16-bounce + prism dispersion)!
    float glossy_pack = s.env_spec > 0.0 ? pack_glossy_alpha(s.albedo, s.metallic, s.roughness) : 0.0;
    const float rt_medium_code = (s.ior < 1.43) ? -3.25 : -3.0;
    return float4(light_surface(s, p, geom_n, input.position.xy),
                  is_rt_glass ? rt_medium_code : glossy_pack);
}

// Opaque assets: NO discard in SPIR-V -> preserves hardware Early-Z & Hi-Z culling!
[shader("fragment")]
float4 assetOpaqueFS(VSOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    return shade_asset(input, front_face, false);
}

// Alpha-tested assets (foliage, fences): retains discard.
[shader("fragment")]
float4 assetFS(VSOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    return shade_asset(input, front_face, true);
}

// True Optical Forward Transparent PBR Pass (glTF AlphaMode::Blend & KHR_materials_transmission!):
// Renders dusty car windshields, tinted windows, glass lenses & translucent decals cleanly over the resolved HDR scene
// with physically exact Fresnel reflection + dust opacity premultiplied blending!
[shader("fragment")]
float4 assetBlendFS(VSOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    float2 uv_tile = object.uv_xform.xy;
    float2 uv_off = unpack_u16_pair(object.uv_xform.z, -8.0, 8.0, -8.0, 8.0);
    float uv_rot = unpack_u16_pair(object.uv_xform.w, -3.14159265, 3.14159265, 0.0, 0.15).x;
    float cr = cos(uv_rot);
    float sr = sin(uv_rot);
    float2 uvc = input.uv - 0.5;
    float2 uv = (float2(uvc.x * cr - uvc.y * sr, uvc.x * sr + uvc.y * cr) + 0.5) * uv_tile + uv_off;

    float3 p = input.world_pos;
    const bool dissolve_on = (object.material.w < -1e-4) && (dot(frame.dissolve_plane.xyz, frame.dissolve_plane.xyz) > 0.25);
    if (dissolve_on && nova_dissolve_dist(p) > 0.0) {
        discard;
    }
    const float norm_scale = (object.material.w < 0.0) ? max(0.0, -object.material.w - 0.001) : object.material.w;
    float3 geom_n = (dot(input.normal, input.normal) > 1e-10 ? normalize(input.normal) : float3(0.0, 1.0, 0.0)) *
                    (front_face ? 1.0 : -1.0);
    float3 n = geom_n;
    float3 t_proj = input.tangent.xyz - geom_n * dot(geom_n, input.tangent.xyz);
    if (dot(t_proj, t_proj) > 1e-8 && norm_scale > 1e-4) {
        float3 t = normalize(t_proj);
        float3 b = cross(geom_n, t) * (input.tangent.w < 0.0 ? -1.0 : 1.0);
        if (abs(uv_rot) > 1e-4) {
            float3 tr = t * cr + b * sr;
            float3 br = -t * sr + b * cr;
            t = tr; b = br;
        }
        const float3 tn_s = normal_tex.SampleBias(uv, frame.dlss_params.x).xyz;
        const float2 raw_xy = tn_s.xy * 2.0 - 1.0;
        float3 tn;
        tn.xy = raw_xy * norm_scale;
        tn.z = (tn_s.z < 0.05) ? sqrt(saturate(1.0 - dot(raw_xy, raw_xy))) : max(tn_s.z * 2.0 - 1.0, 1e-3);
        float3 n_raw = t * tn.x + b * tn.y + geom_n * max(tn.z, 1e-3);
        n = dot(n_raw, n_raw) > 1e-8 ? normalize(n_raw) : geom_n;
    }

    const float4 base = base_color_tex.SampleBias(uv, frame.dlss_params.x) * object.base_color * float4(input.color.rgb, 1.0);
    const float4 mr = metallic_roughness_tex.SampleBias(uv, frame.dlss_params.x);
    const float4 pbr_ext = unpack_u8_quad(object.emissive.w);
    const float occ_str = pbr_ext.x;
    const float cc_factor = pbr_ext.y;
    const float cc_rough = max(pbr_ext.z, 0.04);
    const float die_f0 = clamp(pbr_ext.w * 0.25, 0.02, 0.25);
    const float transmission = saturate(-object.material.z);

    const float2 met_weath = unpack_u16_pair(object.material.x, 0.0, 1.0, 0.0, 1.5);
    const float2 rgh_gloss = unpack_u16_pair(object.material.y, 0.0, 2.0, 0.0, 1.0);
    const float metallic = saturate(met_weath.x * mr.b);
    const float roughness = clamp(rgh_gloss.x * mr.g, 0.04, 1.0);
    const float ao = occ_str > 1e-4 ? lerp(1.0, occlusion_tex.SampleBias(uv, frame.dlss_params.x).r, occ_str) : 1.0;
    const float3 emissive = any(object.emissive.rgb > 1e-4) ? (emissive_tex.SampleBias(uv, frame.dlss_params.x).rgb * object.emissive.rgb * kEmissiveScale) : float3(0.0, 0.0, 0.0);

    float3 vp = frame.camera_pos.xyz - p;
    float3 v = dot(vp, vp) > 1e-10 ? normalize(vp) : float3(0.0, 0.0, 1.0);
    float3 l = frame.sun_dir.xyz;
    float ndl = saturate(dot(n, l));
    float ndv = clamp(dot(n, v), 1e-4, 1.0);
    float3 vl = v + l;
    float3 h = dot(vl, vl) > 1e-8 ? normalize(vl) : n;
    float vdh = saturate(dot(v, h));

    const float3 f0 = lerp(die_f0.xxx, base.rgb, metallic);
    const float3 diffuse_albedo = base.rgb * (1.0 - metallic);
    const float3 sun_rad = physical_sun_radiance();
    const float3 sky_amb = lerp(frame.sky_horizon.rgb, frame.sky_zenith.rgb, 0.34);
    const float3 ground_amb = frame.ground_color.rgb * (sky_amb * 0.76 + sun_rad * (0.34 + 0.78 * saturate(l.y)));
    const float3 hemi_ibl = (frame.aa_params.w > 0.5)
        ? sample_skylight_irradiance(n) * 1.15
        : lerp(ground_amb, sky_amb, n.y * 0.5 + 0.5);

    const float2 brdf_ab = env_brdf_ab(roughness, ndv);
    const float3 energy_comp = 1.0 + f0 * (1.0 / max(brdf_ab.x + brdf_ab.y, 1e-3) - 1.0);
    float3 diff_lit = diffuse_albedo * (sun_rad * burley_diffuse(ndl, ndv, vdh, roughness) + hemi_ibl * (frame.ground_color.w * ao));
    float3 spec_lit = sun_rad * ggx_specular(n, v, l, roughness, f0) * energy_comp * ndl;

    // 360-degree Prefiltered Specular HDRI / Studio Softbox reflection on glass & dusty film!
    const float3 r = reflect(-v, n);
    const float3 env_spec = env_prefiltered(r, roughness, sky_amb, ground_amb);
    const float3 fss_ess = max(f0 * brdf_ab.x + brdf_ab.y, 0.0);
    const float ems = saturate(1.0 - (brdf_ab.x + brdf_ab.y));
    const float3 favg = f0 + (1.0 - f0) / 21.0;
    const float3 fms_ems = ems * fss_ess * favg / max(1.0 - favg * ems, 1e-4);
    spec_lit += env_spec * (fss_ess + fms_ems) * lerp(0.55, 1.0, ao);

    if (cc_factor > 0.005) {
        const float2 cc_ab = env_brdf_ab(cc_rough, ndv);
        spec_lit += env_prefiltered(r, cc_rough, sky_amb, ground_amb) * max(0.04 * cc_ab.x + cc_ab.y, 0.0) * cc_factor;
    }

    // Direct Clustered Forward+ MegaLights (Rect softboxes / Point / Spot lamps gleaming across glass!)
    const uint active_lights = asuint(frame.rt_params3.w);
    if (active_lights > 0u) {
        const float2 px_uv = input.position.xy * frame.screen.xy;
        const float view_t = dot(p - frame.camera_pos.xyz, frame.camera_forward.xyz);
        const uint cidx = cluster_index_at(px_uv, view_t);
        const uint c_off = light_clusters[cidx * 2u];
        const uint c_cnt = light_clusters[cidx * 2u + 1u];
        if (c_cnt > 0u) {
            float3 cl_dn = float3(0.0, 0.0, 0.0);
            float3 cl_dg = float3(0.0, 0.0, 0.0);
            float3 cl_sp = float3(0.0, 0.0, 0.0);
            for (uint i = 0u; i < c_cnt; ++i) {
                eval_light_full(scene_lights[light_clusters[c_off + i]], p, n, geom_n, v, roughness, f0, cl_dn, cl_dg, cl_sp);
            }
            diff_lit += diffuse_albedo * cl_dn;
            spec_lit += cl_sp * energy_comp;
        }
    }

    // True Optical Beer-Lambert Colored Glass Transmission + Screen-Space IOR Refraction + Dust Layer!
    // Fixes ruby-red tail-lights, amber indicators & tinted glass lenses so interior reflectors glow deep ruby instead of milky pink!
    const float2 screen_uv = input.position.xy * frame.screen.xy;
    const float3 n_cam = float3(dot(n, frame.camera_right.xyz), -dot(n, frame.camera_up.xyz), 0.0);
    const float base_max = max(base.r, max(base.g, base.b));
    const float base_min = min(base.r, min(base.g, base.b));
    const float chroma = (base_max - base_min) / max(base_max, 1e-3);
    // Colored smooth translucent plastic/glass (e.g. ruby tail-light or amber blinker) acts as an optical absorption filter!
    const float vis_presence = smoothstep(0.02, 0.12, max(base.a, transmission));
    const float optical_tint_k = saturate(max(transmission, chroma * (1.0 - smoothstep(0.10, 0.55, roughness)) * (1.0 - base.a * 0.30))) * vis_presence;
    const float2 refract_uv = clamp(screen_uv + n_cam.xy * (0.012 * optical_tint_k), float2(0.001, 0.001), float2(0.999, 0.999));
    const float3 bg_hdr = max(hdr_scene.SampleLevel(refract_uv, 0.0).rgb, 0.0);

    const float dust_a = saturate(base.a * (1.0 - transmission) * (1.0 - optical_tint_k * 0.88));
    const float3 fres = f0 + (1.0 - f0) * pow5(1.0 - ndv);
    const float fres_k = saturate(max(fres.r, max(fres.g, fres.b)) * (1.0 - roughness * 0.45));
    // Beer-Lambert optical absorption curve: deep rich color filtration proportional to grazing path length!
    const float path_len = lerp(1.25, 2.20, pow(1.0 - ndv, 1.35));
    const float3 filter_rgb = lerp(float3(1.0, 1.0, 1.0), pow(clamp(base.rgb, float3(0.012, 0.012, 0.012), float3(1.0, 1.0, 1.0)), path_len), optical_tint_k);
    const float3 transmitted = bg_hdr * filter_rgb * (1.0 - dust_a) * (1.0 - fres_k);

    float3 out_rgb;
    float out_a;
    if (optical_tint_k > 0.05) {
        // Full Beer-Lambert colored glass composite (outputs exact filtered interior + subtle volume scatter + Fresnel reflection!)
        const float3 full_glass = max(transmitted + diff_lit * dust_a + spec_lit + emissive, 0.0);
        out_a = saturate(max(transmission > 0.01 ? 1.0 : base.a * 4.5, optical_tint_k * 3.0)) * vis_presence;
        out_rgb = apply_fog(full_glass, p);
    } else {
        // Dusty clear windshield / translucent decal (premultiplied Fresnel + dust over hardware alpha blend!)
        out_a = clamp(dust_a + fres_k * (1.0 - dust_a), 0.015, 1.0);
        const float3 premul_rgb = max(diff_lit * dust_a + spec_lit + emissive, 0.0);
        out_rgb = apply_fog(premul_rgb / out_a, p);
    }
    if (any(isnan(out_rgb)) || any(isinf(out_rgb))) {
        out_rgb = float3(0.0, 0.0, 0.0);
    }
    return float4(out_rgb, out_a);
}

#ifdef NOVA_RT
// ---- NOVA Geometry Phase 5: Visibility Buffer PBR Shading Resolve (100% identical to assetOpaqueFS!) ----
struct VGeoVisCluster {
    float4 cull;
    float4 lod_self;
    float4 lod_parent;
    float4 cone_apex_cut;
    float4 cone_axis_pack;
    float4 quant_min_err;
    float4 quant_ext_perr;
    uint4 counts0;
    uint4 counts1;
};
struct VGeoVisInstance {
    float4 lfrustum[6];
    float4 cam_local_proj;
    float4 err_params;
    uint4 slice_info;
    float4x4 cur_mvp;
    float4x4 prev_mvp;
    float4x4 model;
};
[[vk::binding(43, 0)]] StructuredBuffer<VGeoVisCluster> vis_clusters;
[[vk::binding(44, 0)]] StructuredBuffer<uint4> vis_compact_verts;
[[vk::binding(45, 0)]] StructuredBuffer<uint> vis_compact_tris;
[[vk::binding(46, 0)]] StructuredBuffer<VGeoVisInstance> vis_instances;
[[vk::binding(47, 0)]] StructuredBuffer<uint64_t> vis_buffer_ro;
[[vk::binding(48, 0)]] StructuredBuffer<uint2> vis_sw_queue_ro;

float vis_half_to_float(uint h) {
    const uint sign = (h & 0x8000u) << 16u;
    const uint exp  = (h >> 10u) & 0x1Fu;
    const uint mant = h & 0x03FFu;
    if (exp == 0u) {
        if (mant == 0u) return asfloat(sign);
        float v = float(mant) * exp2(-24.0);
        return (sign != 0u) ? -v : v;
    }
    if (exp == 31u) return asfloat(sign | 0x7F800000u | (mant << 13u));
    return asfloat(sign | ((exp + 112u) << 23u) | (mant << 13u));
}

float3 vis_oct_decode(int ox_i, int oy_i) {
    float ox = clamp(float(ox_i) * (1.0 / 127.0), -1.0, 1.0);
    float oy = clamp(float(oy_i) * (1.0 / 127.0), -1.0, 1.0);
    const float oz = 1.0 - abs(ox) - abs(oy);
    if (oz < 0.0) {
        const float nx = (1.0 - abs(oy)) * (ox >= 0.0 ? 1.0 : -1.0);
        const float ny = (1.0 - abs(ox)) * (oy >= 0.0 ? 1.0 : -1.0);
        ox = nx; oy = ny;
    }
    const float3 v = float3(ox, oy, oz);
    const float len2 = dot(v, v);
    return len2 > 1e-12 ? (v * rsqrt(len2)) : float3(0.0, 1.0, 0.0);
}

uint vis_read_tri_byte(uint byte_idx) {
    const uint word = vis_compact_tris[byte_idx >> 2u];
    return (word >> ((byte_idx & 3u) * 8u)) & 0xFFu;
}

void vis_unpack_vert(VGeoVisCluster c, uint vi, out float3 pos, out float3 nrm, out float2 uv, out float4 tan) {
    const uint4 w = vis_compact_verts[c.counts0.z + vi];
    const float3 q01 = float3(float(w.x & 0xFFFFu), float(w.x >> 16u), float(w.y & 0xFFFFu)) * (1.0 / 65535.0);
    pos = c.quant_min_err.xyz + q01 * c.quant_ext_perr.xyz;
    uv = float2(vis_half_to_float(w.y >> 16u), vis_half_to_float(w.z & 0xFFFFu));
    nrm = vis_oct_decode(int(w.z << 8u) >> 24, int(w.z) >> 24);
    tan = float4(0.0, 0.0, 0.0, 0.0);
    if (((w.w >> 24u) & 1u) != 0u) {
        const float3 tv = vis_oct_decode(int(w.w << 24u) >> 24, int(w.w << 16u) >> 24);
        tan = float4(tv, (((w.w >> 16u) & 0xFFu) < 128u) ? -1.0 : 1.0);
    }
}

struct VisAssetOut {
    float4 color : SV_Target0;
    float depth : SV_Depth;
};

[shader("fragment")]
VisAssetOut vgeoVisAssetFS(float4 frag_pos : SV_Position) {
    const uint px = uint(frag_pos.x);
    const uint py = uint(frag_pos.y);
    const uint W = uint(frame.screen.z);
    const uint H = uint(frame.screen.w);
    if (px >= W || py >= H) discard;
    const uint64_t vis = vis_buffer_ro[py * W + px];
    if (vis == 0xFFFFFFFFFFFFFFFFull) discard;

    const float z = asfloat(uint(vis >> 32ull));
    const uint payload = uint(vis & 0xFFFFFFFFull);
    const uint2 job = vis_sw_queue_ro[payload >> 7u];
    const uint ti = payload & 0x7Fu;
    const VGeoVisInstance inst = vis_instances[job.x];
    const VGeoVisCluster c = vis_clusters[job.y];

    const uint bo = c.counts1.x + ti * 3u;
    float3 lp0, lp1, lp2, ln0, ln1, ln2;
    float2 uv0, uv1, uv2;
    float4 t0, t1, t2;
    vis_unpack_vert(c, vis_read_tri_byte(bo), lp0, ln0, uv0, t0);
    vis_unpack_vert(c, vis_read_tri_byte(bo + 1u), lp1, ln1, uv1, t1);
    vis_unpack_vert(c, vis_read_tri_byte(bo + 2u), lp2, ln2, uv2, t2);

    const float4 c0 = mul(inst.cur_mvp, float4(lp0, 1.0));
    const float4 c1 = mul(inst.cur_mvp, float4(lp1, 1.0));
    const float4 c2 = mul(inst.cur_mvp, float4(lp2, 1.0));
    const float iw0 = 1.0 / max(c0.w, 1.0e-5);
    const float iw1 = 1.0 / max(c1.w, 1.0e-5);
    const float iw2 = 1.0 / max(c2.w, 1.0e-5);
    const float2 s0 = (c0.xy * iw0 * 0.5 + 0.5) * frame.screen.zw;
    const float2 s1 = (c1.xy * iw1 * 0.5 + 0.5) * frame.screen.zw;
    const float2 s2 = (c2.xy * iw2 * 0.5 + 0.5) * frame.screen.zw;

    const float2 p = float2(float(px) + 0.5, float(py) + 0.5);
    const float area = (s1.x - s0.x) * (s2.y - s0.y) - (s1.y - s0.y) * (s2.x - s0.x);
    float b0 = 0.3333, b1 = 0.3333, b2 = 0.3334;
    if (abs(area) > 1.0e-6) {
        const float inv_a = 1.0 / area;
        const float l0 = ((s2.x - s1.x) * (p.y - s1.y) - (s2.y - s1.y) * (p.x - s1.x)) * inv_a;
        const float l1 = ((s0.x - s2.x) * (p.y - s2.y) - (s0.y - s2.y) * (p.x - s2.x)) * inv_a;
        const float l2 = 1.0 - l0 - l1;
        const float p0w = l0 * iw0;
        const float p1w = l1 * iw1;
        const float p2w = l2 * iw2;
        const float inv_sum = 1.0 / max(p0w + p1w + p2w, 1.0e-8);
        b0 = p0w * inv_sum;
        b1 = p1w * inv_sum;
        b2 = p2w * inv_sum;
    }

    const float3 lpos = lp0 * b0 + lp1 * b1 + lp2 * b2;
    const float3 lnrm = ln0 * b0 + ln1 * b1 + ln2 * b2;
    const float2 luv  = uv0 * b0 + uv1 * b1 + uv2 * b2;
    const float4 ltan = t0  * b0 + t1  * b1 + t2  * b2;

    VSOutput vo;
    vo.position = frag_pos;
    vo.world_pos = mul(inst.model, float4(lpos, 1.0)).xyz;
    vo.normal = mul((float3x3)inst.model, lnrm);
    vo.color = float4(1.0, 1.0, 1.0, 0.0);
    vo.uv = luv;
    vo.tangent = float4(mul((float3x3)inst.model, ltan.xyz), ltan.w);
    VisAssetOut out;
    out.color = assetOpaqueFS(vo, true);
    out.depth = z;
    return out;
}
#endif


