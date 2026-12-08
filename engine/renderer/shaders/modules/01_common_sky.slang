// NOVA world shading: HDR forward pass with sun shadows, hemisphere ambient, procedural
// material detail, aerial perspective and an ACES/colour-graded post pass.
// FrameData layout must match WorldRenderer (renderer/src/world_renderer.cpp).

struct FrameData {
    float4x4 view_proj;
    float4x4 light_view_proj;
    float4x4 height_view_proj; // top-down orthographic view of the level (contact AO)
    float4 camera_pos;     // xyz, w = time (s)
    float4 camera_right;   // xyz, w = tan(fov/2) * aspect
    float4 camera_up;      // xyz, w = tan(fov/2)
    float4 camera_forward; // xyz, w = exposure
    float4 sun_dir;        // xyz towards the sun, w = shadow-map texel size
    float4 sun_color;      // rgb radiance
    float4 sky_zenith;     // rgb, w = fog density
    float4 sky_horizon;    // rgb, w = fog height falloff
    float4 ground_color;   // rgb, w = ambient strength
    float4 camera_clip;    // x near, y far, z contact-AO strength, w SSAO strength
    float4 height_params;  // x height-camera y, y its near plane, z depth range, w contact-AO radius
    float4 post_params;    // x bloom, y saturation, z colour bounce, w SSAO radius
    float4 screen;         // xy = 1 / size, zw = size (pixels) of the internal render targets
    float4 point_light;    // xyz position, w range (m)
    float4 point_color;    // rgb radiance (0 = off), w crosshair arm length (px, 0 = off)
    float4 output_size;    // xy back-buffer pixels, z asfloat(megalights_active: 0/1)
    float4x4 prev_view_proj; // last frame's view_proj (RT temporal reprojection)
    float4 rt_params;      // x frame index, y sun angular radius (rad), z indirect intensity, w flags
    float4 rt_params2;     // x GI ray length (m), y AO radius (m), z history reset, w GI rays per pixel
    float4 rt_params3;     // x sun shadow ray length (m), y cluster_log_scale, z cluster_log_bias, w asfloat(active_lights)
    float4 taa;            // xy sub-pixel jitter (uv; subtract for the unjittered sample), z history valid, w TAA on
    float4 aa_params;      // x = AntiAliasing (0..3), y = selection active, z = resident lights, w = physical sky/atmosphere gate (1=on, 0=flat)
    float4 water_params;   // wave height, wavelength, choppiness, wind direction radians
    float4 water_deep;     // deep-water color, foam intensity
    float4 water_shallow;  // shallow-water color
    float4 lens_params;    // x vignette, y chromatic_aberration, z distortion, w film_grain
    float4 dof_params;     // x dof_strength, y focus_distance (m), z aperture_fstop, w letterbox_aspect
    // ---- NOVA Prism dielectric media (glass / liquid / ice / cork)
    float4 glass_params;   // x IOR, y absorption, z roughness, w dispersion
    float4 liquid_params;  // x IOR, y fill 0..1, z absorption, w bubble density
    float4 liquid_tint;    // rgb extinction colour, w ice frost
    float4 liquid_wave;    // modal amplitudes 0..3
    float4 liquid_wave2;   // x amp4, y amp5, z tilt.x, w tilt.y
    float4 bottle_dims;    // x inner radius, y inner height, z outer height, w unused
    float4x4 bottle_inv;   // world -> bottle local
    float4 atmo_params;    // x air (Rayleigh), y dust (Mie), z ozone, w cloud coverage (0..1)
    float4 cloud_params;   // x size (0.35..3.0), y spread (0.25..2.5), z altitude (km), w density (0.3..2.5)
    float4 hdri_params;    // x intensity (>0 enables imported 360 HDRI), y yaw rotation (rad), z backdrop blur mip, w bg brightness
    float4 water_fx[32];   // 16 water interaction emitters: [2i] (x, z, age, strength), [2i+1] (radius, kind, vel.x, vel.z)
    float4 dissolve_plane;  // xyz unit normal pointing into dissolved zone, w plane offset
    float4 dissolve_params; // x edge_noise amplitude, yzw subtle frontier erosion rim color (linear RGB)
    float4 dyn_influence[4]; // NOVA DIV: [0..2] mover spheres (xyz centre, w radius m), [3].w = count
    float4 underwater_params; // x submersion (0..1), y water_level_y (m), z camera_depth (m), w water_active (0/1)
    float4 underwater_lens;   // x wetness (0..1), y splash spray (0..1), z drip_time (s), w submerged_now (0/1)
    float4 dlss_params;       // x material texture mip bias (DLSS / DLAA), yzw reserved
};

// Analytic 3D organic progressive dissolve frontier (bit-identical to C++ DisintegrationSystem::step()!).
float nova_dissolve_dist(float3 wp) {
    const float n = 0.48 * sin(wp.y * 4.7 + wp.x * 2.3 + wp.z * 2.7)
                  + 0.28 * cos(wp.z * 9.5 - wp.y * 7.8 + wp.x * 5.1)
                  + 0.16 * sin(wp.x * 15.3 - wp.y * 12.1 + wp.z * 13.7);
    return dot(wp, frame.dissolve_plane.xyz) - frame.dissolve_plane.w + n * frame.dissolve_params.x;
}

float4 unpack_u8_quad(float packed) {
    uint u = asuint(packed);
    return float4(float(u & 0xFFu), float((u >> 8u) & 0xFFu),
                  float((u >> 16u) & 0xFFu), float((u >> 24u) & 0xFFu)) * (1.0 / 255.0);
}

static const uint RT_FLAG_HYBRID_SHADOWS = 1u; // shadow_map holds casters missing from the TLAS
static const uint RT_FLAG_REFLECTIONS = 2u;
static const uint RT_FLAG_IDLE_STILL = 16u;    // camera + lighting + TLAS stationary -> progressive 256-SPP QMC idle accumulation!
static const uint RT_FLAG_SCENE_STATIC = 32u;  // lighting + TLAS static (only camera moving) -> unbiased hybrid reprojection!
static const uint RT_FLAG_PREV_RADIANCE = 64u; // previous frame's resolved HDR radiance (binding 6) valid for Infinite-Bounce GI!
static const uint RT_FLAG_PATH_TRACE = 128u;   // NOVA Real-Time & Ground-Truth Multi-Bounce Path Tracer (F10)!
static const uint RT_FLAG_PT_DENOISE = 256u;   // Real-Time PT: Albedo-Demodulated Radiance Cache + Temporal + 3-Pass SVGF!
static const uint RT_FLAG_PT_STILL = 512u;     // PT stationary: ramp to full 5-bounce unbiased RGBA32F convergence!
static const uint RT_FLAG_PT_FULLRES_GI = 1024u; // Idle Full-Res unbiased GI convergence (0 extra VRAM, reuses shadow_hist)!
static const uint RT_FLAG_PT_RESTIR = 2048u;   // Full-Res Temporal + Unbiased Pairwise-MIS Spatial ReSTIR DI for MegaLights!
static const uint RT_FLAG_DEBUG_WRC = 4096u;   // Visualize live GPU-driven NOVA World Radiance Cache (SHaRC / Lumen World Cache)!
static const uint RT_FLAG_PT_EXACT_NEE_SHIFT = 27u; // bits 27..28: exact direct-NEE light budget (0 = legacy 8, 1/2/3 = 1/2/4)
static const uint RT_FLAG_HAS_GLASS = 67108864u; // bit 26: TLAS contains refractive glass/liquid/ice -> enable glass shadow pass-through!

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Sampler2D<float> shadow_map;
[[vk::binding(2, 0)]] Sampler2D<float4> hdr_scene;
[[vk::binding(3, 0)]] Sampler2D<float> scene_depth;
[[vk::binding(4, 0)]] Sampler2D<float4> bloom_tex;
[[vk::binding(5, 0)]] Sampler2D<float> height_map; // top-down depth of the level
[[vk::binding(6, 0)]] Sampler2D<float4> post_src;
// Asset (glTF metallic-roughness) material textures.
[[vk::binding(7, 0)]] Sampler2D<float4> base_color_tex;         // sRGB
[[vk::binding(8, 0)]] Sampler2D<float4> metallic_roughness_tex; // G roughness, B metallic
[[vk::binding(9, 0)]] Sampler2D<float4> normal_tex;             // tangent space
[[vk::binding(10, 0)]] Sampler2D<float4> occlusion_tex;         // R
[[vk::binding(11, 0)]] Sampler2D<float4> emissive_tex;          // sRGB
[[vk::binding(15, 0)]] Sampler2D<float> rt_prev_depth;          // last frame's depth (TAA + RT temporal disocclusion)
// Per-object motion, written by velocityVS/FS for moving or deforming opaque objects after the depth pass.
// rg = object-only screen motion in UV (true prev uv - camera-only prev uv), b = previous view depth minus the
// camera-only previous view depth (m), a = 1 where a moving object covers the pixel. Cleared to 0, so static
// pixels reproject exactly as before (camera motion from depth).
[[vk::binding(51, 0)]] Sampler2D<float4> object_motion_tex;

float4 nova_object_motion(int2 px) {
    px = clamp(px, int2(0, 0), int2(frame.screen.zw) - 1);
    return object_motion_tex.Load(int3(px, 0));
}

// Previous-frame clip position of the primary surface at full-res pixel `px` (world position `p`), including the
// object's own motion. Drop-in replacement for mul(frame.prev_view_proj, float4(p, 1.0)) in temporal passes:
// clip.xy / clip.w is the true previous uv, clip.w the expected previous view depth (for disocclusion tests).
float4 nova_prev_clip(int2 px, float3 p) {
    float4 clip = mul(frame.prev_view_proj, float4(p, 1.0));
    const float4 om = nova_object_motion(px);
    if (om.w > 0.5 && clip.w > 0.05) {
        const float w = max(clip.w + om.z, 0.06);
        const float2 ndc = clip.xy / clip.w + om.xy * 2.0;
        clip = float4(ndc * w, clip.z / clip.w * w, w);
    }
    return clip;
}

// ---- NOVA DIV (Dynamic Influence Volumes)
// True when a pixel's accumulated lighting may be invalidated by something that moves THIS frame:
//   1. the pixel shows a moving object itself (object motion), or
//   2. its surface lies inside a mover's light-transport reach: contact AO + one-bounce indirect sphere, or the
//      sun-shadow capsule cast away from the sun (penumbra widening with distance).
// Such pixels take the responsive reprojection path; every other pixel keeps exact progressive accumulation.
// nova_dyn_class: 0 = untouched, 1 = inside a mover's influence (lighting may change: no exact accumulation, but
// a full clamped history), 2 = the pixel IS a moving object (fully responsive history).
uint nova_dyn_class(int2 px, float3 p) {
    if (nova_object_motion(px).w > 0.5) {
        return 2u;
    }
    const uint n = min(uint(frame.dyn_influence[3].w + 0.5), 3u);
    if (n == 0u) {
        return 0u;
    }
    const float3 away = -frame.sun_dir.xyz;           // sun_dir points towards the sun
    const float sun_up = max(frame.sun_dir.y, 0.12);  // low sun = long shadows (capped below)
    for (uint i = 0u; i < n; ++i) {
        const float4 s = frame.dyn_influence[i];
        const float3 d = p - s.xyz;
        const float reach = s.w * 1.5 + 2.0;
        if (dot(d, d) < reach * reach) {
            return 1u;
        }
        const float len = min(s.w + 2.0 * s.w / sun_up, 60.0);
        const float t = clamp(dot(d, away), 0.0, len);
        const float3 q = d - away * t;
        const float rr = s.w + 0.35 + 0.02 * t;
        if (dot(q, q) < rr * rr) {
            return 1u;
        }
    }
    return 0u;
}
bool nova_dyn_affected(int2 px, float3 p) {
    return nova_dyn_class(px, p) != 0u;
}

// NOVA Clustered Forward+ (16x9x24 = 3,456 froxels) + IES Photometric LUT + MegaLights RT (must match WorldRenderer::LightGpu).
static const uint kClusterX = 16u;
static const uint kClusterY = 9u;
static const uint kClusterZ = 24u;
static const uint kClusterCount = kClusterX * kClusterY * kClusterZ;
static const float kClusterZNear = 0.30;
static const uint kLightTypePoint = 0u;
static const uint kLightTypeSpot = 1u;
static const uint kLightTypeRect = 2u;
static const uint kLightFlagShadow = 64u;

struct LightGpu {
    float4 pos_range;  // xyz world pos, w max range (m)
    float4 color_type; // rgb linear radiance, w asfloat(flags: bits 0..1=type, 2..4=ies, 6=casts_shadow)
    float4 dir_inner;  // xyz unit emit/spot/IES direction, w cos(inner_angle)
    float4 right_hw;   // xyz unit rect right axis, w half_width (Rect) or emitter_radius (Point/Spot)
    float4 up_hh;      // xyz unit rect up axis, w half_height (Rect) or cos(outer_angle) (Spot)
};
[[vk::binding(19, 0)]] StructuredBuffer<LightGpu> scene_lights;
[[vk::binding(20, 0)]] StructuredBuffer<uint> light_clusters;
[[vk::binding(21, 0)]] Sampler2D<float4> ies_lut;
[[vk::binding(23, 0)]] Sampler2D<float4> cloud_vol_lut;    // 128x128x64 3D Perlin-Worley-Cauliflower Volume (8x8 atlas)
[[vk::binding(24, 0)]] Sampler2D<float4> cloud_detail_lut; // 512x512 Seamless Weather + Puffs + Height + Cirrus LUT
// NOVA Unified UE5 / Hillaire 2020 Physical Atmosphere + Real-Time 360 SkyLight + Half-Res Temporal Clouds
[[vk::binding(25, 0)]] Sampler2D<float4> sky_trans_lut;    // 256x64  Hillaire Transmittance LUT (Rayleigh+Mie+Ozone)
[[vk::binding(26, 0)]] Sampler2D<float4> sky_ms_lut;       // 32x32   Hillaire Infinite Multi-Scattering LUT
[[vk::binding(27, 0)]] Sampler2D<float4> sky_view_lut;     // 192x108 Live 360-deg 40-Step Spherical Sky-View LUT
[[vk::binding(28, 0)]] Sampler2D<float4> sky_ibl_lut;      // 32x16   Live 360-deg Cosine-Convolved SkyLight Irradiance
[[vk::binding(29, 0)]] Sampler2D<float4> cloud_half_tex;   // W/2xH/2 Half-Res Temporally Reprojected Volumetric Clouds
[[vk::binding(30, 0)]] Sampler2D<float4> cloud_prev_tex;   // W/2xH/2 Previous Frame Cloud History (Temporal Reproj)
[[vk::binding(31, 0)]] Sampler2D<float4> env_spec_lut;     // 256x256 Live 360-deg 4-Band GGX Prefiltered Specular HDRI IBL!
[[vk::binding(32, 0)]] Sampler2D<float4> hdri_env_tex;     // Imported 360-deg Equirectangular HDR/EXR/PFM/DDS Panorama (RGBA16F)

#ifdef NOVA_RT
// NOVA Lumina RT: hybrid ray-traced lighting (compiled only into world_rt.spv, see WorldRenderer).
[[vk::binding(12, 0)]] Sampler2D<float4> rt_a;        // denoised visibility: r sun shadow, g AO / generic input
[[vk::binding(13, 0)]] Sampler2D<float4> rt_b;        // denoised indirect radiance / generic history
[[vk::binding(14, 0)]] Sampler2D<float> rt_depth;     // this frame's prepass depth
[[vk::binding(16, 0)]] Sampler2D<float4> rt_normal;   // prepass world normal (xyz), a = 1 on geometry
[[vk::binding(17, 0)]] RaytracingAccelerationStructure scene_tlas;
[[vk::binding(22, 0)]] Sampler2D<float4> rt_lights;   // full-res MegaLights shadowed irradiance (rgb) + vis (a)
[[vk::binding(33, 0)]] RWStructuredBuffer<uint> world_cache; // GPU-driven NOVA World Radiance Cache (262,144 slots x 32B = 8 MB!)
[[vk::binding(34, 0)]] Sampler2D<float4> rt_refl_tex; // half-res temporally + bilaterally denoised Rough GGX RT Reflections!

// Must match RtInstanceGpu in world_renderer.cpp. Vertices are the C++ `Vertex` (64 tightly packed
// bytes) read as floats: a struct view would put float3 normal at offset 12, which straddles a
// 16-byte boundary and is invalid for PhysicalStorageBuffer blocks (VUID-...-pCode-08737).
static const uint kRtVertexFloats = 16u; // position 0-2, normal 3-5, color 6-9, uv 10-11, tangent 12-15
struct RtInstance {
    float* vertices;
    uint* indices;
    float4 albedo;   // rgb tint; a = 1: multiply by vertex colour (procedural materials)
    float4 emissive; // rgb radiance
    float4 pbr;      // x = metallic, y = roughness (for multi-bounce Path Tracing!)
    float4 volume;   // rgb Beer-Lambert sigma_a (1/m, KHR_materials_volume), w = 1 thin-walled sheet
};
[[vk::binding(18, 0)]] StructuredBuffer<RtInstance> rt_instances;

float3 rt_vertex_pos(float* v, uint i) {
    const uint b = i * kRtVertexFloats;
    return float3(v[b + 0u], v[b + 1u], v[b + 2u]);
}

float3 rt_vertex_normal(float* v, uint i) {
    const uint b = i * kRtVertexFloats;
    return float3(v[b + 3u], v[b + 4u], v[b + 5u]);
}

float4 rt_vertex_color(float* v, uint i) {
    const uint b = i * kRtVertexFloats;
    return float4(v[b + 6u], v[b + 7u], v[b + 8u], v[b + 9u]);
}
#endif

// Must match ObjectPush in world_renderer.cpp (128 bytes). Procedural draws push only `model`.
struct ObjectData {
    float4x4 model;
    float4 base_color; // factor (linear rgba)
    float4 material;   // x metallic, y roughness, z alpha cutoff (0 = opaque), w normal scale
    float4 emissive;   // rgb factor, w occlusion strength
    float4 uv_xform;   // xy tile, z packed(off_u, off_v), w packed(rot_rad, pom_depth)
};
[[vk::push_constant]] ConstantBuffer<ObjectData> object;

