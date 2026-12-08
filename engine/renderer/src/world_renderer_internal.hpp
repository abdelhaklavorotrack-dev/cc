#pragma once

#include "nova/renderer/world_renderer.hpp"

#include "nova/core/assert.hpp"
#include "nova/core/log.hpp"
#include "nova/renderer/lod.hpp"
#include "nova/renderer/png_image.hpp"


#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <memory>
#include <ranges>
#include <unordered_map>
#include <span>
#include <thread>
#include <vector>

namespace nova::renderer {

using math::Mat4;
using math::Vec3;

// Must match FrameData in world.slang (std140: matrices then float4s).
struct FrameData {
    Mat4 view_proj;
    Mat4 light_view_proj;
    Mat4 height_view_proj;
    f32 camera_pos[4];
    f32 camera_right[4];
    f32 camera_up[4];
    f32 camera_forward[4];
    f32 sun_dir[4];
    f32 sun_color[4];
    f32 sky_zenith[4];
    f32 sky_horizon[4];
    f32 ground_color[4];
    f32 camera_clip[4];
    f32 height_params[4];
    f32 post_params[4];
    f32 screen[4];
    f32 point_light[4]; // xyz position, w range
    f32 point_color[4]; // rgb radiance, w crosshair size (px)
    f32 output_size[4]; // back-buffer pixels
    Mat4 prev_view_proj;
    f32 rt_params[4];  // frame index, sun angular radius, indirect intensity, flags (bits)
    f32 rt_params2[4]; // GI ray length, AO radius, history reset, GI rays per pixel
    f32 rt_params3[4]; // sun shadow ray length
    f32 taa[4];        // jitter (uv), history valid, enabled
    f32 aa_params[4];  // x = AntiAliasing (0..3), y = selection active, z = resident lights, w = physical sky gate (1=on, 0=flat)
    f32 water_params[4]; // wave height, wavelength, choppiness, wind direction radians
    f32 water_deep[4]; // deep-water color, foam intensity
    f32 water_shallow[4]; // shallow-water color
    f32 lens_params[4];   // x vignette, y chromatic_aberration, z distortion, w film_grain
    f32 dof_params[4];    // x dof_strength, y focus_distance (m), z aperture_fstop, w letterbox_aspect
    f32 glass_params[4];
    f32 liquid_params[4];
    f32 liquid_tint[4];
    f32 liquid_wave[4];
    f32 liquid_wave2[4];
    f32 bottle_dims[4];
    Mat4 bottle_inv;
    f32 atmo_params[4];  // x air (Rayleigh), y dust (Mie), z ozone, w cloud coverage
    f32 cloud_params[4]; // x size (scale), y spread (dispersion), z altitude (km), w optical density
    f32 hdri_params[4];  // x intensity (>0 active), y rotation_rad, z backdrop_blur_mip, w bg_brightness
    f32 water_fx[32][4]; // 16 water interaction emitters x 2 float4 (see WorldSettings::water_fx)
    f32 dissolve_plane[4];  // xyz unit normal into dissolved zone, w plane offset
    f32 dissolve_params[4]; // x edge_noise amplitude, yzw subtle frontier rim color (linear RGB)
    // NOVA DIV (Dynamic Influence Volumes): [0..2] = xyz centre, w radius (m) of moving TLAS casters;
    // [3] = x/y/z reserved, w = active volume count (0..3). See nova_dyn_affected() in 01_common_sky.slang.
    f32 dyn_influence[4][4];
    // Underwater optical camera state: x submersion (0..1), y water_level_y (m), z camera_depth (m), w water_active (0/1)
    f32 underwater_params[4];
    // Wet camera lens optical state: x wetness (0..1), y splash spray (0..1), z drip_time (s), w submerged_now (0/1)
    f32 underwater_lens[4];
    // DLSS / DLAA: x material texture mip bias (log2(render / output) - 1 while DLSS resolves, else 0), yzw reserved
    f32 dlss_params[4];
};
static_assert(sizeof(FrameData) == 192 + 16 * 16 + 64 + 10 * 16 + 6 * 16 + 64 + 48 + 32 * 16 + 32 + 64 + 32 + 16);
static_assert(offsetof(FrameData, view_proj) == 0 && offsetof(FrameData, light_view_proj) == 64 &&
              offsetof(FrameData, height_view_proj) == 128 && offsetof(FrameData, camera_pos) == 192 &&
              offsetof(FrameData, prev_view_proj) == 448 && offsetof(FrameData, rt_params) == 512 &&
              offsetof(FrameData, taa) == 560 && offsetof(FrameData, aa_params) == 576 &&
              offsetof(FrameData, water_params) == 592 && offsetof(FrameData, water_deep) == 608 &&
              offsetof(FrameData, water_shallow) == 624 && offsetof(FrameData, lens_params) == 640 &&
              offsetof(FrameData, dof_params) == 656 &&
              offsetof(FrameData, glass_params) == 672 &&
              offsetof(FrameData, liquid_params) == 688 &&
              offsetof(FrameData, liquid_tint) == 704 &&
              offsetof(FrameData, liquid_wave) == 720 &&
              offsetof(FrameData, liquid_wave2) == 736 &&
              offsetof(FrameData, bottle_dims) == 752 &&
              offsetof(FrameData, bottle_inv) == 768 &&
              offsetof(FrameData, atmo_params) == 832 &&
              offsetof(FrameData, cloud_params) == 848 &&
              offsetof(FrameData, hdri_params) == 864 &&
              offsetof(FrameData, water_fx) == 880,
              "FrameData member offsets must match std140 FrameData in world.slang");

// RT hit shading reads vertices through shader pointers as floats (world.slang kRtVertexFloats).
static_assert(sizeof(Vertex) == 64 && offsetof(Vertex, normal) == 12 && offsetof(Vertex, color) == 24 &&
              offsetof(Vertex, uv) == 40 && offsetof(Vertex, tangent) == 48,
              "Vertex layout must match kRtVertexFloats offsets in world.slang");
struct RtInstanceGpu {
    u64 vertices;
    u64 indices;
    f32 albedo[4];   // rgb, a = 1 multiplies vertex colour (procedural materials)
    f32 emissive[4]; // rgb
    f32 pbr[4];      // x = metallic, y = roughness (for multi-bounce Path Tracing!)
    f32 volume[4];   // rgb Beer-Lambert sigma_a (1/m, KHR_materials_volume), w = 1 thin-walled sheet
};
static_assert(sizeof(RtInstanceGpu) == 80);

struct LookDevFrameGpu {
    Mat4 view_proj;
    f32 camera_pos[4];
    f32 bg_params[4];
};
static_assert(sizeof(LookDevFrameGpu) == 96);

struct LookDevPushGpu {
    Mat4 model;
    f32 base_color[4];
    f32 pbr[4];      // x = metallic, y = roughness, z = normal_scale, w = ao_strength
    f32 optical[4];  // x = transmission, y = ior, z = clearcoat, w = alpha_cutoff
    f32 emissive[4]; // xyz = emissive_factor, w = uv_tile
};
static_assert(sizeof(LookDevPushGpu) == 128);

constexpr u32 kRtFlagHybridShadows = 1u;
constexpr u32 kRtFlagReflections = 2u;
constexpr u32 kRtFlagIdleStill = 16u;    // bit 4: camera + lighting + TLAS are stationary -> progressive QMC idle accumulation!
constexpr u32 kRtFlagSceneStatic = 32u;  // bit 5: lighting + TLAS static (only camera moving) -> unbiased hybrid reprojection!
constexpr u32 kRtFlagPrevRadiance = 64u; // bit 6: previous frame's resolved HDR radiance (binding 6) valid for Infinite-Bounce GI!
constexpr u32 kRtFlagPathTrace = 128u;   // bit 7: NOVA Real-Time & Ground-Truth Multi-Bounce Path Tracer (F10) mode!
constexpr u32 kRtFlagPtDenoise = 256u;   // bit 8: Real-Time PT (Albedo-Demodulated Radiance Cache + SVGF)!
constexpr u32 kRtFlagPtStill = 512u;     // bit 9: PT stationary -> ramp to full 5-bounce unbiased RGBA32F convergence!
constexpr u32 kRtFlagPtFullresGi = 1024u; // bit 10: Idle Full-Res unbiased GI convergence (0 extra VRAM, reuses shadow_hist)!
constexpr u32 kRtFlagPtRestir = 2048u;    // bit 11: Full-Res Temporal+Spatial ReSTIR DI for MegaLights in Path Tracing!
constexpr u32 kRtFlagDebugWrc = 4096u;    // bit 12: Visualize live GPU-driven NOVA World Radiance Cache (SHaRC / Lumen)!
constexpr u32 kRtFlagPtExactNeeShift = 27u; // bits 27..28: exact direct-NEE light budget (0 = legacy 8, 1/2/3 = 1/2/4)
constexpr u32 kRtFlagHasGlass = 1u << 26u; // bit 26: TLAS contains refractive dielectric (glass/liquid/ice) -> enable glass shadow pass-through!
constexpr u32 kWrcSlots = 262144u;        // 2^18 spatial hash slots x 8 u32 = 8 MB VRAM
constexpr u32 kWrcUintsPerSlot = 8u;
constexpr f32 kEmissiveScale = 4.0f;     // Must match kEmissiveScale in world.slang!

// NOVA Clustered Forward+ (16x9x24 = 3,456 froxels) + MegaLights RT constants (must match world.slang!).
constexpr u32 kClusterX = 16u;
constexpr u32 kClusterY = 9u;
constexpr u32 kClusterZ = 24u;
constexpr u32 kClusterCount = kClusterX * kClusterY * kClusterZ;
constexpr u32 kMaxLightsPerCluster = 64u;
constexpr u32 kMaxSceneLights = 4096u;
constexpr f32 kClusterZNear = 0.30f;

enum RtShaderSlot {
    kRtMainVS, kRtMainFS, kRtAssetOpaqueFS, kRtAssetFS, kRtSkyVS, kRtSkyFS, kRtPostVS,
    kRtPrepassFS, kRtPrepassTwoSidedFS,
    kRtPrepassAssetOpaqueFS, kRtPrepassAssetOpaqueTwoSidedFS,
    kRtPrepassAssetFS, kRtPrepassAssetTwoSidedFS,
    kRtShadowFS, kRtGiFS, kRtMegaLightsFS, kRtPathTraceFS, kRtPtRestirFS, kRtPtDirectFS, kRtPtGiFS,
    kRtPtTemporalFS, kRtPtTemporalGiFS, kRtPtDenoiseDirect1FS, kRtPtDenoiseDirect2FS,
    kRtPtDenoiseGi1FS, kRtPtDenoiseGi2FS, kRtPtDenoiseGi3FS, kRtPtDenoiseGi4FS, kRtPtDenoiseGi5FS,
    kRtPtVarianceFS, kRtPtRestoreFS, kRtPtCompositeFS, kRtPtGuideNormalFS, kRtPtGuideAlbedoFS, kRtPtGuideSpecularFS,
    kRtTemporalShadowFS, kRtTemporalGiFS,
    kRtDenoiseShadowFS, kRtDenoiseGiFS, kRtDenoiseGi2FS, kRtDenoiseGi3FS, kRtDenoiseGi4FS, kRtDenoiseGi5FS,
    kRtUpsampleGiFS,
    kRtReflTraceFS, kRtTemporalReflFS, kRtDenoiseReflFS, kRtDenoiseRefl2FS, kRtCompositeFS, kRtCompositeWaterFS,
    kRtCompositeGlassFS,
    kRtVisAssetFS,
    kRtVelocityVS, kRtVelocityFS,
    kRtShaderCount
};

inline void set4(f32 (&dst)[4], const Vec3& v, f32 w) {
    dst[0] = v.x;
    dst[1] = v.y;
    dst[2] = v.z;
    dst[3] = w;
}

enum ShaderSlot {
    kSkyVS, kSkyFS, kShadowVS, kShadowFS, kMainVS, kMainFS,
    kPostVS, kPostFS, kCompositeFS, kBloomDownFS, kBloomBlurHFS, kBloomBlurVFS,
    kShadowAssetVS, kShadowAssetFS, kAssetOpaqueFS, kAssetFS, kAssetBlendFS,
    kGiAoFS, kGiAoDenoiseFS, kTaaFS, kMotionVecFS, kAeAdaptFS, kWireframeFS, kSelectionMaskFS, kParticleFS,
    kSkyTransLutFS, kSkyMsLutFS, kSkyViewLutFS, kSkyIblLutFS, kEnvSpecLutFS, kCloudRenderFS, kCloudTemporalFS,
    kVelocityVS, kVelocityFS,
    kDofPrefilterFS, kDofGatherFS, kDofFillFS,
    kDlssReactiveFS,
    kShaderCount
};
static_assert(kShaderCount == 38, "update WorldRenderer::shaders_[] in world_renderer.hpp");
constexpr u32 kHeightMapSize = 1024;

// Must match ObjectData in world.slang (exact 128-byte Vulkan push constant block).
struct ObjectPush {
    Mat4 model;
    f32 base_color[4];
    f32 material[4]; // metallic, roughness, alpha cutoff, normal scale
    f32 emissive[4]; // rgb, occlusion strength
    f32 uv_xform[4]; // tile_u, tile_v, packed(off_u, off_v), packed(rot_rad, pom_depth)
};
static_assert(sizeof(ObjectPush) == 128);

inline f32 pack_u16_pair(f32 a, f32 lo_a, f32 hi_a, f32 b, f32 lo_b, f32 hi_b) noexcept {
    const f32 na = std::clamp((a - lo_a) / (hi_a - lo_a), 0.0f, 1.0f);
    const f32 nb = std::clamp((b - lo_b) / (hi_b - lo_b), 0.0f, 1.0f);
    const u32 qa = static_cast<u32>(na * 65535.0f + 0.5f) & 0xFFFFu;
    const u32 qb = static_cast<u32>(nb * 65535.0f + 0.5f) & 0xFFFFu;
    return std::bit_cast<f32>(qa | (qb << 16u));
}

inline void hash_bytes(u64& h, const void* data, usize size) noexcept {
    const auto* p = static_cast<const u8*>(data);
    usize i = 0;
    for (; i + sizeof(u64) <= size; i += sizeof(u64)) {
        u64 w = 0;
        std::memcpy(&w, p + i, sizeof(u64));
        h ^= w;
        h *= 1099511628211ull;
    }
    for (; i < size; ++i) {
        h ^= static_cast<u64>(p[i]);
        h *= 1099511628211ull;
    }
}

constexpr rhi::Format kHdrFormat = rhi::Format::RGBA16_Float;

inline void to_3x4(const Mat4& m, f32 (&out)[3][4]) noexcept {
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
            out[r][c] = m.m[c][r]; // Mat4 is column-major: m[column][row]
        }
    }
}

