// =====================================================================================================
// nextgen_renderer.slang -- NextGenRenderer for NOVA-LuminaRT (Slang -> SPIR-V 1.4, inline RayQuery only)
//
// UNIT CONVENTION (explicit and self-consistent)
//   * Everything in this file is PHYSICAL and scene-linear (Rec.709 primaries):
//       radiance          W / (m^2 sr)
//       BSDF              1 / sr, exactly what openpbr_eval returns (the cosine is applied here)
//       point/spot light  radiant intensity W / sr
//       rect light / sky  radiance
//       sun               radiance of a uniform disc of half-angle theta_max
//   * NOVA's "pi-free" light intensities are converted ONCE on the CPU (multiplied by pi) before they
//     reach this file, so no kPi factor appears in any estimator below. A white Lambertian surface
//     under a pi-free sun irradiance E therefore still shows radiance E * NdotL, as in WorldRenderer.
//   * The present pass applies exposure, AgX, and writes LINEAR display values; the *_sRGB swapchain
//     format performs the sRGB encode.
//
// ENTRY POINTS
//   ngr_trace       compute   path tracing (reference accumulation or 1-spp real-time streams)
//   ngr_temporal    compute   real-time mode: reprojection + moments
//   ngr_atrous      compute   real-time mode: edge-aware a-trous wavelet filter (one iteration)
//   ngr_present_vs  vertex    fullscreen triangle
//   ngr_present_fs  fragment  exposure + AgX
//
// RESOURCES (single descriptor set 0; one numbering shared by all entry points)
//    0 UniformBuffer          NgrFrame
//    1 AccelerationStructure  TLAS
//    2 StorageBuffer          NgrInstance[]   (custom_index -> element)
//    3 StorageBuffer          NgrMaterial[]
//    4 StorageBuffer          NgrLight[]
//    5 StorageImage rgba32f   reference accumulation (running mean)
//    6 StorageImage rgba16f   real-time: demodulated radiance of this frame
//    7 StorageImage rgba32f   real-time: guide (oct normal xy, view depth, instance id + 1)
//    8 StorageImage rgba16f   real-time: motion (pixel delta xy, expected previous view depth)
//    9 StorageImage rgba8     real-time: demodulation albedo
//   10 StorageImage rgba32f   previous guide
//   11 StorageImage rgba16f   previous history colour (a = history length)
//   12 StorageImage rg16f     previous luminance moments
//   13 StorageImage rgba16f   new history colour
//   14 StorageImage rg16f     new luminance moments
//   15 StorageImage rgba16f   filter input  (rgb colour, a variance)
//   16 StorageImage rgba16f   filter output
//   17 SampledTexture         present: HDR colour
//   18 SampledTexture         present: demodulation albedo
//
// The ONLY function that touches OpenPBRParams members is ngr_to_openpbr(). Every other helper is
// prefixed ngr_/Ngr/kNgr so nothing here can collide with a definition inside bsdf/openpbr.slang.
// =====================================================================================================

#include "bsdf/openpbr.slang"
// Analytic water waves shared with WorldRenderer and the CPU (src/water.cpp): same swell, same ripples.
#include "modules/water_waves.slang"

// ----------------------------------------------------------------------------------------- constants
static const float kNgrPi = 3.14159265358979323846;
static const float kNgrTwoPi = 6.28318530717958647692;
static const float kNgrFar = 1.0e30;

// NgrFrame::counts.y
static const uint kNgrFlagReference = 1u << 0;     // unbiased progressive mode (!settings.pt_denoise)
static const uint kNgrFlagDielectric = 1u << 1;    // at least one transmissive instance in the TLAS
static const uint kNgrFlagScene = 1u << 2;         // TLAS holds at least one instance
static const uint kNgrFlagFurnace = 1u << 3;       // white furnace self-check
static const uint kNgrFlagNeeOnly = 1u << 4;       // MIS self-check: light sampling only
static const uint kNgrFlagBsdfOnly = 1u << 5;      // MIS self-check: BSDF sampling only
static const uint kNgrFlagResetHistory = 1u << 6;  // real-time mode: drop temporal history
static const uint kNgrFlagDlssRR = 1u << 7;        // real-time mode: write DLSS-RR AOVs & modulated radiance

// NgrInstance::flags
static const uint kNgrInstTransmissive = 1u << 0;
static const uint kNgrInstSelected = 1u << 1;
static const uint kNgrInstAlphaTest = 1u << 2;     // non-opaque TLAS instance: candidates run ngr_alpha_passes()

// NgrLight::position_type.w
static const uint kNgrLightPoint = 0u;
static const uint kNgrLightSpot = 1u;
static const uint kNgrLightRect = 2u;

// How a sun / rect-light hit found by BSDF sampling is weighted.
static const uint kNgrEmitFull = 0u;  // no light sampling could have produced it: weight 1
static const uint kNgrEmitMis = 1u;   // the previous vertex also sampled lights: MIS weight
static const uint kNgrEmitNone = 2u;  // refracted continuation of light already counted straight-line: weight 0

// NgrPush::flags
static const uint kNgrPushRemodulate = 1u << 0;
static const uint kNgrPushFurnaceView = 1u << 1;
static const uint kNgrPushRaw = 1u << 2;
static const uint kNgrPushTonemapShift = 3u;
static const uint kNgrPushTonemapMask = 3u << 3u;
static const uint kNgrPushHasSelection = 1u << 5;

// Watchdogs against a hung GPU, not quality settings. Reference paths end by leaving the scene or by
// Russian roulette; the path guard is only reached by a path that stays trapped AND lossless
// (throughput 1) for that many bounces, e.g. albedo-1 surfaces in a sealed room.
static const uint kNgrPathGuard = 1024u;
static const uint kNgrShadowGuard = 64u;

static const float kNgrMaxHistory = 32.0;

// --------------------------------------------------------------------------------------- GPU structs
// Mirrored byte-for-byte by nextgen_renderer.cpp (static_assert on size and every offset).

struct NgrFrame  // 464 bytes, only float4 / uint4 members so std140 == std430 == C++
{
    float4 cam_pos;         // xyz eye
    float4 cam_right;       // xyz unit right * tan(fov_x / 2)
    float4 cam_up;          // xyz unit up * tan(fov_y / 2)
    float4 cam_fwd;         // xyz unit forward
    float4 prev_cam_pos;
    float4 prev_cam_right;
    float4 prev_cam_up;
    float4 prev_cam_fwd;
    float4 sun_dir;         // xyz unit direction TOWARDS the sun, w = 1 - cos(theta_max)
    float4 sun_radiance;    // rgb radiance of the disc, w = sin^2(theta_max)
    float4 sky_zenith;      // rgb radiance
    float4 sky_horizon;     // rgb radiance
    float4 sky_ground;      // rgb radiance
    float4 params;          // x firefly clamp, y regularisation roughness, z hdri intensity, w hdri rotation rad
    uint4 dims;             // x width, y height, z rng sample base, w samples accumulated so far
    uint4 counts;           // x light count, y flags, z samples per pixel, w max path segments
    uint4 env_ids;          // x bindless HDRI, y cloud_vol_lut, z cloud_detail_lut, w flags (bit0=proc,1=volPT,2=actor,3=2x,4=ring)
    float4 rr_params;       // xy Halton sub-pixel sample offset [-0.5, +0.5], z z_near, w z_far
    float4 grade_a;         // x temperature [-1..1], y tint [-1..1], z contrast [0.7..1.4], w shadow_lift [0..1]
    float4 grade_b;         // x auto_exposure [0..1], y lumina_living [0..1], z saturation [0.5..1.6], w vignette [0..1]
    float4 atmo_params;     // x air (Rayleigh), y dust (Mie), z ozone, w cloud_coverage [0..1]
    float4 cloud_params;    // x size, y spread, z altitude (km), w density
    float4 water_params;    // x wave_height (m), y wavelength (m), z choppiness, w time_sec
    float4 water_optics;    // rgb dissolved absorption (1/m), w wind_angle_rad
    float4 water_scatter;   // rgb turbidity / scattering (1/m), w foam [0..1]
    float4 focus_pos_rad;   // xyz focus origin, w radius (m)
    float4 focus_dir_cfg;   // xyz unit cone axis, w cos(half_angle)
    float4 underwater_params; // x near_or_submerged (0/1), y water_level_y (m), z cam_depth (m), w water_active (0/1)
    float4 underwater_lens;   // x wetness (0..1), y splash (0..1), z drip_time (s), w submerged_now (0/1)
};

struct NgrInstance  // 144 bytes
{
    uint64_t vertices;      // device address of the 64-byte Vertex array
    uint64_t indices;       // device address of the u32 index array
    float4 world_r0;        // rows of the 3x4 object -> world matrix
    float4 world_r1;
    float4 world_r2;
    float4 prev_r0;         // the same for the previous frame
    float4 prev_r1;
    float4 prev_r2;
    uint material;
    uint flags;
    float uv_rotation;      // radians, around the UV centre before tiling (WorldRenderer convention)
    uint pad1;
    float4 uv_xform;        // x tile_u, y tile_v, z off_u, w off_v
};

struct NgrMaterial  // 96 bytes -- exact authoring parameters + bindless 4K PBR texture indices
{
    float4 base_color_metallic;  // rgb base colour, a metallic
    float4 emission_roughness;   // rgb emitted radiance, a roughness
    float4 ior_trans_coat;       // x ior, y transmission, z coat, w normal_scale
    uint4 tex_ids;               // x albedo, y normal, z metallic_roughness, w emissive (0 = none)
    float4 alpha_coat;           // x alpha cutoff (0 = opaque), y alpha factor, z coat roughness, w alpha texture (uint bits)
    float4 volume;               // rgb Beer-Lambert sigma_a (1/m, KHR_materials_volume), w = 1 thin-walled sheet
};

// Same UV transform as WorldRenderer shade_asset(): rotate around (0.5, 0.5), then tile, then offset.
float2 ngr_transform_uv(float2 uv, float rotation, float4 xform)
{
    if (rotation != 0.0)
    {
        float cr = cos(rotation);
        float sr = sin(rotation);
        float2 c = uv - 0.5;
        uv = float2(c.x * cr - c.y * sr, c.x * sr + c.y * cr) + 0.5;
    }
    return uv * xform.xy + xform.zw;
}

struct NgrLight  // 64 bytes
{
    float4 position_type;   // xyz position (rect: centre), w type
    float4 emission;        // point/spot: rgb radiant intensity, rect: rgb radiance
    float4 axis_u;          // rect: xyz half-extent vector U | spot: xyz unit emission axis, w cos(outer)
    float4 axis_v;          // rect: xyz half-extent vector V (U x V = emitting side) | spot: w cos(inner)
};

struct NgrPush  // 16 bytes
{
    float exposure;
    uint flags;
    int step;
    float dt;
};

// ------------------------------------------------------------------------------------------ bindings
[[vk::binding(0, 0)]] ConstantBuffer<NgrFrame> g_frame;
[[vk::binding(1, 0)]] RaytracingAccelerationStructure g_tlas;
[[vk::binding(2, 0)]] StructuredBuffer<NgrInstance> g_instances;
[[vk::binding(3, 0)]] StructuredBuffer<NgrMaterial> g_materials;
[[vk::binding(4, 0)]] StructuredBuffer<NgrLight> g_lights;