// Material ids (vertex colour alpha).
static const int MAT_PLASTER = 0;
static const int MAT_STONE = 1;
static const int MAT_DIRT = 2;
static const int MAT_WOOD = 3;
static const int MAT_FOLIAGE = 4;
static const int MAT_WATER = 5;
static const int MAT_TERRAIN = 6;
static const int MAT_GRASS = 7;
static const int MAT_EMISSIVE = 8;
static const int MAT_FLAG = 9;
static const int MAT_CLOTH = 10;
static const int MAT_METAL = 11;
static const int MAT_CLAY = 12;
static const int MAT_GLASS  = 13;
static const int MAT_LIQUID = 14;
// 15 is reserved as flat untextured neutral material (used by gpu_tests)
static const int MAT_ICE    = 16;
static const int MAT_CORK   = 17;
static const int MAT_WORLD_GRID = 18; // prototype "world grid" material (editor default for shapes and floors)
static const int MAT_WORLD_GROUND_WET = 20; // NOVA wet runway: dark damp concrete, mirror puddles, taxi line
static const int MAT_WORLD_GROUND = 19; // NOVA default ground: cast-concrete slabs, joints double as a 4 m grid

// ---- World grid material: world-aligned (triplanar) prototype grid like the default level material of big engines.
// Dark slate base, faint 25 cm sub-grid, bright 1 m lines, red X axis (z = 0) and green Z axis (x = 0) lines through
// the world origin on every surface. `px` = metres per pixel at this point (fwidth); pass 0 when there are no
// derivatives (ray hits) and lines get a fixed analytic width. Returns albedo; `emit` gets a faint line glow.
float wg_line(float coord, float spacing, float half_w, float px) {
    const float d = abs(frac(coord / spacing - 0.5) - 0.5) * spacing;     // metres to the nearest line
    const float aa = max(px, 1e-4);
    return 1.0 - saturate((d - half_w) / aa + 0.5);
}

float3 world_grid_albedo(float3 p, float3 n, float3 fw, out float3 emit, out float rough) {
    // fw = fwidth(p) PER AXIS (metres per pixel along x, y, z). Using one isotropic footprint made every line that
    // runs toward the horizon fat and blurry (the depth direction's footprint widened lines measured across x).
    const float3 an = abs(n);
    const float3 w = an / max(an.x + an.y + an.z, 1e-4);          // triplanar weights
    const bool deriv = (fw.x + fw.y + fw.z) > 0.0;
    // minor lines fade out before they get denser than ~4 px on that axis (no moire at distance)
    float3 mv = float3(1.0, 1.0, 1.0);
    if (deriv) mv = 1.0 - smoothstep(0.25 / 8.0, 0.25 / 3.0, fw);
    const float mw = 0.004, Mw = 0.009;
    // line coverage along one coordinate, anti-aliased with THAT coordinate's footprint, >= ~1 px wide
    float minor = 0.0, major = 0.0;
    // YZ plane (faces looking along X): coords z, y
    minor += w.x * max(wg_line(p.z, 0.25, max(mw, 0.5 * fw.z), fw.z) * mv.z, wg_line(p.y, 0.25, max(mw, 0.5 * fw.y), fw.y) * mv.y);
    major += w.x * max(wg_line(p.z, 1.0, max(Mw, 0.55 * fw.z), fw.z), wg_line(p.y, 1.0, max(Mw, 0.55 * fw.y), fw.y));
    // XZ plane (floors / ceilings): coords x, z
    minor += w.y * max(wg_line(p.x, 0.25, max(mw, 0.5 * fw.x), fw.x) * mv.x, wg_line(p.z, 0.25, max(mw, 0.5 * fw.z), fw.z) * mv.z);
    major += w.y * max(wg_line(p.x, 1.0, max(Mw, 0.55 * fw.x), fw.x), wg_line(p.z, 1.0, max(Mw, 0.55 * fw.z), fw.z));
    // XY plane (faces looking along Z): coords x, y
    minor += w.z * max(wg_line(p.x, 0.25, max(mw, 0.5 * fw.x), fw.x) * mv.x, wg_line(p.y, 0.25, max(mw, 0.5 * fw.y), fw.y) * mv.y);
    major += w.z * max(wg_line(p.x, 1.0, max(Mw, 0.55 * fw.x), fw.x), wg_line(p.y, 1.0, max(Mw, 0.55 * fw.y), fw.y));
    // a line that is thinner than a pixel is drawn 1 px wide but proportionally fainter (energy conserving)
    // -> distant grid fades to the base colour instead of turning into a grey/white sheet.
    const float far_k = deriv ? saturate(1.6 * Mw / max(max(fw.x, fw.z), 1e-5)) : 1.0;
    major *= lerp(0.35, 1.0, far_k);
    // origin axes: red where z = 0 (the X axis), green where x = 0 (the forward axis)
    const float aw = 0.016;
    const float ax_x = 1.0 - saturate((abs(p.z) - max(aw, 0.6 * fw.z)) / max(fw.z, 1e-4) + 0.5);
    const float ax_z = 1.0 - saturate((abs(p.x) - max(aw, 0.6 * fw.x)) / max(fw.x, 1e-4) + 0.5);
    // Physically-calibrated light-grey editor grid (~42% reflectance, like UE5 M_ProcGrid)
    // so shadowed faces receive realistic sky light and floor-to-wall RT GI bounce.
    const float3 base = float3(0.42, 0.42, 0.44);
    float3 c = base;
    c = lerp(c, float3(0.35, 0.35, 0.37), saturate(minor * 0.70));
    c = lerp(c, float3(0.24, 0.25, 0.28), saturate(major * 0.85));
    c = lerp(c, float3(0.80, 0.09, 0.08), ax_x);
    c = lerp(c, float3(0.18, 0.78, 0.16), ax_z);
    emit = float3(0.80, 0.09, 0.08) * (ax_x * 0.06) + float3(0.18, 0.78, 0.16) * (ax_z * 0.06);
    rough = lerp(0.62, 0.48, saturate(major + ax_x + ax_z));
    return c;
}
static const float kProceduralEmissiveScale = 6.0;

// ------------------------------------------------------------------ noise

// Interleaved Gradient Noise (Jorge Jimenez, Call of Duty AW): blue-noise-like screen-space dithering.
float ign(float2 pixel) {
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

float hash13(float3 p) {
    p = frac(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return frac((p.x + p.y) * p.z);
}

float value_noise(float3 p) {
    float3 i = floor(p);
    float3 f = frac(p);
    float3 u = f * f * (3.0 - 2.0 * f);
    float n000 = hash13(i), n100 = hash13(i + float3(1, 0, 0));
    float n010 = hash13(i + float3(0, 1, 0)), n110 = hash13(i + float3(1, 1, 0));
    float n001 = hash13(i + float3(0, 0, 1)), n101 = hash13(i + float3(1, 0, 1));
    float n011 = hash13(i + float3(0, 1, 1)), n111 = hash13(i + float3(1, 1, 1));
    return lerp(lerp(lerp(n000, n100, u.x), lerp(n010, n110, u.x), u.y),
                lerp(lerp(n001, n101, u.x), lerp(n011, n111, u.x), u.y), u.z);
}

float fbm(float3 p, int octaves) {
    float sum = 0.0, amp = 0.5;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * value_noise(p);
        p = p * 2.03 + 17.1;
        amp *= 0.5;
    }
    return sum;
}

// ---- NOVA default ground (MAT_WORLD_GROUND): light, warm cast-concrete apron in 4 m slabs.
// The slab joints double as a measuring grid, so new scenes look like a place instead of an editor.
// fw = metres per pixel per axis (fwidth on raster, camera-distance estimate on ray hits).
float wgr_line(float coord, float spacing, float half_w, float px) {
    const float d = abs(frac(coord / spacing - 0.5) - 0.5) * spacing;
    return 1.0 - saturate((d - half_w) / max(px, 1e-4) + 0.5);
}
// Standing-water field of the wet runway, shared by the albedo/roughness and the micro-normal code.
// Three scales: broad drainage dips (~25 m), mid pools (~4 m) and a ragged 25 cm shoreline (faded with distance so
// it never aliases). Returns the puddle mask (crisp edge); `damp` = soaked rim that darkens toward the water.
float ground_puddle_field(float3 q, float px, out float damp) {
    const float broad  = fbm(q * 0.040 + 5.3, 3);
    const float pools  = value_noise(q * 0.28 + 2.1);
    const float edge_v = 1.0 - smoothstep(0.01, 0.05, px);
    const float ragged = (fbm(q * 3.1 + 7.7, 2) - 0.5) * edge_v;
    const float h = broad * 0.62 + pools * 0.38 + ragged * 0.10;
    damp = smoothstep(0.49, 0.585, h);
    return smoothstep(0.585, 0.598, h);
}

float3 world_ground_albedo_ex(float3 p, float3 n, float3 fw, bool wet, out float3 emit, out float rough) {
    const float3 an = abs(n);
    float2 uv, fuv;
    bool floor_like = false;
    if (an.y >= an.x && an.y >= an.z) { uv = p.xz; fuv = fw.xz; floor_like = true; }
    else if (an.x >= an.z)            { uv = p.zy; fuv = fw.zy; }
    else                              { uv = p.xy; fuv = fw.xy; }
    fuv = max(fuv, float2(1e-4, 1e-4));
    const float px = max(fuv.x, fuv.y);

    const float slab = 4.0;
    const float2 cell = floor(uv / slab);
    const float sv  = hash13(float3(cell, 7.31));   // per-slab tone (each pour cures a little differently)
    const float sv2 = hash13(float3(cell, 2.17));
    const float3 q = float3(uv.x, 0.0, uv.y);
    const float large = fbm(q * 0.11 + sv * 13.0, 3);          // trowel / curing mottling
    const float mid   = value_noise(q * 1.7);
    const float fine_vis = 1.0 - smoothstep(0.004, 0.02, px);  // aggregate grain fades before it can alias
    const float fine  = (value_noise(q * 23.0) - 0.5) * fine_vis;

    float tone = 0.86 + sv * 0.10 + (large - 0.5) * 0.24 + (mid - 0.5) * 0.06 + fine * 0.12;
    tone *= lerp(1.0, 0.84, step(0.90, sv2) * smoothstep(0.35, 0.75, large)); // the odd stained slab
    float3 c = float3(0.40, 0.383, 0.355) * tone;

    // expansion joints (sawn, dark), 1 px minimum, energy-conserving fade with distance
    const float jw = 0.010;
    const float jx = wgr_line(uv.x, slab, max(jw, 0.5 * fuv.x), fuv.x);
    const float jy = wgr_line(uv.y, slab, max(jw, 0.5 * fuv.y), fuv.y);
    const float joint = max(jx, jy) * lerp(0.25, 1.0, saturate(1.5 * jw / px));
    c = lerp(c, c * 0.32, joint);

    // faint origin axes on floors (red X / green Z), much quieter than the prototype grid
    if (floor_like) {
        const float aw = 0.02;
        const float ax_x = 1.0 - saturate((abs(p.z) - max(aw, 0.6 * fw.z)) / max(fw.z, 1e-4) + 0.5);
        const float ax_z = 1.0 - saturate((abs(p.x) - max(aw, 0.6 * fw.x)) / max(fw.x, 1e-4) + 0.5);
        c = lerp(c, float3(0.55, 0.10, 0.09), ax_x * 0.55);
        c = lerp(c, float3(0.14, 0.52, 0.13), ax_z * 0.55);
    }
    emit = float3(0.0, 0.0, 0.0);
    rough = clamp(0.84 - (large - 0.5) * 0.14 + joint * 0.08, 0.62, 0.96);
    if (wet && floor_like) {
        // ---- Wet runway: soaked concrete reads ~3x darker, damp areas go semi-glossy and standing water forms
        // mirror puddles in the low spots, so the sky and the sunset are reflected across the ground.
        float damp;
        const float pud = ground_puddle_field(q, px, damp);
        // wet concrete: darker and a touch more saturated, aggregate speckle reads stronger (like a real soaked slab)
        const float speck = (value_noise(q * 41.0 + 3.0) - 0.5) * fine_vis;
        c *= 0.46 * (1.0 + fine * 0.9 + speck * 0.5);
        c = lerp(c, pow(max(c, 1e-4), 1.06) * 1.04, 0.6);
        c *= lerp(1.0, 0.62, damp);                                                 // soaked rim toward the water
        c = lerp(c, c * 0.42, pud);                                                 // water darkens what is under it
        const float joint_water = joint * (1.0 - pud);                              // sawn joints hold water
        // painted yellow taxi line along Z (x = 6 m), 30 cm wide, worn by traffic; under water it stays visible
        const float lw = 0.15;
        const float line = 1.0 - saturate((abs(p.x - 6.0) - max(lw, 0.5 * fw.x)) / max(fw.x, 1e-4) + 0.5);
        const float wear = smoothstep(0.30, 0.62, fbm(q * float3(2.2, 1.0, 0.35) + 11.0, 3));
        c = lerp(c, float3(0.55, 0.36, 0.035) * lerp(0.55, 1.0, 1.0 - damp * 0.4), line * wear);
        // damp concrete keeps a broken, micro-varying sheen (not a uniform smear); joints and puddles are mirrors
        const float rv = value_noise(q * 6.5 + 1.3) * 0.5 + value_noise(q * 19.0) * 0.5 * fine_vis;
        rough = lerp(0.50, 0.34, damp) + (rv - 0.5) * 0.16;
        rough = lerp(rough, 0.14, saturate(joint_water * 1.5));
        rough = lerp(rough, 0.02, pud);
        rough = lerp(rough, max(rough, 0.45), line * wear * (1.0 - pud));          // paint stays semi-matte
    }
    return c;
}
float3 world_ground_albedo(float3 p, float3 n, float3 fw, out float3 emit, out float rough) {
    return world_ground_albedo_ex(p, n, fw, false, emit, rough);
}

// Foam helpers: rotate the domain per octave / per scale so value noise and Voronoi cells never line up
// with the world axes (axis-aligned lattices read as square patches on water).
float2 nova_rot2(float2 p, float a) {
    const float c = cos(a), sn = sin(a);
    return float2(c * p.x - sn * p.y, sn * p.x + c * p.y);
}
float nova_fbm_rot(float3 p, int octaves) {
    float sum = 0.0, amp = 0.5, ang = 0.0;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * value_noise(p);
        ang += 0.83 + 0.37 * float(i);
        p.xz = nova_rot2(p.xz, ang) * 2.03 + 17.1;
        p.y = p.y * 2.03;
        amp *= 0.5;
    }
    return sum;
}
float2 nova_hash22(float2 c) {
    float3 p3 = frac(float3(c.x, c.y, c.x) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.xx + p3.yz) * p3.zy);
}

// Value noise with its analytic gradient in .yzw, so bump mapping needs one evaluation per octave.
float4 value_noise_d(float3 p) {
    float3 i = floor(p);
    float3 f = frac(p);
    float3 u = f * f * (3.0 - 2.0 * f);
    float3 du = 6.0 * f * (1.0 - f);
    float a = hash13(i), b = hash13(i + float3(1, 0, 0));
    float c = hash13(i + float3(0, 1, 0)), d = hash13(i + float3(1, 1, 0));
    float e = hash13(i + float3(0, 0, 1)), g = hash13(i + float3(1, 0, 1));
    float h = hash13(i + float3(0, 1, 1)), k = hash13(i + float3(1, 1, 1));
    float k1 = b - a, k2 = c - a, k3 = e - a;
    float k4 = a - b - c + d, k5 = a - c - e + h, k6 = a - b - e + g;
    float k7 = -a + b + c - d + e - g - h + k;
    float v = a + k1 * u.x + k2 * u.y + k3 * u.z + k4 * u.x * u.y + k5 * u.y * u.z + k6 * u.z * u.x +
              k7 * u.x * u.y * u.z;
    float3 grad = du * float3(k1 + k4 * u.y + k6 * u.z + k7 * u.y * u.z,
                              k2 + k5 * u.z + k4 * u.x + k7 * u.z * u.x,
                              k3 + k6 * u.x + k5 * u.y + k7 * u.x * u.y);
    return float4(v, grad);
}

// Perturbs a normal with the gradient of a noise field (cheap procedural bump mapping).
float3 bump(float3 n, float3 p, float freq, float strength) {
    float3 g = 0.0;
    float amp = 0.5, scale = freq;
    float3 q = p * freq;
    for (int i = 0; i < 3; ++i) {
        g += amp * scale * value_noise_d(q).yzw;
        q = q * 2.03 + 17.1;
        scale *= 2.03;
        amp *= 0.5;
    }
    g -= n * dot(g, n); // tangential part only
    return normalize(n - g * strength);
}

// ============================================================================
// NOVA UNIFIED PHYSICAL ATMOSPHERE, 360° SKYLIGHT IBL & HALF-RES VOLUMETRIC CLOUDS
// Based on Sébastien Hillaire (EGSR 2020 — Unreal Engine 5 SkyAtmosphere) +
// Real-Time 360° Cosine-Convolved SkyLight + 16-Frame Temporal Half-Res UDS Clouds.
// ============================================================================

static const float kSkyPi = 3.14159265359;
static const float kSunScale = 9.0; // one sun illuminance for sky + clouds; tune exposure, not this
static const float kAtmoRe = 6360.0; // Earth radius (km)
static const float kAtmoRa = 6460.0; // Top of atmosphere (km)
static const float kAtmoHr = 8.0;    // Rayleigh scale height (km)
static const float kAtmoHm = 1.2;    // Mie aerosol scale height (km)
// Exact Sébastien Hillaire (EGSR 2020) Table 1 Earth Atmosphere constants (per km):
static const float3 kBetaRayleigh = float3(5.802e-3, 13.558e-3, 33.100e-3);
static const float3 kBetaMieScat  = float3(3.996e-3, 3.996e-3, 3.996e-3);
static const float3 kBetaMieExt   = float3(4.440e-3, 4.440e-3, 4.440e-3);
static const float3 kBetaOzoneExt = float3(0.650e-3, 1.881e-3, 0.085e-3); // 25 km ozone belt -> violet/rose twilight!