inline Vec3 inv_transform_point(const Mat4& m, const Vec3& p) noexcept {
    const Vec3 c0{m.m[0][0], m.m[0][1], m.m[0][2]};
    const Vec3 c1{m.m[1][0], m.m[1][1], m.m[1][2]};
    const Vec3 c2{m.m[2][0], m.m[2][1], m.m[2][2]};
    const Vec3 t{m.m[3][0], m.m[3][1], m.m[3][2]};
    const f32 det = math::dot(c0, math::cross(c1, c2));
    if (std::abs(det) < 1e-12f) {
        return {0.0f, 0.0f, 0.0f};
    }
    const f32 inv_det = 1.0f / det;
    const Vec3 d = p - t;
    return {
        math::dot(math::cross(c1, c2), d) * inv_det,
        math::dot(math::cross(c2, c0), d) * inv_det,
        math::dot(math::cross(c0, c1), d) * inv_det,
    };
}

inline f32 pack_u8_quad_f32(f32 a, f32 b, f32 c, f32 d) noexcept {
    const u32 qa = static_cast<u32>(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f) & 0xFFu;
    const u32 qb = static_cast<u32>(std::clamp(b, 0.0f, 1.0f) * 255.0f + 0.5f) & 0xFFu;
    const u32 qc = static_cast<u32>(std::clamp(c, 0.0f, 1.0f) * 255.0f + 0.5f) & 0xFFu;
    const u32 qd = static_cast<u32>(std::clamp(d, 0.0f, 1.0f) * 255.0f + 0.5f) & 0xFFu;
    return std::bit_cast<f32>(qa | (qb << 8u) | (qc << 16u) | (qd << 24u));
}