[[vk::binding(5, 0)]] [[vk::image_format("rgba32f")]] RWTexture2D<float4> g_accum;
[[vk::binding(6, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_noisy;
[[vk::binding(7, 0)]] [[vk::image_format("rgba32f")]] RWTexture2D<float4> g_guide;
[[vk::binding(8, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_motion;
[[vk::binding(9, 0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> g_albedo;
[[vk::binding(10, 0)]] [[vk::image_format("rgba32f")]] RWTexture2D<float4> g_guide_prev;
[[vk::binding(11, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_hist_color_prev;
[[vk::binding(12, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> g_hist_moments_prev;
[[vk::binding(13, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_hist_color_out;
[[vk::binding(14, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> g_hist_moments_out;
[[vk::binding(15, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_filter_in;
[[vk::binding(16, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_filter_out;

[[vk::binding(17, 0)]] Sampler2D<float4> g_present_color;
[[vk::binding(18, 0)]] Sampler2D<float4> g_present_albedo;

// Optional DLSS Ray Reconstruction guide AOV outputs (written only when kNgrFlagDlssRR is set)
[[vk::binding(19, 0)]] [[vk::image_format("r32f")]] RWTexture2D<float> g_rr_depth;
[[vk::binding(20, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> g_rr_mv;
[[vk::binding(21, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_rr_normals;
[[vk::binding(22, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_rr_diffuse;
[[vk::binding(23, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_rr_specular;

// 1x1 Temporal Eye Adaptation (Auto Exposure) state: r = adapted log2 luma, g = valid tag, a = gain
[[vk::binding(24, 0)]] [[vk::image_format("rgba32f")]] RWTexture2D<float4> g_ae_rw;
[[vk::binding(25, 0)]] Sampler2D<float4> g_ae_read;

// Spatial-Hash World Radiance Cache (SHaRC / WRC): 262,144 cells x 32 B = 8 MB VRAM
struct NgrSharcCell
{
    uint key_lo;
    uint key_hi;
    uint r_fp;
    uint g_fp;
    uint b_fp;
    uint count;
    uint last_frame;
    uint pad;
};
static const uint kNgrSharcMask = (1u << 18u) - 1u;
[[vk::binding(26, 0)]] RWStructuredBuffer<NgrSharcCell> g_sharc;

// ReSTIR DI ping-pong spatiotemporal reservoirs (RGBA32F: light_idx, u, v, W; RG32F: M, p_hat)
[[vk::binding(27, 0)]] [[vk::image_format("rgba32f")]] RWTexture2D<float4> g_restir_prev;
[[vk::binding(28, 0)]] [[vk::image_format("rg32f")]] RWTexture2D<float2> g_restir_aux_prev;
[[vk::binding(29, 0)]] [[vk::image_format("rgba32f")]] RWTexture2D<float4> g_restir_out;
[[vk::binding(30, 0)]] [[vk::image_format("rg32f")]] RWTexture2D<float2> g_restir_aux_out;

// Vulkan 1.4 global bindless 2D texture array (set 1, binding 0; trilinear + 16x aniso repeat sampler)
[[vk::binding(0, 1)]] Sampler2D<float4> g_bindless[];

[[vk::push_constant]] ConstantBuffer<NgrPush> g_push;

// ------------------------------------------------------------------------------------------- helpers
float ngr_max3(float3 v) { return max(v.x, max(v.y, v.z)); }

float ngr_luminance(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

bool ngr_finite3(float3 v) { return !any(isnan(v)) && !any(isinf(v)); }

// Returns `fallback` for zero-length, non-finite or NaN input (every comparison with NaN is false).
float3 ngr_safe_normalize(float3 v, float3 fallback)
{
    float l2 = dot(v, v);
    if (l2 > 1.0e-30 && l2 < 1.0e30)
        return v * rsqrt(l2);
    return fallback;
}

// Power heuristic (beta = 2), scaled so huge pdfs cannot overflow to inf / inf.
float ngr_power_heuristic(float a, float b)
{
    float m = max(a, b);
    if (!(m > 0.0) || isinf(m))
        return a >= b ? 1.0 : 0.0;
    a /= m;
    b /= m;
    return a * a / (a * a + b * b);
}

void ngr_basis(float3 n, out float3 t, out float3 b)
{
    float s = n.z >= 0.0 ? 1.0 : -1.0;
    float a = -1.0 / (s + n.z);
    float c = n.x * n.y * a;
    t = float3(1.0 + s * n.x * n.x * a, s * c, -s * n.x);
    b = float3(c, s + n.y * n.y * a, -n.y);
}

float2 ngr_oct_encode(float3 n)
{
    float d = abs(n.x) + abs(n.y) + abs(n.z);
    float2 p = n.xy / max(d, 1.0e-20);
    if (n.z < 0.0)
    {
        float2 s = float2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
        p = (float2(1.0, 1.0) - abs(p.yx)) * s;
    }
    return p;
}

float3 ngr_oct_decode(float2 p)
{
    float3 n = float3(p.x, p.y, 1.0 - abs(p.x) - abs(p.y));
    float t = saturate(-n.z);
    n.x += n.x >= 0.0 ? -t : t;
    n.y += n.y >= 0.0 ? -t : t;
    return ngr_safe_normalize(n, float3(0.0, 0.0, 1.0));
}

// Ray-origin offset along the geometric normal, scaled with the magnitude of the position.
float ngr_ray_epsilon(float3 p) { return 3.0e-5 * max(1.0, ngr_max3(abs(p))); }

// Exact unpolarised Fresnel reflectance entering a medium of relative ior eta >= 1.
float ngr_fresnel_dielectric(float cos_i, float eta)
{
    float c = saturate(cos_i);
    float e = max(eta, 1.0);
    float sin2_t = (1.0 - c * c) / (e * e);
    float cos_t = sqrt(max(1.0 - sin2_t, 0.0));
    float rp = (e * c - cos_t) / max(e * c + cos_t, 1.0e-12);
    float rs = (c - e * cos_t) / max(c + e * cos_t, 1.0e-12);
    return saturate(0.5 * (rp * rp + rs * rs));
}

// ----------------------------------------------------------------------------------------------- rng
// One PCG stream per (pixel, global sample index): every sample of a multi-spp batch and every
// frame draws independent numbers for the lens jitter, the sun, the lights and the BSDF lobes.
struct NgrRng
{
    uint s;
};

uint ngr_hash(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

NgrRng ngr_rng_init(uint2 pixel, uint sample_index)
{
    NgrRng r;
    r.s = ngr_hash(pixel.x + ngr_hash(pixel.y + ngr_hash(sample_index)));
    return r;
}

float ngr_rand(inout NgrRng r)  // [0, 1)
{
    r.s = r.s * 747796405u + 2891336453u;
    uint w = ((r.s >> ((r.s >> 28u) + 4u)) ^ r.s) * 277803737u;
    w = (w >> 22u) ^ w;
    return float(w >> 8u) * (1.0 / 16777216.0);
}

// ------------------------------------------------------------------------------------------ geometry
float3 ngr_point_to_world(float4 r0, float4 r1, float4 r2, float3 p)
{
    float4 h = float4(p, 1.0);
    return float3(dot(r0, h), dot(r1, h), dot(r2, h));
}

float3 ngr_vector_to_world(float4 r0, float4 r1, float4 r2, float3 v)
{
    return float3(dot(r0.xyz, v), dot(r1.xyz, v), dot(r2.xyz, v));
}

// Cofactor matrix times n, i.e. det(M) * transpose(inverse(M)) * n: no CPU-side inverse needed.
float3 ngr_cofactor_mul(float4 r0, float4 r1, float4 r2, float3 n)
{
    return float3(dot(cross(r1.xyz, r2.xyz), n), dot(cross(r2.xyz, r0.xyz), n), dot(cross(r0.xyz, r1.xyz), n));
}

float3 ngr_load3(Ptr<float> base, uint first)
{
    return float3(base[first], base[first + 1u], base[first + 2u]);
}

struct NgrSurface
{
    float3 position;       // world
    float3 prev_position;  // world, previous frame
    float3 ng;             // unit geometric normal, front side by winding (CCW)
    float3 ns;             // unit shading normal, same hemisphere as ng
    float3 color;          // interpolated vertex colour (linear albedo)
    float proc_mat;        // Vertex::color.a (NOVA procedural material ID: 5=Water, 13=Glass, 14=Liquid, 16=Ice...)
    float2 uv;             // transformed texture coordinates
    float3 tangent;        // orthonormal world tangent for normal mapping
    float tangent_sign;    // bitangent handedness (+1 / -1)
    bool has_tangent;
    uint material;
    uint flags;
};

// Vertex layout (nova/renderer/mesh.hpp, 16 floats): position 0..2, normal 3..5, colour 6..9,
// uv 10..11, tangent 12..15.
NgrSurface ngr_surface(uint instance_id, uint primitive, float2 bary, float3 fallback_normal)
{
    NgrInstance inst = g_instances[instance_id];
    Ptr<uint> ip = Ptr<uint>(inst.indices);
    Ptr<float> vp = Ptr<float>(inst.vertices);
    uint i0 = ip[primitive * 3u + 0u] * 16u;
    uint i1 = ip[primitive * 3u + 1u] * 16u;
    uint i2 = ip[primitive * 3u + 2u] * 16u;

    float w0 = 1.0 - bary.x - bary.y;
    float w1 = bary.x;
    float w2 = bary.y;

    float3 p0 = ngr_load3(vp, i0);
    float3 p1 = ngr_load3(vp, i1);
    float3 p2 = ngr_load3(vp, i2);
    float3 po = p0 * w0 + p1 * w1 + p2 * w2;
    float3 no = ngr_load3(vp, i0 + 3u) * w0 + ngr_load3(vp, i1 + 3u) * w1 + ngr_load3(vp, i2 + 3u) * w2;
    float3 co = ngr_load3(vp, i0 + 6u) * w0 + ngr_load3(vp, i1 + 6u) * w1 + ngr_load3(vp, i2 + 6u) * w2;
    float2 uv0 = float2(vp[i0 + 10u], vp[i0 + 11u]);
    float2 uv1 = float2(vp[i1 + 10u], vp[i1 + 11u]);
    float2 uv2 = float2(vp[i2 + 10u], vp[i2 + 11u]);
    float2 uv = uv0 * w0 + uv1 * w1 + uv2 * w2;
    float3 to = ngr_load3(vp, i0 + 12u) * w0 + ngr_load3(vp, i1 + 12u) * w1 + ngr_load3(vp, i2 + 12u) * w2;
    float tw = vp[i0 + 15u];

    // A mirrored instance (negative determinant) flips the winding seen in world space.
    float det = dot(inst.world_r0.xyz, cross(inst.world_r1.xyz, inst.world_r2.xyz));
    float handed = det < 0.0 ? -1.0 : 1.0;

    float3 e1 = ngr_vector_to_world(inst.world_r0, inst.world_r1, inst.world_r2, p1 - p0);
    float3 e2 = ngr_vector_to_world(inst.world_r0, inst.world_r1, inst.world_r2, p2 - p0);

    NgrSurface s;
    s.position = ngr_point_to_world(inst.world_r0, inst.world_r1, inst.world_r2, po);
    s.prev_position = ngr_point_to_world(inst.prev_r0, inst.prev_r1, inst.prev_r2, po);
    s.ng = ngr_safe_normalize(cross(e1, e2) * handed, fallback_normal);
    s.ns = ngr_safe_normalize(ngr_cofactor_mul(inst.world_r0, inst.world_r1, inst.world_r2, no) * handed, s.ng);
    if (dot(s.ns, s.ng) < 0.0)
        s.ns = -s.ns;
    s.color = max(co, float3(0.0, 0.0, 0.0));
    s.proc_mat = vp[i0 + 9u];
    s.uv = ngr_transform_uv(uv, inst.uv_rotation, inst.uv_xform);
    float3 wt = ngr_vector_to_world(inst.world_r0, inst.world_r1, inst.world_r2, to);
    wt -= s.ns * dot(s.ns, wt);
    float wt2 = dot(wt, wt);
    s.has_tangent = wt2 > 1.0e-12;
    s.tangent = s.has_tangent ? wt * rsqrt(wt2) : float3(1.0, 0.0, 0.0);
    s.tangent_sign = (tw < 0.0 ? -1.0 : 1.0) * handed;
    s.material = inst.material;
    s.flags = inst.flags;
    return s;
}

// ------------------------------------------------------------------------------------------ material
// The single place that knows OpenPBRParams member names. The exact authoring parameters go straight
// into the BSDF; nothing is ever reconstructed from a (diffuse albedo, F0) pair.
OpenPBRParams ngr_to_openpbr(float3 base_color, float metallic, float roughness, float ior, float transmission, float coat,
                             float coat_roughness = 0.0, float3 transmission_color = float3(1.0, 1.0, 1.0))
{
    OpenPBRParams p = openpbr_default();
    p.base_color = base_color;
    p.base_metalness = metallic;
    p.specular_roughness = roughness;
    p.specular_ior = ior;
    p.transmission_weight = transmission;
    p.coat_weight = coat;
    p.coat_roughness = coat_roughness;
    p.transmission_color = transmission_color;
    return p;
}

struct NgrShading
{
    OpenPBRParams bsdf;
    float3 base_color;
    float3 emission;
    float metallic;
    float roughness;
    float ior;
    float transmission;
    float trans_fraction;  // (1 - metallic) * transmission: share of the surface that lets light through
};

float ngr_water_hash21(float2 p)
{
    p = frac(p * float2(0.1031, 0.1030));
    p += dot(p, p.yx + 33.33);
    return frac((p.x + p.y) * p.x);
}

float ngr_water_vnoise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(ngr_water_hash21(i), ngr_water_hash21(i + float2(1.0, 0.0)), u.x),
                lerp(ngr_water_hash21(i + float2(0.0, 1.0)), ngr_water_hash21(i + float2(1.0, 1.0)), u.x), u.y);
}

// Photographic lacy whitecap bubble web (matches NOVA Ocean foam breakup without solid blotches)
float ngr_water_foam_lace(float2 xz, float raw_cov, float t, float ca, float sa)
{
    if (raw_cov <= 1.0e-3)
        return 0.0;
    float2 rot_xz = float2(xz.x * ca + xz.y * sa, -xz.x * sa + xz.y * ca);
    float2 q0 = rot_xz * float2(0.55, 1.35) + float2(-t * 0.22, t * 0.06);
    float2 q1 = rot_xz * 2.85 + float2(-t * 0.35, -t * 0.18);
    float2 q2 = rot_xz * 7.20 + float2(t * 0.14, t * 0.26);
    float n_streak = ngr_water_vnoise(q0);
    float n_web = 0.62 * ngr_water_vnoise(q1) + 0.38 * ngr_water_vnoise(q2);
    float lace = smoothstep(0.28, 0.78, raw_cov * 0.92 + (n_streak - 0.45) * 0.38 + (n_web - 0.50) * 0.42);
    return saturate(smoothstep(0.05, 0.92, raw_cov) * (0.28 + 0.72 * lace) * 0.90);
}

// MAT_WATER (5) surface normal: the SAME swell + capillary ripples WorldRenderer draws
// (modules/water_waves.slang), so Hybrid RT, Real-Time PT and NextGen show one water surface.
// The FFT ocean is not sampled here yet: with gpu_ocean_enabled the host maps its parameters onto this swell.
float3 ngr_water_wave_normal(float3 world_pos, float cam_dist, out float crest_foam, out float crest_h)
{
    const float h = clamp(g_frame.water_params.x, 0.0, 20.0);
    const float wl = max(g_frame.water_params.y, 0.5);
    const float chop = clamp(g_frame.water_params.z, 0.0, 1.5);
    const float t = g_frame.water_params.w;
    const float wa = g_frame.water_optics.w;
    const float ca = cos(wa);
    const float sa = sin(wa);

    // 1. Macro swell, written as a slope like water_aaa_normal() does.
    const float3 macro_n = nova_wave_normal(world_pos.xz, h, wl, chop, wa, t);
    float2 grad = float2(-macro_n.x, -macro_n.z) / max(macro_n.y, 0.22);

    // 2. Capillary wavelets at 0.35x of the raster amplitude: in the path tracer these slopes also bend every
    // REFRACTED ray, and at full strength the pool floor scrambles into a milky slab once DLSS-RR denoises it
    // (and incoherent refraction rays cost ~2x ngr.trace close to the water). Reflections still show them.
    grad += 0.35 * nova_capillary_slope(world_pos.xz, h, wl, chop, wa, t, cam_dist);

    const float g_len = length(grad);
    if (g_len > 0.68)
        grad *= 0.68 / g_len; // same slope cap as water_aaa_normal(): no folded / inverted normals

    // Crest height from the same displacement the raster mesh moves by (water_crest_glow() uses this mapping).
    const float disp_y = nova_wave_displacement(world_pos.xz, h, wl, chop, wa, t).y;
    crest_h = (h > 0.02) ? saturate(disp_y / (0.55 * h) * 0.5 + 0.5) : 0.25;
    float raw_foam = smoothstep(0.78, 0.98, crest_h) * saturate(g_frame.water_scatter.w) * smoothstep(0.05, 0.24, h);
    crest_foam = ngr_water_foam_lace(world_pos.xz, raw_foam, t, ca, sa);
    return ngr_safe_normalize(float3(-grad.x, 1.0, -grad.y), float3(0.0, 1.0, 0.0));
}

// Physical Jerlov water-column absorption + turbidity scatter (1/m)
void ngr_water_medium(out float3 sigma_a, out float3 sigma_s)
{
    float3 abs_rgb = max(g_frame.water_optics.rgb, float3(0.0, 0.0, 0.0));
    float3 scat_rgb = max(g_frame.water_scatter.rgb, float3(0.0, 0.0, 0.0));
    sigma_a = float3(0.340, 0.057, 0.012) + abs_rgb;
    sigma_s = max(scat_rgb, float3(0.004, 0.014, 0.024));
}

// ============================================================================
// NextGen PT Full Underwater Helpers: Voronoi RGB Caustics, Volumetric Shafts,
// Radiant Snell's Window Ceiling & Split-Lens Near-Plane Waterline Meniscus
// ============================================================================
float2 ngr_hash22(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.xx + p3.yz) * p3.zy);
}

float2 ngr_rot2(float2 p, float a)
{
    float c = cos(a);
    float s = sin(a);
    return float2(p.x * c - p.y * s, p.x * s + p.y * c);
}

float2 ngr_voronoi_f12(float2 x)
{
    float2 n = floor(x);
    float2 f = frac(x);
    float d1 = 8.0, d2 = 8.0;
    [unroll]
    for (int j = -1; j <= 1; ++j)
    {
        [unroll]
        for (int i = -1; i <= 1; ++i)
        {
            float2 g = float2(float(i), float(j));
            float2 r = g + (0.08 + 0.84 * ngr_hash22(n + g)) - f;
            float d = dot(r, r);
            if (d < d1) { d2 = d1; d1 = d; } else if (d < d2) { d2 = d; }
        }
    }
    return float2(sqrt(d1), sqrt(d2));
}

float ngr_voronoi_ridge(float2 p, float t)
{
    float2 warp = float2(
        sin(p.y * 1.45 + t * 0.95) * 0.36 + cos(p.x * 1.05 - t * 0.76) * 0.24,
        cos(p.x * 1.38 - t * 0.88) * 0.36 + sin(p.y * 1.15 + t * 0.70) * 0.24);
    float2 f12 = ngr_voronoi_f12(p + warp);
    float edge = max(f12.y - f12.x, 0.0);
    return pow(1.0 - smoothstep(0.0, 0.28, edge), 2.35);
}

float3 ngr_voronoi_caustics(float2 xz, float t)
{
    float2 p1 = xz * 0.74 + float2(t * 0.16, -t * 0.11);
    float2 p2 = ngr_rot2(xz, 0.84) * 1.48 + float2(-t * 0.22, t * 0.17);
    float2 disp = float2(0.036, -0.028);
    float r1 = ngr_voronoi_ridge(p1 + disp, t);
    float g1 = ngr_voronoi_ridge(p1, t);
    float b1 = ngr_voronoi_ridge(p1 - disp, t);
    float c2 = ngr_voronoi_ridge(p2, t * 1.32);
    float3 web = float3(r1, g1, b1) * (0.85 + 0.65 * c2) + float3(0.45, 0.88, 0.98) * (c2 * 0.45);
    return web * float3(1.22, 1.12, 0.92);
}

float ngr_shaft_curtain(float2 surf_xz, float t)
{
    float2 q1 = surf_xz * 0.34 + float2(t * 0.08, -t * 0.05);
    float2 q2 = ngr_rot2(surf_xz, 0.72) * 0.68 + float2(-t * 0.10, t * 0.07);
    float w1 = 0.5 + 0.5 * sin(q1.x * 2.4 + sin(q1.y * 1.7 + t * 0.45) * 1.6);
    float w2 = 0.5 + 0.5 * cos(q2.x * 2.8 - sin(q2.y * 2.1 - t * 0.52) * 1.4);
    float w3 = 0.5 + 0.5 * sin((q1.x - q1.y) * 3.6 + t * 0.38);
    float raw = saturate(w1 * 0.52 + w2 * 0.33 + w3 * 0.25);
    return pow(smoothstep(0.28, 0.96, raw), 1.85);
}

float ngr_underwater_near_height(float3 ray_o, float3 ray_d, out float water_y)
{
    float near_d = max(g_frame.rr_params.z, 0.12);
    float cos_f = max(dot(ray_d, g_frame.cam_fwd.xyz), 0.15);
    float3 p_near = ray_o + ray_d * (near_d / cos_f);
    float2 probe_xz = ray_o.xz + (p_near.xz - ray_o.xz) * 4.5;
    float t = g_frame.water_params.w;
    float h = max(g_frame.water_params.x, 0.016);
    float wave_disp = (sin(probe_xz.x * 0.55 + t * 1.35) * 0.55 + cos(probe_xz.y * 0.68 - t * 1.15) * 0.45) * h * 0.22;
    float lens_wave = clamp(wave_disp, -0.045, 0.045)
        + sin(probe_xz.x * 3.8 + t * 1.9) * 0.0045
        + cos(probe_xz.y * 4.6 - t * 1.6) * 0.0032;
    water_y = g_frame.underwater_params.y + lens_wave;
    return p_near.y - water_y;
}

float3 ngr_water_underside_boost(float3 rd, float3 wn_u, float3 sun_irrad, float3 sky_amb)
{
    float3 sdir = ngr_safe_normalize(g_frame.sun_dir.xyz, float3(0.0, 1.0, 0.0));
    float3 crown_dir = ngr_safe_normalize(lerp(float3(0.0, 1.0, 0.0), sdir, 0.50), float3(0.0, 1.0, 0.0));
    float sun_view = saturate(dot(rd, crown_dir));
    float up_al = saturate(rd.y * 1.45);
    float wave_slope = saturate(length(wn_u.xz) * 3.4);
    float crest_lit = pow(saturate(dot(-wn_u, ngr_safe_normalize(sdir + float3(0.0, 0.65, 0.0), float3(0.0, 1.0, 0.0)))), 1.9);
    float ripple_hi = smoothstep(0.16, 0.80, wave_slope * (0.40 + 0.85 * crest_lit));
    float ripple_spark = pow(ripple_hi, 2.4);

    float3 light_ref = max(sun_irrad * 0.55 + sky_amb * 0.85, float3(0.5, 0.9, 1.1));
    float3 bright_aqua = float3(0.10, 0.78, 0.98) * light_ref;
    float3 white_cyan  = float3(0.85, 1.00, 1.00) * light_ref;
    float crown_env = smoothstep(0.18, 0.82, sun_view);

    float3 boost = bright_aqua * (ripple_hi * (0.28 + 1.10 * crown_env) + 0.14 * up_al * crown_env)
                 + white_cyan  * (ripple_spark * (0.35 + 1.85 * pow(sun_view, 2.2)));
    float breakthrough = pow(sun_view, 2.6) * (0.30 + 1.25 * ripple_hi + 0.95 * ripple_spark);
    boost += lerp(bright_aqua, white_cyan, pow(sun_view, 1.8) * 0.75) * (breakthrough * 0.75);
    return max(boost, float3(0.0, 0.0, 0.0));
}

NgrShading ngr_shading(inout NgrSurface sf, float min_roughness, bool apply_normal_map, float tex_lod)
{
    NgrMaterial m = g_materials[sf.material];
    bool furnace = (g_frame.counts.y & kNgrFlagFurnace) != 0u;
    const int proc_id = (sf.material == 0u && !furnace && (g_frame.env_ids.w & 1u) != 0u)
                            ? int(sf.proc_mat + 0.5)
                            : -1;

    // NOVA procedural Ocean / Water (MAT_WATER = 5): Vertex::color.r is the wave mask (NOT red albedo!).
    if (proc_id == 5)
    {
        float foam_k = 0.0;
        float crest_h = 0.25;
        float cam_dist = length(sf.position - g_frame.cam_pos.xyz);
        if (apply_normal_map)
        {
            float3 wn = ngr_water_wave_normal(sf.position, cam_dist, foam_k, crest_h);
            if (dot(wn, sf.ng) > 1.0e-3)
                sf.ns = wn;
        }
        float3 sigma_a, sigma_s;
        ngr_water_medium(sigma_a, sigma_s);
        float3 sigma_t = sigma_a + sigma_s;

        // Backlit emerald-turquoise subsurface scattering through actual elevated ocean wave crests
        // (calm indoor pools with wave_height < 6cm stay 100% free of unshadowed glow -> crisp refraction & reflections!)
        float3 sss = float3(0.0, 0.0, 0.0);
        const float wave_sss = smoothstep(0.06, 0.30, g_frame.water_params.x) * smoothstep(0.55, 0.95, crest_h);
        if (apply_normal_map && wave_sss > 1.0e-3 && g_frame.sun_dir.w > 0.0 && ngr_max3(g_frame.sun_radiance.rgb) > 0.0)
        {
            float3 wo_cam = ngr_safe_normalize(g_frame.cam_pos.xyz - sf.position, float3(0.0, 1.0, 0.0));
            float3 sun_d = ngr_safe_normalize(g_frame.sun_dir.xyz, float3(0.0, 1.0, 0.0));
            float sun_omega = kNgrTwoPi * max(g_frame.sun_dir.w, 0.0);
            float3 sun_irrad = g_frame.sun_radiance.rgb * sun_omega;
            float fwd = pow(saturate(dot(wo_cam, -sun_d)), 4.0) * saturate(sun_d.y * 3.5 + 0.12);
            float lean = saturate(dot(sf.ns, wo_cam) * 1.4 + 0.25) * (1.0 - saturate(sf.ns.y) * 0.55);
            float3 crest_tint = exp(-sigma_t * 1.55) * float3(0.18, 0.42, 0.46);
            sss = crest_tint * sun_irrad * (0.52 * wave_sss * (0.35 + 0.65 * fwd) * lean * (1.0 - foam_k));
        }

        NgrShading ws;
        // Clear physical water-air interface (underwater depth color comes from Beer-Lambert medium in ngr_trace_path!)
        ws.base_color = lerp(float3(0.97, 0.99, 1.0), float3(0.93, 0.96, 0.99), foam_k);
        ws.emission = sss;
        ws.metallic = 0.0;
        ws.roughness = clamp(max(lerp(0.014, 0.42, foam_k), min_roughness), 0.0, 1.0);
        ws.ior = 1.333;
        ws.transmission = lerp(0.97, 0.0, foam_k);
        ws.trans_fraction = ws.transmission;
        ws.bsdf = ngr_to_openpbr(ws.base_color, ws.metallic, ws.roughness, ws.ior, ws.transmission, 0.0);
        return ws;
    }

    // NOVA procedural Optical Glass (13), Clear Liquid (14), Frosted Ice (16)
    if (proc_id == 13 || proc_id == 14 || proc_id == 16)
    {
        NgrShading gs;
        gs.emission = float3(0.0, 0.0, 0.0);
        gs.metallic = 0.0;
        if (proc_id == 13)
        {
            gs.base_color = float3(0.96, 0.99, 1.0);
            gs.roughness = clamp(max(0.015, min_roughness), 0.0, 1.0);
            gs.ior = 1.52;
            gs.transmission = 0.96;
        }
        else if (proc_id == 14)
        {
            gs.base_color = max(sf.color, float3(0.18, 0.48, 0.56));
            gs.roughness = clamp(max(0.02, min_roughness), 0.0, 1.0);
            gs.ior = 1.333;
            gs.transmission = 0.94;
        }
        else
        {
            gs.base_color = float3(0.86, 0.95, 1.0);
            gs.roughness = clamp(max(0.14, min_roughness), 0.0, 1.0);
            gs.ior = 1.31;
            gs.transmission = 0.85;
        }
        gs.trans_fraction = gs.transmission;
        gs.bsdf = ngr_to_openpbr(gs.base_color, gs.metallic, gs.roughness, gs.ior, gs.transmission, 0.0);
        return gs;
    }

    float3 albedo_tex = float3(1.0, 1.0, 1.0);
    float met_tex = 1.0;
    float rgh_tex = 1.0;
    float3 emis_tex = float3(1.0, 1.0, 1.0);
    if (!furnace)
    {
        if (m.tex_ids.x > 0u)
            albedo_tex = g_bindless[NonUniformResourceIndex(m.tex_ids.x)].SampleLevel(sf.uv, tex_lod).rgb;
        if (m.tex_ids.z > 0u)
        {
            float4 mr = g_bindless[NonUniformResourceIndex(m.tex_ids.z)].SampleLevel(sf.uv, tex_lod);
            rgh_tex = mr.g;
            met_tex = mr.b;
        }
        if (m.tex_ids.w > 0u)
            emis_tex = g_bindless[NonUniformResourceIndex(m.tex_ids.w)].SampleLevel(sf.uv, tex_lod).rgb;
        if (apply_normal_map && m.tex_ids.y > 0u && sf.has_tangent && m.ior_trans_coat.w > 1.0e-4)
        {
            float3 tn_s = g_bindless[NonUniformResourceIndex(m.tex_ids.y)].SampleLevel(sf.uv, tex_lod).xyz;
            float2 raw_xy = tn_s.xy * 2.0 - 1.0;
            float3 tn;
            tn.xy = raw_xy * m.ior_trans_coat.w;
            // Dual BC5_UNORM (Z reconstructed) + RGBA8 normal map support matching NOVA WorldRenderer.
            tn.z = (tn_s.z < 0.05) ? sqrt(saturate(1.0 - dot(raw_xy, raw_xy))) : max(tn_s.z * 2.0 - 1.0, 1.0e-3);
            float3 b = cross(sf.ns, sf.tangent) * sf.tangent_sign;
            float3 perturbed = ngr_safe_normalize(sf.tangent * tn.x + b * tn.y + sf.ns * max(tn.z, 1.0e-3), sf.ns);
            if (dot(perturbed, sf.ng) > 1.0e-3)
                sf.ns = perturbed;
        }
    }

    NgrShading s;
    s.base_color = furnace ? float3(1.0, 1.0, 1.0) : saturate(m.base_color_metallic.rgb * albedo_tex * sf.color);
    s.emission = furnace ? float3(0.0, 0.0, 0.0) : max(m.emission_roughness.rgb * emis_tex, float3(0.0, 0.0, 0.0));
    s.metallic = saturate(m.base_color_metallic.a * met_tex);
    s.roughness = clamp(max(m.emission_roughness.a * rgh_tex, min_roughness), 0.0, 1.0);
    if (proc_id == 11)
    {
        s.metallic = 0.92;
        s.roughness = clamp(max(0.22, min_roughness), 0.0, 1.0);
    }
    else if (proc_id == 8)
    {
        s.emission = max(s.emission, sf.color * 4.0);
    }
    s.ior = max(m.ior_trans_coat.x, 1.0);
    s.transmission = saturate(m.ior_trans_coat.y);
    s.trans_fraction = (1.0 - s.metallic) * s.transmission;
    s.bsdf = ngr_to_openpbr(s.base_color, s.metallic, s.roughness, s.ior, s.transmission, saturate(m.ior_trans_coat.z),
                            clamp(max(m.alpha_coat.z, min_roughness), 0.0, 1.0),
                            s.base_color);  // glTF KHR_materials_transmission: base colour tints transmitted light
    return s;
}

// Normalisation used by the real-time filter only. It is divided out and multiplied back at the SAME
// pixel, so it cannot change energy; it is the physical diffuse albedo plus the specular F0 (plus the
// transmission tint), hence never a constant 1 on rough metals.
float3 ngr_demodulation_albedo(NgrShading s)
{
    float f0 = (s.ior - 1.0) / (s.ior + 1.0);
    f0 *= f0;
    float3 diffuse = s.base_color * ((1.0 - s.metallic) * (1.0 - s.transmission));
    float3 specular = lerp(float3(f0, f0, f0), s.base_color, s.metallic);
    return diffuse + specular + s.base_color * s.trans_fraction;
}

// ----------------------------------------------------------------------------------------------- rays
struct NgrHit
{
    bool valid;
    float t;
    uint instance;
    uint primitive;
    float2 bary;
};

// Alpha test for a candidate on a non-opaque (kNgrInstAlphaTest) instance: glTF MASK,
// alpha = base_color_factor.a * albedo_texture.a, kept when alpha >= cutoff (WorldRenderer rule).
// Only the UVs are interpolated; the texture is read at its top mip so thin leaves and fences stay crisp.
bool ngr_alpha_passes(uint instance_id, uint primitive, float2 bary)
{
    NgrInstance inst = g_instances[instance_id];
    if ((inst.flags & kNgrInstAlphaTest) == 0u)
        return true;
    NgrMaterial m = g_materials[inst.material];
    float cutoff = m.alpha_coat.x;
    if (!(cutoff > 0.0))
        return true;
    float alpha = m.alpha_coat.y;
    uint tex = asuint(m.alpha_coat.w);
    if (tex > 0u)
    {
        Ptr<uint> ip = Ptr<uint>(inst.indices);
        Ptr<float> vp = Ptr<float>(inst.vertices);
        uint i0 = ip[primitive * 3u + 0u] * 16u;
        uint i1 = ip[primitive * 3u + 1u] * 16u;
        uint i2 = ip[primitive * 3u + 2u] * 16u;
        float w0 = 1.0 - bary.x - bary.y;
        float2 uv = float2(vp[i0 + 10u], vp[i0 + 11u]) * w0 + float2(vp[i1 + 10u], vp[i1 + 11u]) * bary.x +
                    float2(vp[i2 + 10u], vp[i2 + 11u]) * bary.y;
        uv = ngr_transform_uv(uv, inst.uv_rotation, inst.uv_xform);
        alpha *= g_bindless[NonUniformResourceIndex(tex)].SampleLevel(uv, 0.0).a;
    }
    return alpha >= cutoff;
}

// Drives a RayQuery to completion, committing non-opaque candidates that pass the alpha test.
// Opaque instances (everything without kNgrInstAlphaTest) never produce candidates, so a scene
// without cutout materials traverses exactly as before.
#define NGR_RESOLVE_CANDIDATES(q)                                                                       \
    while (q.Proceed())                                                                                \
    {                                                                                                  \
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&                                      \
            ngr_alpha_passes(q.CandidateInstanceID(), q.CandidatePrimitiveIndex(),                     \
                             q.CandidateTriangleBarycentrics()))                                       \
            q.CommitNonOpaqueTriangleHit();                                                            \
    }

NgrHit ngr_closest_hit(float3 origin, float3 direction, float t_min, float t_max)
{
    NgrHit h;
    h.valid = false;
    h.t = t_max;
    h.instance = 0u;
    h.primitive = 0u;
    h.bary = float2(0.0, 0.0);
    if ((g_frame.counts.y & kNgrFlagScene) == 0u)
        return h;

    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = t_min;
    ray.TMax = t_max;

    RayQuery<RAY_FLAG_NONE> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_NONE, 0xFFu, ray);
    NGR_RESOLVE_CANDIDATES(q)
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        h.valid = true;
        h.t = q.CommittedRayT();
        h.instance = q.CommittedInstanceID();
        h.primitive = q.CommittedPrimitiveIndex();
        h.bary = q.CommittedTriangleBarycentrics();
    }
    return h;
}

// Straight-line transmittance between a point and an emitter, valid at EVERY path depth.
//   * No transmissive instance in the scene: one any-hit style query
//     (ACCEPT_FIRST_HIT_AND_END_SEARCH | FORCE_OPAQUE), the fastest traversal the hardware offers.
//   * Otherwise: walk the closest hits; an opaque instance blocks, a dielectric interface attenuates by
//     trans_fraction * (1 - Fresnel) * sqrt(tint) (two interfaces of a closed object tint once).
// Light sampling and BSDF sampling both evaluate this same function (see ngr_trace_path).
float3 ngr_transmittance(float3 origin, float3 direction, float t_max)
{
    float3 tr = float3(1.0, 1.0, 1.0);
    uint flags = g_frame.counts.y;
    if ((flags & kNgrFlagScene) == 0u)
        return tr;

    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = t_max;

    if ((flags & kNgrFlagDielectric) == 0u)
    {
        RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
        q.TraceRayInline(g_tlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFFu, ray);
        NGR_RESOLVE_CANDIDATES(q)
        return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? float3(0.0, 0.0, 0.0) : tr;
    }

    float step = ngr_ray_epsilon(origin);
    float vol_t0 = -1.0;                         // where the shadow ray entered an absorbing body
    float3 vol_sigma = float3(0.0, 0.0, 0.0);
    for (uint i = 0u; i < kNgrShadowGuard; ++i)
    {
        RayQuery<RAY_FLAG_NONE> q;
        q.TraceRayInline(g_tlas, RAY_FLAG_NONE, 0xFFu, ray);
        NGR_RESOLVE_CANDIDATES(q)
        if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
            return tr;

        uint instance_id = q.CommittedInstanceID();
        if ((g_instances[instance_id].flags & kNgrInstTransmissive) == 0u)
            return float3(0.0, 0.0, 0.0);

        NgrSurface sf = ngr_surface(instance_id, q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(), -direction);
        NgrShading sh = ngr_shading(sf, 0.0, false, 2.0);
        if (!(sh.trans_fraction > 0.0))
            return float3(0.0, 0.0, 0.0);
        float fresnel = ngr_fresnel_dielectric(abs(dot(sf.ng, direction)), sh.ior);
        tr *= sqrt(sh.base_color) * (sh.trans_fraction * (1.0 - fresnel));
        float t = q.CommittedRayT();
        {
            float4 vol = g_materials[sf.material].volume;
            if (vol.w < 0.5 && ngr_max3(vol.rgb) > 0.0)
            {
                if (dot(sf.ng, direction) < 0.0)
                {
                    vol_t0 = t;
                    vol_sigma = vol.rgb;
                }
                else if (vol_t0 >= 0.0)
                {
                    tr *= exp(-vol_sigma * (t - vol_t0));
                    vol_t0 = -1.0;
                }
            }
        }
        if (!(ngr_max3(tr) > 0.0))
            return float3(0.0, 0.0, 0.0);

        ray.TMin = t + max(step, t * 1.0e-5);
        if (ray.TMin >= ray.TMax)
            return tr;
    }
    return float3(0.0, 0.0, 0.0);
}

// ------------------------------------------------------------------------------------- environment
float ngr_hg_phase(float cos_t, float g)
{
    float g2 = g * g;
    return (1.0 - g2) / max(4.0 * kNgrPi * pow(max(1.0 + g2 - 2.0 * g * cos_t, 1e-4), 1.5), 1e-4);
}

// True Trilinear 128x128x64 3D Perlin-Worley Volume lookup (matching NOVA WorldRenderer's 8x8 atlas)
float4 ngr_sample_cloud_vol3d(uint vol_id, float3 uvw)
{
    const float2 uv = frac(uvw.xz) * (127.0 / 128.0) + (0.5 / 128.0);
    const float zf = frac(uvw.y) * 64.0;
    const uint z0 = uint(floor(zf)) & 63u;
    const uint z1 = (z0 + 1u) & 63u;
    const float fz = frac(zf);
    const float2 uv0 = (float2(float(z0 & 7u), float(z0 >> 3u)) + uv) * (1.0 / 8.0);
    const float2 uv1 = (float2(float(z1 & 7u), float(z1 >> 3u)) + uv) * (1.0 / 8.0);
    return lerp(g_bindless[NonUniformResourceIndex(vol_id)].SampleLevel(uv0, 0.0),
                g_bindless[NonUniformResourceIndex(vol_id)].SampleLevel(uv1, 0.0), fz);
}

float ngr_cloud_density(uint vol_id, uint det_id, float3 p, float h_norm, float coverage, float size_v, float spread_v, float dens_v, bool detailed)
{
    const float3 wind = float3(g_frame.water_params.w * 22.0, 0.0, g_frame.water_params.w * 11.0);
    const float3 q = (p + wind) * (0.000115 / max(size_v, 0.35));
    const float2 w_uv = q.xz * (0.48 * spread_v) + float2(0.18, -0.11);
    const float4 w0 = g_bindless[NonUniformResourceIndex(det_id)].SampleLevel(w_uv, 0.0);
    const float2 w_uv2 = float2(w_uv.x * 0.7986 - w_uv.y * 0.6018, w_uv.x * 0.6018 + w_uv.y * 0.7986) * 1.31 + float2(0.27, -0.39);
    const float4 w1 = g_bindless[NonUniformResourceIndex(det_id)].SampleLevel(w_uv2, 0.0);
    const float wx = lerp(w0.r, w1.r, 0.45);

    const float cov = saturate((wx + coverage - 0.72) * 1.85);
    if (cov <= 0.005)
        return 0.0;
    const float h_prof = smoothstep(0.0, 0.16, h_norm) * (1.0 - smoothstep(0.55 + 0.32 * w0.g, 1.0, h_norm));
    if (h_prof <= 0.005)
        return 0.0;

    const float4 vol = ngr_sample_cloud_vol3d(vol_id, float3(q.x * 2.2, h_norm * 0.92, q.z * 2.2));
    float base_shape = vol.r * 0.65 + vol.g * 0.35;
    float d = saturate((base_shape * h_prof * cov - 0.14) * 3.1);
    if (detailed && d > 0.004)
    {
        const float4 det = ngr_sample_cloud_vol3d(vol_id, float3(q.x * 8.5, h_norm * 2.4, q.z * 8.5));
        float erode = (1.0 - (det.b * 0.6 + det.a * 0.4)) * 0.28 * (1.0 - d * 0.55);
        d = saturate((d - erode) / max(1.0 - erode, 0.15));
    }
    return d * dens_v * 0.00145;
}

float3 ngr_sky(float3 d, bool high_quality)
{
    if ((g_frame.counts.y & kNgrFlagFurnace) != 0u)
        return float3(1.0, 1.0, 1.0);
    if (g_frame.env_ids.x > 0u && g_frame.params.z > 0.0)
    {
        float phi = atan2(d.z, d.x) + g_frame.params.w;
        float u = frac(phi / kNgrTwoPi + 0.5);
        float v = acos(clamp(d.y, -1.0, 1.0)) / kNgrPi;
        return max(g_bindless[NonUniformResourceIndex(g_frame.env_ids.x)].SampleLevel(float2(u, v), 0.0).rgb, float3(0.0, 0.0, 0.0)) * g_frame.params.z;
    }

    float3 sky;
    if (d.y >= 0.0)
    {
        const float air_k = clamp(g_frame.atmo_params.x > 0.01 ? g_frame.atmo_params.x : 1.0, 0.2, 2.5);
        const float dust_k = clamp(g_frame.atmo_params.y > 0.001 ? g_frame.atmo_params.y : 0.8, 0.02, 2.5);
        float t_zen = pow(saturate(d.y), lerp(0.62, 0.42, saturate(air_k * 0.5)));
        sky = lerp(g_frame.sky_horizon.rgb, g_frame.sky_zenith.rgb, t_zen);
        // Physical forward Mie solar aureole & horizon glow (when sun is active)
        if (g_frame.sun_dir.w > 0.0 && ngr_max3(g_frame.sun_radiance.rgb) > 0.0)
        {
            const float cos_s = dot(d, g_frame.sun_dir.xyz);
            const float3 sun_irrad = g_frame.sun_radiance.rgb * g_frame.sun_radiance.w;
            const float mie_halo = ngr_hg_phase(cos_s, 0.76) * 0.28 + ngr_hg_phase(cos_s, 0.94) * 0.045;
            const float horizon_scatter = exp(-max(d.y, 0.0) * 5.0);
            sky += sun_irrad * (mie_halo * dust_k * (0.35 + 0.65 * horizon_scatter));
        }
    }
    else
    {
        sky = lerp(g_frame.sky_horizon.rgb, g_frame.sky_ground.rgb, saturate(-d.y * 4.0));
    }

    // 3D Volumetric Raymarched Clouds (shares WorldRenderer's 3D Perlin-Worley + Weather LUTs at 0 MB extra VRAM!)
    const float cov = g_frame.atmo_params.w;
    const uint vol_id = g_frame.env_ids.y;
    const uint det_id = g_frame.env_ids.z;
    if (d.y > 0.018 && cov > 0.015 && vol_id > 0u && det_id > 0u)
    {
        const float R = 6371000.0;
        const float sz = clamp(g_frame.cloud_params.x > 0.01 ? g_frame.cloud_params.x : 1.0, 0.35, 3.0);
        const float spr = clamp(g_frame.cloud_params.y > 0.01 ? g_frame.cloud_params.y : 1.0, 0.25, 2.5);
        const float h_bot = clamp(g_frame.cloud_params.z > 0.01 ? g_frame.cloud_params.z : 1.8, 1.0, 6.5) * 1000.0;
        const float h_thick = lerp(1200.0, 2600.0, saturate((sz - 0.35) / 2.65));
        const float h_top = h_bot + h_thick;
        const float dens_v = clamp(g_frame.cloud_params.w > 0.01 ? g_frame.cloud_params.w : 1.0, 0.3, 2.5);

        const float b = R * d.y;
        const float t0 = -b + sqrt(b * b + 2.0 * R * h_bot + h_bot * h_bot);
        const float t1 = min(-b + sqrt(b * b + 2.0 * R * h_top + h_top * h_top), 78000.0);
        if (t1 > t0 + 10.0)
        {
            const uint steps = high_quality ? 16u : 5u;
            const float dt = (t1 - t0) / float(steps);
            const float cos_s = dot(d, g_frame.sun_dir.xyz);
            const float phase = lerp(ngr_hg_phase(cos_s, 0.72), ngr_hg_phase(cos_s, -0.25), 0.28) * 3.8;
            const float3 sun_col = (g_frame.sun_dir.w > 0.0)
                ? (g_frame.sun_radiance.rgb * g_frame.sun_radiance.w * 2.2)
                : float3(0.0, 0.0, 0.0);
            const float3 amb_top = g_frame.sky_zenith.rgb * 0.95 + g_frame.sky_horizon.rgb * 0.55;
            const float3 amb_bot = g_frame.sky_horizon.rgb * 0.42 + g_frame.sky_ground.rgb * 0.22;

            float3 cloud_col = float3(0.0, 0.0, 0.0);
            float trans = 1.0;
            // Deterministic blue-noise-like jitter from ray direction to eliminate banding
            float j = frac(sin(dot(d.xz, float2(12.9898, 78.233))) * 43758.5453);
            for (uint i = 0u; i < steps; ++i)
            {
                const float t = t0 + (float(i) + j) * dt;
                const float3 p = g_frame.cam_pos.xyz + d * t;
                const float h_norm = saturate((length(float3(p.x, R + max(p.y, 0.0), p.z)) - R - h_bot) / h_thick);
                const float sigma = ngr_cloud_density(vol_id, det_id, p, h_norm, cov, sz, spr, dens_v, high_quality);
                if (sigma > 1.0e-5)
                {
                    // 2-step sun light marching (Beer-Powder silver lining)
                    float od = 0.0;
                    if (g_frame.sun_dir.y > -0.05)
                    {
                        float3 p1 = p + g_frame.sun_dir.xyz * 220.0;
                        float h1 = saturate(h_norm + g_frame.sun_dir.y * (220.0 / h_thick));
                        od += ngr_cloud_density(vol_id, det_id, p1, h1, cov, sz, spr, dens_v, false) * 240.0;
                        if (high_quality)
                        {
                            float3 p2 = p + g_frame.sun_dir.xyz * 680.0;
                            float h2 = saturate(h_norm + g_frame.sun_dir.y * (680.0 / h_thick));
                            od += ngr_cloud_density(vol_id, det_id, p2, h2, cov, sz, spr, dens_v, false) * 520.0;
                        }
                    }
                    const float beer = exp(-od * 1.15);
                    const float powder = 1.0 - 0.55 * exp(-od * 2.2);
                    const float3 direct_l = sun_col * (beer * powder * phase + exp(-od * 0.25) * 0.14);
                    const float3 amb_l = lerp(amb_bot, amb_top, smoothstep(0.05, 0.85, h_norm));
                    const float step_tr = exp(-sigma * dt);
                    cloud_col += trans * (1.0 - step_tr) * (direct_l + amb_l);
                    trans *= step_tr;
                    if (trans < 0.02)
                    {
                        trans = 0.0;
                        break;
                    }
                }
            }
            const float horizon_fade = smoothstep(0.018, 0.12, d.y) * exp(-t0 * 0.000012);
            sky = lerp(sky, cloud_col + sky * trans, horizon_fade);
        }
    }
    return sky;
}

// Inside the sun disc? Uses sin^2 from the cross product: accurate for a 0.27 degree half-angle,
// where 1 - cos(theta) is at the edge of float precision.
bool ngr_in_sun(float3 d)
{
    float3 c = cross(d, g_frame.sun_dir.xyz);
    return dot(d, g_frame.sun_dir.xyz) > 0.0 && dot(c, c) <= g_frame.sun_radiance.w;
}

float ngr_sun_pdf() { return 1.0 / (kNgrTwoPi * g_frame.sun_dir.w); }

// Uniform direction inside the sun cone (pdf = ngr_sun_pdf()).
float3 ngr_sample_sun(float2 u)
{
    float one_minus_cos = u.x * g_frame.sun_dir.w;
    float cos_t = 1.0 - one_minus_cos;
    float sin_t = sqrt(max(one_minus_cos * (1.0 + cos_t), 0.0));
    float phi = kNgrTwoPi * u.y;
    float3 t;
    float3 b;
    ngr_basis(g_frame.sun_dir.xyz, t, b);
    return ngr_safe_normalize(g_frame.sun_dir.xyz * cos_t + (t * cos(phi) + b * sin(phi)) * sin_t, g_frame.sun_dir.xyz);
}

// -------------------------------------------------------------------------------------------- lights
uint ngr_light_type(NgrLight l) { return uint(l.position_type.w + 0.5); }

float ngr_rect_area(NgrLight l) { return 4.0 * length(cross(l.axis_u.xyz, l.axis_v.xyz)); }

// Selection weight of a light as seen from x. It depends on x only, so the selection probability can
// be re-evaluated exactly when BSDF sampling hits the same light (exact mixture pdf on both sides).
// It is > 0 wherever the light can contribute.
float ngr_light_range_window(float d2, float range)
{
    if (!(range > 0.0))
        return 1.0;
    float r2 = range * range;
    if (d2 >= r2)
        return 0.0;
    float q = d2 / r2;
    float w = saturate(1.0 - q * q);
    return w * w;
}

float ngr_light_importance(NgrLight l, float3 x)
{
    float3 d = l.position_type.xyz - x;
    float d2 = dot(d, d);
    float e = ngr_max3(l.emission.rgb);
    if (ngr_light_type(l) == kNgrLightRect)
    {
        float area = ngr_rect_area(l);
        return e * area / max(d2, max(area, 1.0e-8));
    }
    float win = ngr_light_range_window(d2, l.emission.w);
    if (!(win > 0.0))
        return 0.0;
    return (e * win) / max(d2, 1.0e-8);
}

float ngr_light_select_pdf(uint index, float3 x)
{
    float total = 0.0;
    float own = 0.0;
    uint n = g_frame.counts.x;
    for (uint i = 0u; i < n; ++i)
    {
        float w = ngr_light_importance(g_lights[i], x);
        total += w;
        if (i == index)
            own = w;
    }
    return total > 0.0 ? own / total : 0.0;
}

struct NgrLightSample
{
    float3 wi;        // unit direction from the shaded point to the light
    float dist;
    float3 emitted;   // radiance (area light) or intensity / d^2 (delta light)
    float pdf;        // solid-angle pdf of the direction given the light (area light), 1 for delta
    bool delta;
    bool valid;
};

NgrLightSample ngr_sample_light(NgrLight l, float3 x, float2 u)
{
    NgrLightSample s;
    s.wi = float3(0.0, 1.0, 0.0);
    s.dist = 0.0;
    s.emitted = float3(0.0, 0.0, 0.0);
    s.pdf = 1.0;
    s.delta = true;
    s.valid = false;

    uint type = ngr_light_type(l);
    if (type == kNgrLightRect)
    {
        float3 n = cross(l.axis_u.xyz, l.axis_v.xyz);
        float half_area = length(n);
        if (!(half_area > 1.0e-12))
            return s;
        n /= half_area;
        float3 y = l.position_type.xyz + l.axis_u.xyz * (2.0 * u.x - 1.0) + l.axis_v.xyz * (2.0 * u.y - 1.0);
        float3 d = y - x;
        float d2 = dot(d, d);
        if (!(d2 > 1.0e-12))
            return s;
        s.dist = sqrt(d2);
        s.wi = d / s.dist;
        float cos_l = -dot(n, s.wi);
        if (!(cos_l > 1.0e-6))
            return s;  // one-sided emitter
        s.emitted = l.emission.rgb;
        s.pdf = d2 / (4.0 * half_area * cos_l);
        s.delta = false;
        s.valid = true;
        return s;
    }

    float3 d = l.position_type.xyz - x;
    float d2 = dot(d, d);
    if (!(d2 > 1.0e-12))
        return s;
    float win = ngr_light_range_window(d2, l.emission.w);
    if (!(win > 0.0))
        return s;
    s.dist = sqrt(d2);
    s.wi = d / s.dist;
    float cone = 1.0;
    if (type == kNgrLightSpot)
    {
        float c = dot(-s.wi, l.axis_u.xyz);
        cone = smoothstep(l.axis_u.w, max(l.axis_v.w, l.axis_u.w + 1.0e-4), c);
    }
    s.emitted = l.emission.rgb * (cone * win / d2);
    s.valid = cone > 0.0;
    return s;
}

// Front-side hit of a rect light strictly before t_max.
bool ngr_rect_hit(NgrLight l, float3 origin, float3 direction, float t_max, out float t, out float cos_l)
{
    t = 0.0;
    cos_l = 0.0;
    float3 n = cross(l.axis_u.xyz, l.axis_v.xyz);
    float half_area = length(n);
    if (!(half_area > 1.0e-12))
        return false;
    n /= half_area;
    float denom = dot(n, direction);
    if (!(denom < -1.0e-6))
        return false;
    float th = dot(n, l.position_type.xyz - origin) / denom;
    if (!(th > 0.0) || !(th < t_max))
        return false;
    float3 q = origin + direction * th - l.position_type.xyz;
    float a = dot(q, l.axis_u.xyz) / max(dot(l.axis_u.xyz, l.axis_u.xyz), 1.0e-20);
    float b = dot(q, l.axis_v.xyz) / max(dot(l.axis_v.xyz, l.axis_v.xyz), 1.0e-20);
    if (abs(a) > 1.0 || abs(b) > 1.0)
        return false;
    t = th;
    cos_l = -denom;
    return true;
}

// ----------------------------------------------------------------------------------------------- MIS
// Weight of a sun / rect-light hit reached by BSDF sampling.
float ngr_emit_weight(uint emit_mode, float pdf_bsdf, float pdf_light)
{
    if (emit_mode == kNgrEmitFull)
        return 1.0;
    if (emit_mode == kNgrEmitNone)
        return 0.0;
    uint flags = g_frame.counts.y;
    if ((flags & kNgrFlagNeeOnly) != 0u)
        return 0.0;
    if ((flags & kNgrFlagBsdfOnly) != 0u)
        return 1.0;
    return ngr_power_heuristic(pdf_bsdf, pdf_light);
}

// Weight of the same transport reached by light sampling (area lights and the sun only).
float ngr_nee_weight(float pdf_light, float pdf_bsdf)
{
    uint flags = g_frame.counts.y;
    if ((flags & kNgrFlagNeeOnly) != 0u)
        return 1.0;
    if ((flags & kNgrFlagBsdfOnly) != 0u)
        return 0.0;
    return ngr_power_heuristic(pdf_light, pdf_bsdf);
}

// Rect lights are analytic (not in the TLAS): add those the ray passes before t_max.
float3 ngr_rect_emission(float3 origin, float3 direction, float t_max, uint emit_mode, float prev_pdf, float3 prev_pos)
{
    float3 sum = float3(0.0, 0.0, 0.0);
    if (emit_mode == kNgrEmitNone || (g_frame.counts.y & kNgrFlagFurnace) != 0u)
        return sum;
    uint n = g_frame.counts.x;
    for (uint i = 0u; i < n; ++i)
    {
        NgrLight l = g_lights[i];
        if (ngr_light_type(l) != kNgrLightRect)
            continue;
        float t;
        float cos_l;
        if (!ngr_rect_hit(l, origin, direction, t_max, t, cos_l))
            continue;
        float w = 1.0;
        if (emit_mode == kNgrEmitMis)
        {
            float pdf_light = t * t / max(ngr_rect_area(l) * cos_l, 1.0e-20) * ngr_light_select_pdf(i, prev_pos);
            w = ngr_emit_weight(emit_mode, prev_pdf, pdf_light);
        }
        sum += l.emission.rgb * w;
    }
    return sum;
}

// BSDF-sampling half of the direct-light estimator when the sampled ray's first hit (at t_hit) is a
// dielectric. Light sampling at the previous vertex reaches the sun and rect lights behind that
// surface through ngr_transmittance, so the BSDF sample must evaluate the very same integrand:
// emitter radiance along the straight line times the straight-line transmittance, MIS-weighted.
// The extra walk is traced only when the direction actually points at an emitter.
float3 ngr_emission_behind_dielectric(float3 origin, float3 direction, float t_hit, float prev_pdf, float3 prev_pos,
                                      bool sun_on, uint light_count)
{
    float3 sum = float3(0.0, 0.0, 0.0);
    if (sun_on && ngr_in_sun(direction))
    {
        float w = ngr_emit_weight(kNgrEmitMis, prev_pdf, ngr_sun_pdf());
        if (w > 0.0)
            sum += g_frame.sun_radiance.rgb * w * ngr_transmittance(origin, direction, kNgrFar);
    }
    for (uint i = 0u; i < light_count; ++i)
    {
        NgrLight l = g_lights[i];
        if (ngr_light_type(l) != kNgrLightRect)
            continue;
        float t;
        float cos_l;
        if (!ngr_rect_hit(l, origin, direction, kNgrFar, t, cos_l))
            continue;
        if (!(t > t_hit))
            continue;  // in front of the surface: ngr_rect_emission already added it
        float pdf_light = t * t / max(ngr_rect_area(l) * cos_l, 1.0e-20) * ngr_light_select_pdf(i, prev_pos);
        float w = ngr_emit_weight(kNgrEmitMis, prev_pdf, pdf_light);
        if (w > 0.0)
            sum += l.emission.rgb * w * ngr_transmittance(origin, direction, t * (1.0 - 1.0e-4));
    }
    return sum;
}

// --------------------------------------------------------------------------------------- integrator
struct NgrPrimary
{
    bool hit;
    bool selected;         // true if the primary hit instance is selected in NOVA Studio
    float3 guide_normal;   // SVGF guide normal (blended smooth + bump to suppress bump sparkles)
    float3 rr_normal;      // DLSS-RR full perturbed shading normal facing the camera
    float roughness;       // primary hit roughness for DLSS-RR normals.w
    float view_depth;
    float id;              // instance index + 1
    float3 albedo;         // SVGF demodulation albedo
    float3 diffuse_albedo; // DLSS-RR diffuse albedo guide
    float3 specular_albedo;// DLSS-RR specular albedo guide
    float3 prev_position;
    float focus_w;         // Smart Volume PT priority weight [0..1]
    float focus_ring;      // Optional 3D holographic boundary ring preview intensity [0..1]
};

NgrPrimary ngr_primary_default()
{
    NgrPrimary p;
    p.hit = false;
    p.selected = false;
    p.guide_normal = float3(0.0, 0.0, 1.0);
    p.rr_normal = float3(0.0, 0.0, 1.0);
    p.roughness = 1.0;
    p.view_depth = -1.0;
    p.id = 0.0;
    p.albedo = float3(1.0, 1.0, 1.0);
    p.diffuse_albedo = float3(0.0, 0.0, 0.0);
    p.specular_albedo = float3(0.0, 0.0, 0.0);
    p.prev_position = float3(0.0, 0.0, 0.0);
    p.focus_w = 1.0;
    p.focus_ring = 0.0;
    return p;
}

// NOVA Smart Focus / Posing Volume PT: evaluates smooth 3D priority weight [0..1] for any world point.
// Inside radius R (default 10m) & cone angle (default 120 deg): weight = 1.0 (full multi-bounce PT).
// Outside: smoothly collapses bounce/light budget for huge GPU savings with zero hard seam!
float ngr_focus_weight(float3 world_pos, out float edge_ring)
{
    edge_ring = 0.0;
    const uint eflags = g_frame.env_ids.w;
    if ((eflags & 2u) == 0u || g_frame.focus_pos_rad.w <= 0.01)
        return 1.0;

    const bool actor_mode = (eflags & 4u) != 0u;
    const float R = max(g_frame.focus_pos_rad.w, 1.0);
    const float3 to_pt = world_pos - g_frame.focus_pos_rad.xyz;
    const float dist = length(to_pt);
    // Wide silky radial feather across [0.72*R .. 1.32*R] so stochastic GI crossfade has zero visible seam
    const float w_rad = 1.0 - smoothstep(R * 0.72, R * 1.32, dist);

    // Cone check: in Camera Cone mode measured from cam_pos along cam_fwd; in Selected Actor mode
    // a 360-deg sphere if cos_half <= -0.98, else directional cone from camera!
    float w_ang = 1.0;
    float ang_edge = 0.0;
    const float cos_half = g_frame.focus_dir_cfg.w;
    if (cos_half > -0.98)
    {
        float3 cone_vec = actor_mode ? (world_pos - g_frame.cam_pos.xyz) : to_pt;
        float clen = length(cone_vec);
        if (clen > 0.25)
        {
            float c = dot(cone_vec / clen, g_frame.focus_dir_cfg.xyz);
            w_ang = smoothstep(cos_half - 0.18, cos_half + 0.04, c);
            if ((eflags & 16u) != 0u && dist <= R * 1.04)
            {
                ang_edge = (1.0 - smoothstep(0.0, 0.018, abs(c - cos_half))) * smoothstep(0.3, 1.2, clen);
            }
        }
    }

    if ((eflags & 16u) != 0u)
    {
        float band = max(R * 0.022, 0.08);
        float rad_edge = (1.0 - smoothstep(0.0, band, abs(dist - R))) * smoothstep(0.05, 0.45, w_ang);
        edge_ring = saturate(max(rad_edge, ang_edge * 0.75));
    }

    return actor_mode ? (w_rad * lerp(0.55, 1.0, w_ang)) : (w_rad * w_ang);
}

// Physically-calibrated zero-ray far-field indirect GI + reflection fill for pixels outside Smart Volume PT.
// Matches cosine-weighted sky + volumetric clouds + sunlit ground/wall bounce so shadows stay warm/natural
// with zero blue shift and zero seam against multi-bounce PT!
float3 ngr_far_indirect(NgrShading sh, float3 ns_view, float3 wo, bool sun_on)
{
    const float3 sun_irrad = sun_on ? (g_frame.sun_radiance.rgb * g_frame.sun_radiance.w) : float3(0.0, 0.0, 0.0);
    const float sun_elev = saturate(g_frame.sun_dir.y);
    const float up_w = saturate(ns_view.y * 0.5 + 0.5);

    float3 sky_hemi;
    if (g_frame.env_ids.x > 0u && g_frame.params.z > 0.0)
    {
        float3 d_mid = ngr_safe_normalize(float3(ns_view.x * 0.65, max(ns_view.y * 0.45 + 0.35, 0.25), ns_view.z * 0.65), float3(0.0, 1.0, 0.0));
        sky_hemi = ngr_sky(d_mid, false);
    }
    else
    {
        // Cosine-weighted hemisphere integral is horizon/mid-sky dominated (~35 deg elevation), NOT deep zenith blue!
        const float cov = saturate(g_frame.atmo_params.w);
        const float3 sky_mid = lerp(g_frame.sky_horizon.rgb, g_frame.sky_zenith.rgb, 0.26);
        const float3 mie_warm = sun_irrad * (0.085 + 0.095 * sun_elev);
        const float3 cloud_fill = (sun_irrad * (0.14 + 0.16 * sun_elev) + g_frame.sky_horizon.rgb * 0.55);
        sky_hemi = lerp(sky_mid + mie_warm, sky_mid * 0.45 + cloud_fill, cov * 0.70);
    }

    // Multi-bounce sunlit environment bounce (terrain & walls bouncing warm sunlight back into shadowed areas)
    const float3 env_bounce = sun_irrad * (max(sun_elev, 0.12) * 0.23) *
                              lerp(float3(0.78, 0.76, 0.73), g_frame.sky_horizon.rgb + float3(0.24, 0.22, 0.20), 0.30);
    const float3 ground_fill = g_frame.sky_ground.rgb * 0.55 + env_bounce * 0.85;
    const float3 hemi_irrad = lerp(ground_fill, sky_hemi * 0.78 + env_bounce * 0.60, up_w);

    const float3 diff_alb = sh.base_color * ((1.0 - sh.metallic) * (1.0 - sh.transmission));
    float3 out_rad = diff_alb * hemi_irrad;

    // Cheap analytical sky reflection for smooth / metallic distant surfaces (no ray trace!)
    const float smooth_k = 1.0 - saturate(sh.roughness);
    if (smooth_k > 0.15 || sh.metallic > 0.2)
    {
        float ndv = saturate(dot(ns_view, wo));
        float f0_s = (sh.ior - 1.0) / (sh.ior + 1.0);
        f0_s *= f0_s;
        float3 f0 = lerp(float3(f0_s, f0_s, f0_s), sh.base_color, sh.metallic);
        float3 fresnel = f0 + (1.0 - f0) * pow(1.0 - ndv, 5.0);
        float3 refl_d = reflect(-wo, ns_view);
        float3 refl_env = (g_frame.env_ids.x > 0u && g_frame.params.z > 0.0)
                              ? ngr_sky(float3(refl_d.x, max(refl_d.y, 0.04), refl_d.z), false)
                              : lerp(g_frame.sky_horizon.rgb, g_frame.sky_zenith.rgb, pow(saturate(max(refl_d.y, 0.0)), 0.55));
        out_rad += fresnel * refl_env * lerp(0.28, 0.85, smooth_k * smooth_k);
    }
    return out_rad;
}

// Drops non-finite terms (numerical failure, never a legitimate sample) and, in real-time mode only,
// applies the firefly clamp. Reference mode passes clamp_it = false for every term.
float3 ngr_term(float3 c, bool clamp_it, float limit)
{
    if (!ngr_finite3(c))
        return float3(0.0, 0.0, 0.0);
    c = max(c, float3(0.0, 0.0, 0.0));
    if (clamp_it)
    {
        float m = ngr_max3(c);
        if (m > limit)
            c *= limit / m;
    }
    return c;
}

// Direct light arriving from one sampled direction, shadow ray included. `emitted` is radiance for
// the sun / rect lights and intensity / d^2 for delta lights. Light sampling covers the reflection
// hemisphere (geometric AND shading) of the surface; ngr_trace_path uses the same predicate to decide
// whether a BSDF sample competes with it.
float3 ngr_direct(NgrSurface sf, NgrShading sh, ShadingFrame frame, float3 wo_l, float3 ng_view, float3 ns_view,
                  float3 wi, float dist, float3 emitted, float pdf_light, bool delta)
{
    float gcos = dot(wi, ng_view);
    float scos = dot(wi, ns_view);
    if (!(gcos > 0.0) || !(scos > 0.0))
        return float3(0.0, 0.0, 0.0);

    float3 wi_l = to_local(frame, wi);
    float3 f = openpbr_eval(sh.bsdf, wo_l, wi_l);
    if (!(ngr_max3(f) > 0.0))
        return float3(0.0, 0.0, 0.0);

    float w = 1.0;
    if (!delta)
        w = ngr_nee_weight(pdf_light, openpbr_pdf(sh.bsdf, wo_l, wi_l)) / pdf_light;
    if (!(w > 0.0))
        return float3(0.0, 0.0, 0.0);

    float3 tr = ngr_transmittance(sf.position + ng_view * ngr_ray_epsilon(sf.position), wi, dist);
    return f * emitted * tr * (scos * w);
}

// ============================================================================
// SHaRC / World Radiance Cache (Camera-Distance-Adaptive 3D Spatial Hash)
// ============================================================================
uint ngr_sharc_hash_u32(uint x)
{
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

void ngr_sharc_keys(float3 pos, float3 n, out uint slot, out uint key_lo, out uint key_hi)
{
    float cam_d = length(pos - g_frame.cam_pos.xyz);
    uint lod = clamp(uint(floor(log2(max(cam_d * 0.14, 1.0)))), 0u, 7u);
    float cell_sz = 0.28 * float(1u << lod);
    int3 q = int3(floor(pos / cell_sz));
    float3 an = abs(n);
    uint dom = (an.x >= an.y && an.x >= an.z) ? 0u : ((an.y >= an.z) ? 1u : 2u);
    uint sgn = (n.x >= 0.0 ? 1u : 0u) | (n.y >= 0.0 ? 2u : 0u) | (n.z >= 0.0 ? 4u : 0u);
    uint n_id = (dom << 3u) | sgn; // 24 discrete surface orientations (zero thin-wall light leak!)

    uint ux = asuint(q.x);
    uint uy = asuint(q.y);
    uint uz = asuint(q.z);
    uint h0 = ngr_sharc_hash_u32(ux ^ ngr_sharc_hash_u32(uy ^ ngr_sharc_hash_u32(uz ^ (n_id * 0x9e3779b9u) ^ (lod * 0x85ebca6bu))));
    uint h1 = ngr_sharc_hash_u32((ux * 0x27d4eb2du) ^ (uy * 0x165667b1u) ^ (uz * 0x9e3779b1u) ^ (n_id + 17u) ^ (lod << 8u));
    slot = h0 & kNgrSharcMask;
    key_lo = (h0 == 0u) ? 1u : h0;
    key_hi = (h1 == 0u) ? 1u : h1;
}

void ngr_sharc_insert(float3 pos, float3 n, float3 rad)
{
    if (!ngr_finite3(rad))
        return;
    float3 c = clamp(rad, float3(0.0, 0.0, 0.0), float3(64.0, 64.0, 64.0));
    uint3 fp = uint3(c * 1024.0 + 0.5);
    uint slot, klo, khi;
    ngr_sharc_keys(pos, n, slot, klo, khi);
    const uint cur_f = g_frame.dims.z;

    [unroll]
    for (uint p = 0u; p < 4u; ++p)
    {
        uint idx = (slot + p) & kNgrSharcMask;
        uint cur_lo = g_sharc[idx].key_lo;
        uint age = cur_f - g_sharc[idx].last_frame;
        if (cur_lo == klo && g_sharc[idx].key_hi == khi && age <= 28u)
        {
            uint cnt = g_sharc[idx].count;
            if (cnt < 96u)
            {
                InterlockedAdd(g_sharc[idx].r_fp, fp.x);
                InterlockedAdd(g_sharc[idx].g_fp, fp.y);
                InterlockedAdd(g_sharc[idx].b_fp, fp.z);
                InterlockedAdd(g_sharc[idx].count, 1u);
                g_sharc[idx].last_frame = cur_f;
            }
            else if ((cur_f & 7u) == 0u)
            {
                // Smooth exponential decay so dynamic lights & moving geometry update in <0.5s without uint overflow
                g_sharc[idx].r_fp = (g_sharc[idx].r_fp >> 1u) + fp.x;
                g_sharc[idx].g_fp = (g_sharc[idx].g_fp >> 1u) + fp.y;
                g_sharc[idx].b_fp = (g_sharc[idx].b_fp >> 1u) + fp.z;
                g_sharc[idx].count = (cnt >> 1u) + 1u;
                g_sharc[idx].last_frame = cur_f;
            }
            return;
        }
        if (cur_lo == 0u || age > 28u)
        {
            uint prev_lo = 0u;
            InterlockedCompareExchange(g_sharc[idx].key_lo, cur_lo, klo, prev_lo);
            if (prev_lo == cur_lo)
            {
                g_sharc[idx].key_hi = khi;
                g_sharc[idx].r_fp = fp.x;
                g_sharc[idx].g_fp = fp.y;
                g_sharc[idx].b_fp = fp.z;
                g_sharc[idx].count = 1u;
                g_sharc[idx].last_frame = cur_f;
                return;
            }
        }
    }
}

bool ngr_sharc_query(float3 pos, float3 n, out float3 out_rad)
{
    out_rad = float3(0.0, 0.0, 0.0);
    uint slot, klo, khi;
    ngr_sharc_keys(pos, n, slot, klo, khi);
    const uint cur_f = g_frame.dims.z;
    [unroll]
    for (uint p = 0u; p < 4u; ++p)
    {
        uint idx = (slot + p) & kNgrSharcMask;
        if (g_sharc[idx].key_lo == klo && g_sharc[idx].key_hi == khi)
        {
            uint age = cur_f - g_sharc[idx].last_frame;
            uint cnt = g_sharc[idx].count;
            if (age <= 32u && cnt >= 3u)
            {
                float inv = 1.0 / (float(cnt) * 1024.0);
                out_rad = float3(g_sharc[idx].r_fp, g_sharc[idx].g_fp, g_sharc[idx].b_fp) * inv;
                return ngr_finite3(out_rad);
            }
            return false;
        }
    }
    return false;
}

// Stochastic SHaRC lookup: the query point is jittered by up to half a cache cell in the surface's tangent plane,
// so neighbouring pixels read neighbouring cells and the temporal accumulation / DLSS-RR blend the cell borders.
// Without it every 0.28 m * 2^lod voxel returns one flat value and walls show hard stair-step squares.
bool ngr_sharc_query_jittered(float3 pos, float3 n, float2 u, out float3 out_rad)
{
    const float cam_d = length(pos - g_frame.cam_pos.xyz);
    const uint lod = clamp(uint(floor(log2(max(cam_d * 0.14, 1.0)))), 0u, 7u); // same lod as ngr_sharc_keys
    const float cell_sz = 0.28 * float(1u << lod);
    const float3 t = (abs(n.y) < 0.99) ? normalize(cross(n, float3(0.0, 1.0, 0.0))) : float3(1.0, 0.0, 0.0);
    const float3 b = cross(n, t);
    const float3 p = pos + (t * (u.x - 0.5) + b * (u.y - 0.5)) * cell_sz;
    return ngr_sharc_query(p, n, out_rad);
}

// ============================================================================
// ReSTIR DI (Spatiotemporal Reservoir Resampling for 1024+ Real-Time Lights)
// ============================================================================
struct NgrReservoir
{
    uint light_idx;
    float2 uv;
    float w_sum;
    float W;
    float M;
    float p_hat;
};

NgrReservoir ngr_res_empty()
{
    NgrReservoir r;
    r.light_idx = 0u;
    r.uv = float2(0.5, 0.5);
    r.w_sum = 0.0;
    r.W = 0.0;
    r.M = 0.0;
    r.p_hat = 0.0;
    return r;
}

void ngr_res_update(inout NgrReservoir r, uint lid, float2 uv, float weight, float p_hat, float M_add, inout NgrRng rng)
{
    r.M += M_add;
    if (!(weight > 0.0) || isnan(weight) || isinf(weight))
        return;
    r.w_sum += weight;
    if (ngr_rand(rng) * r.w_sum < weight)
    {
        r.light_idx = lid;
        r.uv = uv;
        r.p_hat = p_hat;
    }
}

// Evaluates unshadowed BSDF * Le * cos / pdf_light for candidate target PDF p_hat (0 extra shadow rays!)
float ngr_restir_target_pdf(uint light_idx, float2 uv, NgrSurface sf, NgrShading sh, ShadingFrame frame,
                            float3 wo_l, float3 ng_view, float3 ns_view, out NgrLightSample ls_out)
{
    ls_out = ngr_sample_light(g_lights[light_idx], sf.position, uv);
    if (!ls_out.valid)
        return 0.0;
    float gcos = dot(ls_out.wi, ng_view);
    float scos = dot(ls_out.wi, ns_view);
    if (!(gcos > 0.0) || !(scos > 0.0))
        return 0.0;
    float3 f = openpbr_eval(sh.bsdf, wo_l, to_local(frame, ls_out.wi));
    if (!(ngr_max3(f) > 0.0))
        return 0.0;
    float inv_pdf = ls_out.delta ? 1.0 : (1.0 / max(ls_out.pdf, 1.0e-8));
    float3 unsh = f * ls_out.emitted * (scos * inv_pdf);
    return ngr_finite3(unsh) ? max(ngr_luminance(unsh), 0.0) : 0.0;
}

float3 ngr_restir_di_shade(uint2 pixel, uint light_count, NgrSurface sf, NgrShading sh, ShadingFrame frame,
                           float3 wo_l, float3 ng_view, float3 ns_view, float primary_depth, float primary_id,
                           inout NgrRng rng, out float4 out_res, out float2 out_aux)
{
    out_res = float4(0.0, 0.0, 0.0, 0.0);
    out_aux = float2(0.0, 0.0);

    // 1. Initial RIS Candidate Generation (M = min(light_count, 8) O(1) candidates!)
    NgrReservoir R = ngr_res_empty();
    const uint m_init = min(light_count, 8u);
    const float inv_p_src = float(light_count);
    NgrLightSample tmp_ls;
    for (uint c = 0u; c < m_init; ++c)
    {
        uint lid = min(uint(ngr_rand(rng) * float(light_count)), light_count - 1u);
        float2 uv = float2(ngr_rand(rng), ngr_rand(rng));
        float ph = ngr_restir_target_pdf(lid, uv, sf, sh, frame, wo_l, ng_view, ns_view, tmp_ls);
        ngr_res_update(R, lid, uv, ph * inv_p_src, ph, 1.0, rng);
    }
    R.W = (R.p_hat > 1.0e-8 && R.M > 0.0) ? (R.w_sum / (R.M * R.p_hat)) : 0.0;

    // Initial visibility check (eliminates occluded candidates before temporal/spatial reuse!)
    if (R.W > 0.0)
    {
        NgrLightSample vls = ngr_sample_light(g_lights[R.light_idx], sf.position, R.uv);
        if (vls.valid)
        {
            float3 tr = ngr_transmittance(sf.position + ng_view * ngr_ray_epsilon(sf.position), vls.wi, vls.dist * (1.0 - 1.0e-4));
            if (!(ngr_max3(tr) > 1.0e-4))
            {
                R.W = 0.0;
                R.w_sum = 0.0;
                R.p_hat = 0.0;
            }
        }
    }

    // 2. Spatiotemporal Reuse (Temporal + 4 Jittered Spatial Neighbors from previous frame's reservoirs!)
    const bool hist_ok = (g_frame.counts.y & kNgrFlagResetHistory) == 0u;
    if (hist_ok)
    {
        float3 v_prev = sf.prev_position - g_frame.prev_cam_pos.xyz;
        float z_prev_proj = dot(v_prev, g_frame.prev_cam_fwd.xyz);
        if (z_prev_proj > 1.0e-4)
        {
            float x_p = dot(v_prev, g_frame.prev_cam_right.xyz) / max(dot(g_frame.prev_cam_right.xyz, g_frame.prev_cam_right.xyz), 1.0e-20);
            float y_p = dot(v_prev, g_frame.prev_cam_up.xyz) / max(dot(g_frame.prev_cam_up.xyz, g_frame.prev_cam_up.xyz), 1.0e-20);
            int2 extent_i = int2(g_frame.dims.xy);
            int2 base_px = int2(floor(float2((x_p / z_prev_proj * 0.5 + 0.5) * float(extent_i.x),
                                             (0.5 - y_p / z_prev_proj * 0.5) * float(extent_i.y))));

            // Combine current reservoir + 1 temporal tap + 4 spatial taps (pairwise clamped MIS -> zero bright-edge fireflies!)
            NgrReservoir comb = ngr_res_empty();
            ngr_res_update(comb, R.light_idx, R.uv, R.p_hat * R.W * R.M, R.p_hat, R.M, rng);

            const float2 sp_offs[5] = {
                float2(0.0, 0.0),
                float2( 1.0,  0.35),
                float2(-1.0, -0.35),
                float2( 0.35, -1.0),
                float2(-0.35,  1.0)
            };
            const float spin = ngr_rand(rng) * kNgrTwoPi;
            const float cs = cos(spin), sn = sin(spin);
            const float sp_rad = 11.0;

            [unroll]
            for (int k = 0; k < 5; ++k)
            {
                int2 tap_px = base_px;
                if (k > 0)
                {
                    float2 o = sp_offs[k] * (sp_rad * (0.45 + 0.55 * ngr_rand(rng)));
                    tap_px = base_px + int2(round(float2(o.x * cs - o.y * sn, o.x * sn + o.y * cs)));
                }
                if (tap_px.x < 0 || tap_px.y < 0 || tap_px.x >= extent_i.x || tap_px.y >= extent_i.y)
                    continue;

                float4 gp = g_guide_prev[uint2(tap_px)];
                if (!(gp.z > 0.0))
                    continue;
                if (k == 0 && abs(gp.w - primary_id) > 0.5)
                    continue;
                float dz = abs(gp.z - primary_depth) / max(primary_depth, 0.25);
                if (dz > (k == 0 ? 0.06 : 0.08))
                    continue;
                float3 np = ngr_oct_decode(gp.xy);
                if (dot(np, ns_view) < (k == 0 ? 0.90 : 0.85))
                    continue;

                float4 r_tap = g_restir_prev[uint2(tap_px)];
                float2 a_tap = g_restir_aux_prev[uint2(tap_px)];
                uint tap_lid = asuint(r_tap.x);
                float tap_W = r_tap.w;
                float tap_M = min(a_tap.x, k == 0 ? 20.0 : 8.0);
                if (tap_lid >= light_count || !(tap_W > 0.0) || !(tap_M > 0.0) || isnan(tap_W) || isinf(tap_W))
                    continue;

                float ph_cur = ngr_restir_target_pdf(tap_lid, r_tap.yz, sf, sh, frame, wo_l, ng_view, ns_view, tmp_ls);
                if (ph_cur > 1.0e-8)
                {
                    // Guard against Jacobian spikes across steep curvature changes
                    float eff_W = min(tap_W, 32.0);
                    ngr_res_update(comb, tap_lid, r_tap.yz, ph_cur * eff_W * tap_M, ph_cur, tap_M, rng);
                }
            }
            comb.W = (comb.p_hat > 1.0e-8 && comb.M > 0.0) ? min(comb.w_sum / (comb.M * comb.p_hat), 48.0) : 0.0;
            R = comb;
        }
    }

    // Store reservoir for next frame's spatiotemporal reuse
    out_res = float4(asfloat(R.light_idx), R.uv.x, R.uv.y, R.W);
    out_aux = float2(min(R.M, 20.0), R.p_hat);

    // 3. Final exact shadowed shading with winning reservoir light!
    if (!(R.W > 0.0) || R.light_idx >= light_count)
        return float3(0.0, 0.0, 0.0);

    NgrLightSample fls = ngr_sample_light(g_lights[R.light_idx], sf.position, R.uv);
    if (!fls.valid)
        return float3(0.0, 0.0, 0.0);
    float gcos = dot(fls.wi, ng_view);
    float scos = dot(fls.wi, ns_view);
    if (!(gcos > 0.0) || !(scos > 0.0))
        return float3(0.0, 0.0, 0.0);
    float3 wi_l = to_local(frame, fls.wi);
    float3 f = openpbr_eval(sh.bsdf, wo_l, wi_l);
    if (!(ngr_max3(f) > 0.0))
        return float3(0.0, 0.0, 0.0);
    float3 tr = ngr_transmittance(sf.position + ng_view * ngr_ray_epsilon(sf.position), fls.wi, fls.dist * (1.0 - 1.0e-4));
    if (!(ngr_max3(tr) > 0.0))
    {
        // Zero out occluded winner in stored reservoir so dark silhouettes stay razor-sharp!
        out_res.w = 0.0;
        return float3(0.0, 0.0, 0.0);
    }
    float inv_pdf = fls.delta ? 1.0 : (1.0 / max(fls.pdf, 1.0e-8));
    // Balance with BSDF MIS weight for finite area rect lights (matches emit_mode == kNgrEmitMis!)
    float mis_w = fls.delta ? 1.0 : ngr_nee_weight(fls.pdf / max(R.W, 1.0e-6), openpbr_pdf(sh.bsdf, wo_l, wi_l));
    return f * fls.emitted * tr * (scos * inv_pdf * R.W * mis_w);
}

// One camera path. Estimator (reference mode: no clamps, no bounce cap):
//   L = sum over vertices of  throughput * [ emission + direct(sun) + direct(one light) ]
// Mesh emission and the sky are reached by BSDF sampling only (weight 1). The sun and rect lights are
// estimated by light sampling AND BSDF sampling, combined with the power heuristic.
//
// Dielectric shadows. The direct-light integrand at a vertex x is
//     f(x, w) * cos * Le(straight line from x along w) * T(straight line),
// where T (ngr_transmittance) lets light pass straight through transmissive surfaces with an
// attenuation instead of treating them as blockers. BOTH strategies evaluate that integrand:
//   * light sampling: the shadow ray is the transmittance walk;
//   * BSDF sampling: an emitter in front of the first hit, or the sun on a miss, is counted with T = 1
//     (kNgrEmitMis); if the first hit is a dielectric, the emitters behind it are counted through the
//     same walk (ngr_emission_behind_dielectric).
// The refracted continuation of the path would deliver that light a second time, so after a path
// leaves a light-sampling vertex and TRANSMITS through a dielectric it collects no sun / rect-light
// emission (kNgrEmitNone) until its next non-transmissive scattering. A chain that starts at the
// camera, at a Dirac lobe or at an internal reflection has no light sampling in front of it and keeps
// weight 1 (kNgrEmitFull), so emitters stay visible through glass and light that is reflected inside
// a dielectric is followed physically. Vertices seen from inside a dielectric do no light sampling.
// This is a consistent light model applied identically at every depth; it is not refraction-exact
// caustics, and point / spot lights are not seen through internal reflections.
float3 ngr_trace_path(uint2 pixel, float3 ray_o, float3 ray_d, inout NgrRng rng, out NgrPrimary primary,
                      out float4 out_restir_res, out float2 out_restir_aux)
{
    primary = ngr_primary_default();
    out_restir_res = float4(0.0, 0.0, 0.0, 0.0);
    out_restir_aux = float2(0.0, 0.0);

    const uint flags = g_frame.counts.y;
    const bool reference = (flags & kNgrFlagReference) != 0u;
    const bool furnace = (flags & kNgrFlagFurnace) != 0u;
    const uint light_count = furnace ? 0u : g_frame.counts.x;
    const bool sun_on = !furnace && g_frame.sun_dir.w > 0.0 && ngr_max3(g_frame.sun_radiance.rgb) > 0.0;
    const uint max_segments = reference ? kNgrPathGuard : max(g_frame.counts.w, 1u);
    const uint rr_start = reference ? 3u : 1u;
    const float clamp_limit = g_frame.params.x;

    float3 radiance = float3(0.0, 0.0, 0.0);
    float3 throughput = float3(1.0, 1.0, 1.0);
    uint emit_mode = kNgrEmitFull;
    float prev_pdf = 0.0;
    float3 prev_pos = ray_o;
    float min_roughness = 0.0;
    uint seg_budget = max_segments;
    uint extra_trans = 0u;
    uint extra_trans_cap = 6u;
    float focus_w = 1.0;
    float uw_water_y = g_frame.underwater_params.y;
    float uw_h_above = 1.0e9;
    bool cam_submerged = false;
    if (!furnace && g_frame.underwater_params.x > 0.5)
    {
        uw_h_above = ngr_underwater_near_height(ray_o, ray_d, uw_water_y);
        cam_submerged = (uw_h_above <= 0.0022);
    }
    bool in_water = cam_submerged;
    const float3 first_cam_o = ray_o;
    const float3 first_cam_d = ray_d;
    float first_water_dist = 0.0;
    const float uw_t_anim = g_frame.water_params.w;
    const float3 uw_sdir = ngr_safe_normalize(g_frame.sun_dir.xyz, float3(0.0, 1.0, 0.0));
    const float3 uw_s_in = (uw_sdir.y > 1.0e-3)
        ? ngr_safe_normalize(refract(-uw_sdir, float3(0.0, 1.0, 0.0), 1.0 / 1.333), float3(0.0, -1.0, 0.0))
        : float3(0.0, -1.0, 0.0);
    const float3 uw_sun_irrad = sun_on ? (g_frame.sun_radiance.rgb * (kNgrTwoPi * max(g_frame.sun_dir.w, 0.0)) * max(uw_sdir.y, 0.0))
                                       : float3(0.0, 0.0, 0.0);
    const float3 uw_sky_amb = (g_frame.env_ids.x > 0u)
                                  ? (ngr_sky(float3(0.0, 0.65, 0.76), false) * 0.55)
                                  : (g_frame.sky_zenith.rgb * 0.52 + g_frame.sky_horizon.rgb * 0.28);

    float3 glass_sigma = float3(0.0, 0.0, 0.0);  // absorption of the solid dielectric the path is inside
    for (uint depth = 0u; depth < seg_budget; ++depth)
    {
        const bool clamp_it = !reference && depth > 0u;
        NgrHit hit = ngr_closest_hit(ray_o, ray_d, 0.0, kNgrFar);
        // Beer-Lambert across the body (KHR_materials_volume), applied on the segment that ends at the hit.
        if (hit.valid && ngr_max3(glass_sigma) > 0.0)
            throughput *= exp(-glass_sigma * hit.t);

        // Physical Beer-Lambert underwater depth absorption + luminous sapphire-turquoise volume in-scattering
        if (in_water)
        {
            float3 sigma_a, sigma_s;
            ngr_water_medium(sigma_a, sigma_s);
            float3 sigma_t = sigma_a + sigma_s;
            float3 single_alb = sigma_s / max(sigma_t, float3(1.0e-4, 1.0e-4, 1.0e-4));
            float3 aqua_scatter = float3(0.018, 0.34, 0.56) * (uw_sun_irrad * 0.24 + uw_sky_amb * 0.48)
                                + single_alb * (uw_sun_irrad * 0.14 + uw_sky_amb * 0.34);

            if (depth == 0u)
            {
                if (hit.valid)
                    first_water_dist = hit.t;
                else if (ray_d.y > 0.012 && ray_o.y < uw_water_y)
                    first_water_dist = min((uw_water_y - ray_o.y) / ray_d.y, 120.0);
                else
                    first_water_dist = 120.0;
            }

            if (!hit.valid)
            {
                if (cam_submerged && ray_d.y > 0.012 && ray_o.y < uw_water_y)
                {
                    // 360-degree Procedural Overhead Rippling Water Ceiling (outside water mesh bounds!)
                    float t_surf = min((uw_water_y - ray_o.y) / ray_d.y, 120.0);
                    float3 p_surf = ray_o + ray_d * t_surf;
                    float fk_u = 0.0, ch_u = 0.0;
                    float3 wn_u = -ngr_water_wave_normal(p_surf, t_surf, fk_u, ch_u);
                    float ndv_u = clamp(dot(wn_u, -ray_d), 0.02, 1.0);
                    float sin2_t = (1.333 * 1.333) * max(0.0, 1.0 - ndv_u * ndv_u);
                    float3 ceil_col = aqua_scatter * 0.65 + ngr_water_underside_boost(ray_d, wn_u, uw_sun_irrad, uw_sky_amb);
                    if (sin2_t < 0.999)
                    {
                        float3 tdir_air = ngr_safe_normalize(refract(ray_d, wn_u, 1.333), float3(0.0, 1.0, 0.0));
                        float3 sky_above = ngr_sky(float3(tdir_air.x, max(tdir_air.y, 0.015), tdir_air.z), depth == 0u);
                        float F_u = ngr_fresnel_dielectric(ndv_u, 1.0 / 1.333);
                        ceil_col = lerp(sky_above * float3(0.68, 1.00, 1.12), ceil_col, F_u * 0.72)
                                 + ngr_water_underside_boost(ray_d, wn_u, uw_sun_irrad, uw_sky_amb) * 0.55;
                    }
                    float3 T_s = exp(-sigma_t * min(t_surf, 16.0) * 0.36);
                    float3 insc_s = aqua_scatter * (1.0 - exp(-max(t_surf - 2.0, 0.0) * 0.040)) * 0.65;
                    radiance += ngr_term(throughput * (ceil_col * T_s + insc_s), clamp_it, clamp_limit);
                }
                else
                {
                    // Infinite open deep sapphire-turquoise ocean below: never leak dry horizon sky!
                    float down_k = saturate(-ray_d.y * 1.8);
                    radiance += ngr_term(throughput * aqua_scatter * lerp(1.0, 0.42, down_k), clamp_it, clamp_limit);
                }
                break;
            }
            float near_clear = (depth == 0u) ? smoothstep(1.5, 9.5, hit.t) : 1.0;
            float3 tr_w = exp(-sigma_t * max(hit.t, 0.0) * 0.85);
            float fog_k = (1.0 - exp(-max(hit.t - 1.5, 0.0) * 0.042)) * (0.28 + 0.72 * near_clear);
            radiance += ngr_term(throughput * aqua_scatter * (fog_k * 0.95), clamp_it, clamp_limit);
            throughput *= tr_w;
        }

        if (light_count > 0u)
            radiance += ngr_term(throughput * ngr_rect_emission(ray_o, ray_d, hit.t, emit_mode, prev_pdf, prev_pos), clamp_it, clamp_limit);

        if (!hit.valid)
        {
            // Sky dome keeps honoring the user's clamp toggle so indirect sky light is not darkened.
            radiance += ngr_term(throughput * ngr_sky(ray_d, depth == 0u), clamp_it, clamp_limit);
            // In real-time mode (DLSS-RR / SVGF), always clamp only the sun-disc spike (~130,000) so neural
            // upscaling / spatial filters never ring into a solar halo; Reference stays 100% unclamped.
            if (sun_on && ngr_in_sun(ray_d))
                radiance += ngr_term(throughput * g_frame.sun_radiance.rgb *
                                         ngr_emit_weight(emit_mode, prev_pdf, ngr_sun_pdf()),
                                     clamp_it || !reference, clamp_limit);
            break;
        }

        NgrSurface sf = ngr_surface(hit.instance, hit.primitive, hit.bary, -ray_d);
        const float3 smooth_ns_raw = sf.ns;
        const float tex_lod = (reference || depth == 0u) ? 0.0 : 2.0;
        NgrShading sh = ngr_shading(sf, min_roughness, true, tex_lod);

        // First hit is a dielectric and the previous vertex sampled lights: count the emitters the
        // straight line reaches behind it (the BSDF-sampling half of that vertex's direct light).
        if (emit_mode == kNgrEmitMis && (sf.flags & kNgrInstTransmissive) != 0u && (sun_on || light_count > 0u))
        {
            float3 behind = ngr_emission_behind_dielectric(ray_o, ray_d, hit.t, prev_pdf, prev_pos, sun_on, light_count);
            radiance += ngr_term(throughput * behind, clamp_it, clamp_limit);
        }

        const float3 wo = -ray_d;
        const bool transmissive = sh.trans_fraction > 0.0;
        const float side = dot(wo, sf.ng) >= 0.0 ? 1.0 : -1.0;
        const float3 ng_view = sf.ng * side;
        float3 ns_view = sf.ns * side;
        float ndv = dot(ns_view, wo);
        if (ndv < 1.0e-3)
            ns_view = ngr_safe_normalize(ns_view + wo * (1.0e-3 - ndv), ng_view);
        // Opaque surfaces are two-sided: shade with the normal facing the viewer. Transmissive
        // surfaces keep the outward normal so the BSDF can tell entering from leaving.
        const float3 ns_bsdf = transmissive ? ns_view * side : ns_view;
        const ShadingFrame frame = make_frame(ns_bsdf);
        const float3 wo_l = to_local(frame, wo);

        if (depth == 0u)
        {
            float3 smooth_ns = smooth_ns_raw * side;
            float sndv = dot(smooth_ns, wo);
            if (sndv < 1.0e-3)
                smooth_ns = ngr_safe_normalize(smooth_ns + wo * (1.0e-3 - sndv), ng_view);
            float f0 = (sh.ior - 1.0) / (sh.ior + 1.0);
            f0 *= f0;
            primary.hit = true;
            primary.selected = (sf.flags & kNgrInstSelected) != 0u;
            primary.guide_normal = ngr_safe_normalize(lerp(smooth_ns, ns_view, 0.35), smooth_ns);
            primary.rr_normal = ns_view;
            primary.roughness = sh.roughness;
            primary.view_depth = dot(sf.position - g_frame.cam_pos.xyz, g_frame.cam_fwd.xyz);
            primary.id = float(hit.instance + 1u);
            primary.albedo = ngr_demodulation_albedo(sh);
            primary.diffuse_albedo = sh.base_color * ((1.0 - sh.metallic) * (1.0 - sh.transmission));
            if (ngr_max3(sh.emission) > 0.0 && !transmissive)
                primary.diffuse_albedo = max(primary.diffuse_albedo, saturate(sh.emission));
            primary.specular_albedo = max(lerp(float3(f0, f0, f0), sh.base_color, sh.metallic),
                                          sh.base_color * (sh.trans_fraction * 0.85));
            primary.prev_position = sf.prev_position;

            // Smart Focus / Posing Volume PT: dynamically adapt bounce & transmission budget to 3D zone!
            if (!furnace && (g_frame.env_ids.w & 2u) != 0u)
            {
                float ring = 0.0;
                focus_w = ngr_focus_weight(sf.position, ring);
                primary.focus_w = focus_w;
                primary.focus_ring = ring;
                if (focus_w < 0.99)
                {
                    // Smoothly scale bounce depth from 1 real GI bounce (seg_budget=3) at fringe to full inside.
                    uint min_gi_seg = min(max_segments, 3u);
                    uint span = (max_segments > min_gi_seg) ? (max_segments - min_gi_seg) : 0u;
                    seg_budget = min_gi_seg + uint(floor(focus_w * float(span) + 0.5));
                    extra_trans_cap = (focus_w <= 0.15) ? 2u : 3u;
                }
            }
        }

        if (ngr_max3(sh.emission) > 0.0)
            radiance += ngr_term(throughput * sh.emission, clamp_it, clamp_limit);

        // The path may still collect emission at this vertex, but a vertex that cannot be followed
        // by another segment does no light sampling either, keeping both MIS strategies paired.
        if (depth + 1u >= seg_budget)
        {
            // SHaRC / World Radiance Cache terminal multi-bounce GI lookup (real-time mode only -> infinite-bounce GI!)
            if (!reference && !furnace && !transmissive)
            {
                float3 cached_rad;
                if (ngr_sharc_query_jittered(sf.position, ns_view, float2(ngr_rand(rng), ngr_rand(rng)), cached_rad))
                {
                    float3 diff_alb = sh.base_color * ((1.0 - sh.metallic) * (1.0 - sh.trans_fraction));
                    radiance += ngr_term(throughput * diff_alb * cached_rad, true, clamp_limit);
                }
            }
            break;
        }

        // Seen from inside a dielectric, the surface gets no light sampling: a straight shadow ray
        // would carry light into directions that are totally internally reflected, where no outside
        // light can physically arrive. Internal reflections are followed by BSDF sampling alone.
        const bool inside = transmissive && side < 0.0;
        const bool hit_water_surf = (sf.material == 0u && !furnace && (g_frame.env_ids.w & 1u) != 0u &&
                                     int(sf.proc_mat + 0.5) == 5);

        // Radiant turquoise-white sunlit Snell crown & backlit liquid-silver wave crests on water underside!
        if (in_water && hit_water_surf)
        {
            float3 uw_boost = ngr_water_underside_boost(ray_d, -sf.ns, uw_sun_irrad, uw_sky_amb);
            radiance += ngr_term(throughput * uw_boost, clamp_it, clamp_limit);
        }

        const bool clamp_direct = !reference;
        float3 vertex_direct = float3(0.0, 0.0, 0.0);
        if (sun_on && !inside)
        {
            float3 wi = ngr_sample_sun(float2(ngr_rand(rng), ngr_rand(rng)));
            float3 c = ngr_direct(sf, sh, frame, wo_l, ng_view, ns_view, wi, kNgrFar, g_frame.sun_radiance.rgb, ngr_sun_pdf(), false);
            // Physical underwater downwelling sun attenuation + razor-sharp golden-aqua Voronoi RGB caustics!
            if (in_water && !hit_water_surf && sf.position.y < uw_water_y + 0.12)
            {
                float sub_z = max(uw_water_y - sf.position.y, 0.05);
                float3 sigma_a, sigma_s;
                ngr_water_medium(sigma_a, sigma_s);
                float3 sigma_t = sigma_a + sigma_s;
                float3 T_down = exp(-sigma_t * (min(sub_z, 18.0) * 0.42));
                float sun_al = saturate(dot(ns_view, -uw_s_in));
                float up_bias = saturate(ns_view.y * 0.80 + 0.20);
                float wall_catch = (1.0 - abs(ns_view.y)) * (0.28 + 0.58 * sun_al);
                float orient = saturate(max(sun_al * 1.15, max(up_bias * 0.82, wall_catch)));
                float2 caust_xz = sf.position.xz - uw_s_in.xz * (sub_z / max(-uw_s_in.y, 0.22))
                                + sf.position.y * float2(0.34, -0.26) * (1.0 - abs(ns_view.y));
                float3 vor_web = ngr_voronoi_caustics(caust_xz, uw_t_anim);
                float caust_fade = exp(-sub_z * 0.038);
                float cw = saturate(orient * caust_fade);
                float3 caustic_mod = lerp(float3(0.32, 0.42, 0.48), float3(3.10, 2.85, 2.25) * vor_web + float3(0.45, 0.60, 0.68), saturate(cw));
                c = c * T_down * lerp(float3(1.0, 1.0, 1.0), caustic_mod, cw);
                // Subtle indirect underwater turquoise caustic shimmer on shadowed/grazing temple columns
                if (depth == 0u)
                {
                    float3 sh_c = vor_web * float3(0.24, 0.86, 1.00) * uw_sun_irrad * T_down * (cw * 0.065);
                    radiance += ngr_term(throughput * sh.base_color * sh_c, clamp_direct, clamp_limit);
                }
            }
            vertex_direct += c;
            radiance += ngr_term(throughput * c, clamp_direct && depth > 0u, clamp_limit);
        }

        if (light_count > 0u && !inside)
        {
            const bool use_restir_di = (depth == 0u) && !reference && !furnace && (light_count > 1u) &&
                                       ((flags & (kNgrFlagNeeOnly | kNgrFlagBsdfOnly)) == 0u);
            if (use_restir_di)
            {
                float3 c_di = ngr_restir_di_shade(pixel, light_count, sf, sh, frame, wo_l, ng_view, ns_view,
                                                  primary.view_depth, primary.id, rng, out_restir_res, out_restir_aux);
                vertex_direct += c_di;
                radiance += ngr_term(throughput * c_di, clamp_direct, clamp_limit);
            }
            else if (focus_w <= 0.15 && light_count > 2u)
            {
                // Outside Smart Volume PT: skip O(N) per-pixel light-importance scan (O(1) uniform light pick!)
                uint chosen = min(uint(ngr_rand(rng) * float(light_count)), light_count - 1u);
                float p_select = 1.0 / float(light_count);
                float2 u = float2(ngr_rand(rng), ngr_rand(rng));
                NgrLightSample ls = ngr_sample_light(g_lights[chosen], sf.position, u);
                if (ls.valid)
                {
                    float t_max = ls.dist * (1.0 - 1.0e-4);
                    float3 c = ngr_direct(sf, sh, frame, wo_l, ng_view, ns_view, ls.wi, t_max, ls.emitted, ls.pdf * p_select, ls.delta);
                    if (ls.delta)
                        c /= p_select;
                    vertex_direct += c;
                    radiance += ngr_term(throughput * c, clamp_direct && depth > 0u, clamp_limit);
                }
            }
            else
            {
                // Pick one light with probability proportional to its importance at this point.
                float pick = ngr_rand(rng);
                float2 u = float2(ngr_rand(rng), ngr_rand(rng));
                float total = 0.0;
                float chosen_w = 0.0;
                uint chosen = 0u;
                for (uint i = 0u; i < light_count; ++i)
                {
                    float w = ngr_light_importance(g_lights[i], sf.position);
                    if (!(w > 0.0))
                        continue;
                    total += w;
                    float p = w / total;
                    if (pick < p)
                    {
                        chosen = i;
                        chosen_w = w;
                        pick /= p;
                    }
                    else
                    {
                        pick = (pick - p) / (1.0 - p);
                    }
                }
                if (chosen_w > 0.0)
                {
                    float p_select = chosen_w / total;
                    NgrLightSample ls = ngr_sample_light(g_lights[chosen], sf.position, u);
                    if (ls.valid)
                    {
                        float t_max = ls.dist * (1.0 - 1.0e-4);
                        float3 c = ngr_direct(sf, sh, frame, wo_l, ng_view, ns_view, ls.wi, t_max, ls.emitted, ls.pdf * p_select, ls.delta);
                        if (ls.delta)
                            c /= p_select;
                        vertex_direct += c;
                        radiance += ngr_term(throughput * c, clamp_direct && depth > 0u, clamp_limit);
                    }
                }
            }
        }

        // SHaRC / World Radiance Cache online seeding (albedo-demodulated irradiance + emission -> fuels infinite-bounce GI!)
        if (!reference && !furnace && !transmissive && !hit_water_surf && depth <= 1u)
        {
            if (depth == 1u || (((pixel.x ^ pixel.y ^ g_frame.dims.z) & 1u) == 0u))
            {
                float3 diff_alb = max(sh.base_color * (1.0 - sh.metallic), float3(0.06, 0.06, 0.06));
                float3 seed_irrad = vertex_direct / diff_alb + sh.emission;
                ngr_sharc_insert(sf.position, ns_view, seed_irrad);
            }
        }

        // Smart Volume PT continuous stochastic transition (SHaRC-backed GI outer zone -> zero flat ambient!)
        if (depth == 0u && focus_w < 0.99 && !transmissive && !reference && !furnace && (g_frame.env_ids.w & 2u) != 0u)
        {
            if (focus_w <= 0.001 || ngr_rand(rng) >= focus_w)
            {
                float3 sharc_rad;
                float3 outer_gi = ngr_far_indirect(sh, ns_view, wo, sun_on);
                if (ngr_sharc_query_jittered(sf.position, ns_view, float2(ngr_rand(rng), ngr_rand(rng)), sharc_rad))
                {
                    float3 diff_alb = sh.base_color * ((1.0 - sh.metallic) * (1.0 - sh.trans_fraction));
                    outer_gi = lerp(outer_gi, diff_alb * sharc_rad, 0.78);
                }
                radiance += ngr_term(throughput * outer_gi, true, clamp_limit);
                break;
            }
        }

        // ---- continue the path by sampling the BSDF
        OpbrSample bs = openpbr_sample(sh.bsdf, wo_l, float4(ngr_rand(rng), ngr_rand(rng), ngr_rand(rng), ngr_rand(rng)));
        if (!bs.valid || !(bs.pdf > 0.0) || !ngr_finite3(bs.weight) || !(ngr_max3(bs.weight) > 0.0))
            break;
        float3 wi = ngr_safe_normalize(to_world(frame, bs.wi), float3(0.0, 0.0, 0.0));
        if (!(dot(wi, wi) > 0.0))
            break;

        const bool transmit = dot(wi, ng_view) < 0.0;
        if (transmit && !transmissive)
            break;  // shading-normal leak through an opaque surface

        // The pdf light sampling competes against is evaluated with the same function on both sides
        // of the MIS weight. A specular sample whose direction has no density is a Dirac lobe.
        float pdf_mis = openpbr_pdf(sh.bsdf, wo_l, bs.wi);
        bool dirac = false;
        if (!(pdf_mis > 0.0))
        {
            dirac = bs.is_specular;
            pdf_mis = bs.pdf;
        }

        throughput *= bs.weight;

        if (transmit)
        {
            const bool hit_water = (sf.material == 0u && !furnace && (g_frame.env_ids.w & 1u) != 0u &&
                                    int(sf.proc_mat + 0.5) == 5);
            if (hit_water)
            {
                in_water = (side > 0.0);
            }
            else
            {
                float4 vol = g_materials[sf.material].volume;
                if (vol.w > 0.5)
                    wi = -wo;  // thin-walled sheet: no bending, the path continues straight on
                else
                    glass_sigma = (side > 0.0) ? max(vol.rgb, float3(0.0, 0.0, 0.0)) : float3(0.0, 0.0, 0.0);
            }
            if (emit_mode == kNgrEmitMis)
                emit_mode = kNgrEmitNone;
            // Hollow crystal bottles / double-pane glass / water need 4+ refraction hops; grant free
            // dielectric transmission hops in real-time mode so crystal glass never dies to black!
            if (!reference && extra_trans < extra_trans_cap)
            {
                ++extra_trans;
                ++seg_budget;
            }
        }
        else if (!inside && dot(wi, ns_view) > 0.0 && !dirac)
        {
            // Exactly the directions ngr_direct covered at this vertex.
            emit_mode = kNgrEmitMis;
            prev_pdf = pdf_mis;
            prev_pos = sf.position;
        }
        else
        {
            // Dirac lobe, internal reflection, or a direction light sampling does not cover.
            emit_mode = kNgrEmitFull;
        }

        // Real-time mode only: after a diffuse bounce, widen later specular lobes (path regularisation).
        if (!reference && !bs.is_specular)
            min_roughness = max(min_roughness, g_frame.params.y);

        // Russian roulette with survival probability min(1, max throughput): unbiased, and the
        // surviving throughput never grows above its pre-roulette maximum, so lossless chains (total
        // internal reflection, white surfaces) cannot turn into fireflies.
        if (depth >= rr_start)
        {
            float survive = min(ngr_max3(throughput), 1.0);
            if (!(survive > 0.0))
                break;
            if (survive < 1.0)
            {
                if (ngr_rand(rng) >= survive)
                    break;
                throughput /= survive;
            }
        }

        float eps = ngr_ray_epsilon(sf.position);
        ray_o = sf.position + sf.ng * (dot(wi, sf.ng) >= 0.0 ? eps : -eps);
        ray_d = wi;
    }

    // ---- Hardware Ray-Traced Volumetric Underwater Sun God-Rays + Rising Bubble Streams + Split-Lens Meniscus ----
    if (cam_submerged && !furnace && first_water_dist > 0.35)
    {
        float3 sigma_a, sigma_s;
        ngr_water_medium(sigma_a, sigma_s);
        float3 sigma_t = sigma_a + sigma_s;

        // 1. 8-Step Hardware-RT-Shadowed Volumetric Underwater Sun God-Rays (carved in 3D by temple roofs & columns!)
        if (sun_on)
        {
            float max_march = min(first_water_dist, 34.0);
            float ds = max_march * (1.0 / 8.0);
            float j_ray = ngr_rand(rng);
            float3 shaft_dir = ngr_safe_normalize(lerp(float3(0.0, 0.86, 0.0), -uw_s_in, 0.55), float3(0.0, 1.0, 0.0));
            float dir_boost = 0.48 + 1.45 * pow(saturate(dot(first_cam_d, shaft_dir)), 1.9)
                            + 0.55 * saturate(first_cam_d.y * 1.4 + 0.15);
            float3 shaft_acc = float3(0.0, 0.0, 0.0);
            [unroll]
            for (int i = 0; i < 8; ++i)
            {
                float st = (float(i) + j_ray) * ds;
                float3 sp = first_cam_o + first_cam_d * st;
                float z_below = uw_water_y - sp.y;
                if (z_below <= 0.02)
                    continue;
                float2 surf_xz = sp.xz - uw_s_in.xz * (z_below / max(-uw_s_in.y, 0.25));
                float beam = ngr_shaft_curtain(surf_xz, uw_t_anim);
                // Real hardware ray-traced sun visibility through temple architecture (passes cleanly through water!)
                float t_to_surf = min(z_below / max(uw_sdir.y, 0.15), 42.0);
                float3 vis_tr = ngr_transmittance(sp, uw_sdir, t_to_surf);
                float vis = lerp(0.14, 1.0, saturate(ngr_max3(vis_tr)));
                float surf_glow = exp(-z_below * 0.068);
                float3 att = exp(-sigma_t * (st * 0.38 + z_below * 0.28));
                shaft_acc += att * (beam * vis * surf_glow * (ds / 18.0));
            }
            float3 shaft_light = max(uw_sun_irrad, float3(0.8, 1.2, 1.4)) * float3(0.18, 0.84, 1.00);
            radiance += shaft_light * shaft_acc * (dir_boost * 0.62);
        }

        // 2. 3-Layer Glistening Rising Air-Bubble Streams + Sunlit Marine Snow Motes
        if (first_water_dist > 1.2)
        {
            float3 part_acc = float3(0.0, 0.0, 0.0);
            [unroll]
            for (int layer = 0; layer < 3; ++layer)
            {
                float d_layer = (layer == 0) ? 2.8 : ((layer == 1) ? 6.2 : 11.0);
                if (first_water_dist < d_layer)
                    continue;
                float3 mp = first_cam_o + first_cam_d * d_layer;
                if (mp.y > uw_water_y - 0.05)
                    continue;
                float sc = (layer == 0) ? 4.6 : ((layer == 1) ? 3.0 : 1.9);
                float rv = (layer == 0) ? 0.55 : ((layer == 1) ? 0.42 : 0.28);
                float3 wobble = float3(sin(mp.y * 2.2 + uw_t_anim * 1.4 + float(layer)) * 0.14,
                                      -uw_t_anim * rv,
                                       cos(mp.y * 1.9 - uw_t_anim * 1.2) * 0.14);
                float3 cell_p = mp * sc + wobble;
                float3 cid = floor(cell_p);
                float3 cf = frac(cell_p) - 0.5;
                float2 col_rnd = ngr_hash22(floor(mp.xz * 0.65) + float2(float(layer) * 19.3, 7.1));
                float2 rnd = ngr_hash22(cid.xz + cid.y * 17.3 + float2(float(layer) * 11.7, 3.3));
                float3 jc = float3(rnd.x - 0.5, frac(rnd.x * 31.7 + rnd.y) - 0.5, rnd.y - 0.5) * 0.62;
                float3 dv = cf - jc;
                float dist_m = length(dv);
                bool in_stream = (col_rnd.x > 0.68);
                float thresh = in_stream ? 0.48 : 0.82;
                float r_m = in_stream ? lerp(0.022, 0.052, rnd.y * rnd.y) : 0.018;
                if (rnd.x > thresh && dist_m < r_m)
                {
                    float norm_r = dist_m / max(r_m, 1.0e-4);
                    float core = smoothstep(1.0, 0.20, norm_r);
                    float ring = in_stream ? (smoothstep(0.38, 0.88, norm_r) * smoothstep(1.0, 0.82, norm_r)) : 0.0;
                    float top_hi = in_stream ? smoothstep(0.55, 0.05, length(dv.xy / max(r_m, 1.0e-4) - float2(-0.25, 0.30))) : 0.0;
                    float depth_vis = exp(-max(uw_water_y - mp.y, 0.0) * 0.075) * (layer == 0 ? 1.0 : (layer == 1 ? 0.74 : 0.48));
                    float b_int = (core * (in_stream ? 0.30 : 0.60) + ring * 0.92 + top_hi * 1.05) * depth_vis;
                    part_acc += lerp(float3(0.45, 0.92, 1.00), float3(0.98, 1.00, 1.00), top_hi) * b_int;
                }
            }
            radiance += (uw_sun_irrad * 0.55 + uw_sky_amb * 0.55 + float3(0.20, 0.40, 0.50)) * part_acc * 0.50;
        }
    }

    // 3. Curved Glossy Dark-Teal Split-Lens Waterline Meniscus (~12-16 px sleek sea-glass edge!)
    if (!furnace && g_frame.underwater_params.x > 0.5 && abs(uw_h_above) < 0.0048)
    {
        float men_band = 1.0 - smoothstep(0.0, 0.0048, abs(uw_h_above));
        float core = pow(men_band, 1.65);
        float top_lip = exp(-pow((uw_h_above - 0.0018) / 0.0009, 2.0));
        float bot_lip = exp(-pow((uw_h_above + 0.0022) / 0.0012, 2.0));
        float3 glass_tint = float3(0.006, 0.042, 0.058);
        float3 spec_lip = (uw_sun_irrad * 0.14 + uw_sky_amb * 0.28 + float3(0.08, 0.22, 0.26)) * (top_lip * 0.55 + bot_lip * 0.28);
        radiance = lerp(radiance, radiance * 0.18 + glass_tint, core * 0.88) + spec_lip;
    }

    return radiance;
}

// ------------------------------------------------------------------------------------------ ngr_trace
[shader("compute")]
[numthreads(8, 8, 1)]
void ngr_trace(uint3 tid : SV_DispatchThreadID)
{
    const uint2 pixel = tid.xy;
    const uint2 extent = g_frame.dims.xy;
    if (pixel.x >= extent.x || pixel.y >= extent.y)
        return;

    const bool reference = (g_frame.counts.y & kNgrFlagReference) != 0u;
    const bool dlss_rr = !reference && (g_frame.counts.y & kNgrFlagDlssRR) != 0u;
    const uint spp = max(g_frame.counts.z, 1u);

    float3 sum = float3(0.0, 0.0, 0.0);
    NgrPrimary first = ngr_primary_default();
    float2 first_jitter = float2(0.5, 0.5);
    float3 first_dir = g_frame.cam_fwd.xyz;
    float4 first_restir_res = float4(0.0, 0.0, 0.0, 0.0);
    float2 first_restir_aux = float2(0.0, 0.0);

    for (uint s = 0u; s < spp; ++s)
    {
        NgrRng rng = ngr_rng_init(pixel, g_frame.dims.z + s);
        float2 jitter = (dlss_rr && s == 0u)
                            ? (float2(0.5, 0.5) + g_frame.rr_params.xy)
                            : float2(ngr_rand(rng), ngr_rand(rng));
        // Pixel (0, 0) is the top-left of the image and +cam_up is the top of the screen.
        float2 ndc = float2((float(pixel.x) + jitter.x) / float(extent.x) * 2.0 - 1.0,
                            1.0 - (float(pixel.y) + jitter.y) / float(extent.y) * 2.0);
        float3 dir = ngr_safe_normalize(g_frame.cam_fwd.xyz + g_frame.cam_right.xyz * ndc.x + g_frame.cam_up.xyz * ndc.y,
                                        g_frame.cam_fwd.xyz);
        NgrPrimary prim;
        float4 r_res;
        float2 r_aux;
        float3 c = ngr_trace_path(pixel, g_frame.cam_pos.xyz, dir, rng, prim, r_res, r_aux);
        if (!ngr_finite3(c))
            c = float3(0.0, 0.0, 0.0);
        sum += c;
        if (s == 0u)
        {
            first = prim;
            first_jitter = jitter;
            first_dir = dir;
            first_restir_res = r_res;
            first_restir_aux = r_aux;
        }
    }

    // Store ReSTIR DI reservoir for next frame's spatiotemporal reuse (0 cost on sky/single-light)
    if (!reference)
    {
        g_restir_out[pixel] = first_restir_res;
        g_restir_aux_out[pixel] = first_restir_aux;
    }

    // Smart Volume PT Hero 2x SPP Boost: allocate a 2nd independent sample ONLY inside the focus volume!
    uint total_spp = spp;
    if (!reference && spp == 1u && (g_frame.env_ids.w & 10u) == 10u && first.hit && first.focus_w > 0.45)
    {
        NgrRng rng2 = ngr_rng_init(pixel, g_frame.dims.z + 1u);
        float2 j2 = float2(ngr_rand(rng2), ngr_rand(rng2));
        float2 ndc2 = float2((float(pixel.x) + j2.x) / float(extent.x) * 2.0 - 1.0,
                             1.0 - (float(pixel.y) + j2.y) / float(extent.y) * 2.0);
        float3 dir2 = ngr_safe_normalize(g_frame.cam_fwd.xyz + g_frame.cam_right.xyz * ndc2.x + g_frame.cam_up.xyz * ndc2.y,
                                         g_frame.cam_fwd.xyz);
        NgrPrimary prim2;
        float4 r_res2;
        float2 r_aux2;
        float3 c2 = ngr_trace_path(pixel, g_frame.cam_pos.xyz, dir2, rng2, prim2, r_res2, r_aux2);
        if (ngr_finite3(c2))
        {
            sum += c2;
            total_spp = 2u;
        }
    }

    // Optional live 3D holographic focus-zone boundary ring preview (zero extra pass, zero VRAM!)
    const float3 focus_overlay = ((g_frame.env_ids.w & 18u) == 18u && first.hit && first.focus_ring > 0.005)
                                     ? (float3(0.14, 0.88, 1.0) * (first.focus_ring * 0.72))
                                     : float3(0.0, 0.0, 0.0);

    if (reference)
    {
        // Running mean over all samples since the last reset.
        float n = float(g_frame.dims.w);
        float3 prev = float3(0.0, 0.0, 0.0);
        if (g_frame.dims.w > 0u)
            prev = g_accum[pixel].rgb;
        float3 mean = prev + ((sum + focus_overlay * float(total_spp)) - prev * float(total_spp)) / (n + float(total_spp));
        g_accum[pixel] = float4(mean, 1.0);
        g_albedo[pixel] = float4(1.0, 1.0, 1.0, first.selected ? 1.0 : 0.0);
        return;
    }

    float3 mean = sum / float(total_spp) + focus_overlay;
    float3 albedo = float3(1.0, 1.0, 1.0);
    float4 guide = float4(0.0, 0.0, -1.0, 0.0);
    float4 motion = float4(0.0, 0.0, 0.0, 0.0);
    float2 rr_mv = float2(0.0, 0.0);
    if (first.hit)
    {
        // Quantise exactly as the rgba8 target stores it, so divide and multiply use the same value.
        albedo = round(clamp(first.albedo, 0.04, 1.0) * 255.0) / 255.0;
        guide = float4(ngr_oct_encode(first.guide_normal), max(first.view_depth, 1.0e-6), first.id);

        float3 v = first.prev_position - g_frame.prev_cam_pos.xyz;
        float z = dot(v, g_frame.prev_cam_fwd.xyz);
        float2 delta = float2(-3.0e4, -3.0e4);  // lands outside the image: no history
        if (z > 1.0e-4)
        {
            float x = dot(v, g_frame.prev_cam_right.xyz) / max(dot(g_frame.prev_cam_right.xyz, g_frame.prev_cam_right.xyz), 1.0e-20);
            float y = dot(v, g_frame.prev_cam_up.xyz) / max(dot(g_frame.prev_cam_up.xyz, g_frame.prev_cam_up.xyz), 1.0e-20);
            float2 prev_px = float2((x / z * 0.5 + 0.5) * float(extent.x), (0.5 - y / z * 0.5) * float(extent.y));
            delta = clamp(prev_px - (float2(pixel) + first_jitter), float2(-3.0e4, -3.0e4), float2(3.0e4, 3.0e4));
            rr_mv = clamp(prev_px - (float2(pixel) + first_jitter), -float2(extent), float2(extent));
        }
        motion = float4(delta, clamp(z, 0.0, 6.0e4), 0.0);
    }
    else if (dlss_rr)
    {
        // Pure rotational sky motion vector for DLSS Ray Reconstruction
        float z = dot(first_dir, g_frame.prev_cam_fwd.xyz);
        if (z > 1.0e-4)
        {
            float x = dot(first_dir, g_frame.prev_cam_right.xyz) / max(dot(g_frame.prev_cam_right.xyz, g_frame.prev_cam_right.xyz), 1.0e-20);
            float y = dot(first_dir, g_frame.prev_cam_up.xyz) / max(dot(g_frame.prev_cam_up.xyz, g_frame.prev_cam_up.xyz), 1.0e-20);
            float2 prev_px = float2((x / z * 0.5 + 0.5) * float(extent.x), (0.5 - y / z * 0.5) * float(extent.y));
            rr_mv = clamp(prev_px - (float2(pixel) + first_jitter), -float2(extent), float2(extent));
        }
    }

    // DLSS-RR expects MODULATED noisy HDR radiance; SVGF expects DEMODULATED radiance.
    float3 noisy_out = dlss_rr ? mean : (mean / albedo);
    g_noisy[pixel] = float4(min(noisy_out, float3(6.0e4, 6.0e4, 6.0e4)), 1.0);
    g_guide[pixel] = guide;
    g_motion[pixel] = motion;
    g_albedo[pixel] = float4(albedo, first.selected ? 1.0 : 0.0);

    if (dlss_rr)
    {
        float ndc_depth = 1.0;
        if (first.hit)
        {
            float zn = max(g_frame.rr_params.z, 1.0e-4);
            float zf = max(g_frame.rr_params.w, zn + 1.0);
            float z = max(first.view_depth, zn);
            ndc_depth = saturate((zf * (z - zn)) / max(z * (zf - zn), 1.0e-6));
        }
        g_rr_depth[pixel] = ndc_depth;
        g_rr_mv[pixel] = rr_mv;
        // Sky/background pixels MUST carry a unit normal and unit white diffuse albedo (1,1,1) for DLSS-RR:
        // writing (0,0,0) causes DLSS-RR internal demodulation to divide bright sky radiance by ~0, creating
        // a blazing solar corona/halo around every object silhouette during upscaling.
        g_rr_normals[pixel] = first.hit ? float4(first.rr_normal, first.roughness) : float4(0.0, 0.0, 1.0, 1.0);
        g_rr_diffuse[pixel] = first.hit ? float4(first.diffuse_albedo, 1.0) : float4(1.0, 1.0, 1.0, 1.0);
        g_rr_specular[pixel] = first.hit ? float4(first.specular_albedo, 1.0) : float4(0.0, 0.0, 0.0, 1.0);
    }
}

// --------------------------------------------------------------------------------------- ngr_temporal
// Real-time mode. Reprojects the history with the per-pixel motion, rejects it on instance, depth or
// normal mismatch, and blends. Biased by design (temporal lag); reference mode never runs this pass.
[shader("compute")]
[numthreads(8, 8, 1)]
void ngr_temporal(uint3 tid : SV_DispatchThreadID)
{
    const int2 pixel = int2(tid.xy);
    const int2 extent = int2(g_frame.dims.xy);
    if (pixel.x >= extent.x || pixel.y >= extent.y)
        return;

    float3 cur = g_noisy[pixel].rgb;
    float4 guide = g_guide[pixel];
    float lum = ngr_luminance(cur);

    if (!(guide.z > 0.0))
    {
        // Sky: nothing to denoise.
        g_hist_color_out[pixel] = float4(cur, 1.0);
        g_hist_moments_out[pixel] = float2(lum, lum * lum);
        g_filter_out[pixel] = float4(cur, 0.0);
        return;
    }

    float3 hist_color = float3(0.0, 0.0, 0.0);
    float2 hist_moments = float2(0.0, 0.0);
    float hist_len = 0.0;

    if ((g_frame.counts.y & kNgrFlagResetHistory) == 0u)
    {
        float4 motion = g_motion[pixel];
        float2 prev = float2(pixel) + motion.xy;  // texel-centre coordinates in the previous frame
        float2 base = floor(prev);
        float2 f = prev - base;
        float3 n = ngr_oct_decode(guide.xy);
        float wsum = 0.0;
        for (int j = 0; j < 4; ++j)
        {
            int2 o = int2(j & 1, j >> 1);
            int2 q = int2(base) + o;
            if (q.x < 0 || q.y < 0 || q.x >= extent.x || q.y >= extent.y)
                continue;
            float4 pg = g_guide_prev[q];
            if (pg.w != guide.w)
                continue;
            if (abs(pg.z - motion.z) > 0.05 * max(motion.z, 1.0e-3))
                continue;
            if (dot(ngr_oct_decode(pg.xy), n) < 0.9)
                continue;
            float w = (o.x == 0 ? 1.0 - f.x : f.x) * (o.y == 0 ? 1.0 - f.y : f.y);
            float4 hc = g_hist_color_prev[q];
            hist_color += hc.rgb * w;
            hist_len += hc.a * w;
            hist_moments += g_hist_moments_prev[q] * w;
            wsum += w;
        }
        if (wsum > 1.0e-3)
        {
            hist_color /= wsum;
            hist_moments /= wsum;
            hist_len /= wsum;
        }
        else
        {
            hist_color = float3(0.0, 0.0, 0.0);
            hist_moments = float2(0.0, 0.0);
            hist_len = 0.0;
        }
    }

    float len = min(hist_len + 1.0, kNgrMaxHistory);
    float alpha = 1.0 / len;
    float3 color = lerp(hist_color, cur, alpha);
    float2 moments = lerp(hist_moments, float2(lum, lum * lum), alpha);
    float variance = max(moments.y - moments.x * moments.x, 0.0);

    if (len < 4.0)
    {
        // Too little history for a temporal variance: estimate it spatially and inflate it.
        float m1 = 0.0;
        float m2 = 0.0;
        float cnt = 0.0;
        for (int dy = -1; dy <= 1; ++dy)
        {
            for (int dx = -1; dx <= 1; ++dx)
            {
                int2 q = pixel + int2(dx, dy);
                if (q.x < 0 || q.y < 0 || q.x >= extent.x || q.y >= extent.y)
                    continue;
                float l = ngr_luminance(g_noisy[q].rgb);
                m1 += l;
                m2 += l * l;
                cnt += 1.0;
            }
        }
        m1 /= cnt;
        m2 /= cnt;
        variance = max(variance, max(m2 - m1 * m1, 0.0)) * (4.0 / len);
    }

    g_hist_color_out[pixel] = float4(color, len);
    g_hist_moments_out[pixel] = moments;
    g_filter_out[pixel] = float4(color, min(variance, 6.0e4));
}

// ----------------------------------------------------------------------------------------- ngr_atrous
// World position of a pixel centre at a given view depth. cam_right / cam_up are perpendicular to
// cam_fwd, so the un-normalised view ray has a forward component of exactly 1.
float3 ngr_world_from_depth(int2 pixel, float view_depth)
{
    float2 ndc = float2((float(pixel.x) + 0.5) / float(g_frame.dims.x) * 2.0 - 1.0,
                        1.0 - (float(pixel.y) + 0.5) / float(g_frame.dims.y) * 2.0);
    float3 ray = g_frame.cam_fwd.xyz + g_frame.cam_right.xyz * ndc.x + g_frame.cam_up.xyz * ndc.y;
    return g_frame.cam_pos.xyz + ray * view_depth;
}

// One iteration of a 5x5 B3-spline a-trous filter with instance, normal, plane-distance and
// variance-guided luminance stopping functions. The variance in alpha is filtered alongside.
[shader("compute")]
[numthreads(8, 8, 1)]
void ngr_atrous(uint3 tid : SV_DispatchThreadID)
{
    const int2 pixel = int2(tid.xy);
    const int2 extent = int2(g_frame.dims.xy);
    if (pixel.x >= extent.x || pixel.y >= extent.y)
        return;

    float4 center = g_filter_in[pixel];
    float4 guide = g_guide[pixel];
    if (!(guide.z > 0.0))
    {
        g_filter_out[pixel] = center;
        return;
    }

    // 3x3 Gaussian prefilter of the variance stabilises the luminance weight.
    float var = 0.0;
    float var_w = 0.0;
    for (int dy = -1; dy <= 1; ++dy)
    {
        for (int dx = -1; dx <= 1; ++dx)
        {
            int2 q = pixel + int2(dx, dy);
            if (q.x < 0 || q.y < 0 || q.x >= extent.x || q.y >= extent.y)
                continue;
            float w = (dx == 0 ? 2.0 : 1.0) * (dy == 0 ? 2.0 : 1.0);
            var += g_filter_in[q].a * w;
            var_w += w;
        }
    }
    var /= var_w;

    const float3 n = ngr_oct_decode(guide.xy);
    const float3 p = ngr_world_from_depth(pixel, guide.z);
    const float lum = ngr_luminance(center.rgb);
    const float sigma_l = 4.0 * sqrt(max(var, 0.0)) + 1.0e-3;
    const float sigma_p = 0.01 * guide.z + 1.0e-4;
    const int step = max(g_push.step, 1);

    float3 sum = center.rgb;
    float sum_var = center.a;
    float wsum = 1.0;
    for (int ky = -2; ky <= 2; ++ky)
    {
        for (int kx = -2; kx <= 2; ++kx)
        {
            if (kx == 0 && ky == 0)
                continue;
            int2 q = pixel + int2(kx, ky) * step;
            if (q.x < 0 || q.y < 0 || q.x >= extent.x || q.y >= extent.y)
                continue;
            float4 qg = g_guide[q];
            if (qg.w != guide.w || !(qg.z > 0.0))
                continue;
            int ax = abs(kx);
            int ay = abs(ky);
            float h = (ax == 0 ? 1.0 : (ax == 1 ? 2.0 / 3.0 : 1.0 / 6.0)) * (ay == 0 ? 1.0 : (ay == 1 ? 2.0 / 3.0 : 1.0 / 6.0));
            float wn = pow(saturate(dot(n, ngr_oct_decode(qg.xy))), 16.0);
            float wp = exp(-abs(dot(ngr_world_from_depth(q, qg.z) - p, n)) / sigma_p);
            float4 qc = g_filter_in[q];
            float wl = exp(-abs(ngr_luminance(qc.rgb) - lum) / sigma_l);
            float w = h * wn * wp * wl;
            sum += qc.rgb * w;
            sum_var += qc.a * w * w;
            wsum += w;
        }
    }
    g_filter_out[pixel] = float4(sum / wsum, sum_var / (wsum * wsum));
}

// ------------------------------------------------------------------------------------------- present
// Shared Pro Cinema Color Pipeline (exact match to NOVA WorldRenderer):
//   Exposure + Auto-Exposure -> Bradford LMS Kelvin White Balance -> 18% Middle-Grey Linear Contrast
//   -> Tonemap (NOVA / AgX / ACES / Neutral) -> Lens Vignette -> Black-Anchored Shadow Recovery
//   -> Kodak 2383 Film Print Split-Tone + Subtractive Density -> Saturation -> Linear display output.

float3 ngr_srgb_eotf(float3 c)
{
    c = max(c, 0.0);
    return select(c <= 0.04045, c / 12.92, pow((c + 0.055) / 1.055, 2.4));
}

float3 ngr_srgb_oetf(float3 c)
{
    c = max(c, 0.0);
    return select(c <= 0.0031308, c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055);
}

float3 ngr_white_balance(float3 hdr, float temp, float tint)
{
    if (abs(temp) <= 0.003 && abs(tint) <= 0.003)
        return hdr;
    const float T = clamp(6500.0 * exp2(-temp * 0.85), 2500.0, 14000.0);
    const float invT = 1000.0 / T;
    const float x = (T <= 7000.0)
        ? ((((-4.6070 * invT + 2.9678) * invT) + 0.09911) * invT + 0.244063)
        : ((((-2.0064 * invT + 1.9018) * invT) + 0.24748) * invT + 0.237040);
    const float y = max(-3.000 * x * x + 2.870 * x - 0.275 - tint * 0.032, 0.15);
    const float3 xyz_t = float3(x / y, 1.0, (1.0 - x - y) / y);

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

float3 ngr_linear_contrast(float3 hdr, float contrast)
{
    if (abs(contrast - 1.0) <= 0.003)
        return hdr;
    const float pivot = 0.18;
    const float lum = max(dot(hdr, float3(0.2126, 0.7152, 0.0722)), 1e-5);
    const float lum_c = pivot * pow(lum / pivot, contrast);
    const float3 lum_scaled = hdr * (lum_c / lum);
    const float3 ch_scaled = pivot * pow(max(hdr, 1e-5) / pivot, contrast);
    return max(lerp(lum_scaled, ch_scaled, 0.30), 0.0);
}

// Row-normalized AgX (Troy Sobotka) + optional NOVA Signature Look.
float3 ngr_agx_look(float3 val, bool nova_look)
{
    const float3x3 agx_inset = float3x3(
        0.84236416, 0.07842290, 0.07921294,
        0.04232981, 0.87850114, 0.07916906,
        0.04237768, 0.07843735, 0.87918497
    );
    const float3x3 agx_outset = float3x3(
        1.19704227, -0.09801725, -0.09902501,
       -0.05290407,  1.15186052, -0.09895645,
       -0.05297886, -0.09803982,  1.15101868
    );
    const float min_ev = -12.47393;
    const float max_ev = 4.02607;

    float3 v = mul(agx_inset, max(val, 1e-6));
    v = clamp(log2(v), min_ev, max_ev);
    v = (v - min_ev) / (max_ev - min_ev);
    float3 v2 = v * v;
    float3 v4 = v2 * v2;
    v = 15.5 * v4 * v2 - 40.14 * v4 * v + 31.96 * v4 - 6.868 * v2 * v + 0.4298 * v2 + 0.1191 * v - 0.00232;
    if (nova_look)
    {
        v = saturate(v * float3(1.010, 1.000, 0.985));
        const float3 s_curve = v * v * (3.0 - 2.0 * v);
        v = lerp(v, s_curve, 0.18);
        const float l = dot(v, float3(0.2126, 0.7152, 0.0722));
        const float sat_w = lerp(1.12, 1.24, smoothstep(0.06, 0.35, l));
        v = max(l + sat_w * (v - l), 0.0);
    }
    v = mul(agx_outset, v);
    return saturate(ngr_srgb_eotf(saturate(v)));
}

float3 ngr_aces(float3 x)
{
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

float3 ngr_neutral(float3 color)
{
    const float start_comp = 0.8 - 0.04;
    const float desat = 0.15;
    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    color -= offset;
    float peak = max(color.r, max(color.g, color.b));
    if (peak < start_comp)
        return saturate(color);
    const float d = 1.0 - start_comp;
    float new_peak = 1.0 - d * d / (peak + d - start_comp);
    color *= new_peak / max(peak, 1e-5);
    float g = 1.0 - 1.0 / (desat * (peak - new_peak) + 1.0);
    return saturate(lerp(color, new_peak.xxx, g));
}

// 1x1 Temporal Eye Adaptation (center-weighted 16x9 log2 luminance metering, ~0.005 ms)
[shader("compute")]
[numthreads(1, 1, 1)]
void ngr_ae(uint3 tid : SV_DispatchThreadID)
{
    const float base_exp = max(g_push.exposure, 1e-4);
    const bool remod = (g_push.flags & kNgrPushRemodulate) != 0u;
    float log_sum = 0.0;
    float w_sum = 0.0;
    for (int iy = 0; iy < 9; ++iy)
    {
        const float vy = (float(iy) + 0.5) / 9.0;
        for (int ix = 0; ix < 16; ++ix)
        {
            const float vx = (float(ix) + 0.5) / 16.0;
            const float dx = vx - 0.5;
            const float dy = vy - 0.5;
            const float w = exp(-(dx * dx + dy * dy) * 3.0);
            float3 s = g_present_color.SampleLevel(float2(vx, vy), 0.0).rgb;
            if (remod)
                s *= g_present_albedo.SampleLevel(float2(vx, vy), 0.0).rgb;
            if (!ngr_finite3(s))
                s = float3(0.0, 0.0, 0.0);
            s = max(s, 0.0) * base_exp;
            const float lum = dot(s, float3(0.2126, 0.7152, 0.0722));
            log_sum += clamp(log2(max(lum, 1e-5)), -12.0, 3.0) * w;
            w_sum += w;
        }
    }
    const float cur = log_sum / max(w_sum, 1e-4);
    const float4 prev = g_ae_rw[uint2(0, 0)];
    float adapted = cur;
    if (g_push.step == 0 && abs(prev.b - 12345.0) <= 0.5 && abs(prev.r) < 64.0)
    {
        const float dt = clamp(g_push.dt, 1.0 / 240.0, 0.25);
        const float rate = (cur > prev.r) ? 2.2 : 1.1;
        adapted = lerp(prev.r, cur, 1.0 - exp(-dt * rate));
    }
    const float avg_lum = exp2(adapted);
    const float desired_gain = clamp(0.175 / max(avg_lum, 1e-5), 1.0 / 16.0, 16.0);
    const float ae_gain = lerp(1.0, desired_gain, saturate(g_frame.grade_b.x));
    g_ae_rw[uint2(0, 0)] = float4(adapted, 0.0, 12345.0, ae_gain);
}

struct NgrPresentVsOut
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

// SV_VulkanVertexID is gl_VertexIndex itself; SV_VertexID would subtract gl_BaseVertex and require
// the shaderDrawParameters device feature.
[shader("vertex")]
NgrPresentVsOut ngr_present_vs(uint vertex_id : SV_VulkanVertexID)
{
    NgrPresentVsOut o;
    float2 uv = float2(float((vertex_id << 1u) & 2u), float(vertex_id & 2u));
    o.position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    o.uv = uv;
    return o;
}

float3 ngr_present_tonemap_at(float2 uv, float eff_exp, uint tm_mode)
{
    float3 c = g_present_color.SampleLevel(uv, 0.0).rgb;
    if ((g_push.flags & kNgrPushRemodulate) != 0u)
        c *= g_present_albedo.SampleLevel(uv, 0.0).rgb;
    if (!ngr_finite3(c))
        c = float3(0.0, 0.0, 0.0);
    float3 hdr = max(c, float3(0.0, 0.0, 0.0)) * eff_exp;
    hdr = ngr_white_balance(hdr, g_frame.grade_a.x, g_frame.grade_a.y);
    hdr = ngr_linear_contrast(hdr, g_frame.grade_a.z);
    return (tm_mode == 1u) ? ngr_aces(hdr)
         : (tm_mode == 2u) ? ngr_neutral(hdr)
                           : ngr_agx_look(hdr, tm_mode == 3u);
}

float4 ngr_wet_drop_layer(float2 uv, float aspect, float t, float2 grid, float seed, float wet_amt)
{
    const float col_id = floor(uv.x * grid.x);
    const float2 cn = ngr_hash22(float2(col_id, seed * 19.17));
    const float col_t = t * (0.62 + 0.78 * cn.x) + cn.y * 6.2831853;
    const float col_scroll = (col_t - 0.60 * sin(col_t) - 0.14 * sin(2.0 * col_t)) * 0.34;

    const float2 st = float2(uv.x * grid.x, uv.y * grid.y - col_scroll);
    const float2 id = floor(st);
    const float2 gv = frac(st) - 0.5;
    const float2 n  = ngr_hash22(id + float2(seed * 31.7, seed * 17.3));
    const float2 n2 = ngr_hash22(id * 1.73 + float2(seed * 11.3, seed * 43.1));

    const float life = saturate((wet_amt - (1.0 - n2.x) * 0.56) / 0.44);
    if (life <= 0.002)
        return float4(0.0, 0.0, 0.0, 0.0);

    const float base_x = (n.x - 0.5) * 0.44;
    const float wiggle = sin(uv.y * 19.0 + n.y * 6.2831853) * 0.080
                       + sin(uv.y * 43.0 + n.x * 12.56637) * 0.032;
    const float drop_x = base_x + wiggle * (0.48 - abs(base_x));
    const float drop_y = (n.y - 0.5) * 0.24;

    const float iso_x = aspect * grid.y / max(grid.x, 1.0e-4);
    const float2 d_raw = gv - float2(drop_x, drop_y);
    const float2 d = float2(d_raw.x * iso_x, d_raw.y);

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
    const float radial_t = saturate(dist / max(r, 1.0e-4));
    const float2 drop_n = (dist < r) ? (dt / max(r, 1.0e-4)) * (0.55 + 0.65 * radial_t * radial_t) * drop_mask : float2(0.0, 0.0);

    const float above = drop_y - gv.y;
    const float trail_fade = smoothstep(0.0, 0.04, above) * smoothstep(drop_y + 0.48, drop_y + 0.08, above);
    const float trail_w = r * lerp(0.86, 0.26, saturate(above * 1.45));
    const float wipe = smoothstep(trail_w, trail_w * 0.12, abs(d.x)) * trail_fade * life;

    const float bead_freq = 10.5;
    const float bead_id = floor(st.y * bead_freq);
    const float2 bn = ngr_hash22(float2(bead_id, id.x * 7.3 + id.y * 13.1 + seed * 5.7));
    const float bead_present = smoothstep(0.32, 0.48, bn.x);
    const float bead_y = (frac(st.y * bead_freq) - 0.5 + (bn.y - 0.5) * 0.38) / bead_freq;
    const float bead_x = d.x + (bn.x - 0.5) * r * 0.28;
    const float2 bead_d = float2(bead_x, bead_y);
    const float bead_r = r * lerp(0.34, 0.14, saturate(above * 1.65)) * (0.75 + 0.50 * bn.y);
    const float bead_dist = length(bead_d);
    const float bead_mask = smoothstep(bead_r, bead_r * 0.52, bead_dist)
                          * trail_fade * smoothstep(r * 0.85, r * 1.55, above) * bead_present * life * 0.88;
    const float2 bead_n = (bead_dist < bead_r) ? (bead_d / max(bead_r, 1.0e-4)) * bead_mask * 0.62 : float2(0.0, 0.0);

    const float total_m = saturate(max(drop_mask, bead_mask));
    const float2 total_n = drop_n + bead_n * (1.0 - drop_mask);
    return float4(total_n.x, total_n.y, total_m, wipe);
}

float3 ngr_wet_spray_layer(float2 uv, float aspect, float t, float2 grid, float seed, float strength)
{
    const float2 st = float2(uv.x * grid.x, uv.y * grid.y - t * 0.032);
    const float2 id = floor(st);
    const float2 gv = frac(st) - 0.5;
    const float2 n  = ngr_hash22(id + float2(seed * 23.1, seed * 41.7));
    const float2 n2 = ngr_hash22(id * 1.91 + float2(seed * 7.7, seed * 53.3));

    const float life = saturate((strength - (1.0 - n2.x) * 0.65) / 0.35);
    if (life <= 0.002)
        return float3(0.0, 0.0, 0.0);

    const float iso_x = aspect * grid.y / max(grid.x, 1.0e-4);
    const float2 off = (n - 0.5) * 0.56;
    const float2 d = float2((gv.x - off.x) * iso_x, gv.y - off.y);
    const float r = lerp(0.055, 0.175, n2.y * n2.y) * sqrt(life);
    const float dist = length(d);
    const float m = smoothstep(r, r * 0.55, dist) * life;
    const float2 dn = (dist < r) ? (d / max(r, 1.0e-4)) * m : float2(0.0, 0.0);
    return float3(dn.x, dn.y, m);
}

float3 ngr_apply_wet_camera_lens(float3 col, float2 uv, float eff_exp, uint tm_mode)
{
    const float wet    = saturate(g_frame.underwater_lens.x);
    const float splash = saturate(g_frame.underwater_lens.y);
    const float drip_t = g_frame.underwater_lens.z;
    const float subm   = g_frame.underwater_lens.w;

    if (wet <= 0.002 && splash <= 0.002)
        return col;

    const float2 dims_f = max(float2(g_frame.dims.xy), float2(1.0, 1.0));
    const float aspect = dims_f.x / dims_f.y;
    const float2 px = 1.0 / dims_f;
    const float2 centered = (uv - 0.5) * float2(aspect, 1.0);
    const float rad = length(centered);
    const float edge_mask = smoothstep(0.14, 0.86, rad);

    const float3 sdir = ngr_safe_normalize(g_frame.sun_dir.xyz, float3(0.0, 1.0, 0.0));
    const float3 cr = ngr_safe_normalize(g_frame.cam_right.xyz, float3(1.0, 0.0, 0.0));
    const float3 cu = ngr_safe_normalize(g_frame.cam_up.xyz, float3(0.0, 1.0, 0.0));
    const float3 cf = ngr_safe_normalize(g_frame.cam_fwd.xyz, float3(0.0, 0.0, -1.0));
    const float3 sun_cam = float3(dot(sdir, cr), -dot(sdir, cu), max(dot(sdir, cf), 0.25));
    const float3 light_dir = normalize(lerp(float3(-0.26, -0.74, 0.62), normalize(sun_cam), 0.55));
    const float3 glint_tint = float3(0.92, 0.97, 1.00);

    const float sp2 = splash * splash;
    float2 splash_n = float2(0.0, 0.0);
    float splash_foam = 0.0;
    if (splash > 0.005)
    {
        const float wave_a = sin(uv.y * 24.0 - drip_t * 22.0 + sin(uv.x * 12.0 + drip_t * 5.0) * 1.4);
        const float wave_b = cos(uv.x * 18.0 + uv.y * 13.0 - drip_t * 17.0);
        splash_n = float2(wave_b * 0.65, wave_a * 0.80 - 0.28) * sp2 * (0.40 + 0.65 * edge_mask);
        const float2 radial_uv = uv - centered * (0.042 * sp2) + float2(0.0, -drip_t * 0.24);
        const float3 burst_spray = ngr_wet_spray_layer(radial_uv, aspect, drip_t * 3.4, float2(30.0, 17.0), 9.4, splash * (0.50 + 0.55 * edge_mask));
        splash_n += burst_spray.xy * (0.82 * splash);
        splash_foam = burst_spray.z * splash * (0.40 + 0.55 * edge_mask);
    }

    if (subm > 0.5)
    {
        float3 out_c = col;
        const float housing_edge = smoothstep(0.52, 0.96, rad);
        if (housing_edge > 0.01 && splash <= 0.005)
        {
            const float2 ca_uv = (uv - 0.5) * (0.0032 * housing_edge);
            return saturate(float3(
                ngr_present_tonemap_at(saturate(uv + ca_uv), eff_exp, tm_mode).r,
                col.g,
                ngr_present_tonemap_at(saturate(uv - ca_uv), eff_exp, tm_mode).b));
        }
        if (splash > 0.004)
        {
            const float plunge = smoothstep(0.0, 0.85, splash);
            const float2 bub_uv1 = float2(uv.x + sin(uv.y * 9.0 + drip_t * 3.8) * 0.014 * plunge, uv.y + drip_t * 0.38);
            const float2 bub_uv2 = float2(uv.x + cos(uv.y * 14.0 - drip_t * 5.2) * 0.010 * plunge, uv.y + drip_t * 0.62);
            const float3 bub_lg = ngr_wet_spray_layer(bub_uv1, aspect, 0.0, float2(16.0, 10.0), 17.3, plunge * (0.55 + 0.55 * edge_mask));
            const float3 bub_sm = ngr_wet_spray_layer(bub_uv2, aspect, 0.0, float2(34.0, 20.0), 29.7, plunge * (0.65 + 0.45 * edge_mask));
            const float bub_mask = saturate(max(bub_lg.z, bub_sm.z * 0.85));
            const float2 bub_n = bub_lg.xy * 1.10 + bub_sm.xy * (0.65 * (1.0 - bub_lg.z * 0.6));
            const float2 total_sub_n = splash_n * 0.95 + bub_n * (0.85 * plunge);
            const float2 refr_uv = saturate(uv - total_sub_n * float2(0.032 / max(aspect, 0.5), 0.032));
            const float2 disp = total_sub_n * 0.0022;
            float3 refr_c = float3(
                ngr_present_tonemap_at(saturate(refr_uv + disp), eff_exp, tm_mode).r,
                ngr_present_tonemap_at(refr_uv, eff_exp, tm_mode).g,
                ngr_present_tonemap_at(saturate(refr_uv - disp), eff_exp, tm_mode).b);
            const float surge_blur = plunge * (0.26 + 0.42 * edge_mask);
            const float blur_r = lerp(2.0, 8.5, plunge);
            float3 b_acc = refr_c * 0.36
                         + ngr_present_tonemap_at(saturate(refr_uv + float2( blur_r,  blur_r) * px), eff_exp, tm_mode) * 0.16
                         + ngr_present_tonemap_at(saturate(refr_uv + float2(-blur_r,  blur_r) * px), eff_exp, tm_mode) * 0.16
                         + ngr_present_tonemap_at(saturate(refr_uv + float2( blur_r, -blur_r) * px), eff_exp, tm_mode) * 0.16
                         + ngr_present_tonemap_at(saturate(refr_uv + float2(-blur_r, -blur_r) * px), eff_exp, tm_mode) * 0.16;
            out_c = lerp(refr_c, b_acc, surge_blur * (1.0 - bub_mask * 0.65));
            const float b_len = length(bub_n);
            const float bub_ring = smoothstep(0.42, 0.92, b_len) * bub_mask;
            const float3 bn3 = normalize(float3(bub_n.x, bub_n.y, sqrt(max(0.08, 1.0 - saturate(b_len * b_len * 0.80)))));
            const float bub_spec = pow(saturate(dot(bn3, light_dir)), 64.0) * bub_mask;
            const float3 foam_tint = float3(0.76, 0.93, 0.98);
            const float froth_veil = plunge * plunge * (0.08 + 0.24 * edge_mask) + splash_foam * 0.22;
            out_c = lerp(out_c, foam_tint, saturate(froth_veil));
            out_c += foam_tint * (bub_ring * 0.34 * plunge) + glint_tint * (bub_spec * 0.72 * plunge);
        }
        return saturate(out_c);
    }

    const float4 hero_drops = ngr_wet_drop_layer(uv, aspect, drip_t * 1.05, float2(11.0, 3.8), 1.37, wet);
    const float4 mid_drops  = ngr_wet_drop_layer(uv, aspect, drip_t * 1.52, float2(18.5, 6.2), 5.83, wet * 0.95);
    const float3 fine_spray = ngr_wet_spray_layer(uv, aspect, drip_t * 0.65, float2(38.0, 22.0), 3.19,
                                                  saturate(wet * (0.45 + 0.55 * edge_mask) + splash * 0.55));

    const float drop_mask = saturate(max(max(hero_drops.z, mid_drops.z * 0.92), fine_spray.z * 0.76));
    const float wipe_mask = saturate(max(hero_drops.w, mid_drops.w * 0.85) + hero_drops.z + mid_drops.z);
    const float2 drop_n = hero_drops.xy * 1.05
                        + mid_drops.xy * (0.84 * (1.0 - hero_drops.z * 0.68))
                        + fine_spray.xy * (0.48 * (1.0 - saturate(hero_drops.z + mid_drops.z)));
    const float2 total_n = drop_n + splash_n * 0.82;

    const float mist_base = smoothstep(0.05, 0.92, wet) * (0.36 + 0.58 * edge_mask) + sp2 * 0.24;
    const float mist_mask = saturate(mist_base * (1.0 - wipe_mask * 0.92));

    float3 base_c = col;
    if (mist_mask > 0.008)
    {
        const float r1 = lerp(3.0, 10.5, mist_mask);
        const float r2 = r1 * 0.56;
        float3 fog_blur = col * 0.16;
        fog_blur += ngr_present_tonemap_at(saturate(uv + float2( r1,  0.0) * px), eff_exp, tm_mode) * 0.105;
        fog_blur += ngr_present_tonemap_at(saturate(uv + float2(-r1,  0.0) * px), eff_exp, tm_mode) * 0.105;
        fog_blur += ngr_present_tonemap_at(saturate(uv + float2( 0.0,  r1) * px), eff_exp, tm_mode) * 0.105;
        fog_blur += ngr_present_tonemap_at(saturate(uv + float2( 0.0, -r1) * px), eff_exp, tm_mode) * 0.105;
        fog_blur += ngr_present_tonemap_at(saturate(uv + float2( r2,  r2) * px), eff_exp, tm_mode) * 0.105;
        fog_blur += ngr_present_tonemap_at(saturate(uv + float2(-r2,  r2) * px), eff_exp, tm_mode) * 0.105;
        fog_blur += ngr_present_tonemap_at(saturate(uv + float2( r2, -r2) * px), eff_exp, tm_mode) * 0.105;
        fog_blur += ngr_present_tonemap_at(saturate(uv + float2(-r2, -r2) * px), eff_exp, tm_mode) * 0.105;
        const float scene_lum = saturate(dot(fog_blur, float3(0.2126, 0.7152, 0.0722)));
        const float3 humid_veil = lerp(float3(0.10, 0.14, 0.17), float3(0.82, 0.91, 0.96), smoothstep(0.02, 0.65, scene_lum));
        const float3 misted = lerp(fog_blur, humid_veil, mist_mask * 0.22);
        base_c = lerp(col, misted, saturate(mist_mask * 0.92));
    }

    const float refract_w = saturate(drop_mask + sp2 * 0.85 + splash_foam * 0.72);
    if (refract_w > 0.004)
    {
        const float2 refr_shift = total_n * float2(0.036 / max(aspect, 0.5), 0.036);
        const float2 uv_g = saturate(uv - refr_shift);
        const float2 disp = refr_shift * 0.024;
        float3 refr_c = float3(
            ngr_present_tonemap_at(saturate(uv_g - disp), eff_exp, tm_mode).r,
            ngr_present_tonemap_at(uv_g, eff_exp, tm_mode).g,
            ngr_present_tonemap_at(saturate(uv_g + disp), eff_exp, tm_mode).b);
        const float n_len2 = dot(total_n, total_n);
        const float n_len = sqrt(n_len2);
        const float nz = sqrt(max(0.08, 1.0 - saturate(n_len2 * 0.80)));
        const float3 N = normalize(float3(total_n.x, total_n.y, nz));
        const float rim_edge = smoothstep(0.58, 0.96, n_len) * drop_mask;
        const float bg_lum = saturate(dot(refr_c, float3(0.2126, 0.7152, 0.0722)));
        const float rim_shade = lerp(1.06, 0.88, smoothstep(0.12, 0.65, bg_lum));
        refr_c *= lerp(1.0, rim_shade, rim_edge);
        const float spec_pin = pow(saturate(dot(N, light_dir)), 96.0) * (drop_mask * 0.90 + splash_foam * 0.55);
        const float bottom_caustic = saturate(total_n.y) * rim_edge * (0.04 + 0.14 * bg_lum);
        refr_c += glint_tint * (spec_pin * (0.28 + 0.55 * bg_lum) + bottom_caustic)
                + float3(0.80, 0.92, 0.97) * (splash_foam * 0.14);
        base_c = lerp(base_c, refr_c, refract_w);
    }

    return saturate(base_c);
}

[shader("fragment")]
float4 ngr_present_fs(NgrPresentVsOut input) : SV_Target0
{
    float3 c = g_present_color.SampleLevel(input.uv, 0.0).rgb;
    if ((g_push.flags & kNgrPushRemodulate) != 0u)
        c *= g_present_albedo.SampleLevel(input.uv, 0.0).rgb;
    if (!ngr_finite3(c))
        c = float3(0.0, 0.0, 0.0);
    c = max(c, float3(0.0, 0.0, 0.0));

    if ((g_push.flags & kNgrPushFurnaceView) != 0u)
    {
        // White furnace read-out: mid grey inside +-1 %, red when energy is gained, blue when lost.
        float err = ngr_luminance(c) - 1.0;
        float3 view = float3(0.5, 0.5, 0.5);
        if (err > 0.01)
            view = lerp(float3(0.5, 0.5, 0.5), float3(1.0, 0.0, 0.0), saturate(err * 10.0));
        else if (err < -0.01)
            view = lerp(float3(0.5, 0.5, 0.5), float3(0.0, 0.0, 1.0), saturate(-err * 10.0));
        return float4(view, 1.0);
    }
    if ((g_push.flags & kNgrPushRaw) != 0u)
        return float4(saturate(c * g_push.exposure), 1.0);

    // 1. Exposure + Temporal Eye Adaptation
    float ae_gain = 1.0;
    if (g_frame.grade_b.x > 0.004)
    {
        const float4 ae = g_ae_read.Load(int3(0, 0, 0));
        if (abs(ae.b - 12345.0) <= 0.5 && ae.a > 0.01)
            ae_gain = ae.a;
    }
    float3 hdr = c * (g_push.exposure * ae_gain);

    // 2. Bradford LMS Kelvin White Balance + Scene-Linear 18%-Pivot Contrast (pre-tonemap)
    hdr = ngr_white_balance(hdr, g_frame.grade_a.x, g_frame.grade_a.y);
    hdr = ngr_linear_contrast(hdr, g_frame.grade_a.z);

    // 3. Filmic Tonemapper (0 = AgX, 1 = ACES, 2 = Neutral, 3 = NOVA Look)
    const uint tm_mode = (g_push.flags & kNgrPushTonemapMask) >> kNgrPushTonemapShift;
    const float eff_exp = g_push.exposure * ae_gain;
    float3 out_lin = (tm_mode == 1u) ? ngr_aces(hdr)
                   : (tm_mode == 2u) ? ngr_neutral(hdr)
                                     : ngr_agx_look(hdr, tm_mode == 3u);

    // 3b. Photorealistic Wet Camera Lens Material (dive-in plunge bubbles + breach spray + dripping droplets + wiped fog)
    out_lin = ngr_apply_wet_camera_lens(out_lin, input.uv, eff_exp, tm_mode);

    // 4. Physical Lens Vignette + Perceptual Display-Space Finishing
    const float vig = g_frame.grade_b.w;
    if (vig > 0.002)
        out_lin *= 1.0 - vig * smoothstep(0.35, 0.71, distance(input.uv, float2(0.5, 0.5)));

    const float shadow_lift = g_frame.grade_a.w;
    const float lumina_k = g_frame.grade_b.y;
    const float sat_k = g_frame.grade_b.z;
    if (shadow_lift > 0.004 || lumina_k > 0.004 || abs(sat_k - 1.0) > 0.004)
    {
        float3 g = ngr_srgb_oetf(saturate(out_lin));
        if (shadow_lift > 0.004)
        {
            const float3 inv_g = 1.0 - g;
            const float3 toe = smoothstep(0.0, 0.055, g) * (inv_g * inv_g * inv_g);
            g = saturate(g + toe * (shadow_lift * 0.26));
        }
        if (lumina_k > 0.004)
        {
            const float lm = dot(g, float3(0.2126, 0.7152, 0.0722));
            const float sh_w = smoothstep(0.02, 0.14, lm) * (1.0 - smoothstep(0.14, 0.44, lm)) * (0.060 * lumina_k);
            const float hi_w = smoothstep(0.46, 0.84, lm) * (1.0 - smoothstep(0.88, 0.99, lm)) * (0.055 * lumina_k);
            g = saturate(g + float3(-0.014, 0.002, 0.024) * sh_w + float3(0.024, 0.011, -0.019) * hi_w);
            const float cmax = max(g.r, max(g.g, g.b));
            const float cmin = min(g.r, min(g.g, g.b));
            const float sat_cur = (cmax - cmin) / max(cmax, 1e-4);
            const float density = 1.0 - sat_cur * sat_cur * (0.09 * lumina_k) * smoothstep(0.10, 0.55, lm);
            g *= density;
            const float lm2 = dot(g, float3(0.2126, 0.7152, 0.0722));
            const float vib = (1.0 - sat_cur) * (0.20 * lumina_k) * smoothstep(0.06, 0.28, lm2) * (1.0 - smoothstep(0.85, 0.99, lm2));
            g = saturate(lerp(lm2.xxx, g, 1.0 + vib));
        }
        if (abs(sat_k - 1.0) > 0.004)
        {
            const float gl = dot(g, float3(0.2126, 0.7152, 0.0722));
            g = saturate(lerp(gl.xxx, g, sat_k));
        }
        out_lin = ngr_srgb_eotf(g);
    }

    // 5. Clean Outer-Only Selection Silhouette Outline (matches WorldRenderer UE5/Blender cyan contour, 0 extra VRAM!)
    if ((g_push.flags & kNgrPushHasSelection) != 0u)
    {
        const float m0 = g_present_albedo.SampleLevel(input.uv, 0.0).a;
        const float outside = saturate(1.0 - smoothstep(0.30, 0.70, m0));
        if (outside > 0.001)
        {
            const float2 texel = 1.0 / max(float2(g_frame.dims.xy), float2(1.0, 1.0));
            float inner_max = 0.0;
            float inner_avg = 0.0;
            float outer_avg = 0.0;
            [unroll]
            for (int i = 0; i < 8; ++i)
            {
                const float a = float(i) * 0.78539816;
                const float2 dir = float2(cos(a), sin(a));
                const float s_in  = g_present_albedo.SampleLevel(saturate(input.uv + dir * texel * 1.65), 0.0).a;
                const float s_out = g_present_albedo.SampleLevel(saturate(input.uv + dir * texel * 3.40), 0.0).a;
                inner_max = max(inner_max, s_in);
                inner_avg += s_in;
                outer_avg += s_out;
            }
            inner_avg *= 0.125;
            outer_avg *= 0.125;
            const float core = saturate((inner_max * 0.72 + inner_avg * 0.28) * outside * 1.45);
            const float halo = smoothstep(0.05, 0.85, (inner_avg * 0.55 + outer_avg * 0.45) * outside);
            const float3 glow_core = float3(0.24, 0.88, 1.00);
            const float3 glow_halo = float3(0.08, 0.62, 0.92);
            out_lin = lerp(out_lin, glow_core, core * 0.85);
            out_lin = saturate(out_lin + glow_halo * (halo * 0.22));
        }
    }
    return float4(saturate(out_lin), 1.0);
}