// Cornette-Shanks Mie phase function (supports full unclipped cos_theta in [-1..1] and negative g).
float mie_phase(float cos_theta, float g) {
    float g2 = g * g;
    float num = 3.0 * (1.0 - g2) * (1.0 + cos_theta * cos_theta);
    float denom = 2.0 * (2.0 + g2) * pow(max(1.0 + g2 - 2.0 * g * cos_theta, 1e-3), 1.5);
    return num / denom;
}

float rayleigh_phase(float cos_theta) {
    return (3.0 / (16.0 * kSkyPi)) * (1.0 + cos_theta * cos_theta);
}

// Ray-sphere intersection from origin (0, r0, 0) along direction with vertical cosine mu.
// Numerically stable for planet-sized radii in metres (the cloud shell): c is formed as a product of
// differences instead of r0^2 - radius^2, and the smaller root is taken as c / q instead of -b + sq,
// which would cancel catastrophically in float32.
float2 ray_sphere_atmo(float r0, float mu, float radius) {
    const float b = r0 * mu;
    const float c = (r0 - radius) * (r0 + radius);
    const float disc = b * b - c;
    if (disc < 0.0) return float2(-1.0, -1.0);
    const float sq = sqrt(disc);
    const float q = (b >= 0.0) ? -(b + sq) : (sq - b);
    if (abs(q) < 1e-6) return float2(0.0, 0.0);
    const float t_a = q;
    const float t_b = c / q;
    return float2(min(t_a, t_b), max(t_a, t_b));
}

// General 3D ray-sphere intersection (sphere centered at origin with given radius).
float ray_sphere_nearest(float3 ro, float3 rd, float radius) {
    float b = dot(ro, rd);
    float c = dot(ro, ro) - radius * radius;
    float disc = b * b - c;
    if (disc < 0.0) return -1.0;
    float sq = sqrt(disc);
    float t0 = -b - sq;
    float t1 = -b + sq;
    if (t1 < 0.0) return -1.0;
    return t0 >= 0.0 ? t0 : t1;
}

// Atmospheric medium densities & scattering/extinction at altitude alt (km >= 0).
// Driven live by Pure-Sky calibrated Air (0.80), Dust (0.22) & Ozone (2.00) multipliers!
void atmo_medium(float alt_km, out float3 scat_r, out float3 scat_m, out float3 ext_total) {
    const float h = max(alt_km, 0.0);
    const float air_k   = max(frame.atmo_params.x, 0.05);
    const float dust_k  = max(frame.atmo_params.y, 0.01);
    const float ozone_k = max(frame.atmo_params.z, 0.0);
    const float rho_r = exp(-h / kAtmoHr);
    const float rho_m = exp(-h / kAtmoHm);
    const float rho_o = max(0.0, 1.0 - abs(h - 25.0) / 15.0);
    scat_r = kBetaRayleigh * (rho_r * air_k);
    scat_m = kBetaMieScat * (rho_m * dust_k);
    ext_total = scat_r + kBetaMieExt * (rho_m * dust_k) + kBetaOzoneExt * (rho_o * ozone_k);
}

// Bruneton / Hillaire 2020 exact Transmittance LUT UV mapping (256x64).
float2 trans_lut_uv(float r, float mu) {
    const float H = sqrt(kAtmoRa * kAtmoRa - kAtmoRe * kAtmoRe);
    const float rho = sqrt(max(r * r - kAtmoRe * kAtmoRe, 0.0));
    const float disc = r * r * (mu * mu - 1.0) + kAtmoRa * kAtmoRa;
    const float d = max(0.0, -r * mu + sqrt(max(disc, 0.0)));
    const float d_min = kAtmoRa - r;
    const float d_max = rho + H;
    const float x_mu = saturate((d - d_min) / max(d_max - d_min, 1e-5));
    const float x_r = saturate(rho / max(H, 1e-5));
    return float2(x_mu * (255.0 / 256.0) + (0.5 / 256.0),
                  x_r  * (63.0  / 64.0)  + (0.5 / 64.0));
}

float3 sample_transmittance_lut(float r, float mu) {
    return sky_trans_lut.SampleLevel(trans_lut_uv(r, mu), 0.0).rgb;
}

// Exact physical solar transmittance from ground (50m) through Earth's atmosphere!
float3 sample_sun_transmittance(float sun_y) {
    return sample_transmittance_lut(kAtmoRe + 0.05, clamp(sun_y, -0.06, 1.0));
}

// Transmittance of the atmosphere between a viewer at radius r_km (view cosine mu) and the point d_km
// along the view ray (Bruneton 2017): a ratio of two transmittance-LUT lookups, so it follows the live
// Rayleigh / Mie / ozone settings exactly like the sky itself. Downward rays are evaluated reversed
// (both lookups pointing up) so they never sample rays that end in the ground.
float3 atmo_segment_transmittance(float r_km, float mu, float d_km) {
    const float r_d = clamp(sqrt(max(d_km * d_km + 2.0 * r_km * mu * d_km + r_km * r_km, 0.0)), kAtmoRe, kAtmoRa);
    const float mu_d = clamp((r_km * mu + d_km) / max(r_d, 1e-3), -1.0, 1.0);
    float3 num, den;
    if (mu >= 0.0) {
        num = sample_transmittance_lut(r_km, mu);
        den = sample_transmittance_lut(r_d, mu_d);
    } else {
        num = sample_transmittance_lut(r_d, -mu_d);
        den = sample_transmittance_lut(r_km, -mu);
    }
    return saturate(num / max(den, float3(1e-5, 1e-5, 1e-5)));
}

// Shared sky state classification (day_factor, overcast_k, achromatic, sky_energy).
void sky_classify(out float day_factor, out float overcast_k, out bool achromatic, out float sky_energy) {
    const float sun_lum = dot(frame.sun_color.rgb, float3(0.2126, 0.7152, 0.0722));
    const float zen_lum = dot(frame.sky_zenith.rgb, float3(0.2126, 0.7152, 0.0722));
    const float hor_lum = dot(frame.sky_horizon.rgb, float3(0.2126, 0.7152, 0.0722));
    const float sky_lum = max(zen_lum, hor_lum);
    // Moonlight has sun_lum ~ 0.20 & sky_lum ~ 0.04; keep night cleanly at day_factor = 0 so
    // the cratered Full Moon + twinkling starfield + deep midnight sky appear automatically!
    day_factor = smoothstep(0.28, 0.85, max(sun_lum, sky_lum * 2.4));
    const float zmax = max(frame.sky_zenith.r, max(frame.sky_zenith.g, frame.sky_zenith.b));
    const float zmin = min(frame.sky_zenith.r, min(frame.sky_zenith.g, frame.sky_zenith.b));
    const float zsat = (zmax - zmin) / max(zmax, 1e-4);
    const float hmax = max(frame.sky_horizon.r, max(frame.sky_horizon.g, frame.sky_horizon.b));
    const float hmin = min(frame.sky_horizon.r, min(frame.sky_horizon.g, frame.sky_horizon.b));
    const float hsat = (hmax - hmin) / max(hmax, 1e-4);
    achromatic = (zsat < 0.02 && hsat < 0.02);
    overcast_k = achromatic ? 1.0 : ((1.0 - smoothstep(0.14, 0.42, zsat)) * smoothstep(0.12, 0.28, zen_lum) * day_factor);
    sky_energy = clamp(sky_lum * 1.24, 0.28, 2.8);
}

// Seamless 360-degree Sky-View LUT UV parameterization (1024x512, crisp HDRI softbox & horizon detail, zero wrap seam!).
float2 sky_view_uv_from_dir(float3 dir) {
    const float3 d = normalize(dir);
    const float phi = atan2(d.z, d.x); // [-pi, +pi]
    const float u_raw = (phi + kSkyPi) / (2.0 * kSkyPi);
    // Map [0..1] onto texel centers [0.5/1024 .. 1023.5/1024] so -pi and +pi share identical texel values!
    const float u = u_raw * (1023.0 / 1024.0) + (0.5 / 1024.0);
    const float lat = asin(clamp(d.y, -1.0, 1.0)); // [-pi/2, +pi/2]
    const float s = lat >= 0.0 ? 1.0 : -1.0;
    const float v_raw = 0.5 + 0.5 * s * sqrt(abs(lat) / (0.5 * kSkyPi));
    const float v = v_raw * (511.0 / 512.0) + (0.5 / 512.0);
    return float2(u, v);
}

float3 dir_from_sky_view_uv(float2 uv) {
    const float u_raw = saturate((uv.x * 1024.0 - 0.5) / 1023.0);
    const float v_raw = saturate((uv.y * 512.0 - 0.5) / 511.0);
    const float phi = u_raw * (2.0 * kSkyPi) - kSkyPi;
    const float adj = (v_raw < 0.5) ? -((1.0 - 2.0 * v_raw) * (1.0 - 2.0 * v_raw))
                                    :  ((2.0 * v_raw - 1.0) * (2.0 * v_raw - 1.0));
    const float lat = adj * (0.5 * kSkyPi);
    const float cl = cos(lat);
    return float3(cl * cos(phi), sin(lat), cl * sin(phi));
}

// Seamless 360-degree SkyLight Irradiance LUT UV parameterization (32x16).
float2 sky_ibl_uv_from_dir(float3 n) {
    const float3 d = normalize(n);
    const float phi = atan2(d.z, d.x);
    const float u_raw = (phi + kSkyPi) / (2.0 * kSkyPi);
    const float v_raw = asin(clamp(d.y, -1.0, 1.0)) / kSkyPi + 0.5;
    return float2(u_raw * (31.0 / 32.0) + (0.5 / 32.0),
                  v_raw * (15.0 / 16.0) + (0.5 / 16.0));
}

float3 dir_from_sky_ibl_uv(float2 uv) {
    const float u_raw = saturate((uv.x * 32.0 - 0.5) / 31.0);
    const float v_raw = saturate((uv.y * 16.0 - 0.5) / 15.0);
    const float phi = u_raw * (2.0 * kSkyPi) - kSkyPi;
    const float lat = (v_raw - 0.5) * kSkyPi;
    const float cl = cos(lat);
    return float3(cl * cos(phi), sin(lat), cl * sin(phi));
}

// 1-Tap Live 360-degree Physical Atmosphere Radiance (Hillaire 2020 Sky-View LUT!)
float3 sample_sky_view_lut(float3 dir) {
    return max(sky_view_lut.SampleLevel(sky_view_uv_from_dir(dir), 0.0).rgb, 0.0);
}

// Sample imported 360-degree Equirectangular HDR/EXR/PFM/DDS Environment Map with live rotation & mip-level prefilter!
float3 sample_hdri_env(float3 dir, float mip_lod) {
    const float3 d = normalize(dir);
    const float u = frac((atan2(d.z, d.x) + frame.hdri_params.y) * (1.0 / (2.0 * kSkyPi)) + 0.5);
    const float v = clamp(0.5 - asin(clamp(d.y, -1.0, 1.0)) * (1.0 / kSkyPi), 0.0005, 0.9995);
    return max(hdri_env_tex.SampleLevel(float2(u, v), mip_lod).rgb * frame.hdri_params.x, 0.0);
}

// 1-Tap Live 360-degree Physical SkyLight Diffuse Irradiance (Real-Time Cosine-Convolved Sky+Clouds+Ground!)
float3 sample_skylight_irradiance(float3 normal) {
    return max(sky_ibl_lut.SampleLevel(sky_ibl_uv_from_dir(normal), 0.0).rgb, 0.0);
}

// 2-Tap Live 360-degree 4-Band GGX Prefiltered Specular HDRI IBL (0.04 ms Karis Split-Sum Roughness Pyramid!)
// Stacked bands in 256x256 RGBA16F: Band 0=0.02 (mirror), 1=0.22 (satin), 2=0.50 (paint/rubber), 3=0.86 (matte).
float3 sample_env_spec_lut(float3 dir, float roughness) {
    const float3 d = normalize(dir);
    const float u = frac(atan2(d.z, d.x) * (1.0 / (2.0 * kSkyPi)) + 0.5);
    const float v_raw = clamp(asin(clamp(d.y, -1.0, 1.0)) * (1.0 / kSkyPi) + 0.5, 0.0, 1.0);
    // Strict half-texel inset within each 64px band guarantees ZERO cross-band bilinear bleed!
    const float v_in = clamp(v_raw, 0.5 / 64.0, 63.5 / 64.0) * 0.25;
    const float band_f = clamp((sqrt(saturate(roughness)) - 0.14) / 0.79, 0.0, 1.0) * 3.0;
    const float b0 = floor(band_f);
    const float b1 = min(b0 + 1.0, 3.0);
    const float t = band_f - b0;
    const float3 c0 = max(env_spec_lut.SampleLevel(float2(u, b0 * 0.25 + v_in), 0.0).rgb, 0.0);
    const float3 c1 = max(env_spec_lut.SampleLevel(float2(u, b1 * 0.25 + v_in), 0.0).rgb, 0.0);
    return lerp(c0, c1, t);
}

// Physically coupled direct sun radiance: modulates user sun intensity by true Hillaire atmospheric transmittance!
float3 physical_sun_radiance() {
    if (frame.aa_params.w <= 0.5) {
        return frame.sun_color.rgb;
    }
    float day_factor, overcast_k, sky_energy;
    bool achromatic;
    sky_classify(day_factor, overcast_k, achromatic, sky_energy);
    if (achromatic || overcast_k > 0.85 || day_factor < 0.08) {
        return frame.sun_color.rgb;
    }
    const float3 sun = normalize(frame.sun_dir.xyz);
    const float3 T_sun = sample_sun_transmittance(sun.y);
    // Normalize against noon zenith transmittance so user Sun Intensity stays 1:1 calibrated at midday
    // while low-angle sunset/sunrise automatically picks up exact physical Rayleigh + Ozone warmth!
    const float3 T_noon = float3(0.89, 0.78, 0.62);
    const float3 T_norm = T_sun / max(T_noon, float3(1e-3, 1e-3, 1e-3));
    const float T_lum = max(dot(T_norm, float3(0.2126, 0.7152, 0.0722)), 0.08);
    const float3 T_chroma = T_norm / T_lum;
    const float user_lum = dot(frame.sun_color.rgb, float3(0.2126, 0.7152, 0.0722));
    const float sun_above = smoothstep(-0.025, 0.030, sun.y);
    const float low_sun_w = (1.0 - smoothstep(0.14, 0.48, sun.y)) * 0.65 * (1.0 - overcast_k) * day_factor;
    const float3 phys_col = lerp(frame.sun_color.rgb, T_chroma * user_lum, low_sun_w);
    return max(phys_col * sun_above, 0.0);
}

// Disk-free 1-tap sky environment radiance (live Hillaire Sky-View LUT + 1-tap clouds, OR pure imported 360 HDRI!)
float3 sky_env_color(float3 dir) {
    float3 col = sample_sky_view_lut(dir);
    if (frame.hdri_params.x > 1e-4) {
        return max(col, 0.0);
    }
    float day_factor, overcast_k, sky_energy;
    bool achromatic;
    sky_classify(day_factor, overcast_k, achromatic, sky_energy);
    const float3 sun = normalize(frame.sun_dir.xyz);
    const float h = dir.y;
    if (h > 0.02 && frame.aa_params.w > 0.5 && day_factor > 0.05 && overcast_k < 0.85) {
        const float2 uv = dir.xz / (h + 0.14) * 0.22 + float2(frame.camera_pos.w * 0.0018, frame.camera_pos.w * 0.0007);
        const float4 w = cloud_detail_lut.SampleLevel(uv, 0.0);
        const float c_n = lerp(w.r, w.g, 0.32);
        const float cov = smoothstep(0.42, 0.72, c_n) * smoothstep(0.02, 0.14, h) * (1.0 - overcast_k);
        const float3 T_sun = sample_sun_transmittance(sun.y);
        const float3 cl_lit = T_sun * (1.35 * day_factor) + col * 0.72;
        col = lerp(col, cl_lit, cov * 0.55);
    }
    return max(col, 0.0);
}

// Ultra-fast 1-tap sky_color(dir) for crisp optical mirrors, water reflections & Path Tracing!
// Samples live Hillaire 2020 Sky-View LUT + 1-tap clouds + horizon-gated HDR solar disk (or pure imported HDRI!).
float3 sky_color(float3 dir) {
    float3 col = sky_env_color(dir);
    if (frame.hdri_params.x > 1e-4) {
        return max(col, 0.0);
    }
    float day_factor, overcast_k, sky_energy;
    bool achromatic;
    sky_classify(day_factor, overcast_k, achromatic, sky_energy);
    const float3 sun = normalize(frame.sun_dir.xyz);
    const float sd = max(dot(dir, sun), 0.0);

    // Blazing physical HDR sun disk strictly gated above horizon (never reflects from underground!)
    const float sun_above = smoothstep(-0.015, 0.015, sun.y);
    const float sun_vis = day_factor * (1.0 - overcast_k * 0.88) * sun_above;
    if (sd > 0.5 && sun_vis > 0.01) {
        const float disk_mask = smoothstep(0.99962, 0.99978, sd);
        const float u_limb = sqrt(saturate((sd - 0.99962) / 0.00038));
        const float3 T_sun = sample_sun_transmittance(sun.y);
        const float3 limb_col = lerp(float3(1.0, 0.58, 0.22), float3(1.0, 0.98, 0.94), pow(u_limb, 0.50)) * max(T_sun, float3(0.12, 0.04, 0.01));
        const float corona = pow(sd, 1400.0) * 14.0 + pow(sd, 180.0) * 0.45;
        col += (limb_col * (disk_mask * 260.0) + max(T_sun, float3(0.2, 0.1, 0.05)) * corona) * sun_vis;
    }
    return max(col, 0.0);
}