inline ObjectPush make_object_push(const WorldDrawItem& item, const PbrMaterial& m) noexcept {
    ObjectPush push{};
    push.model = item.transform;
    std::memcpy(push.base_color, &m.base_color_factor, sizeof(push.base_color));
    push.material[0] = pack_u16_pair(m.metallic, 0.0f, 1.0f, m.weathering, 0.0f, 1.5f);
    push.material[1] = pack_u16_pair(m.roughness, 0.0f, 2.0f, m.wet_gloss, 0.0f, 1.0f);
    // Mask materials store positive alpha_cutoff; Blend/Transmissive materials store -transmission_factor (<= 0).
    push.material[2] = (m.alpha_blend || m.transmission_factor > 0.01f)
                           ? -std::clamp(m.transmission_factor, 0.0f, 1.0f)
                           : m.alpha_cutoff;
    push.material[3] = item.dissolve_clip ? -(std::max(0.0f, m.normal_scale) + 0.001f) : m.normal_scale;
    // Pack glTF 2.0 PBR extensions cleanly into emissive[3]: (occlusion_strength, clearcoat, cc_roughness, dielectric_f0/0.25)
    const f32 ior_r = (std::clamp(m.ior, 1.0f, 2.5f) - 1.0f) / (std::clamp(m.ior, 1.0f, 2.5f) + 1.0f);
    const f32 die_f0 = std::clamp(ior_r * ior_r * std::clamp(m.specular_factor, 0.0f, 2.0f), 0.002f, 0.25f);
    set4(push.emissive, m.emissive_factor,
         pack_u8_quad_f32(m.occlusion_strength, m.clearcoat_factor, m.clearcoat_roughness, die_f0 * 4.0f));
    f32 tu = item.uv_tile.x;
    f32 tv = item.uv_tile.y;
    if (item.world_lock_uv) {
        const f32 sx = std::sqrt(item.transform.m[0][0] * item.transform.m[0][0] +
                                 item.transform.m[0][1] * item.transform.m[0][1] +
                                 item.transform.m[0][2] * item.transform.m[0][2]);
        const f32 sy = std::sqrt(item.transform.m[1][0] * item.transform.m[1][0] +
                                 item.transform.m[1][1] * item.transform.m[1][1] +
                                 item.transform.m[1][2] * item.transform.m[1][2]);
        const f32 sz = std::sqrt(item.transform.m[2][0] * item.transform.m[2][0] +
                                 item.transform.m[2][1] * item.transform.m[2][1] +
                                 item.transform.m[2][2] * item.transform.m[2][2]);
        if (sy < std::min(sx, sz) * 0.5f) {
            // Horizontal floor/slab: top/bottom faces span X x Z (prevents 100:1 stretching on wide thin slabs!)
            tu *= std::max(0.05f, sx);
            tv *= std::max(0.05f, sz);
        } else {
            tu *= std::max(0.05f, std::max(sx, sz));
            tv *= std::max(0.05f, sy);
        }
    }
    push.uv_xform[0] = tu;
    push.uv_xform[1] = tv;
    push.uv_xform[2] = pack_u16_pair(item.uv_offset.x, -8.0f, 8.0f, item.uv_offset.y, -8.0f, 8.0f);
    const f32 wrapped_rot_deg = std::remainder(item.uv_rotation_deg, 360.0f);
    push.uv_xform[3] = pack_u16_pair(math::radians(wrapped_rot_deg), -math::kPi, math::kPi,
                                     item.pom_depth, 0.0f, 0.15f);
    return push;
}