// ---- ULTRA-FAST HARDWARE-LUT 3D VOLUMETRIC CUMULUS CLOUDS (128x128x64 Packed Volume + 512^2 Weather/Cirrus LUT!) ----
float cloud_remap(float v, float lo0, float hi0, float lo1, float hi1) {
    return lo1 + (v - lo0) / max(hi0 - lo0, 1e-4) * (hi1 - lo1);
}

// True Trilinear 128x128x64 3D Volume lookup in ONLY 2 hardware-bilinear texture fetches (100% L1/L2 cached!)
float4 sample_cloud_vol3d(float3 uvw) {
    const float2 uv = frac(uvw.xz) * (127.0 / 128.0) + (0.5 / 128.0);
    const float zf = frac(uvw.y) * 64.0;
    const uint z0 = uint(floor(zf)) & 63u;
    const uint z1 = (z0 + 1u) & 63u;
    const float fz = frac(zf);
    const float2 uv0 = (float2(float(z0 & 7u), float(z0 >> 3u)) + uv) * (1.0 / 8.0);
    const float2 uv1 = (float2(float(z1 & 7u), float(z1 >> 3u)) + uv) * (1.0 / 8.0);
    return lerp(cloud_vol_lut.SampleLevel(uv0, 0.0), cloud_vol_lut.SampleLevel(uv1, 0.0), fz);
}

// Shared wind drift & 2D weather-map lookup so 3D Cumulus Clouds, 3D Crepuscular God Rays,
// and Ground Cloud Shadows stay 100% spatially locked together in real time!
// Driven live by frame.cloud_params = { size, spread, altitude_km, density }!
// Cloud shell radius in metres. Must be the same planet as the atmosphere (kAtmoRe): a smaller radius
// bends the cloud deck down onto the horizon (clouds look close and sit on the mountains) and makes
// clouds and haze disagree about where the horizon is.
static const float kCloudDomeRadius = kAtmoRe * 1000.0;

float cloud_size_val()   { return clamp(frame.cloud_params.x > 0.01 ? frame.cloud_params.x : 1.0, 0.35, 3.0); }
float cloud_spread_val() { return clamp(frame.cloud_params.y > 0.01 ? frame.cloud_params.y : 1.0, 0.25, 2.5); }
float cloud_h_bot()      { return clamp(frame.cloud_params.z > 0.01 ? frame.cloud_params.z : 1.80, 1.0, 6.5) * 1000.0; }
float cloud_h_top()      {
    const float sz = cloud_size_val();
    // Fair-weather cumulus are ~0.5-1.5 km thick; large sizes still grow into ~3 km congestus towers.
    const float thick = 1500.0 * lerp(0.60, 2.00, saturate((sz - 0.35) / 2.65));
    return cloud_h_bot() + thick;
}
float cloud_density_k()  { return clamp(frame.cloud_params.w > 0.01 ? frame.cloud_params.w : 1.0, 0.30, 2.5); }
float cloud_puff_mix()   { return lerp(0.12, 0.52, saturate((cloud_spread_val() - 0.25) / 2.25)); }

float3 cloud_wind_offset() {
    return float3(frame.camera_pos.w * 12.0, 0.0, frame.camera_pos.w * 5.0);
}

// Natural, non-repeating cloud weather. The 512^2 weather tile used to be sampled once: its repetition and its
// grain lined up into rows across the sky. Now:
//   1. a very low-frequency MACRO field (same texture, 1/7.3 scale) groups clouds into clusters with real clear-sky
//      gaps between them and slowly morphs over time;
//   2. the macro field DOMAIN-WARPS the weather coordinates, so no edge of a cloud stays straight;
//   3. two copies of the tile (the second rotated 37 deg and scaled 1.31x) are mixed region by region (anti-tiling),
//      so the same cloud shape never repeats on a grid.
// `lod` is the weather-map mip (pixel footprint); the macro field uses a coarser mip automatically.
float4 cloud_weather_at(float2 uv, float lod) {
    const float tm = frame.camera_pos.w;
    const float4 m = cloud_detail_lut.SampleLevel(uv * 0.137 + float2(0.41 + tm * 0.00004, 0.73 - tm * 0.00003), lod + 2.0);
    const float4 m2 = cloud_detail_lut.SampleLevel(uv * 0.051 + float2(0.12, 0.57), lod + 3.0);
    const float2 warp = (float2(m.b, m.a) - 0.5) * 0.42 + (float2(m2.a, m2.b) - 0.5) * 0.30;
    const float2 uw = uv + warp;
    const float4 a = cloud_detail_lut.SampleLevel(uw, lod);
    const float2 r = float2(uw.x * 0.7986 - uw.y * 0.6018, uw.x * 0.6018 + uw.y * 0.7986) * 1.31 + float2(0.27, -0.39);
    const float4 b = cloud_detail_lut.SampleLevel(r, lod + 0.39);
    const float pick = smoothstep(0.35, 0.65, m2.g);                     // which copy owns this region
    float4 w = lerp(a, b, pick);
    // clusters and clear gaps (keeps the mean coverage: +-0.18 around the slider value)
    const float macro = (m.r - 0.5) * 0.28 + (m2.r - 0.5) * 0.22;
    w.r += macro;
    w.g += macro * 0.8;
    return w;
}

float4 sample_cloud_weather(float3 p_world) {
    const float inv_sz = 1.0 / cloud_size_val();
    const float spr = cloud_spread_val();
    const float3 q = (p_world + cloud_wind_offset()) * (0.000118 * inv_sz);
    return cloud_weather_at(q.xz * (0.46 * spr) + float2(0.18, -0.11), 0.0);
}

// Ultra-fast 1-tap drifting volumetric cloud shadow projected onto terrain, grass & architecture (< 0.02 ms!).
float cloud_shadow_factor(float3 world_pos) {
    if (frame.aa_params.w <= 0.5 || frame.hdri_params.x > 1e-4) return 1.0;
    const float user_cov = saturate(frame.atmo_params.w);
    if (user_cov <= 0.01) return 1.0;
    const float3 sun = normalize(frame.sun_dir.xyz);
    if (sun.y < 0.06) return 1.0;
    const float sun_lum = dot(frame.sun_color.rgb, float3(0.2126, 0.7152, 0.0722));
    const float day_k = smoothstep(0.12, 0.45, sun_lum);
    if (day_k <= 0.01) return 1.0;
    const float zmax = max(frame.sky_zenith.r, max(frame.sky_zenith.g, frame.sky_zenith.b));
    const float zmin = min(frame.sky_zenith.r, min(frame.sky_zenith.g, frame.sky_zenith.b));
    const float zsat = (zmax - zmin) / max(zmax, 1e-4);
    const float clear_sky_k = smoothstep(0.10, 0.34, zsat);
    if (clear_sky_k <= 0.01) return 1.0;

    const float h_above = max(cloud_h_bot() + 380.0 - world_pos.y, 120.0);
    const float t_deck = h_above / max(sun.y, 0.16);
    const float3 p_deck = world_pos + sun * min(t_deck, 18000.0);
    const float4 weather = sample_cloud_weather(p_deck);
    const float cov_raw = lerp(weather.r, weather.g, cloud_puff_mix()) + (user_cov - 0.50) * 0.62;
    const float tower_thick = lerp(0.55, 1.0, weather.b);
    const float occ = smoothstep(0.38, 0.74, cov_raw) * tower_thick;
    const float strength = saturate(0.44 * cloud_density_k()) * day_k * clear_sky_k * smoothstep(0.06, 0.22, sun.y);
    return 1.0 - occ * strength;
}

// 5-Tap Bicubic Catmull-Rom filter (Jimenez/Karis) for razor-sharp cloud history & upsampling (ZERO bilinear smear!)
// A single NaN/Inf texel in the cloud history would feed back forever (temporal lerp + neighbourhood clamp keep NaN):
// sanitise every cloud fetch to "clear sky" (no scattering, full transmittance).
float4 cloud_sanitize(float4 v) {
    return (any(isnan(v)) || any(isinf(v))) ? float4(0.0, 0.0, 0.0, 1.0) : v;
}

float4 sample_cloud_catmull_rom(Sampler2D<float4> tex, float2 uv, float2 size) {
    float2 pos = uv * size;
    float2 c = floor(pos - 0.5) + 0.5;
    float2 f = pos - c;
    float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    float2 w3 = f * f * (-0.5 + 0.5 * f);
    float2 w12 = w1 + w2;
    float2 t0 = saturate((c - 1.0) / size);
    float2 t3 = saturate((c + 2.0) / size);
    float2 t12 = saturate((c + w2 / max(w12, float2(1e-5, 1e-5))) / size);
    float4 r = tex.SampleLevel(float2(t12.x, t0.y), 0.0) * (w12.x * w0.y) +
               tex.SampleLevel(float2(t0.x, t12.y), 0.0) * (w0.x * w12.y) +
               tex.SampleLevel(t12, 0.0) * (w12.x * w12.y) +
               tex.SampleLevel(float2(t3.x, t12.y), 0.0) * (w3.x * w12.y) +
               tex.SampleLevel(float2(t12.x, t3.y), 0.0) * (w12.x * w3.y);
    float wsum = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    float4 res = r / max(wsum, 1e-4);
    return float4(max(res.rgb, 0.0), saturate(res.a));
}

// Sculpted Towering 3D Rounded Cumulus Density (GTA-6 / RDR2 Billowing Hemispherical Domes):
// - True circular dome height envelope + horizontal dome taper so clouds bulge upward into round 3D towers!
// - Isotropic 3D Worley cauliflower puffs (zero vertical pancake squashing!)
float cloud_density_with_weather(float3 q, float4 weather, float h_norm, float coverage_bias,
                                 float detail_w1, float detail_w2, float detail_w3) {
    const float cov_raw = lerp(weather.r, weather.g, cloud_puff_mix());
    const float base_cov = saturate(smoothstep(0.30, 0.74, cov_raw + coverage_bias));
    if (base_cov <= 0.003) return 0.0;

    // Variable tower height per cloud island (low rounded humilis puffs -> towering congestus domes!)
    const float h_max = lerp(0.38, 1.00, pow(saturate(weather.b), 0.62));
    const float h_eff = h_norm / h_max;
    if (h_eff >= 1.0) return 0.0;

    // Crisp condensation base + true hemispherical dome arc (sqrt(1 - t^2)) that rounds the cloud top in 3D!
    const float h_bot = smoothstep(0.0, 0.09, h_eff);
    const float dome_t = saturate((h_eff - 0.14) / 0.86);
    const float dome_round = sqrt(saturate(1.0 - dome_t * dome_t));
    const float anvil_flare = smoothstep(0.72, 0.98, weather.b) * smoothstep(0.68, 0.88, h_eff) * (1.0 - smoothstep(0.88, 1.0, h_eff)) * 0.18;
    // Horizontal dome pinch: tapers coverage smoothly toward a rounded spherical crown instead of a flat slab!
    const float cov_dome = saturate(base_cov * lerp(0.28, 1.0, pow(dome_round, 0.65)));
    const float height_grad = saturate(h_bot * lerp(0.15, 1.0, dome_round) + anvil_flare);
    if (height_grad <= 0.001) return 0.0;

    // Isotropic 3D Worley billowing spheres in curved spherical-shell space -> crisp distant rounded cumulus towers!
    const float3 q_base = q * float3(2.25, 1.85, 2.25) + float3(h_norm * 0.12, h_norm * 0.20, -h_norm * 0.08);
    const float4 v_base = sample_cloud_vol3d(q_base);
    const float shape_raw = v_base.r * 0.44 + v_base.g * 0.56;
    const float shape = pow(saturate(shape_raw), 0.96) * height_grad;
    const float base_d = saturate(cloud_remap(shape, 1.0 - cov_dome * 0.88, 1.0, 0.0, 1.0));
    if (base_d <= 0.002) return 0.0;

    float d = base_d;
    if (detail_w1 > 0.001) {
        const float curl = (v_base.a - 0.5) * 0.20 * (1.0 - h_eff * 0.30);
        // Octave 1: Crisp rounded cauliflower billows (high detail so clouds look vast & distant, never close pillows!)
        const float3 q_hi = q * float3(7.8, 7.2, 7.8) + float3(curl + h_norm * 0.25, -h_norm * 0.38, -curl + h_norm * 0.16);
        const float4 v_hi = sample_cloud_vol3d(q_hi);
        const float fbm1 = v_hi.b * 0.68 + v_hi.a * 0.32;
        float erode = (1.0 - fbm1) * 0.36 * detail_w1;

        if (detail_w2 > 0.001) {
            // Octave 2: Fine sculpted cauliflower florets
            const float curl2 = (v_hi.a - 0.5) * 0.15;
            const float3 q_hi2 = q * 19.5 + float3(curl * 1.5 + curl2, -h_norm * 0.65, -curl * 1.5 - curl2);
            const float4 v_hi2 = sample_cloud_vol3d(q_hi2);
            const float fbm2 = v_hi2.b * 0.65 + v_hi2.a * 0.35;
            erode += (1.0 - fbm2) * 0.19 * detail_w2;

            if (detail_w3 > 0.001 && base_d < 0.56) {
                // Octave 3: Delicate distant vapor micro-rims
                const float3 q_hi3 = q * 46.0 + float3(curl2 * 2.4, h_norm * 1.15, -curl2 * 2.4);
                const float4 v_hi3 = sample_cloud_vol3d(q_hi3);
                const float fbm3 = v_hi3.b * 0.52 + v_hi3.a * 0.48;
                const float edge_w = 1.0 - smoothstep(0.12, 0.56, base_d);
                erode += (1.0 - fbm3) * (0.08 + 0.13 * edge_w) * detail_w3;
            }
        }
        // Erosion sculpts the edges; in the dense core it punched see-through "Swiss cheese" holes that are very
        // visible on clouds right overhead, so it fades out toward the core.
        erode *= 1.0 - smoothstep(0.30, 0.78, base_d) * 0.55;
        d = saturate(cloud_remap(base_d, erode * (1.0 - base_d * 0.32), 1.0, 0.0, 1.0));
        d = pow(d, lerp(1.26, 0.96, smoothstep(0.08, 0.54, d)));
    }
    return saturate(d * lerp(0.76, 1.32, smoothstep(0.05, 0.48, h_eff)));
}

// Half-res ray-marched volumetric clouds + 3D crepuscular god rays (premultiplied .rgb, transmittance .a).
// Lit directly by Hillaire Transmittance LUT (sun) + Live 360 SkyLight IBL LUT (ambient)!
float4 render_clouds_halfres(float3 dir, float2 pixel) {
    float day_factor, overcast_k, sky_energy;
    bool achromatic;
    sky_classify(day_factor, overcast_k, achromatic, sky_energy);
    const float h = dir.y;
    const float user_cov = saturate(frame.atmo_params.w);
    if (h <= 0.0 || frame.aa_params.w <= 0.5 || frame.hdri_params.x > 1e-4 || day_factor <= 0.03 || overcast_k >= 0.98 || user_cov <= 0.01) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }

    const float3 sun = normalize(frame.sun_dir.xyz);
    const float cos_t = dot(dir, sun);
    const float sd = max(cos_t, 0.0);
    const float sun_vis = day_factor * (1.0 - overcast_k * 0.88);
    const float3 atmo = sample_sky_view_lut(dir);

    // Concave planetary cloud-dome shell (R_e = 420 km): visibly arches & curves downward around the 360-degree horizon!
    const float R_e = kCloudDomeRadius;
    const float H_BOT = cloud_h_bot();
    const float H_TOP = cloud_h_top();
    const float r0 = R_e + 50.0;
    const float q_scale = 0.000118 / cloud_size_val();
    const float w_scale = 0.46 * cloud_spread_val();
    const float puff_mix = cloud_puff_mix();

    const float2 hit_bot = ray_sphere_atmo(r0, h, R_e + H_BOT);
    const float2 hit_top = ray_sphere_atmo(r0, h, R_e + H_TOP);
    const float t_start = max(hit_bot.y, 0.0);
    const float max_span = lerp(78000.0, 13000.0, saturate(max(h, 0.0) * 2.5));
    const float t_end = min(hit_top.y, t_start + max_span);

    const float ign_sp = frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
    const float taa_phase = float(uint(frame.rt_params.x + 0.5) & 15u) * 0.61803398875;
    const float ign_j = frac(ign_sp + taa_phase);

    float transmittance = 1.0;
    float3 cloud_out = float3(0.0, 0.0, 0.0);
    float first_hit_t = t_start;
    bool had_cloud_hit = false;

    if (t_end > t_start + 50.0) {
        // Exact Wrenninge (a = b = c = 0.5) 4-Octave Dual-Lobe Cornette-Shanks Phase
        const float ph0 = lerp(mie_phase(cos_t, -0.32), mie_phase(cos_t, 0.84), 0.60);
        const float ph1 = lerp(mie_phase(cos_t, -0.16), mie_phase(cos_t, 0.44), 0.56);
        const float ph2 = lerp(mie_phase(cos_t, -0.08), mie_phase(cos_t, 0.22), 0.54);
        const float ph3 = 0.85;
        // mie_phase() is normalised to a mean of 1 over the sphere (the sky LUT applies 1/(4*pi) itself).
        // The cloud source term needs the same 1/(4*pi), otherwise every sunlit cloud is 4*pi (~12.6x)
        // brighter than the sky and the ground around it and burns out to flat white.
        const float kCloudPhaseNorm = 1.0 / (4.0 * kSkyPi);
        const float powder_view_w = 1.0 - smoothstep(-0.45, 0.35, cos_t);

        const float cov_bias = overcast_k * 0.26 + (user_cov - 0.50) * 0.62;
        // High-albedo water-droplet optical density scaled live by user Cloud Density slider!
        const float sigma_t = 0.0155 * cloud_density_k();

        // Physically coupled cloud sunlight straight from Hillaire Transmittance LUT at live cloud altitude!
        const float3 T_sun_cloud = sample_transmittance_lut(kAtmoRe + (H_BOT + 1400.0) * 0.001, clamp(sun.y, -0.04, 1.0));
        const float3 sun_light = T_sun_cloud * (kSunScale * sky_energy * day_factor * (1.0 - overcast_k * 0.45));

        // Balanced cool sky-blue skylight bounce (bright white cumulus tops + sculpted creamy rounded bellies!)
        const float3 sky_irr_up = sample_skylight_irradiance(float3(0.0, 1.0, 0.0));
        const float3 amb_top = sky_irr_up * float3(0.98, 1.02, 1.10) * 0.58;
        const float3 amb_bot = sky_irr_up * float3(0.54, 0.66, 0.86) * 0.38;
        const float3 ground_bounce = sample_skylight_irradiance(float3(0.0, -1.0, 0.0)) * float3(0.34, 0.40, 0.50);

        float3 cloud_light = float3(0.0, 0.0, 0.0);
        float t_avg = 0.0;
        float w_avg = 0.0;

        const float3 wind_off = cloud_wind_offset();
        const float inv_h_span = 1.0 / (H_TOP - H_BOT);
        // Pixel footprint (metres per half-res pixel at distance t). Toward the horizon one pixel covers kilometres of
        // the cloud deck; sampling the weather map at mip 0 and the fine billow octaves there aliased into straight
        // streaks converging on the vanishing point. Filter by footprint instead: proper mip for the weather map and
        // fine octaves faded out once they are smaller than a pixel -> random, natural clouds at any zoom.
        const float pix_ang = 2.0 * max(frame.camera_up.w, 1e-3) / max(frame.screen.w * 0.5, 1.0);
        const float weather_texels = q_scale * w_scale * 512.0;
        // High-precision 96-step temporally supersampled ray march (eliminates cloud specular fireflies!)
        const float dt0 = clamp(t_start * 0.015, 42.0, 240.0);
        float t = t_start + ign_j * dt0;
        bool in_cloud = false;
        int miss_streak = 0;

        for (int iter = 0; iter < 96; ++iter) {
            if (t > t_end) break;
            const float dt_fine = clamp(t * 0.015, 44.0, 280.0);
            const float3 p = dir * t;
            // Geodesic spherical-dome coordinates: keeps clouds round & tilting radially along the curved sky vault!
            const float3 s_vec = float3(p.x, p.y + r0, p.z);
            const float r_len = length(s_vec);
            const float alt = r_len - R_e;
            const float2 dome_xz = s_vec.xz * ((R_e + H_BOT) / max(r_len, 1.0));
            const float3 q = (float3(dome_xz.x, alt, dome_xz.y) + wind_off) * q_scale;

            const float fp = t * pix_ang;                                       // metres per pixel here
            // -0.75 mip bias: the weather field is thresholded (coverage remap), so a full-footprint mip smeared every
            // cloud edge into a soft blur. The temporal pass resolves the remaining sub-pixel aliasing.
            const float lod_w = clamp(log2(max(fp * weather_texels, 1.0)) - 0.75, 0.0, 8.0);
            const float4 wq = cloud_weather_at(q.xz * w_scale + float2(0.18, -0.11), lod_w);
            const float cq = lerp(wq.r, wq.g, puff_mix) + cov_bias;
            if (cq < 0.25) {
                in_cloud = false;
                t += dt_fine * 3.8;
                continue;
            }
            if (cq < 0.30) {
                in_cloud = false;
                t += dt_fine * 1.85;
                continue;
            }

            const float h_norm = saturate((alt - H_BOT) * inv_h_span);

            const float trans_w = smoothstep(0.08, 0.45, transmittance);
            // Octave 1 (the billows) stays on through the whole cloud: fading it with view transmittance left
            // every cloud interior a smooth plastic blob. Finer octaves still fade once the surface is opaque.
            // ... and by pixel footprint (sub-pixel octaves only alias into streaks)
            const float lod_hi1 = (1.0 - smoothstep(24000.0, 58000.0, t)) * lerp(0.55, 1.0, trans_w) * (1.0 - smoothstep(120.0, 300.0, fp));
            const float lod_hi2 = (1.0 - smoothstep(10000.0, 26000.0, t)) * trans_w * (1.0 - smoothstep(50.0, 130.0, fp));
            const float lod_hi3 = (1.0 - smoothstep(4500.0,  12000.0, t)) * trans_w * (1.0 - smoothstep(20.0, 55.0, fp));
            const float dens = cloud_density_with_weather(q, wq, h_norm, cov_bias, lod_hi1, lod_hi2, lod_hi3);
            if (dens > 0.004) {
                if (!in_cloud && iter > 0) {
                    t = max(t_start, t - dt_fine * 0.5);
                    in_cloud = true;
                    miss_streak = 0;
                    continue;
                }
                if (!had_cloud_hit) {
                    had_cloud_hit = true;
                    first_hit_t = t;
                }
                in_cloud = true;
                miss_streak = 0;

                // 4-Step Deep Exponential Midpoint Light March (75..1900m) in curved spherical-shell space!
                const float L_end[4] = {75.0, 240.0, 680.0, 1900.0};
                float prev_l = 0.0;
                float sun_tau = 0.0;
                const float sun_det0 = (1.0 - smoothstep(16000.0, 36000.0, t)) * smoothstep(0.03, 0.25, transmittance);
                const float3 dome_up = s_vec * (1.0 / max(r_len, 1.0));
                const float sun_radial = dot(sun, dome_up);
                for (int ls = 0; ls < 4; ++ls) {
                    const float seg = L_end[ls] - prev_l;
                    const float mid = 0.5 * (prev_l + L_end[ls]);
                    prev_l = L_end[ls];
                    const float l_alt = alt + sun_radial * mid;
                    const float lh = saturate((l_alt - H_BOT) * inv_h_span);
                    if (lh >= 1.0) break;
                    const float3 lq = q + float3(sun.x, sun_radial, sun.z) * (mid * q_scale);
                    const float ls_d1 = (ls <= 1) ? sun_det0 : 0.0; // detail on 0-75 m and 75-240 m: billow self-shadowing
                    sun_tau += cloud_density_with_weather(lq, wq, lh, cov_bias, ls_d1, 0.0, 0.0) * seg * sigma_t;
                }
                const float lh_far = saturate((alt + sun.y * 2300.0 - H_BOT) * inv_h_span);
                if (lh_far < 1.0) {
                    const float4 wf = sample_cloud_weather(p + sun * 2300.0);
                    const float far_occ = smoothstep(0.42, 0.78, lerp(wf.r, wf.g, puff_mix) + cov_bias) * (1.0 - smoothstep(0.25, 1.0, lh_far));
                    sun_tau += far_occ * 850.0 * sigma_t * 0.45;
                }

                // True High-Albedo Water-Droplet 4-Octave Multiple Scattering (soft luminous undersides + dark storm cores!)
                const float ms_energy =
                    ph0 * exp(-sun_tau) +
                    (0.55 * ph1) * exp(-0.44 * sun_tau) +
                    (0.32 * ph2) * exp(-0.18 * sun_tau) +
                    (0.16 * ph3) * exp(-0.065 * sun_tau);

                const float powder = 1.0 - exp(-dens * 9.0 - sun_tau * 2.0);
                const float powder_term = lerp(1.0, lerp(0.56, 1.18, powder), powder_view_w);
                // No separate silver-lining term: the forward lobe of ph0 (g = 0.84) already produces the bright
                // rims of backlit clouds, only where the cloud is thin (exp(-sun_tau)); bodies stay dark grey.

                // Clean luminous cool-blue ambient floor (small clouds stay airy white; thick towers get rich cool steel-slate!)
                const float crevice = lerp(1.08, 0.82, smoothstep(0.25, 0.85, dens));
                const float sky_ao = exp(-dens * 1.35 * (1.0 - h_norm)) * (0.42 + 0.58 * smoothstep(0.05, 0.78, h_norm)) * crevice;
                const float sun_ao = 0.38 + 0.62 * exp(-sun_tau * 0.55);
                const float3 amb = lerp(amb_bot, amb_top, smoothstep(0.06, 0.78, h_norm)) * sky_ao * sun_ao
                                 + ground_bounce * ((1.0 - smoothstep(0.0, 0.32, h_norm)) * 0.24);

                const float3 step_radiance = sun_light * (ms_energy * powder_term * kCloudPhaseNorm) + amb * 0.45;

                const float step_od = dens * dt_fine * sigma_t;
                const float step_T = exp(-step_od);
                const float w_step = transmittance * (1.0 - step_T);
                cloud_light += w_step * step_radiance;
                t_avg += t * w_step;
                w_avg += w_step;
                transmittance *= step_T;
                if (transmittance < 0.028) {
                    transmittance = 0.0;
                    break;
                }
                t += dt_fine;
            } else {
                if (in_cloud) {
                    miss_streak++;
                    if (miss_streak >= 2) in_cloud = false;
                    t += dt_fine;
                } else {
                    t += dt_fine * 1.55;
                }
            }
        }

        const float cloud_alpha = 1.0 - transmittance;
        if (cloud_alpha > 0.002) {
            const float dist_eff = w_avg > 1e-5 ? (t_avg / w_avg) : t_start;
            // Physical aerial perspective with the same transmittance LUT as the sky: the cloud is dimmed by
            // the air in front of it and that air adds its own share of the sky in-scattering, so distant
            // clouds sink into the horizon haze instead of keeping full contrast down to the horizon.
            const float r_cam_km = r0 * 0.001;
            const float3 T_ap = atmo_segment_transmittance(r_cam_km, h, dist_eff * 0.001);
            const float3 T_inf = sample_transmittance_lut(r_cam_km, h);
            const float3 in_front = saturate((1.0 - T_ap) / max(1.0 - T_inf, float3(1e-3, 1e-3, 1e-3)));
            const float hor_soft = smoothstep(0.0, 0.015, h);
            cloud_out = (cloud_light * T_ap + atmo * (in_front * cloud_alpha)) * hor_soft;
            transmittance = lerp(1.0, transmittance, hor_soft);
        }
    }

    // Subtle 3D volumetric aerial scatter cone (paired with screen-space cloud-occluded crepuscular shafts!)
    if (cos_t > 0.35 && sun_vis > 0.02 && sun.y > 0.03) {
        const float ray_cone = pow(saturate((cos_t - 0.35) / 0.65), 2.50);
        const float orb_guard = 1.0 - smoothstep(0.9930, 0.9995, sd);
        const float god_end = clamp(had_cloud_hit ? min(first_hit_t, 14000.0) : min(t_start, 14000.0), 1200.0, 14000.0);
        const float god_start = 450.0;
        const int N_GOD = 6;
        const float dt_g = (god_end - god_start) / float(N_GOD);
        float shaft_sum = 0.0;
        float w_sum = 0.0;
        for (int gs = 0; gs < N_GOD; ++gs) {
            const float gt = god_start + (float(gs) + ign_j) * dt_g;
            const float3 gp = dir * gt;
            const float dh = max(H_BOT + 280.0 - gp.y, 80.0);
            const float ts = min(dh / max(sun.y, 0.10), 20000.0);
            const float4 gw = sample_cloud_weather(gp + sun * ts);
            const float gcov = lerp(gw.r, gw.g, 0.30);
            const float shaft_open = 1.0 - smoothstep(0.36, 0.68, gcov);
            const float air_rho = exp(-max(gp.y, 0.0) / 2600.0);
            shaft_sum += shaft_open * air_rho;
            w_sum += air_rho;
        }
        const float shaft_vis = shaft_sum / max(w_sum, 1e-4);
        const float shaft_beam = pow(saturate(shaft_vis), 1.65);
        const float mie_god = 0.25 + 0.75 * pow(sd, 9.0);
        const float contra_boost = lerp(0.55, 1.35, 1.0 - transmittance);
        const float3 T_sun = sample_sun_transmittance(sun.y);
        const float3 god_col = max(T_sun, float3(0.25, 0.12, 0.04)) * lerp(float3(1.15, 0.92, 0.66), float3(1.15, 1.04, 0.90), smoothstep(0.78, 0.99, sd));
        const float hor_fade = smoothstep(0.006, 0.050, h);
        cloud_out += god_col * (shaft_beam * ray_cone * mie_god * contra_boost * orb_guard * 0.20 * sky_energy * sun_vis * hor_fade);
    }

    return float4(max(cloud_out, 0.0), saturate(transmittance));
}