inline ObjectPush make_procedural_push(const Mat4& model) noexcept {
    ObjectPush push{};
    push.model = model;
    push.base_color[0] = push.base_color[1] = push.base_color[2] = push.base_color[3] = 1.0f;
    push.material[0] = pack_u16_pair(0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.5f);
    push.material[1] = pack_u16_pair(0.8f, 0.0f, 2.0f, 0.0f, 0.0f, 1.0f);
    push.emissive[3] = 1.0f;
    push.uv_xform[0] = push.uv_xform[1] = 1.0f;
    return push;
}

inline f32 srgb_to_linear(u8 v) noexcept {
    const f32 c = static_cast<f32>(v) / 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline math::Vec3 average_albedo(const ImageData& image) {
    const usize pixels = static_cast<usize>(image.width) * image.height;
    if (pixels == 0 || image.rgba.size() < pixels * 4) {
        return {1.0f, 1.0f, 1.0f};
    }
    const usize step = std::max<usize>(1, pixels / 4096);
    math::Vec3 sum{0.0f, 0.0f, 0.0f};
    f32 w_sum = 0.0f;
    for (usize i = 0; i < pixels; i += step) {
        const f32 a = static_cast<f32>(image.rgba[i * 4 + 3]) / 255.0f;
        const f32 w = std::max(a, 1e-4f);
        sum = sum + math::Vec3{srgb_to_linear(image.rgba[i * 4]), srgb_to_linear(image.rgba[i * 4 + 1]),
                               srgb_to_linear(image.rgba[i * 4 + 2])} * w;
        w_sum += w;
    }
    return sum * (1.0f / std::max(w_sum, 1e-4f));
}

struct WorldRenderer::RtState {
    static_assert(sizeof(WorldRenderer::LightGpu) == 80, "LightGpu must be 80 bytes (5 x float4) matching world.slang");
    rhi::ShaderHandle shaders[kRtShaderCount]{};
    rhi::PipelineHandle sky, main, main_two_sided, asset_opaque, asset_opaque_two_sided, asset, asset_two_sided;
    rhi::PipelineHandle prepass, prepass_two_sided, prepass_asset_opaque, prepass_asset_opaque_two_sided,
        prepass_asset, prepass_asset_two_sided;
    rhi::PipelineHandle mesh_prepass_opaque, mesh_prepass_opaque_2s, mesh_prepass_alpha, mesh_prepass_alpha_2s,
        mesh_asset_opaque, mesh_asset_opaque_2s, mesh_asset_alpha, mesh_asset_alpha_2s, vis_asset;
    rhi::PipelineHandle velocity; // per-object motion incl. deforming meshes (reads last frame's vertices by address)
    rhi::PipelineHandle shadow_trace, gi_trace, megalights, pathtrace, pt_restir, pt_direct, pt_gi, pt_temporal,
        pt_temporal_gi, pt_denoise_dir1, pt_denoise_dir2, pt_denoise_gi1, pt_denoise_gi2, pt_denoise_gi3,
        pt_denoise_gi4, pt_denoise_gi5, pt_variance, pt_restore, pt_composite, pt_guide_normal_pipe, pt_guide_albedo_pipe,
        pt_guide_specular_pipe, temporal_shadow, temporal_gi, denoise_shadow,
        denoise_gi, denoise_gi2, denoise_gi3, denoise_gi4, denoise_gi5, upsample_gi,
        refl_trace, temporal_refl, denoise_refl, denoise_refl2, composite,
        composite_water, composite_glass;
    rhi::TextureHandle dyn_shadow_map; // casters outside the TLAS (skinned / alpha-tested)
    rhi::BufferHandle world_cache;     // 8 MB GPU-driven NOVA World Radiance Cache (SHaRC / Lumen World Cache)
    bool dyn_shadow_written = false;
    u64 dyn_shadow_hash = 0;
    // Full-res targets: normal, depth[2], shadow_raw, shadow_hist[2], shadow, gi, lights_full, pt_accum[2], pt_restir_buf[2] (lazy).
    // Half-res targets (1/4 pixels!): gi_raw, gi_hist[2], gi_half, lights_raw, lights_hist[2], lights_half, refl_raw, refl_hist[2].
    rhi::TextureHandle normal, depth[2], shadow_raw, gi_raw, shadow_hist[2], gi_hist[2], shadow, gi_half, gi;
    rhi::TextureHandle lights_raw, lights_hist[2], lights_half, lights_full;
    rhi::TextureHandle refl_raw, refl_hist[2];
    rhi::TextureHandle pt_accum[2];
    rhi::TextureHandle pt_var[2], gi_var[2]; // NOVA CARR: per-pixel sample variance + count (RG32F, lazy with pt_accum)
    rhi::TextureHandle pt_restir_buf[2];
    // DLSS Ray Reconstruction guides: normal.xyz + packed roughness.w, diffuse albedo, specular albedo.
    rhi::TextureHandle pt_guide_normal, pt_guide_albedo, pt_guide_specular;
    rhi::Extent extent{};
    std::vector<rhi::TlasHandle> tlas;         // one per frame in flight
    std::vector<rhi::BufferHandle> instances;  // RtInstanceGpu table per frame in flight
    std::vector<u64> tlas_hash;
    u32 capacity = 0;
    u32 frame = 0;
    bool history_valid = false;
    // Camera-cut detection (editor <-> player camera, teleports, cutscene cuts): reprojected RT history from the
    // previous camera is meaningless and leaves stale shadow / GI patches behind, so it is dropped on a cut.
    math::Vec3 last_cam_pos{0.0f, 0.0f, 0.0f};
    math::Vec3 last_cam_fwd{0.0f, 0.0f, -1.0f};
    bool cam_seen = false;
    bool lights_hist_valid = false;
    bool refl_hist_valid = false;
    bool pt_active_prev = false;
    bool pt_pipes_attempted = false;
    bool pt_hist_valid = false;
    bool pt_restir_hist_valid = false;
    bool pt_last_denoise = true;
    u32 pt_samples = 0;
    u32 pt_last_bounces = 0;
    // Smart Idle Progressive Accumulation: tracks exact stillness of camera, lighting & TLAS scene hash.
    u64 last_scene_hash = 0;      // WORLD hash (movers excluded, see DIV) -> drives idle / still accumulation
    u64 last_raw_tlas_hash = 0;   // full TLAS hash incl. movers -> Raw Reference PT (no denoiser) stays strict
    // DIV: last frame each mover key moved (rigid transform or skinned pose). Ever-moved objects leave the world
    // hash for good, so a door that stops opening does not trigger a whole-screen history reset either.
    std::unordered_map<u64, u32> div_last_move;
    u64 last_lights_hash = 0;
    u32 idle_frames = 0;
    u32 last_debug_view = 0;
    // Lighting at the last frame: a discontinuous change invalidates the accumulated history.
    Vec3 last_sun{0, 0, 0};
    std::array<f32, 13> last_light{};
    std::vector<rhi::TlasInstance> tlas_scratch;
    std::vector<RtInstanceGpu> gpu_scratch;

    std::array<rhi::PipelineHandle, 33> base_pipelines() const noexcept {
        return {velocity, sky, main, main_two_sided, asset_opaque, asset_opaque_two_sided, asset, asset_two_sided,
                prepass, prepass_two_sided, prepass_asset_opaque, prepass_asset_opaque_two_sided,
                prepass_asset, prepass_asset_two_sided,
                shadow_trace, gi_trace, megalights, temporal_shadow, temporal_gi,
                denoise_shadow, denoise_gi, denoise_gi2, denoise_gi3, denoise_gi4, denoise_gi5, upsample_gi,
                refl_trace, temporal_refl, denoise_refl, denoise_refl2, composite, composite_water, composite_glass};
    }
    std::array<rhi::PipelineHandle, 19> pt_pipelines() const noexcept {
        return {pathtrace, pt_restir, pt_direct, pt_gi, pt_temporal, pt_temporal_gi, pt_denoise_dir1,
                pt_denoise_dir2, pt_denoise_gi1, pt_denoise_gi2, pt_denoise_gi3, pt_denoise_gi4, pt_denoise_gi5,
                pt_variance, pt_restore, pt_composite, pt_guide_normal_pipe, pt_guide_albedo_pipe, pt_guide_specular_pipe};
    }
    std::array<rhi::PipelineHandle, 52> pipelines() const noexcept {
        return {velocity, sky, main, main_two_sided, asset_opaque, asset_opaque_two_sided, asset, asset_two_sided,
                prepass, prepass_two_sided, prepass_asset_opaque, prepass_asset_opaque_two_sided,
                prepass_asset, prepass_asset_two_sided,
                shadow_trace, gi_trace, megalights, pathtrace, pt_restir, pt_direct, pt_gi, pt_temporal,
                pt_temporal_gi, pt_denoise_dir1, pt_denoise_dir2, pt_denoise_gi1, pt_denoise_gi2,
                pt_denoise_gi3, pt_denoise_gi4, pt_denoise_gi5, pt_variance, pt_restore, pt_composite, pt_guide_normal_pipe,
                pt_guide_albedo_pipe, pt_guide_specular_pipe, temporal_shadow, temporal_gi,
                denoise_shadow, denoise_gi, denoise_gi2, denoise_gi3, denoise_gi4, denoise_gi5, upsample_gi,
                refl_trace, temporal_refl, denoise_refl, denoise_refl2, composite, composite_water, composite_glass};
    }
    std::array<rhi::PipelineHandle, 9> mesh_pipelines() const noexcept {
        return {mesh_prepass_opaque, mesh_prepass_opaque_2s, mesh_prepass_alpha, mesh_prepass_alpha_2s,
                mesh_asset_opaque, mesh_asset_opaque_2s, mesh_asset_alpha, mesh_asset_alpha_2s, vis_asset};
    }
    std::array<rhi::TextureHandle, 31> targets() const noexcept {
        return {normal, depth[0], depth[1], shadow_raw, gi_raw, shadow_hist[0], shadow_hist[1], gi_hist[0], gi_hist[1],
                shadow, gi_half, gi, lights_raw, lights_hist[0], lights_hist[1], lights_half, lights_full,
                refl_raw, refl_hist[0], refl_hist[1],
                pt_accum[0], pt_accum[1], pt_restir_buf[0], pt_restir_buf[1],
                pt_guide_normal, pt_guide_albedo, pt_guide_specular, pt_var[0], pt_var[1], gi_var[0], gi_var[1]};
    }
    std::array<rhi::TextureHandle, 20> base_targets() const noexcept {
        return {normal, depth[0], depth[1], shadow_raw, gi_raw, shadow_hist[0], shadow_hist[1], gi_hist[0], gi_hist[1],
                shadow, gi_half, gi, lights_raw, lights_hist[0], lights_hist[1], lights_half, lights_full,
                refl_raw, refl_hist[0], refl_hist[1]};
    }
};

} // namespace nova::renderer