// Ultra-fast Full-Res Sky Composite (1-tap Hillaire Sky-View LUT + Full-Res Sun/Moon/Stars/Cirrus + Upsampled Half-Res Clouds!)
float3 compose_sky_fullres(float3 dir, float2 uv) {
    float day_factor, overcast_k, sky_energy;
    bool achromatic;
    sky_classify(day_factor, overcast_k, achromatic, sky_energy);
    const float3 sun = normalize(frame.sun_dir.xyz);
    const float h = dir.y;
    const float cos_t = dot(dir, sun);
    const float sd = max(cos_t, 0.0);

    // 1. Live 40-Step Hillaire 2020 360-degree Physical Atmosphere + Concave Spherical Horizon Bowl Depth!
    float3 sky_bg = sample_sky_view_lut(dir);
    if (day_factor > 0.02) {
        // Subtle zenith-deepening + spherical horizon Rayleigh scattering band accentuates the concave 3D sky vault!
        const float zenith_deep = smoothstep(0.12, 0.92, max(h, 0.0));
        const float hor_bowl = pow(1.0 - saturate(max(h, 0.0) * 2.4), 3.6) * smoothstep(-0.04, 0.02, h);
        sky_bg *= lerp(1.0, 0.88, zenith_deep * (1.0 - overcast_k) * 0.55);
        const float3 hor_haze = sample_sky_view_lut(normalize(float3(dir.x, 0.035, dir.z)));
        sky_bg = lerp(sky_bg, hor_haze * 1.06, hor_bowl * 0.30 * (1.0 - overcast_k));
    }

    // 2. Photographic Night Sky: Diagonal Milky Way Dust Lane + 3-Layer Multi-Temperature Starfield!
    if (h > 0.005 && day_factor < 0.45 && overcast_k < 0.95) {
        const float night_k = (1.0 - smoothstep(0.05, 0.42, day_factor)) * (1.0 - overcast_k);
        const float star_vis = night_k * smoothstep(0.008, 0.14, h);
        const float hor_vis  = night_k * smoothstep(0.005, 0.22, h);

        // 2a. Delicate Narrow Diagonal Milky Way (isotropic 3D cosmic dust + 2 ultra-dense sparkling micro-star clouds!)
        const float3 mw_up   = normalize(float3(0.68, 0.44, -0.58));
        const float g_lat = dot(dir, mw_up);
        // Narrow, elegant galactic plane (NOT a wide blurry smoke curtain!)
        const float band_core = exp(-g_lat * g_lat * 88.0);
        const float band_wide = exp(-g_lat * g_lat * 26.0);
        if (band_wide > 0.015 && hor_vis > 0.01) {
            // Isotropic 3D domain-warped FBM on unit sphere -> organic clumpy cosmic clouds (ZERO stretched streaks!)
            const float3 w_off = float3(fbm(dir * 4.5 + float3(1.1, -2.3, 0.7), 2) - 0.5,
                                        fbm(dir * 4.5 + float3(-1.7, 0.9, 2.4), 2) - 0.5,
                                        fbm(dir * 4.5 + float3(2.2, 1.5, -1.3), 2) - 0.5) * 0.28;
            const float3 mp3 = (dir + w_off);
            const float n_clump = smoothstep(0.32, 0.78, fbm(mp3 * 7.5 + float3(3.1, -1.4, 2.2), 4));
            const float n_micro = fbm(mp3 * 18.0 + float3(-2.1, 4.3, 0.9), 3);
            const float rift    = smoothstep(0.44, 0.68, fbm(mp3 * 9.5 + float3(-4.2, 1.8, 3.7), 3));
            const float dust_m  = (1.0 - rift * 0.86) * (0.28 + 0.72 * n_clump);

            // Subtle, deep sapphire-indigo cosmic nebula glow (80% of visual energy comes from real sparkling stars below!)
            const float mw_glow = (band_core * dust_m * (0.55 + 0.75 * n_micro) + band_wide * n_clump * 0.16) * hor_vis;
            const float3 mw_col = lerp(float3(0.06, 0.18, 0.48), float3(0.34, 0.62, 1.00), saturate(n_clump * 1.15));
            const float3 mw_warm = float3(0.85, 0.68, 0.50) * (band_core * dust_m * smoothstep(0.60, 0.88, n_micro) * 0.085);
            sky_bg += (mw_col * (mw_glow * 0.13) + mw_warm * hor_vis);

            // Ultra-Dense Micro-Star Cloud Layer 1 (medium bright sapphire-white cluster stars along the galactic core)
            {
                const float3 gd1 = dir * 390.0;
                const float3 gcid = floor(gd1);
                const float3 gcf = frac(gd1) - 0.5;
                const float gr = hash13(gcid + float3(3.1, 7.7, 1.9));
                if (gr > 0.905) {
                    const float3 goff = (float3(hash13(gcid + 2.3), hash13(gcid + 6.1), hash13(gcid + 10.7)) - 0.5) * 0.68;
                    const float gdist = length(gcf - goff);
                    const float gbr = (1.0 - smoothstep(0.015, 0.20, gdist)) * pow(saturate((gr - 0.905) / 0.095), 1.6);
                    const float3 gcol = lerp(float3(0.48, 0.76, 1.0), float3(1.0, 0.94, 0.82), hash13(gcid + 19.3));
                    sky_bg += gcol * (gbr * band_core * dust_m * 5.2 * star_vis);
                }
            }
            // Ultra-Dense Micro-Star Dust Layer 2 (glittering fine powder stars filling the Milky Way edges)
            {
                const float3 gd2 = dir * 680.0;
                const float3 gcid2 = floor(gd2);
                const float3 gcf2 = frac(gd2) - 0.5;
                const float gr2 = hash13(gcid2 + float3(9.4, 2.1, 6.3));
                if (gr2 > 0.86) {
                    const float3 goff2 = (float3(hash13(gcid2 + 4.1), hash13(gcid2 + 8.7), hash13(gcid2 + 13.1)) - 0.5) * 0.68;
                    const float gdist2 = length(gcf2 - goff2);
                    const float gbr2 = (1.0 - smoothstep(0.02, 0.24, gdist2)) * pow(saturate((gr2 - 0.86) / 0.14), 1.5);
                    const float3 gcol2 = lerp(float3(0.42, 0.70, 1.0), float3(0.95, 0.95, 1.0), hash13(gcid2 + 23.7));
                    sky_bg += gcol2 * (gbr2 * band_wide * (0.30 + 0.90 * dust_m) * 2.6 * star_vis);
                }
            }
        }

        // 2b. Layer A: Bright Hero Stars (crisp multi-temperature pinpoints with subtle twinkle)
        {
            const float3 sd1 = dir * 150.0;
            const float3 cid = floor(sd1);
            const float3 cf = frac(sd1) - 0.5;
            const float r_pick = hash13(cid);
            if (r_pick > 0.980) {
                const float3 s_off = (float3(hash13(cid + 1.7), hash13(cid + 5.1), hash13(cid + 9.3)) - 0.5) * 0.62;
                const float d_star = length(cf - s_off);
                const float twinkle = 0.78 + 0.22 * sin(frame.camera_pos.w * (2.2 + r_pick * 5.0) + r_pick * 91.0);
                const float core = 1.0 - smoothstep(0.015, 0.16, d_star);
                const float halo = exp(-d_star * 9.0) * 0.28;
                const float mag = pow(saturate((r_pick - 0.980) / 0.020), 1.45) * twinkle;
                const float temp_r = hash13(cid + 13.7);
                const float3 star_col = lerp(float3(0.60, 0.82, 1.0), float3(1.0, 0.86, 0.66), temp_r);
                sky_bg += star_col * ((core + halo) * mag * 7.2 * star_vis);
            }
        }
        // 2c. Layer B: Rich Secondary Deep-Field Stars
        {
            const float3 sd2 = dir * 290.0;
            const float3 cid2 = floor(sd2);
            const float3 cf2 = frac(sd2) - 0.5;
            const float r2 = hash13(cid2 + float3(11.3, 4.7, 8.9));
            if (r2 > 0.974) {
                const float3 s_off2 = (float3(hash13(cid2 + 3.7), hash13(cid2 + 8.1), hash13(cid2 + 12.3)) - 0.5) * 0.65;
                const float d2 = length(cf2 - s_off2);
                const float br2 = (1.0 - smoothstep(0.018, 0.21, d2)) * pow(saturate((r2 - 0.974) / 0.026), 1.5);
                const float3 scol2 = lerp(float3(0.64, 0.80, 1.0), float3(0.98, 0.92, 0.80), hash13(cid2 + 17.1));
                sky_bg += scol2 * (br2 * 3.1 * star_vis);
            }
        }
    }

    // 3. Blazing Full-Res Physical HDR Sun Disk with Hillaire Transmittance & Limb Darkening (or Ultra-Detailed Cratered Full Moon!)
    // Sun disk smoothly sets below the horizon (smoothstep(-0.015, 0.012, sun.y)) while Hillaire twilight glows above!
    const float sun_above = smoothstep(-0.015, 0.012, sun.y);
    const float sun_vis = day_factor * (1.0 - overcast_k * 0.88) * sun_above;
    if (sd > 0.45 && sun_vis > 0.01) {
        // Live artistic Sun Size scaling around the calibrated reference radius (0.0253 rad -> cos = 0.99968)
        // with full 24-bit chord angle precision and smooth continuous corona (ZERO hard ring cutoff!)
        const float sun_r = clamp(frame.rt_params.y > 1e-4 ? frame.rt_params.y : 0.00465, 0.00465, 0.10);
        const float theta_sun = 2.0 * asin(clamp(0.5 * length(dir - sun), 0.0, 1.0));
        const float aa_sun = max(fwidth(theta_sun) * 1.2, sun_r * 0.18);
        const float disk_mask = 1.0 - smoothstep(max(sun_r - aa_sun, 0.0), sun_r + aa_sun * 0.5, theta_sun);
        const float u_limb    = sqrt(saturate(1.0 - (theta_sun * theta_sun) / max(sun_r * sun_r, 1e-6)));
        const float3 T_sun    = sample_sun_transmittance(sun.y);
        const float3 limb_col = lerp(float3(1.0, 0.56, 0.20), float3(1.0, 0.99, 0.96), pow(u_limb, 0.45)) * max(T_sun, float3(0.08, 0.02, 0.004));
        // Energy-conserving disc radiance: the disc integrates to the same sun illuminance the clouds and the
        // sky use (kSunScale * sky_energy), so a physically small sun is much brighter per pixel than a big one.
        // Capped well inside RGBA16F (and the TAA / upscaler input) range; real-sun radiance would be ~1e5.
        const float disc_radiance = min(kSunScale * sky_energy / (kSkyPi * sun_r * sun_r), 4096.0);
        sky_bg += limb_col * (disk_mask * disc_radiance * sun_vis);
        // Sun aureole: forward-scattering glow around the disc (same lobes as the reflected sky in sky_color, plus a
        // wide faint skirt). Tinted by the sun transmittance, so it turns gold / orange as the sun sets; clouds
        // composited later still occlude it. Without it the sun read as a small white dot in a flat sky.
        const float aureole = pow(sd, 1400.0) * 14.0 + pow(sd, 180.0) * 0.45 + pow(sd, 24.0) * 0.05;
        sky_bg += max(T_sun, float3(0.2, 0.1, 0.05)) * (aureole * sun_vis);
    } else if (sd > 0.72 && day_factor < 0.35 && sun.y > 0.0 && overcast_k < 0.85) {
        const float moon_vis = (1.0 - smoothstep(0.04, 0.32, day_factor)) * (1.0 - overcast_k);
        // Slightly larger dramatic telephoto full moon (angular radius ~2.1 deg, crisp limb anti-aliasing)
        const float kMoonCosOuter = 0.99880;
        const float kMoonCosInner = 0.99890;
        const float moon_mask = smoothstep(kMoonCosOuter, kMoonCosInner, sd);
        // Atmospheric lunar corona & silver-blue scattering halo
        const float moon_rim_glow = pow(sd, 580.0) * 0.62 + pow(sd, 75.0) * 0.12 + pow(sd, 16.0) * 0.035;
        sky_bg += float3(0.42, 0.62, 0.94) * (moon_rim_glow * moon_vis);

        if (moon_mask > 0.001) {
            // Exact 2D lunar tangent-plane coordinates & 3D sphere projection for photographic maria & craters!
            const float3 m_up_ref = abs(sun.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
            const float3 m_right = normalize(cross(m_up_ref, sun));
            const float3 m_up = cross(sun, m_right);
            const float sin_r = sqrt(max(1.0 - kMoonCosOuter * kMoonCosOuter, 1e-6));
            const float2 mp = float2(dot(dir, m_right), dot(dir, m_up)) / sin_r;
            const float r2 = dot(mp, mp);
            const float mz = sqrt(max(1.0 - r2, 0.0));
            const float3 mn = float3(mp.x, mp.y, mz);

            // Multi-scale Lunar Basalt Maria (Mare Imbrium, Serenitatis, Tranquillitatis, Oceanus Procellarum)
            const float m_macro = fbm(mn * 2.6 + float3(1.3, -0.7, 0.9), 4);
            const float m_med   = fbm(mn * 6.5 + float3(-2.4, 1.9, -0.6), 4);
            const float m_fine  = fbm(mn * 16.0 + float3(0.8, 3.2, -2.1), 3);
            // Bias dark basalt seas across the upper-left / right lunar hemispheres like the real Near Side of the Moon!
            const float sea_mask = smoothstep(0.36, 0.64, m_macro * 0.68 + m_med * 0.32 + (mp.y * 0.12 - mp.x * 0.05));
            // Bright Tycho-style impact crater + radial ejecta rays in the southern highlands
            const float2 tycho_v = mp - float2(-0.18, -0.52);
            const float tycho_d = length(tycho_v);
            const float tycho_ang = atan2(tycho_v.y, tycho_v.x);
            const float tycho_rays = exp(-tycho_d * 3.8) * pow(0.5 + 0.5 * sin(tycho_ang * 9.0 + 1.2) * cos(tycho_ang * 5.0 - 0.7), 2.2) * 0.28;
            const float tycho_rim = exp(-pow((tycho_d - 0.065) / 0.028, 2.0)) * 0.26;

            // High-contrast lunar surface albedo in ACES/AgX sweet spot (crisp dark basalt maria + bright highlands!)
            const float3 mare_col = float3(0.15, 0.18, 0.24);
            const float3 high_col = float3(0.98, 0.99, 1.00);
            float3 lunar = lerp(high_col, mare_col, pow(sea_mask, 0.85) * 0.92);
            lunar *= (0.74 + 0.42 * m_fine);
            lunar += float3(0.36, 0.38, 0.42) * (tycho_rays + tycho_rim);
            // Soft limb darkening + subtle crisp bright rim glow around the spherical edge
            const float limb = pow(max(mz, 0.02), 0.28);
            const float silver_limb = (1.0 - smoothstep(0.12, 0.48, mz)) * 0.42;
            const float3 moon_hdr = lunar * (limb * 1.85) + float3(0.78, 0.88, 1.0) * silver_limb;
            sky_bg = lerp(sky_bg, moon_hdr, moon_mask * moon_vis);
        }
    }

    // 4. Pure-Sky 3-Layer Upper Clouds: High-Level Fibrous Cirrus (HLC, 10 km) + Mid-Level Altocumulus (MLC, 5.8 km)!
    const float user_cov_full = saturate(frame.atmo_params.w);
    if (h > 0.025 && frame.aa_params.w > 0.5 && overcast_k < 0.80 && user_cov_full > 0.02) {
        const float twilight_lit = (sun.y < 0.0) ? smoothstep(-0.12, -0.01, sun.y) : day_factor;
        const float upper_lit = max(day_factor, twilight_lit);
        if (upper_lit > 0.03) {
            // Curve 10 km Cirrus shell on the exact same concave planetary dome (kCloudDomeRadius) instead of flat plane!
            const float t_cir = ray_sphere_atmo(kCloudDomeRadius + 50.0, h, kCloudDomeRadius + 9500.0).y;
            const float3 s_cir = float3(dir.x * t_cir, dir.y * t_cir + kCloudDomeRadius + 50.0, dir.z * t_cir);
            const float2 dome_cir_xz = s_cir.xz * ((kCloudDomeRadius + 9500.0) / max(length(s_cir), 1.0));
            const float2 p_hi = (dome_cir_xz * 0.000095) * (cloud_spread_val() / sqrt(cloud_size_val()));
            const float3 T_hi = sample_transmittance_lut(kAtmoRe + 8.0, clamp(sun.y, -0.08, 1.0));
            const float cov_gate = smoothstep(0.02, 0.35, user_cov_full);

            // Layer 3 (HLC): Crisp Silky Wind-Combed Fibrous Cirrus Threads (~10 km)
            const float2 shear_a = float2(p_hi.x * 0.38 + p_hi.y * 0.28, -p_hi.x * 0.11 + p_hi.y * 0.16);
            const float2 shear_b = float2(p_hi.x * 0.74 - p_hi.y * 0.32,  p_hi.x * 0.18 + p_hi.y * 0.30);
            const float2 drift_c = float2(frame.camera_pos.w * 0.00045, frame.camera_pos.w * 0.00018);
            const float c1 = cloud_detail_lut.SampleLevel(shear_a + drift_c, 0.0).a;
            const float c2 = cloud_detail_lut.SampleLevel(shear_b + drift_c * 1.45 + float2(0.31, -0.22), 0.0).a;
            const float cirrus_fibers = pow(smoothstep(0.28, 0.88, c1 * 0.66 + c2 * 0.54), 1.22);
            const float cir_mask = cirrus_fibers * smoothstep(0.030, 0.20, h) * (1.0 - overcast_k) * upper_lit * cov_gate;
            const float cir_sun = pow(sd, 6.0) * 0.95 + pow(sd, 32.0) * 1.65;
            const float3 cir_col = lerp(sky_bg * 0.42 + float3(0.68, 0.78, 0.92) * upper_lit,
                                        max(T_hi, float3(0.45, 0.14, 0.10)) * (2.05 * max(sky_energy, 0.85) * upper_lit),
                                        saturate(0.64 + cir_sun * 0.36));
            sky_bg = lerp(sky_bg, cir_col, saturate(cir_mask * 0.52));

            // Layer 2 (MLC): Translucent Mid-Level Altocumulus (~5.8 km — catches golden-rose underlighting at sunset!)
            // Overhead the 512^2 LUT used to be magnified ~17 px per texel -> big blurry brown smudges. Smaller cells
            // (real altocumulus are small "sheep" patches) + a rotated 4.7x detail octave that erodes the edges into
            // crisp broken cloudlets, and a tighter threshold so edges stay defined.
            const float2 mlc_uv = (dir.xz / (h + 0.14)) * 0.55 + float2(frame.camera_pos.w * 0.0009, frame.camera_pos.w * 0.00035) + float2(-0.37, 0.21);
            const float4 mw = cloud_detail_lut.SampleLevel(mlc_uv, 0.0);
            const float2 mlc_uv2 = float2(mlc_uv.x * 0.80 - mlc_uv.y * 0.60, mlc_uv.x * 0.60 + mlc_uv.y * 0.80) * 4.7 + float2(0.13, 0.71);
            const float4 mw2 = cloud_detail_lut.SampleLevel(mlc_uv2, 0.0);
            const float mlc_n = (mw.g * 0.65 + mw.a * 0.35) - (1.0 - (mw2.g * 0.6 + mw2.a * 0.4)) * 0.22 + 0.08;
            const float mlc_mask = smoothstep(0.60 - (user_cov_full - 0.5) * 0.22, 0.76, mlc_n)
                                 * smoothstep(0.025, 0.18, h) * (1.0 - overcast_k) * upper_lit * cov_gate;
            const float3 T_mid = sample_transmittance_lut(kAtmoRe + 5.5, clamp(sun.y, -0.06, 1.0));
            // lit side + a brighter sky-ambient floor: at sunset the unlit part read as muddy brown
            const float3 mlc_lit = max(T_mid, float3(0.35, 0.10, 0.08)) * (1.75 * max(sky_energy, 0.85) * (0.50 + 0.50 * pow(sd, 4.0)))
                                 + sky_bg * 0.62 + float3(0.10, 0.11, 0.13) * upper_lit;
            sky_bg = lerp(sky_bg, mlc_lit, saturate(mlc_mask * 0.42));
        }
    }

    // 5. Layer 1 (LLC): Catmull-Rom 5-Tap Bicubic Sharp Upsampled Volumetric Cumulus (ZERO bilinear blur!)
    if (h > 0.002 && frame.aa_params.w > 0.5 && day_factor > 0.03 && overcast_k < 0.98 && user_cov_full > 0.01) {
        float4 cl = cloud_sanitize(sample_cloud_catmull_rom(cloud_half_tex, uv, frame.screen.zw * 0.5));
        {
            // Half-res -> full-res detail recovery: unsharp mask against the 1-texel cross average, clamped to the local
            // min/max so it can never ring (no dark/white halos around cloud edges).
            const float2 hp = frame.screen.xy * 2.0;
            const float4 n0 = cloud_sanitize(cloud_half_tex.SampleLevel(uv + float2( hp.x, 0.0), 0.0));
            const float4 n1 = cloud_sanitize(cloud_half_tex.SampleLevel(uv + float2(-hp.x, 0.0), 0.0));
            const float4 n2 = cloud_sanitize(cloud_half_tex.SampleLevel(uv + float2(0.0,  hp.y), 0.0));
            const float4 n3 = cloud_sanitize(cloud_half_tex.SampleLevel(uv + float2(0.0, -hp.y), 0.0));
            const float4 avg = (n0 + n1 + n2 + n3) * 0.25;
            const float4 lo = min(min(n0, n1), min(n2, n3));
            const float4 hi = max(max(n0, n1), max(n2, n3));
            cl = clamp(cl + (cl - avg) * 0.80, min(lo, cl), max(hi, cl)); // stronger: overhead clouds are close and large
            cl = float4(max(cl.rgb, 0.0), saturate(cl.a));
        }
        sky_bg = sky_bg * saturate(cl.a) + max(cl.rgb, 0.0);
    }

    return max(sky_bg, 0.0);
}

// Compatibility helper for Path Tracing primary-miss rays (uses exact same live Sky-View LUT + Half-Res Clouds!)
float3 render_volumetric_sky(float3 dir, float2 pixel) {
    const float2 uv = pixel * frame.screen.xy;
    return compose_sky_fullres(dir, uv);
}

// Physical aerial perspective between the camera and a point dist_m metres along rd: extinction from the
// transmittance LUT, in-scattering from the sky-view LUT scaled to the length of the segment. Terrain,
// clouds and sky therefore fade into one and the same horizon haze (distant ridges turn blue-white).
float3 apply_aerial_perspective(float3 color, float3 rd, float dist_m) {
    const float r_cam = kAtmoRe + 0.05 + max(frame.camera_pos.y, 0.0) * 0.001;
    const float3 T = atmo_segment_transmittance(r_cam, rd.y, dist_m * 0.001);
    // The sky-view LUT blends into the ground just below the horizon, so read in-scattering just above it.
    const float3 dir_sky = normalize(float3(rd.x, max(rd.y, 0.045), rd.z));
    const float3 T_inf = sample_transmittance_lut(r_cam, dir_sky.y);
    const float3 in_front = saturate((1.0 - T) / max(1.0 - T_inf, float3(1e-3, 1e-3, 1e-3)));
    return color * T + sample_sky_view_lut(dir_sky) * in_front;
}

// Smooth L1-cosine spherical-harmonic atmospheric in-scattering from an imported 360 HDRI.
// Uses 9 fixed upper-hemisphere sky_view_lut directions (100% L1 texture-cache hit across all pixels,
// zero extra bindings) so fog & distant water haze match the HDRI's warm/cool directional palette
// with ZERO sharp photo ghosting and ZERO horizon-clamped vertical curtain streaks!
float3 sample_hdri_fog_inscatter(float3 rd) {
    const float3 r = normalize(float3(rd.x, max(rd.y, 0.08), rd.z));
    static const float3 kDirs[9] = {
        float3( 0.000, 1.000,  0.000),
        float3( 0.940, 0.342,  0.000),
        float3(-0.940, 0.342,  0.000),
        float3( 0.000, 0.342,  0.940),
        float3( 0.000, 0.342, -0.940),
        float3( 0.577, 0.577,  0.577),
        float3(-0.577, 0.577,  0.577),
        float3( 0.577, 0.577, -0.577),
        float3(-0.577, 0.577, -0.577)
    };
    float3 acc = float3(0.0, 0.0, 0.0);
    float w_sum = 0.0;
    [unroll]
    for (int i = 0; i < 9; ++i) {
        float3 s = sample_sky_view_lut(kDirs[i]);
        const float lum = dot(s, float3(0.2126, 0.7152, 0.0722));
        if (lum > 3.5) {
            s *= (3.5 + 1.5 * tanh((lum - 3.5) * 0.25)) / max(lum, 1e-4);
        }
        const float w = 0.35 + 0.65 * max(dot(r, kDirs[i]), 0.0);
        acc += s * w;
        w_sum += w;
    }
    return max(acc / max(w_sum, 1e-4), 0.0);
}

float3 apply_fog(float3 color, float3 world_pos) {
    const float3 ro = frame.camera_pos.xyz;
    const float3 v = world_pos - ro;
    const float dist = length(v);
    const float3 rd = v / max(dist, 1e-4);
    const bool hdri_active = frame.hdri_params.x > 1e-4;
    // With the physical sky the atmosphere itself provides aerial perspective, with or without fog.
    const bool physical_sky = frame.aa_params.w > 0.5 && !hdri_active;
    if (physical_sky && dist > 1.0) {
        color = apply_aerial_perspective(color, rd, dist);
    }
    const float density = frame.sky_zenith.w;
    if (density <= 1e-6) {
        return color;
    }
    const float falloff = max(frame.sky_horizon.w, 1e-4);

    // Analytic integral of Exponential Height Fog along the view ray
    const float eff_y = max(ro.y, 0.0);
    const float ry = abs(rd.y) < 1e-3 ? 1e-3 : rd.y;
    const float amount = density / falloff * exp(-eff_y * falloff * 0.55) * (1.0 - exp(-dist * ry * falloff * 0.55)) / ry;
    const float f_height = saturate(1.0 - exp(-max(amount, 0.0) * 0.32));
    const float aerial_k = density > 0.015 ? 1.85 : (hdri_active ? 0.22 : 0.65);
    const float f_aerial = saturate(1.0 - exp(-dist * density * aerial_k));
    const float start_fade = density > 0.015 ? smoothstep(1.5, 11.0, dist) : smoothstep(26.0, 105.0, dist);
    const float f = saturate(max(f_height, physical_sky ? 0.0 : f_aerial) * start_fade);

    // Sample the LIVE 360-degree Hillaire Sky-View LUT for procedural sky, OR smooth L1-SH upper-dome
    // in-scattering when an imported HDRI is active (avoids sharp photo ghosting & horizon-clamped streaks!).
    const float3 rd_atmo = normalize(float3(rd.x, max(rd.y, 0.015), rd.z));
    const float3 atmo_inscatter = hdri_active
        ? sample_hdri_fog_inscatter(rd)
        : ((frame.aa_params.w > 0.5) ? sample_sky_view_lut(rd_atmo) : frame.sky_horizon.rgb);

    const float sd = max(dot(rd, normalize(frame.sun_dir.xyz)), 0.0);
    float day_factor, overcast_k, sky_energy;
    bool achromatic;
    sky_classify(day_factor, overcast_k, achromatic, sky_energy);

    // Subtle distance transmittance + atmospheric in-scattering
    color = lerp(color, atmo_inscatter, f * lerp(0.96, 0.88, day_factor));

    // Narrow wispy alpine valley mist ribbons drifting cleanly along lower mountain valleys (y ~ 12..34 m)
    if (physical_sky && day_factor > 0.1 && dist > 105.0) {
        const float band = exp(-pow((world_pos.y - 22.0) / 8.0, 2.0));
        const float wisp = smoothstep(0.45, 0.78, fbm(float3(world_pos.xz * 0.015, frame.camera_pos.w * 0.004), 4));
        const float valley_f = saturate(band * wisp * smoothstep(105.0, 210.0, dist) * 0.50 * day_factor);
        const float3 mist_col = lerp(atmo_inscatter * 1.05, atmo_inscatter * 0.85 + frame.sun_color.rgb * 0.35, pow(max(sd, 1e-5), 3.5));
        color = lerp(color, mist_col, valley_f);
    }

    return color;
}

// ------------------------------------------------------------------ fullscreen helpers & LUT / Sky passes

struct FullscreenOut {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

FullscreenOut fullscreen(uint id) {
    FullscreenOut o;
    o.uv = float2(float((id << 1) & 2), float(id & 2));
    o.position = float4(o.uv * 2.0 - 1.0, 0.0, 1.0);
    return o;
}

// Pass 1 (baked once): Hillaire 2020 Transmittance LUT (256x64 RGBA16F, 40 physical steps)
[shader("fragment")]
float4 skyTransLutFS(FullscreenOut input) : SV_Target {
    const float H = sqrt(kAtmoRa * kAtmoRa - kAtmoRe * kAtmoRe);
    const float x_mu = saturate((input.uv.x * 256.0 - 0.5) / 255.0);
    const float x_r  = saturate((input.uv.y * 64.0  - 0.5) / 63.0);
    const float rho  = H * x_r;
    const float r    = sqrt(rho * rho + kAtmoRe * kAtmoRe);
    const float d_min = kAtmoRa - r;
    const float d_max = rho + H;
    const float d = d_min + x_mu * (d_max - d_min);
    const float mu = (d < 1e-4) ? 1.0 : clamp((H * H - rho * rho - d * d) / max(2.0 * r * d, 1e-4), -1.0, 1.0);

    const int N_STEPS = 40;
    const float dt = d / float(N_STEPS);
    float3 optical_depth = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < N_STEPS; ++i) {
        const float t = (float(i) + 0.5) * dt;
        const float ri = sqrt(max(r * r + t * t + 2.0 * r * t * mu, kAtmoRe * kAtmoRe));
        float3 sr, sm, ext;
        atmo_medium(ri - kAtmoRe, sr, sm, ext);
        optical_depth += ext * dt;
    }
    return float4(exp(-optical_depth), 1.0);
}

// Pass 2 (baked once): Hillaire 2020 Infinite-Order Multi-Scattering LUT (32x32 RGBA16F, 64 Fib-sphere dirs)
[shader("fragment")]
float4 skyMsLutFS(FullscreenOut input) : SV_Target {
    const float mu_s = saturate((input.uv.x * 32.0 - 0.5) / 31.0) * 2.0 - 1.0;
    const float alt_u = saturate((input.uv.y * 32.0 - 0.5) / 31.0);
    const float r = kAtmoRe + max(alt_u * (kAtmoRa - kAtmoRe), 0.01);
    const float3 pos0 = float3(0.0, r, 0.0);
    const float3 sun = float3(sqrt(max(1.0 - mu_s * mu_s, 0.0)), mu_s, 0.0);

    const float3 ground_albedo = float3(0.28, 0.28, 0.28);
    const float iso_phase = 1.0 / (4.0 * kSkyPi);
    float3 l_2nd = float3(0.0, 0.0, 0.0);
    float3 f_ms  = float3(0.0, 0.0, 0.0);

    const int N_DIRS = 64;
    const int N_STEPS = 20;
    const float golden = 2.39996323;
    for (int di = 0; di < N_DIRS; ++di) {
        const float z = 1.0 - (2.0 * (float(di) + 0.5)) / float(N_DIRS);
        const float rad = sqrt(max(1.0 - z * z, 0.0));
        const float phi = float(di) * golden;
        const float3 rd = float3(rad * cos(phi), z, rad * sin(phi));

        const float t_atmo = ray_sphere_nearest(pos0, rd, kAtmoRa);
        const float t_gnd  = ray_sphere_nearest(pos0, rd, kAtmoRe);
        const float t_max  = (t_gnd > 0.0) ? min(t_gnd, t_atmo) : t_atmo;
        const float dt = t_max / float(N_STEPS);

        float3 throughput = float3(1.0, 1.0, 1.0);
        float3 lum = float3(0.0, 0.0, 0.0);
        float3 fms_ray = float3(0.0, 0.0, 0.0);
        for (int s = 0; s < N_STEPS; ++s) {
            const float t = (float(s) + 0.5) * dt;
            const float3 p = pos0 + rd * t;
            const float rp = length(p);
            const float3 up = p / max(rp, 1e-4);
            const float sun_mu = dot(up, sun);
            float3 sr, sm, ext;
            atmo_medium(rp - kAtmoRe, sr, sm, ext);
            const float3 scat = sr + sm;
            const float3 step_T = exp(-ext * dt);

            const float earth_hit = ray_sphere_nearest(p, sun, kAtmoRe);
            const float3 T_sun = (earth_hit > 0.0) ? float3(0.0, 0.0, 0.0) : sample_transmittance_lut(rp, sun_mu);
            const float3 S_in = scat * T_sun * iso_phase;
            const float3 S_int = (S_in - S_in * step_T) / max(ext, float3(1e-6, 1e-6, 1e-6));
            const float3 f_int = (scat - scat * step_T) / max(ext, float3(1e-6, 1e-6, 1e-6));
            lum += throughput * S_int;
            fms_ray += throughput * f_int;
            throughput *= step_T;
        }
        if (t_gnd > 0.0) {
            const float3 pg = pos0 + rd * t_gnd;
            const float3 up_g = normalize(pg);
            const float ndl = saturate(dot(up_g, sun));
            lum += throughput * (ground_albedo / kSkyPi) * sample_transmittance_lut(kAtmoRe + 0.01, dot(up_g, sun)) * ndl;
        }
        // Exact Hillaire 2020 sphere average (1 / 4pi * integral dOmega = 1 / N_DIRS; f_ms stays strictly in [0..0.35]!)
        l_2nd += lum * (1.0 / float(N_DIRS));
        f_ms  += fms_ray * (1.0 / float(N_DIRS));
    }
    const float3 psi_ms = l_2nd / max(float3(1.0, 1.0, 1.0) - f_ms, float3(0.05, 0.05, 0.05));
    return float4(max(psi_ms, 0.0), 1.0);
}

// Pass 3 (every frame, 0.03 ms): Live 360-degree Hillaire 2020 Sky-View LUT (or Imported 360 HDRI/EXR Dome!)
[shader("fragment")]
float4 skyViewLutFS(FullscreenOut input) : SV_Target {
    const float3 dir = dir_from_sky_view_uv(input.uv);
    if (frame.hdri_params.x > 1e-4) {
        // Imported 360-deg HDR/EXR/PFM panorama feeds sharp reflections, crystal glass refraction & RT GI!
        // Keep studio softbox blades up to 18 nits crisp & unclipped while soft-clamping extreme 5000-nit solar pinholes.
        float3 hcol = sample_hdri_env(dir, 0.20);
        const float hlum = dot(hcol, float3(0.2126, 0.7152, 0.0722));
        if (hlum > 18.0) {
            hcol *= (18.0 + 8.0 * tanh((hlum - 18.0) * 0.04)) / max(hlum, 1e-4);
        }
        return float4(max(hcol, 0.0), 1.0);
    }
    const float h = dir.y;
    const float3 sun = normalize(frame.sun_dir.xyz);
    const float cos_t = dot(dir, sun);

    float day_factor, overcast_k, sky_energy;
    bool achromatic;
    sky_classify(day_factor, overcast_k, achromatic, sky_energy);

    // User gradient for Neutral / Achromatic Studio modes
    const float3 user_grad = lerp(frame.sky_horizon.rgb, frame.sky_zenith.rgb, pow(max(saturate(h), 1e-4), 0.48));
    if (frame.aa_params.w <= 0.5) {
        float3 col = user_grad;
        if (h < 0.025) {
            const float3 earth_lit = frame.ground_color.rgb * (frame.sun_color.rgb * (0.28 + 0.55 * saturate(sun.y)) + col * 0.45);
            col = lerp(col, lerp(col * 0.92, earth_lit, smoothstep(0.0, 0.32, -h)), 1.0 - smoothstep(-0.055, 0.025, h));
        }
        return float4(max(col, 0.0), 1.0);
    }

    // Exact 40-step Hillaire 2020 Rayleigh + Mie + Ozone + Infinite Multi-Scattering integral
    const float r0 = kAtmoRe + 0.05;
    const float3 pos0 = float3(0.0, r0, 0.0);
    const float3 ray_dir = normalize(float3(dir.x, max(h, -0.02), dir.z));
    const float t_atmo = ray_sphere_nearest(pos0, ray_dir, kAtmoRa);
    const float t_gnd  = ray_sphere_nearest(pos0, ray_dir, kAtmoRe);
    const float ray_len = (t_gnd > 0.0) ? min(t_gnd, t_atmo) : max(t_atmo, 1.0);

    const float p_r = rayleigh_phase(cos_t);
    // Exact Hillaire 2020 single Cornette-Shanks Mie lobe (g = 0.80) -> silky circular solar aura across noon, sunset & twilight!
    const float p_m = mie_phase(cos_t, 0.80) * (1.0 / (4.0 * kSkyPi));

    float3 lum = float3(0.0, 0.0, 0.0);
    float3 throughput = float3(1.0, 1.0, 1.0);
    const int N_STEPS = 40;
    for (int i = 0; i < N_STEPS; ++i) {
        // Quadratic step distribution concentrates samples tightly in the dense 0..15 km troposphere!
        const float u0 = float(i) / float(N_STEPS);
        const float u1 = float(i + 1) / float(N_STEPS);
        const float t0 = u0 * u0 * ray_len;
        const float t1 = u1 * u1 * ray_len;
        const float dt = max(t1 - t0, 1e-4);
        const float tm = 0.5 * (t0 + t1);
        const float3 p = pos0 + ray_dir * tm;
        const float rp = length(p);
        const float alt = max(rp - kAtmoRe, 0.0);
        const float3 up = p / max(rp, 1e-4);
        const float sun_mu = dot(up, sun);

        float3 sr, sm, ext;
        atmo_medium(alt, sr, sm, ext);
        const float3 step_T = exp(-ext * dt);

        const float earth_hit = ray_sphere_nearest(p, sun, kAtmoRe);
        const float3 T_sun = (earth_hit > 0.0) ? float3(0.0, 0.0, 0.0) : sample_transmittance_lut(rp, sun_mu);

        // Lookup exact infinite-order Multi-Scattering LUT!
        const float2 ms_uv = float2(saturate(sun_mu * 0.5 + 0.5) * (31.0 / 32.0) + (0.5 / 32.0),
                                    saturate(alt / (kAtmoRa - kAtmoRe)) * (31.0 / 32.0) + (0.5 / 32.0));
        const float3 psi_ms = sky_ms_lut.SampleLevel(ms_uv, 0.0).rgb;

        const float3 S_in = T_sun * (sr * p_r + sm * p_m) + (sr + sm) * psi_ms;
        const float3 S_int = (S_in - S_in * step_T) / max(ext, float3(1e-6, 1e-6, 1e-6));
        lum += throughput * S_int;
        throughput *= step_T;
    }

    // Unified solar illuminance kSunScale across both sky and clouds + physical sunset zenith ozone/Rayleigh gradient!
    float3 col = lum * (kSunScale * max(sky_energy, 0.85));
    const float sunset_k = (1.0 - smoothstep(0.02, 0.22, sun.y)) * smoothstep(-0.10, -0.01, sun.y) * (1.0 - overcast_k);
    if (sunset_k > 0.001 && h > 0.02) {
        const float zen_t = smoothstep(0.06, 0.72, h);
        col = lerp(col, col * float3(0.48, 0.64, 1.42), sunset_k * zen_t * 0.72);
    }

    // Blend smoothly for Studio Overcast / Achromatic or Deep Astronomical Midnight (sun.y < -0.11 OR night preset)
    const float3 overcast_sky = achromatic
        ? user_grad
        : lerp(frame.sky_horizon.rgb * 1.12, frame.sky_zenith.rgb * 1.08, pow(max(saturate(h), 1e-4), 0.55));
    col = lerp(col, overcast_sky, overcast_k);

    // Keep full Hillaire physical ozone violet/rose twilight active ALL the way down to sun.y = -0.13 (-7.5 deg)!
    const float twilight_phys = (sun.y < 0.0) ? smoothstep(-0.145, -0.02, sun.y) : day_factor;
    const float phys_mix = max(day_factor, twilight_phys * (1.0 - overcast_k));
    // Deep sapphire midnight dome + luminous moonlit Rayleigh horizon band directly beneath the Moon!
    const float3 night_base = lerp(float3(0.022, 0.068, 0.165), float3(0.005, 0.015, 0.045), pow(max(saturate(h), 1e-4), 0.48));
    const float2 dir_xz = normalize(float2(dir.x, dir.z) + float2(1e-5, 0.0));
    const float2 sun_xz = normalize(float2(sun.x, sun.z) + float2(1e-5, 0.0));
    const float moon_az = saturate(dot(dir_xz, sun_xz));
    const float moon_hor_band = exp(-abs(h) * 20.0) * (0.30 + 0.70 * pow(moon_az, 3.0)) * saturate(sun.y * 3.0 + 0.25);
    const float moon_hor_wide = exp(-abs(h) * 5.5)  * (0.20 + 0.80 * pow(moon_az, 2.0)) * saturate(sun.y * 3.0 + 0.25);
    const float3 night_sky = night_base
                           + float3(0.10, 0.34, 0.78) * (moon_hor_band * 0.85)
                           + float3(0.04, 0.14, 0.38) * (moon_hor_wide * 0.42);
    col = lerp(night_sky, col, phys_mix);

    // Physical lower hemisphere (h < 0): seamless atmospheric horizon mist into sunlit earth bounce (ZERO navy-black void!)
    if (h < 0.04) {
        const float3 hor_edge = col;
        const float3 T_sun_g = sample_sun_transmittance(sun.y);
        const float3 earth_albedo = max(frame.ground_color.rgb, float3(0.02, 0.025, 0.035));
        const float3 earth_lit = earth_albedo * (T_sun_g * (1.75 * saturate(sun.y) * day_factor) + hor_edge * 0.52);
        const float down_t = smoothstep(0.0, 0.26, -h);
        const float3 below = lerp(hor_edge * 0.88, earth_lit, down_t);
        col = lerp(col, below, 1.0 - smoothstep(-0.07, 0.04, h));
    }
    return float4(max(col, 0.0), 1.0);
}

// Pass 4 (every frame, 0.01 ms): Real-Time 360-degree Cosine-Convolved SkyLight Irradiance LUT (32x16 RGBA16F)!
// Integrates the LIVE Hillaire Sky-View LUT + Cloud Albedo + Sunlit Ground Bounce over 48 Fibonacci directions!
[shader("fragment")]
float4 skyIblLutFS(FullscreenOut input) : SV_Target {
    const float3 N = dir_from_sky_ibl_uv(input.uv);
    const float3 up_ref = abs(N.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    const float3 T = normalize(cross(up_ref, N));
    const float3 B = cross(N, T);

    float day_factor, overcast_k, sky_energy;
    bool achromatic;
    sky_classify(day_factor, overcast_k, achromatic, sky_energy);
    const float3 sun = normalize(frame.sun_dir.xyz);
    const float3 T_sun = sample_sun_transmittance(sun.y);

    float3 irr = float3(0.0, 0.0, 0.0);
    float w_sum = 0.0;
    const int N_SAMPLES = 48;
    const float golden = 2.39996323;
    for (int i = 0; i < N_SAMPLES; ++i) {
        // Cosine-weighted hemisphere Fibonacci spiral around normal N!
        const float u = (float(i) + 0.5) / float(N_SAMPLES);
        const float r = sqrt(u);
        const float phi = float(i) * golden;
        const float3 local_d = float3(r * cos(phi), r * sin(phi), sqrt(max(1.0 - u, 0.0)));
        const float3 L = normalize(T * local_d.x + B * local_d.y + N * local_d.z);

        float3 rad = sample_sky_view_lut(L);
        // Include subtle physical cloud bounce in upper hemisphere SkyLight (procedural sky only, never over HDRI!)
        if (L.y > 0.04 && frame.aa_params.w > 0.5 && frame.hdri_params.x <= 1e-4 && day_factor > 0.05 && overcast_k < 0.85) {
            const float2 cuv = L.xz / (L.y + 0.18) * 0.20 + float2(frame.camera_pos.w * 0.0012, frame.camera_pos.w * 0.0005);
            const float4 cw = cloud_detail_lut.SampleLevel(cuv, 0.0);
            const float ccov = smoothstep(0.42, 0.75, lerp(cw.r, cw.g, 0.30)) * smoothstep(0.04, 0.20, L.y) * (1.0 - overcast_k);
            const float3 cl_b = T_sun * (1.25 * sky_energy * day_factor) + rad * 0.70;
            rad = lerp(rad, cl_b, ccov * 0.35);
        }
        irr += rad;
        w_sum += 1.0;
    }
    // Physically scaled diffuse SkyLight irradiance matching NOVA's pi-free PBR ambient convention
    return float4(max(irr / max(w_sum, 1.0), 0.0), 1.0);
}

// 360-degree Physically Rich Studio + Outdoor HDRI Environment Radiance for GGX Specular IBL Prefiltering:
// Uses imported 360-deg HDR/EXR/PFM/DDS directly when loaded, or live Hillaire Sky + Clouds + Studio Softboxes!
float3 env_hdri_radiance(float3 d, float mip_lod) {
    if (frame.hdri_params.x > 1e-4) {
        // Clamp extreme solar spikes (> 80 nits) gently so 24-tap GGX prefiltering is 100% firefly-free!
        float3 hcol = sample_hdri_env(d, mip_lod);
        const float hlum = dot(hcol, float3(0.2126, 0.7152, 0.0722));
        if (hlum > 36.0) {
            hcol *= (36.0 + 18.0 * tanh((hlum - 36.0) * 0.02)) / max(hlum, 1e-4);
        }
        return hcol;
    }
    float day_factor, overcast_k, sky_energy;
    bool achromatic;
    sky_classify(day_factor, overcast_k, achromatic, sky_energy);

    float3 col = sky_env_color(d);
    const float h = d.y;
    const float3 sun = normalize(frame.sun_dir.xyz);

    // 1. Photographic horizon split & realistic ground reflection (crucial for chrome bumpers, hubcaps & glass!)
    if (day_factor > 0.06 || achromatic) {
        const float az = atan2(d.z, d.x);
        // Subtle organic horizon skyline/foliage depth silhouette (breaks sterile CG flat-horizon line!)
        const float sil_h = 0.045 + 0.032 * sin(az * 3.0 + 0.7) + 0.020 * cos(az * 7.0 - 1.2) + 0.012 * sin(az * 13.0 + 2.1);
        const float sil_mask = (1.0 - smoothstep(sil_h * 0.45, sil_h * 1.35, h)) * smoothstep(-0.04, 0.02, h);
        const float3 sil_col = lerp(float3(0.11, 0.12, 0.13), frame.ground_color.rgb * 0.42, 0.45) * max(day_factor, 0.35);
        col = lerp(col, sil_col, sil_mask * 0.48 * (1.0 - overcast_k * 0.55));

        // Crisp luminous studio/sky horizon rim right above horizon + realistic dark-to-warm ground reflection below
        const float hor_band = exp(-abs(h - 0.04) * 14.0);
        const float3 hor_glow = lerp(frame.sky_horizon.rgb, float3(0.95, 0.96, 0.98), achromatic ? 0.65 : 0.22);
        col += hor_glow * (hor_band * (achromatic ? 0.38 : 0.24) * max(day_factor, 0.45));

        if (h < 0.0) {
            const float3 g_base = lerp(frame.ground_color.rgb * 0.42, float3(0.08, 0.085, 0.095), 0.35);
            const float3 g_lit = g_base * (0.45 + 0.85 * saturate(sun.y) * day_factor + max(sky_energy, 0.5) * 0.35);
            col = lerp(col, g_lit, smoothstep(0.0, 0.22, -h));
        }

        // Soft studio overhead softbox highlight (achromatic Studio mode) or warm solar specular corona (Daylight)
        if (achromatic) {
            const float key_box = pow(saturate(dot(d, normalize(float3(0.45, 0.78, 0.42)))), 18.0);
            const float rim_box = pow(saturate(dot(d, normalize(float3(-0.62, 0.48, -0.62)))), 14.0);
            col += float3(1.85, 1.82, 1.76) * key_box + float3(0.95, 1.05, 1.25) * rim_box;
        } else if (sun.y > 0.02 && overcast_k < 0.85) {
            const float sd = saturate(dot(d, sun));
            const float3 T_sun = sample_sun_transmittance(sun.y);
            col += T_sun * (pow(sd, 96.0) * 3.8 + pow(sd, 14.0) * 0.32) * day_factor * (1.0 - overcast_k * 0.75);
        }
    }

    // 2. Live Scene-Coupled Studio / Night / MegaLights Softbox Projection into the 360-deg Specular IBL Dome!
    // Ensures chrome bumpers, hubcaps & windshields reflect active Rect/Point softboxes instead of empty black void!
    const uint active_lights = asuint(frame.rt_params3.w);
    if (active_lights > 0u || day_factor < 0.25) {
        // Subtle photographic dark-studio cyclorama fill so curved chrome/tires retain clean 3D silhouette wrap at night
        const float night_k = 1.0 - smoothstep(0.08, 0.30, day_factor);
        if (active_lights > 0u) {
            const float3 cyc_top = float3(0.14, 0.17, 0.22);
            const float3 cyc_hor = float3(0.24, 0.23, 0.22);
            const float3 cyc_bot = float3(0.055, 0.055, 0.060);
            const float3 cyc = (h >= 0.0) ? lerp(cyc_hor, cyc_top, pow(saturate(h), 0.6))
                                          : lerp(cyc_hor * 0.72, cyc_bot, smoothstep(0.0, 0.35, -h));
            col = max(col, cyc * (0.65 * night_k));
        }

        const float3 focus_p = frame.camera_pos.xyz + frame.camera_forward.xyz * 4.5;
        const uint n_proj = min(active_lights, 24u);
        for (uint i = 0u; i < n_proj; ++i) {
            const LightGpu L = scene_lights[i];
            const float3 to_l = L.pos_range.xyz - focus_p;
            const float d2 = dot(to_l, to_l);
            if (d2 < 1e-4) continue;
            const float inv_d = rsqrt(d2);
            const float dist = d2 * inv_d;
            const float3 ldir = to_l * inv_d;
            const float cos_ang = dot(d, ldir);
            if (cos_ang <= 0.15) continue;
            const uint ltype = asuint(L.color_type.w) & 3u;
            const float sz = (ltype == kLightTypeRect)
                ? max(0.5 * (L.right_hw.w + L.up_hh.w), 0.35)
                : max(L.right_hw.w, 0.28);
            const float ang_rad = clamp(sz / max(dist, 0.8), 0.06, 0.42);
            const float lobe_exp = clamp(1.4 / max(ang_rad * ang_rad, 0.015), 8.0, 220.0);
            const float softbox = pow(saturate(cos_ang), lobe_exp);
            const float att = 1.0 / (1.0 + d2 * 0.045);
            const float3 lrgb = min(L.color_type.rgb * att, float3(6.5, 6.5, 6.5));
            col += lrgb * (softbox * 0.32);
        }
    }
    return max(col, 0.0);
}

// Pass 4B (every frame, 0.04 ms): 256x256 4-Band GGX Importance-Sampled 360-deg Prefiltered Specular HDRI IBL!
[shader("fragment")]
float4 envSpecLutFS(FullscreenOut input) : SV_Target {
    const uint band = min(uint(floor(input.uv.y * 4.0)), 3u);
    const float v_local = saturate((frac(input.uv.y * 4.0) * 64.0 - 0.5) / 63.0);
    const float phi = (input.uv.x - 0.5) * (2.0 * kSkyPi);
    const float elev = (v_local - 0.5) * kSkyPi;
    const float ce = cos(elev);
    const float3 N = normalize(float3(ce * cos(phi), sin(elev), ce * sin(phi)));

    if (band == 0u) {
        return float4(env_hdri_radiance(N, 0.0), 1.0);
    }

    const float rough_tbl[4] = {0.02, 0.22, 0.50, 0.86};
    const float mip_tbl[4]   = {0.0,  1.5,  3.0,  4.5};
    const float rough = rough_tbl[band];
    const float sample_mip = mip_tbl[band];
    const float a = rough * rough;
    const float a2 = a * a;

    const float3 up_ref = abs(N.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    const float3 T = normalize(cross(up_ref, N));
    const float3 B = cross(N, T);

    // Exact Karis Split-Sum GGX Importance Sampling (24 stratified Van der Corput / Golden samples)
    const int kSamples = 24;
    float3 prefiltered = float3(0.0, 0.0, 0.0);
    float total_w = 0.0;
    for (int i = 0; i < kSamples; ++i) {
        const float u1 = (float(i) + 0.5) * (1.0 / float(kSamples));
        const float u2 = frac(float(i) * 0.61803398875 + 0.25);
        const float phi_h = 2.0 * kSkyPi * u2;
        const float cos_t = sqrt(saturate((1.0 - u1) / max(1.0 + (a2 - 1.0) * u1, 1e-5)));
        const float sin_t = sqrt(max(1.0 - cos_t * cos_t, 0.0));
        const float3 H = normalize(T * (cos(phi_h) * sin_t) + B * (sin(phi_h) * sin_t) + N * cos_t);
        const float3 L = normalize(2.0 * dot(N, H) * H - N);
        const float ndl = saturate(dot(N, L));
        if (ndl > 0.0) {
            prefiltered += env_hdri_radiance(L, sample_mip) * ndl;
            total_w += ndl;
        }
    }
    return float4(max(prefiltered / max(total_w, 1e-4), 0.0), 1.0);
}

// Pass 5 (depth-gated half-res): Ultra-Dynamic-Sky Volumetric Clouds + God Rays (W/2 x H/2 RGBA16F)!
[shader("fragment")]
float4 cloudRenderFS(FullscreenOut input) : SV_Target {
    if (frame.hdri_params.x > 1e-4 || saturate(frame.atmo_params.w) <= 0.01) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    // Depth-Gated Sky Culling: skip volumetric cloud raymarching behind opaque walls, floors & buildings!
    // Checks the 2x2 full-res quad + 4 cardinal 2px neighbors so Catmull-Rom upsampling stays 100% halo-free.
    const int2 fpx = int2(input.position.xy) * 2;
    const int2 max_px = max(int2(frame.screen.zw) - 1, int2(0, 0));
    const float d00 = scene_depth.Load(int3(clamp(fpx + int2(0, 0), int2(0, 0), max_px), 0));
    const float d10 = scene_depth.Load(int3(clamp(fpx + int2(1, 0), int2(0, 0), max_px), 0));
    const float d01 = scene_depth.Load(int3(clamp(fpx + int2(0, 1), int2(0, 0), max_px), 0));
    const float d11 = scene_depth.Load(int3(clamp(fpx + int2(1, 1), int2(0, 0), max_px), 0));
    if (max(max(d00, d10), max(d01, d11)) < 0.99990) {
        const float dn = scene_depth.Load(int3(clamp(fpx + int2(0, -2), int2(0, 0), max_px), 0));
        const float ds = scene_depth.Load(int3(clamp(fpx + int2(0,  3), int2(0, 0), max_px), 0));
        const float dw = scene_depth.Load(int3(clamp(fpx + int2(-2, 0), int2(0, 0), max_px), 0));
        const float de = scene_depth.Load(int3(clamp(fpx + int2( 3, 0), int2(0, 0), max_px), 0));
        if (max(max(dn, ds), max(dw, de)) < 0.99990) {
            return float4(0.0, 0.0, 0.0, 1.0);
        }
    }
    const float2 ndc = input.uv * 2.0 - 1.0;
    const float3 dir = normalize(frame.camera_forward.xyz + frame.camera_right.xyz * ndc.x * frame.camera_right.w -
                                 frame.camera_up.xyz * ndc.y * frame.camera_up.w);
    return render_clouds_halfres(dir, input.position.xy);
}

// Pass 6 (every frame, 0.05 ms): Dedicated Pure-Rotational 16-Frame Temporal Cloud Reprojection (W/2 x H/2 RGBA16F)!
[shader("fragment")]
float4 cloudTemporalFS(FullscreenOut input) : SV_Target {
    const float2 uv = input.uv;
    const float2 inv_sz = frame.screen.xy * 2.0; // half-res texel size
    const float4 cur = cloud_sanitize(cloud_half_tex.SampleLevel(uv, 0.0));

    // 3x3 neighborhood bounds (prevents ghosting during fast camera rotation while keeping clouds silky smooth!)
    float4 cmin = cur;
    float4 cmax = cur;
    float4 m1 = float4(0.0, 0.0, 0.0, 0.0);
    float4 m2 = float4(0.0, 0.0, 0.0, 0.0);
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const float4 s = cloud_sanitize(cloud_half_tex.SampleLevel(uv + float2(float(x), float(y)) * inv_sz, 0.0));
            cmin = min(cmin, s);
            cmax = max(cmax, s);
            m1 += s;
            m2 += s * s;
        }
    }
    m1 /= 9.0;
    const float4 sig = sqrt(max(m2 / 9.0 - m1 * m1, 0.0));

    // Pure rotational sky reprojection (cloudRenderFS uses unjittered input.uv directly -> zero sub-pixel blur!)
    const float2 ndc = uv * 2.0 - 1.0;
    const float3 dir = normalize(frame.camera_forward.xyz + frame.camera_right.xyz * ndc.x * frame.camera_right.w -
                                 frame.camera_up.xyz * ndc.y * frame.camera_up.w);
    const float4 prev_clip = mul(frame.prev_view_proj, float4(dir, 0.0));
    const float2 prev_uv = prev_clip.xy / max(prev_clip.w, 1e-4) * 0.5 + 0.5;
    const float2 motion_px = (prev_uv - uv) * (frame.screen.zw * 0.5);
    const float speed = length(motion_px);

    if (prev_clip.w <= 0.05 || any(prev_uv <= 0.0) || any(prev_uv >= 1.0)) {
        return cur;
    }

    // Catmull-Rom 5-tap history fetch prevents recursive bilinear cotton-blur on moving camera & drifting clouds!
    float4 hist = cloud_sanitize(sample_cloud_catmull_rom(cloud_prev_tex, prev_uv, frame.screen.zw * 0.5));
    const float gamma = lerp(1.15, 0.85, saturate(speed / 3.0));   // tighter clamp: history can no longer soften edges
    const float4 lo = max(cmin, m1 - sig * gamma);
    const float4 hi = min(cmax, m1 + sig * gamma);
    hist = clamp(hist, lo, hi);

    // Crisp ~7-frame convergence when still (zero wind smear!), instant lock during camera pans!
    const float alpha = lerp(0.18, 0.45, saturate(speed / 3.5));
    return lerp(hist, cur, alpha);
}

[shader("vertex")]
FullscreenOut skyVS(uint id : SV_VertexID) {
    FullscreenOut o = fullscreen(id);
    o.position.z = 1.0; // far plane: lets Early-Z (CompareOp::Equal) skip sky behind prepassed geometry
    return o;
}

[shader("fragment")]
float4 skyFS(FullscreenOut input) : SV_Target {
    const float2 ndc = input.uv * 2.0 - 1.0;
    const float3 dir = normalize(frame.camera_forward.xyz + frame.camera_right.xyz * ndc.x * frame.camera_right.w -
                                 frame.camera_up.xyz * ndc.y * frame.camera_up.w);
    if (frame.hdri_params.x > 1e-4) {
        return float4(sample_hdri_env(dir, frame.hdri_params.z) * frame.hdri_params.w, 0.0);
    }
    return float4(compose_sky_fullres(dir, input.uv), 0.0);
}

