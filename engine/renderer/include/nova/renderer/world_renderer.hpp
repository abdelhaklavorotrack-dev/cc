#pragma once

#include <cmath>

#include "nova/math/math.hpp"
#include "nova/renderer/camera_system.hpp"
#include "nova/renderer/hdri_loader.hpp"
#include "nova/renderer/image_compare.hpp"
#include "nova/renderer/lod.hpp"
#include "nova/renderer/mesh.hpp"
#include "nova/renderer/model.hpp"
#include "nova/renderer/ocean_gpu.hpp"
#include "nova/renderer/renderer.hpp"
#include "nova/renderer/resize_debounce.hpp"
#include "nova/renderer/shallow_water_gpu.hpp"
#include "nova/renderer/cloth_gpu.hpp"
#include "nova/physics/explosion.hpp"
#include "nova/renderer/vgeo.hpp"
#include "nova/renderer/water.hpp"
#include "nova/rhi/rhi.hpp"

#include <atomic>
#include <functional>
#include <filesystem>
#include <memory>
#include <span>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nova::renderer {

// Material ids stored in Vertex::color.a; must match world.slang.
enum class Material : u8 {
    Plaster = 0,
    Stone = 1,
    Dirt = 2,
    Wood = 3,
    Foliage = 4,
    Water = 5,
    Terrain = 6, // shader blends dirt / dry grass / rock / snow by height, slope and noise
    Grass = 7,
    Emissive = 8,
    Flag = 9, // vertex colour rg = flag uv
    Cloth = 10,
    Metal = 11,
    Clay = 12, // pure matte architectural clay (GI & lighting benchmark material: clean surface, soft bevel sheen)
    Glass = 13,
    Liquid = 14,
    // 15 is reserved as flat untextured neutral material (used by gpu_tests)
    Ice = 16,
    Cork = 17,
};

[[nodiscard]] constexpr math::Vec4 material_color(Material m, const math::Vec3& albedo) noexcept {
    return {albedo.x, albedo.y, albedo.z, static_cast<f32>(m)};
}

// NOVA Clustered Forward+ / MegaLights RT light types & IES photometric profiles (must match world.slang).
enum class LightType : u8 {
    Point = 0, // Spherical physical emitter (Karis Representative-Point specular + soft spherical RT shadows)
    Spot = 1,  // Smooth inner/outer cone + spherical specular + soft RT shadows
    Rect = 2,  // Rectangular Area Light (neon billboards, storefronts, softboxes — Karis Rect specular + Rect RT shadows!)
};

enum class IesProfile : u8 {
    None = 0,            // Isotropic (uniform)
    StreetLamp = 1,      // Type III Batwing Cobrahead (wide street throw, cutoff above 82 deg)
    ArchitecturalUp = 2, // Dual-lobe hourglass wall-washer (up + down facade cones)
    MuseumSpot = 3,      // Focused gallery pin-spot with soft outer halo
    StarburstWall = 4,   // Scalloped decorative architectural wall fan
    Headlight = 5,       // Tight automotive core + wide low shoulder cutoff
    LanternCage = 6,     // Fluted wrought-iron lantern ribs
    SoftFlood = 7,       // Smooth wide flood/stadium wash
};

struct SceneLight {
    LightType type = LightType::Point;
    IesProfile ies = IesProfile::None;
    math::Vec3 position{0.0f, 2.0f, 0.0f};
    math::Vec3 direction{0.0f, -1.0f, 0.0f}; // Spot axis / Rect front normal / IES polar reference axis
    math::Vec3 up{0.0f, 1.0f, 0.0f};         // Rect vertical axis (auto-orthonormalized on upload)
    math::Vec3 color{1.0f, 0.92f, 0.80f};    // Linear RGB color
    f32 intensity = 12.0f;                   // Physical radiant intensity (candela / HDR scale)
    f32 range = 14.0f;                       // Smooth influence cutoff radius (m)
    f32 radius = 0.14f;                      // Emitter radius (Point/Spot) or Rect half-width (m)
    f32 height = 0.50f;                      // Rect half-height (m)
    f32 inner_angle_deg = 22.0f;             // Spot inner full-bright half-angle (deg)
    f32 outer_angle_deg = 42.0f;             // Spot outer zero-cutoff half-angle (deg)
    bool casts_shadow = true;                // MegaLights RT stochastic hardware ray-traced soft shadows
};

// Edge anti-aliasing of the final image.
//   None  raw pixels (benchmarks, pixel-exact captures)
//   FXAA  post-process edge search on the tonemapped image; no history, no ghosting, slightly soft
//   TAA   jittered frames resolved into a reprojected HDR history (sharpest, the default)
//   TXAA  NOVA's temporal mode with a wider history filter and longer accumulation. It is not
//         NVIDIA's proprietary TXAA implementation.
enum class AntiAliasing : u8 {
    None = 0,
    FXAA = 1,
    TAA = 2,
    TXAA = 3,
};

// Upscaler selection. These request values are reserved until a reconstruction backend is wired.
// Native NVIDIA DLSS requires NVIDIA NGX / Streamline; this build reports the active upscaler as Off.
enum class Upscaler : u8 {
    Off = 0,
    NovaTSR = 1, // reserved; not currently wired to a reconstruction pass
    DLSS = 2,    // reserved; requires an external NVIDIA NGX / Streamline backend
};

// Intended quality ladder for a future reconstruction backend; currently not applied by the renderer.
enum class UpscaleQuality : u8 {
    Native = 0,           // 100%: anti-aliasing only ("DLAA")
    Quality = 1,          // 66.7%
    Balanced = 2,         // 58%
    Performance = 3,      // 50%
    UltraPerformance = 4, // 33.3%
};

[[nodiscard]] constexpr f32 upscale_render_scale(UpscaleQuality q) noexcept {
    switch (q) {
    case UpscaleQuality::Native: return 1.0f;
    case UpscaleQuality::Quality: return 0.667f;
    case UpscaleQuality::Balanced: return 0.58f;
    case UpscaleQuality::Performance: return 0.5f;
    case UpscaleQuality::UltraPerformance: return 0.333f;
    }
    return 1.0f;
}

[[nodiscard]] constexpr const char* to_string(AntiAliasing aa) noexcept {
    switch (aa) {
    case AntiAliasing::None: return "Off";
    case AntiAliasing::FXAA: return "FXAA";
    case AntiAliasing::TAA: return "TAA";
    case AntiAliasing::TXAA: return "TXAA";
    }
    return "?";
}

[[nodiscard]] constexpr const char* to_string(Upscaler u) noexcept {
    switch (u) {
    case Upscaler::Off: return "Off";
    case Upscaler::NovaTSR: return "NOVA TSR";
    case Upscaler::DLSS: return "DLSS";
    }
    return "?";
}

[[nodiscard]] constexpr const char* to_string(UpscaleQuality q) noexcept {
    switch (q) {
    case UpscaleQuality::Native: return "Native";
    case UpscaleQuality::Quality: return "Quality";
    case UpscaleQuality::Balanced: return "Balanced";
    case UpscaleQuality::Performance: return "Performance";
    case UpscaleQuality::UltraPerformance: return "Ultra Performance";
    }
    return "?";
}

enum class ViewportShading : u8 {
    Lit = 0,              // Full PBR / RT / Path Tracing shaded viewport
    Wireframe = 1,        // Pure hardware Vulkan triangle wireframe (VK_POLYGON_MODE_LINE)
    WireframeOverlay = 2, // Lit PBR/RT viewport + crisp hardware wireframe overlay
};

struct PostProcessPro {
    f32 auto_exposure = 0.0f;  // 0 = manual exposure, 0..1 = smooth log-luminance eye adaptation
    f32 lumina_living = 0.0f;  // 0..1 = NOVA Lumina silky street-canyon dual-temp GI + luminous aerial silk
    f32 temperature = 0.0f;    // -1 (cool) .. +1 (warm) white balance
    f32 tint = 0.0f;           // -1 (green) .. +1 (magenta) white balance
    f32 contrast = 1.0f;       // 0.70 .. 1.40 filmic contrast
    f32 shadow_lift = 0.0f;    // 0.00 .. 1.00 silky airy shadow lift
    u8 tonemap_mode = 3;       // 0 = AgX, 1 = ACES Filmic, 2 = Neutral, 3 = NOVA Look (AgX + signature grade)
};

// Lighting and atmosphere for one view. Defaults give a late-afternoon sun.
struct WorldSettings {
    math::Vec3 sun_direction{0.8f, 0.27f, -0.36f}; // towards the sun
    math::Vec3 sun_color{1.0f, 0.80f, 0.65f};
    f32 sun_intensity = 2.85f;
    math::Vec3 sky_zenith{0.10f, 0.25f, 0.62f};
    math::Vec3 sky_horizon{0.56f, 0.68f, 0.86f};
    math::Vec3 ground_color{0.42f, 0.30f, 0.20f};
    f32 ambient = 0.56f;
    f32 fog_density = 0.0006f;
    f32 fog_height_falloff = 0.016f;
    f32 exposure = 0.68f;
    f32 sky_gain = 1.0f; // sky-dome luminance multiplier: keeps the sky bright while ground exposure stays low
    // Pure-Sky / Hillaire 2020 live physical atmosphere & 3-layer cloud parameters:
    f32 atmo_air = 1.00f;        // Rayleigh air density multiplier (deep royal cobalt sky: 1.00)
    f32 atmo_dust = 1.00f;       // Mie dust/aerosol multiplier (1.00 = average Earth air: white horizon haze + sun aureole)
    f32 atmo_ozone = 1.00f;      // Ozone absorption multiplier (1.00 = Earth; higher over-saturates the zenith blue)
    f32 cloud_coverage = 0.52f;  // 3-layer cloud coverage [0 = clear sky .. 1 = overcast]
    f32 cloud_size = 1.00f;      // Volumetric cloud scale / size [0.35 = tiny puffs .. 3.00 = giant supercells]
    f32 cloud_spread = 1.00f;    // Cloud spread / dispersion across sky [0.25 = clustered .. 2.50 = wide scatter]
    f32 cloud_altitude = 1.80f;  // Cloud deck base altitude in km [1.0 .. 6.5 km] (fair-weather cumulus: ~1.5-2 km)
    f32 cloud_density = 1.00f;   // Optical cloud thickness / storm contrast [0.30 .. 2.50]
    // Imported 360-degree HDRI / EXR / PFM / DDS Environment Map controls (active when WorldRenderer::has_hdri_environment() is true!)
    f32 hdri_intensity = 1.00f;      // Linear exposure multiplier on the imported HDRI dome & IBL
    f32 hdri_rotation_deg = 0.0f;    // Live 0..360 deg horizontal compass rotation of the HDRI
    f32 hdri_backdrop_blur = 0.0f;   // 0.0 = crystal-sharp 4K panorama .. 6.0 = silky Sketchfab studio backdrop blur
    f32 hdri_bg_brightness = 1.00f;  // Independent visible background brightness multiplier
    // Water interaction emitters (objects hitting / floating in / moving through water): up to 16, two float4 each:
    //   [2i]   = (x, z, age seconds, strength; 0 = unused)
    //   [2i+1] = (footprint radius m, kind 0 = impact ring / 1 = contact + wake, velocity x, velocity z)
    std::array<math::Vec4, 32> water_fx{};
    f32 time = 0.0f;
    // Area covered by the sun shadow map (orthographic, centred on shadow_center).
    math::Vec3 shadow_center{0, 0, 0};
    f32 shadow_radius = 50.0f;
    // Contact AO: height map of the level covering shadow_center +- contact_ao_extent.
    f32 contact_ao = 0.7f;
    f32 contact_ao_radius = 2.5f;
    f32 contact_ao_extent = 60.0f;
    // World-Space Smart Weathering global channel multipliers (applied to materials with PbrMaterial::weathering > 0).
    f32 weather_edge_wear = 1.0f;    // 0..1.5 curvature bevel wear & micro-chipping
    f32 weather_rain_streaks = 1.0f; // 0..1.5 vertical rainwater runoff streaks
    f32 weather_ground_dirt = 1.0f;  // 0..1.5 base-of-wall damp earth grime
    f32 weather_cavity_grime = 1.0f; // 0..1.5 joint/pore dark cavity stain
    f32 ssao = 0.8f;         // 0 disables
    f32 ssao_radius = 0.7f;  // metres
    f32 bounce = 0.45f;      // screen-space colour bleed
    f32 bloom = 0.14f;
    f32 saturation = 1.0f;
    // Internal resolution relative to the back buffer: 1.5 = supersampling ("ultra"), < 1 = faster.
    f32 render_scale = 1.0f;
    // One unshadowed point light (muzzle flash, torch...); zero colour disables it.
    math::Vec3 point_light_position{0.0f, 0.0f, 0.0f};
    math::Vec3 point_light_color{0.0f, 0.0f, 0.0f}; // radiance
    f32 point_light_range = 8.0f;
    // NOVA Clustered Forward+ (16x9x24 froxels) + MegaLights RT dynamic lights (up to 4096 lights; 0.00 ms when empty!).
    std::vector<SceneLight> lights;
    // Perceptual light-influence culling: bin lights only where peak * exposure / d^2 can exceed this threshold
    // (with 2x radius / 4x energy safety margin). GPU keeps the authored range; 0 disables.
    f32 light_influence_threshold = 0.002f;
    f32 crosshair_px = 0.0f; // centred crosshair arm length in back-buffer pixels; 0 = none

    // NOVA Lumina RT (used when the device reports rhi::DeviceInfo::ray_tracing): ray-traced sun
    // shadows, AO, one-bounce diffuse GI and water reflections, temporally accumulated and denoised.
    // Without RT support the raster path (shadow map, contact AO, SSAO/SSGI, SSR) is used unchanged.
    bool ray_tracing = true;
    f32 sun_angular_radius = 0.00465f; // radians; 0.00465 = the real sun (disc size and RT shadow penumbra)
    f32 rt_indirect = 1.0f;           // scale of ray-traced sky + bounce light
    f32 rt_gi_distance = 16.0f;       // metres a GI ray may travel before it reads the sky
    f32 rt_ao_radius = 0.9f;          // metres
    // Sun shadow rays see every occluder within this range, including distant terrain the raster
    // shadow map (shadow_radius) never covered. Lower it to keep only local occluders.
    f32 rt_shadow_distance = 2000.0f;
    u32 rt_gi_rays = 1;               // GI rays per pixel per frame (1-4), accumulated over time
    // Shadow rays per pixel per frame (1-16) for the sun disc and point lights, like Unreal's per-light
    // "Samples Per Pixel": smoother soft shadows before denoising (clean in motion), cost ~linear.
    u32 rt_shadow_samples = 1;
    bool rt_reflections = true;       // ray-traced water reflections (else screen-space)
    u32 rt_debug_view = 0;            // 0 off, 1 sun shadow, 2 AO, 3 indirect light (denoised signals)
    // NOVA Real-Time & Reference Ground-Truth Path Tracer (F10): unbiased multi-bounce Monte Carlo path integrator
    // with RGBA32F progressive accumulation, NEE to Sun + all Point/Spot/Rect/IES lights, and GGX mirror-in-mirror!
    // When `pt_denoise` is true (default), moving frames use R2 QMC + Screen-Space Radiance Cache + Albedo-Demodulated
    // Temporal Reprojection + 3-Pass Variance-Guided SVGF, converging seamlessly to 100% unfiltered ground truth on idle!
    bool path_tracing = false;
    bool pt_restore = true;           // NOVA CARR: converge the denoised still image to the unbiased PT mean
    bool pt_denoise = true;           // true = Real-Time Path Tracing (NRD-style); false = Raw Reference 64-tap SSAA
    u32 pt_max_bounces = 5;           // 1..8 indirect bounces (default 5 = 6 total light interactions)
    // Multi-SPP per frame in Reference Path Tracing (Cycles/Arnold mode, pt_denoise == false): 1..8 SPP/frame!
    u32 pt_samples_per_frame = 1;
    // Firefly guard for diffuse->glass->light caustic samples (luminance cap, 0 = off, 0.25 steps up to ~31).
    f32 pt_firefly_clamp = 3.0f;
    // Indirect-bounce cap while the camera moves: 0 = legacy (2), 1..6 = cap, 7 = same as the still image (no brightness flash).
    u32 pt_motion_bounces = 7;
    // Real-Time PT direct lighting: clusters with <= this many lights are evaluated exactly (one shadow ray per light);
    // larger clusters use BRDF-aware RIS with 2 shadow rays. 1, 2, 4 or 8 (8 = legacy, up to 8 shadow rays per pixel).
    // Env override for A/B tests: NOVA_PT_EXACT_DIRECT=1|2|4|8.
    u32 pt_exact_direct_lights = 2;
    // Legacy switch kept for existing callers: false downgrades TAA / TXAA to FXAA.
    bool taa = true;
    // Anti-aliasing mode (see AntiAliasing). Path-traced reference frames ignore it.
    AntiAliasing anti_aliasing = AntiAliasing::TAA;
    // Upscaling request. DLSS is currently reserved; selecting it does not activate a backend.
    Upscaler upscaler = Upscaler::Off;
    UpscaleQuality upscale_quality = UpscaleQuality::Quality; // reserved while no upscaler backend is linked
    // Contrast-adaptive sharpening of the final image, 0..1. Negative = automatic: light sharpening
    // without TAA, none with TAA at native resolution, stronger the lower the internal resolution.
    f32 sharpness = -1.0f;
    WaterSettings water;
    CameraLensSettings camera_lens;
    PostProcessPro post_pro;
    ViewportShading viewport_shading = ViewportShading::Lit;
    // Neutral matte architectural clay material override for the main viewport (preserves real sun, sky, RT GI & shadows).
    bool clay_override = false;
    // Optional sub-viewport rectangle in back-buffer pixels {x, y, w, h}; w <= 0 renders full back buffer.
    math::Vec4 viewport_rect{0.0f, 0.0f, 0.0f, 0.0f};
    // NOVA Hyper-Fluid: when true (e.g. Project Hub or full non-split docked Studio tab covers the viewport),
    // skips all 3D/RT/DLSS passes and renders only Studio LookDev + UI overlay (< 0.2 ms GPU)!
    bool skip_3d_viewport = false;
    // Automatic QEM LOD screen-space pixel error threshold (<= 0 disables LODs, forces LOD0).
    f32 lod_pixel_error = 1.6f;
    // 6-plane camera frustum culling + front-to-back Early-Z sorting.
    bool frustum_culling = true;
    // ---- NOVA Prism dielectric media (Cycles-grade optical crystal glass / liquid / ice / cork)
    f32 glass_ior = 1.52f;
    f32 glass_absorption = 0.22f;
    f32 glass_roughness = 0.004f;
    f32 glass_dispersion = 0.014f;
    f32 liquid_ior = 1.333f;
    f32 liquid_fill = 0.0f;          // 0 = feature disabled (zero GPU cost)
    f32 liquid_absorption = 1.0f;    // 1.0 = tint reproduced exactly across one diameter
    f32 bubble_density = 0.35f;
    f32 ice_frost = 0.25f;
    math::Vec3 liquid_tint{0.62f, 0.20f, 0.07f};
    math::Vec4 liquid_wave{0, 0, 0, 0};
    math::Vec4 liquid_wave2{0, 0, 0, 0};
    // ---- NOVA Prism Volumetric Particles (Fire, Smoke, Dust, Trails — 0.00ms when empty!)
    struct VolumetricParticle {
        math::Vec3 position{0, 0, 0};
        f32 radius = 1.0f;
        math::Vec4 color{0.22f, 0.21f, 0.20f, 0.85f}; // rgb = smoke/dust tint, a = opacity
        f32 heat = 0.0f;   // 0 = smoke/dust, 0.2..1.5 = incandescent blackbody fire
        f32 age = 0.0f;    // 0..1 normalized lifetime (animates FBM curl)
        f32 seed = 0.0f;   // per-particle random phase
        f32 kind = 0.0f;   // 0 = billow fire/smoke, 1 = ground shockwave ring, 2 = rocket trail
    };
    std::vector<VolumetricParticle> particles;
    math::Vec4 bottle_dims{0, 0, 0, 0};
    math::Mat4 bottle_inv = math::Mat4::identity();
    // Progressive Organic 3D Dissolve Frontier (keeps original Car/Jet/Character 100% intact on untouched side!)
    math::Vec4 dissolve_plane{0.0f, 0.0f, 0.0f, 0.0f};  // xyz unit normal into dissolved zone, w plane offset
    math::Vec4 dissolve_params{0.0f, 0.0f, 0.0f, 0.0f}; // x edge_noise amplitude, yzw subtle frontier rim color (linear RGB)
    // ---- WP1: GPU Spectral Ocean (FFT, bindings 35-38) + Interactive Shallow Water & Coast (bindings 39-42) ----
    bool gpu_ocean_enabled = false;
    physics::OceanParams ocean_params{};
    f32 ocean_sea_level = 0.0f;
    bool gpu_swe_enabled = false;
    physics::ShallowWaterConfig swe_config{};
    // ---- NOVA Smart Focus / Posing Volume PT (priority ray/bounce budget inside 3D cone/sphere; 0 MB VRAM) ----
    bool smart_volume_pt = false;
    u32  smart_volume_mode = 0u;           // 0 = Camera Cone, 1 = Selected Actor
    f32  smart_volume_radius = 10.0f;      // Focus radius in meters (default 10m)
    f32  smart_volume_cone_deg = 120.0f;   // Focus cone angle in degrees (default 120 deg)
    bool smart_volume_boost_2x = false;    // Optional 2x SPP priority inside focus volume (1 SPP outside)
    bool smart_volume_preview = false;     // Subtle holographic 3D boundary ring overlay in viewport
    math::Vec3 smart_volume_anchor{0.0f, 0.0f, 0.0f}; // World-space anchor for Selected Actor mode
};

// glTF-style metallic-roughness material for imported assets. Invalid textures fall back to
// neutral defaults (white / flat normal), so factors alone also work.
struct PbrMaterial {
    rhi::TextureHandle base_color;         // sRGB
    rhi::TextureHandle metallic_roughness; // linear: G roughness, B metallic
    rhi::TextureHandle normal;             // linear, tangent space
    rhi::TextureHandle occlusion;          // linear: R
    rhi::TextureHandle emissive;           // sRGB
    math::Vec4 base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
    f32 metallic = 1.0f;
    f32 roughness = 1.0f;
    math::Vec3 emissive_factor{0.0f, 0.0f, 0.0f};
    f32 normal_scale = 1.0f;
    f32 occlusion_strength = 1.0f;
    f32 alpha_cutoff = 0.0f; // > 0 enables alpha testing (glTF MASK)
    bool alpha_blend = false; // true enables true optical Forward Transparent PBR Glass & Dust Pass (glTF BLEND / transmission)
    bool double_sided = false;
    // glTF 2.0 PBR Extensions (KHR_materials_ior / specular / clearcoat / transmission)
    f32 ior = 1.5f;
    f32 specular_factor = 1.0f;
    f32 clearcoat_factor = 0.0f;
    f32 clearcoat_roughness = 0.0f;
    f32 transmission_factor = 0.0f;
    // KHR_materials_volume (glass colour and thickness). attenuation_distance 0 = clear body.
    math::Vec3 attenuation_color{1.0f, 1.0f, 1.0f};
    f32 attenuation_distance = 0.0f;
    bool thin_walled = false; // sheet with no inside: light passes straight through both faces at once
    // GPU World-Space Smart Weathering (0 MB VRAM, works in Raster + Hybrid RT + Path Tracing + VGeo!)
    f32 weathering = 0.0f; // 0..1.5 anti-tiling, curvature edge wear, rain streaks, ground dirt & cavity grime
    f32 wet_gloss = 0.0f;  // 0..1.0 patchy upward-facing wet/polished stone sheen (keeps grout joints matte)
};

// Beer-Lambert absorption coefficient (1/m) of a transmissive material's body:
// sigma_a = -ln(attenuation_color) / attenuation_distance. Zero for clear glass and thin sheets.
[[nodiscard]] inline math::Vec3 volume_absorption(const PbrMaterial& m) noexcept {
    if (m.thin_walled || !(m.attenuation_distance > 0.0f)) {
        return {0.0f, 0.0f, 0.0f};
    }
    auto sa = [&](f32 c) noexcept {
        return -std::log(std::clamp(c, 1.0e-4f, 1.0f)) / m.attenuation_distance;
    };
    return {sa(m.attenuation_color.x), sa(m.attenuation_color.y), sa(m.attenuation_color.z)};
}

struct MaterialId {
    u32 id = 0; // 0 = procedural (Vertex::color.a material ids)
    [[nodiscard]] constexpr bool valid() const noexcept { return id != 0; }
    bool operator==(const MaterialId&) const = default;
};

struct VGeoId {
    u32 id = 0; // 0 = none (regular mesh)
    [[nodiscard]] constexpr bool valid() const noexcept { return id != 0; }
    constexpr bool operator==(const VGeoId&) const noexcept = default;
};

struct WorldDrawItem {
    MeshId mesh;
    math::Mat4 transform = math::Mat4::identity();
    bool two_sided = false; // foliage, grass, flags (asset materials use PbrMaterial::double_sided)
    bool casts_shadow = true;
    MaterialId material;    // valid => textured PBR asset shading
    VGeoId vgeo;            // valid => Nanite-style Cluster DAG rendered via Mega-Buffer + Multi-Draw Indirect
    u64 vgeo_slice_mask = ~0ull; // bit i = 1 shows VGEO material slice i (0 hides it from raster + RT + shadows)
    // NOVA PRISM / Craft live per-object UV & Micro-Geo controls:
    math::Vec2 uv_tile{1.0f, 1.0f};
    math::Vec2 uv_offset{0.0f, 0.0f};
    f32 uv_rotation_deg = 0.0f;
    f32 pom_depth = 0.0f;       // > 0 enables 8-step Steep POM + 4-step Heightfield Micro-Self-Shadowing
    bool world_lock_uv = false; // scales UVs automatically by object scale so textures never stretch
    bool selected = false;      // renders smooth soft-glow selection silhouette outline in Editor
    bool dissolve_clip = false; // progressively clips against WorldSettings::dissolve_plane (live original-mesh dissolve!)
    // Stable per-object id for motion vectors (e.g. entity guid). 0 = automatic: mesh id + draw order, which is
    // right as long as the app submits its items in a stable order.
    u64 motion_id = 0;
};

struct WorldRenderStats {
    u32 draw_calls = 0;
    u32 triangles = 0;
    bool shadow_cached = false; // true when PRISM-VSM reused the cached 4K shadow map (0 ms shadow pass!)
    bool ray_traced = false;    // NOVA Lumina RT lighting was used this frame
    u32 rt_instances = 0;       // instances in the scene TLAS
    bool tlas_rebuilt = false;  // false when the cached TLAS was reused
    u32 culled_draws = 0;       // off-screen items skipped by frustum culling
    u32 lod_draws = 0;          // visible items rendered with a simplified LOD (> LOD0)
    u32 vgeo_clusters_drawn = 0;
    u32 vgeo_clusters_total = 0;
    u32 vgeo_pages_resident = 0;
    u32 vgeo_pages_total = 0;
    u32 vgeo_vram_kb = 0;
    u32 active_lights = 0;       // Clustered Forward+ visible lights this frame
    u32 cluster_light_refs = 0;  // Total packed froxel->light references
    bool path_traced = false;    // NOVA Reference Ground-Truth Path Tracer active this frame
    u32 pt_samples = 0;          // Accumulated progressive samples per pixel (SPP)
    f32 render_scale = 1.0f;     // internal resolution / back buffer, per axis, after upscaler presets
    u32 render_width = 0;        // internal render target size in pixels
    u32 render_height = 0;
    AntiAliasing anti_aliasing = AntiAliasing::None; // mode actually used this frame
    Upscaler upscaler = Upscaler::Off;               // upscaler actually used
    u32 motion_objects = 0;  // moving / deforming objects that wrote per-object motion vectors this frame
};

struct RtIgnitionStatus {
    bool supported = false;
    bool ready = false;
    bool compiling = false;
    bool cache_hit = false;
    u32 batch_threads = 1;
    f64 raster_compile_ms = 0.0;
    f64 rt_compile_ms = 0.0;
};

// HDR forward renderer: contact-AO height map (once) + sun shadow map -> sky and lit geometry into
// RGBA16F + depth -> SSAO and colour bleed -> TAA / TXAA resolve -> quarter-res bloom -> tonemap,
// upscaling, FXAA, sharpening and warm grade.
class WorldRenderer {
public:
    explicit WorldRenderer(rhi::Device& device, u32 shadow_map_size = 2048, bool async_rt = false);
    ~WorldRenderer();
    WorldRenderer(const WorldRenderer&) = delete;
    WorldRenderer& operator=(const WorldRenderer&) = delete;

    [[nodiscard]] bool valid() const noexcept { return valid_; }
    [[nodiscard]] bool dlss_supported() const noexcept { return device_.info().dlss; }
    [[nodiscard]] RtIgnitionStatus rt_ignition_status() const noexcept;
    [[nodiscard]] MeshId upload(const MeshData& mesh);
    // Compact CPU triangle proxy (auto-LOD <= 8,000 tris for giant city meshes) used by Jolt Complex Collision BVH.
    struct CollisionMeshProxy {
        std::vector<math::Vec3> positions;
        std::vector<u32> indices;
        u32 source_triangles = 0;
    };
    [[nodiscard]] const CollisionMeshProxy* mesh_collision_proxy(MeshId id) const noexcept;
    [[nodiscard]] const CollisionMeshProxy* vgeo_collision_proxy(VGeoId id) const noexcept;
    // Builds a merged Jolt collision proxy from ONLY the VGEO slices enabled in `collision_slice_mask`
    // (e.g., an invisible M_Collision proxy layer, or selected solid slices while pass-through slices are excluded).
    [[nodiscard]] bool build_vgeo_collision_proxy_for_mask(VGeoId id, u64 collision_slice_mask,
                                                           CollisionMeshProxy& out) const;
    [[nodiscard]] u32 vgeo_slice_collision_tris(VGeoId id, u32 slice_idx) const noexcept;
    [[nodiscard]] u32 vgeo_slice_source_tris(VGeoId id, u32 slice_idx) const noexcept;
    // CPU copy of a static mesh as uploaded (kept so the studio can turn ANY mesh into an editable PolyMesh).
    // nullptr for dynamic meshes or when retention is off.
    [[nodiscard]] const MeshData* mesh_source(MeshId id) const noexcept;
    void set_retain_mesh_sources(bool on) noexcept { retain_mesh_sources_ = on; }
    // Material of every slice of a VGEO asset (slice order of VGeoAsset::slices).
    [[nodiscard]] std::vector<MaterialId> vgeo_slice_materials(VGeoId id) const;
    // Ultra-fast static preview upload: DEVICE_LOCAL vertex+index only, skips BLAS & LOD generation!
    [[nodiscard]] MeshId upload_preview_static(const MeshData& mesh);
    // Uploads a static mesh alongside precomputed QEM Auto-LODs (generated on a background thread).
    [[nodiscard]] MeshId upload_with_lods(const MeshData& mesh, const std::vector<MeshLod>& lods);
    // Uploads a cooked VGEO Cluster DAG into a single DEVICE_LOCAL Mega-Buffer + static RT BLASes + MDI buffers.
    [[nodiscard]] VGeoId upload_vgeo(const VGeoAsset& asset, std::span<const MaterialId> materials);
    [[nodiscard]] u32 vgeo_slice_count(VGeoId id) const noexcept {
        return (id.valid() && id.id <= vgeos_.size()) ? static_cast<u32>(vgeos_[id.id - 1].slices.size()) : 0u;
    }
    // Batches subsequent texture/mesh/BLAS uploads into a single GPU submission for fast streaming import.
    void begin_upload_batch() { device_.begin_upload_batch(); }
    void end_upload_batch() { device_.end_upload_batch(); }
    [[nodiscard]] rhi::UploadTelemetry upload_telemetry() const noexcept { return device_.upload_telemetry(); }
    // Mesh whose vertices change every frame (skinned characters, viewmodels). Indices are fixed;
    // update_vertices() must pass the same vertex count and takes effect from the next frame.
    [[nodiscard]] MeshId upload_dynamic(const MeshData& mesh);
    void update_vertices(MeshId mesh, std::span<const Vertex> vertices);
    // Reallocates a dynamic mesh's vertex/index buffers and dynamic BLAS in-place when vertex count changes.
    bool replace_dynamic(MeshId mesh, const MeshData& data);
    // Replaces a mesh's topology/vertices and rebuilds its RT BLAS in-place (for live 3D modeling).
    bool replace_mesh(MeshId mesh, const MeshData& data);
    // Textures + materials of `model`, one MaterialId per ModelData::materials entry.
    [[nodiscard]] std::vector<MaterialId> upload_materials(const ModelData& model);
    // Asset resources are owned by the renderer and live until it is destroyed.
    [[nodiscard]] rhi::TextureHandle upload_texture(const ImageData& image, bool srgb, bool is_normal = false);
    // Texture quality cap (render item 4.B): material images larger than this (largest side, px) are box-filtered
    // down by powers of two before upload, so their top mips never occupy VRAM. 0 = no cap. Applies to textures
    // uploaded after the call (reload the scene to apply it to what is already loaded).
    void set_texture_max_size(u32 max_side) noexcept { texture_max_size_ = max_side; }
    [[nodiscard]] u32 texture_max_size() const noexcept { return texture_max_size_; }
    // ---- Texture mip streaming (render item 4.B) ----
    // Each frame, the mip every material texture needs is worked out from the draw list (distance, mesh UV density,
    // screen height); sharper mips are read from the .ntex cache in the background, unneeded ones are dropped, and a
    // global bias keeps the total inside the texture pool. Turn it on before a scene loads so cached textures start
    // with only their small mip tail in VRAM.
    struct TextureStreamingSettings {
        bool enabled = true;
        u32 budget_mb = 0;             // pool for streamed textures; 0 = auto (85% of the VRAM budget minus the rest)
        f32 mip_bias = 0.0f;           // > 0 blurrier, < 0 sharper
        u32 upload_mb_per_frame = 48;  // new mip data copied to VRAM per frame at most
        u32 tail_px = 256;             // mips at or below this size (largest side) never leave VRAM
        u32 unused_frames = 300;       // frames a texture may go undrawn before it drops to its tail
    };
    struct TextureStreamingStats {
        bool enabled = false;
        u32 textures = 0;             // streamable textures known to the streamer
        u64 resident_bytes = 0;       // what they occupy now
        u64 wanted_bytes = 0;         // what the scene asks for without the global bias
        u64 pool_bytes = 0;
        u32 global_bias = 0;          // mips dropped everywhere to fit the pool (0 = everything as wanted)
        u32 sharpening = 0;           // textures waiting for sharper mips
        u32 loads_in_flight = 0;
        u64 promoted_total = 0;
        u64 evicted_total = 0;
        u64 uploaded_bytes_total = 0;
        u64 disk_bytes_read = 0;
        u32 missing_sources = 0;
    };
    // Geometry VRAM by kind (mesh streaming, render item 6): what imported meshes and VGEO assets occupy.
    struct GeometryReport {
        u32 meshes = 0;
        u64 mesh_buffers = 0;      // vertex + index buffers (LOD0, LODs, dynamic slots)
        u64 mesh_blas = 0;         // ray-tracing BLASes of meshes (static + dynamic)
        u32 vgeos = 0;
        u64 vgeo_mega = 0;         // full-precision mega vertex + index buffers (MDI fallback + RT hit fetch)
        u64 vgeo_compact = 0;      // clusters + 16 B compact vertices + u8 meshlet triangles (mesh-shader path)
        u64 vgeo_rt_indices = 0;   // per-slice leaf index buffers for the BLASes
        u64 vgeo_blas = 0;
        u64 vgeo_clusters = 0;     // cluster count (all DAG levels)
        u64 vgeo_leaf_tris = 0;
    };
    [[nodiscard]] GeometryReport geometry_report() const;

    // ---- Mesh streaming (render item 6) ----
    // Big static meshes keep only their coarsest LOD (+ a BLAS on it) in VRAM until the camera is close enough for
    // the LOD selector to want a finer level; the full chain is then read back from a .nmesh disk cache written at
    // upload. Turn it on before a scene loads: only meshes uploaded while it is on can stream.
    struct MeshStreamingSettings {
        bool enabled = true;
        u32 min_mesh_kb = 256;         // meshes whose LOD0 (vertices + indices) is smaller always stay whole
        u32 budget_mb = 0;             // full-detail pool; 0 = auto (35% of the VRAM budget)
        u32 upload_mb_per_frame = 64;  // full chains uploaded per frame at most
        u32 unused_frames = 300;       // undrawn this long -> back to the proxy
        f32 promote_margin = 0.5f;     // start loading at this fraction of lod_pixel_error (before the switch)
        u32 evict_frames = 600;        // neither drawn nor hinted this long (cell unloaded) -> released entirely
    };
    struct MeshStreamingStats {
        bool enabled = false;
        u32 streamable = 0;
        u32 full = 0;
        u32 proxy = 0;
        u32 loading = 0;
        u32 released = 0;       // nothing resident (world cell unloaded)
        u32 dropped_draws = 0;  // draws skipped this frame because their mesh is still released
        u64 full_bytes = 0;     // full chains resident
        u64 proxy_bytes = 0;    // proxies resident
        u64 saved_bytes = 0;    // VRAM the proxies save right now
        u64 pool_bytes = 0;
        u64 promoted_total = 0;
        u64 demoted_total = 0;
        u64 released_total = 0;
        u64 restored_total = 0;
        u64 cache_writes = 0;
        u64 cache_failures = 0;
        u64 disk_bytes_read = 0;
    };
    void set_mesh_streaming(const MeshStreamingSettings& settings);
    // Items that are NOT drawn this frame but whose meshes and texture mips must stay (or become) resident: hidden by
    // occlusion / sub-pixel culling, or in a world cell about to load (render item 7). Used by the next render_frame
    // for streaming decisions only; never drawn. Without hints, an undrawn mesh is released after evict_frames.
    void set_streaming_hints(std::span<const WorldDrawItem> hints) { stream_hints_.assign(hints.begin(), hints.end()); }
    [[nodiscard]] const MeshStreamingSettings& mesh_streaming() const noexcept { return mesh_stream_settings_; }
    [[nodiscard]] const MeshStreamingStats& mesh_streaming_stats() const noexcept { return mesh_stream_stats_; }
    void set_texture_streaming(const TextureStreamingSettings& settings);
    [[nodiscard]] const TextureStreamingSettings& texture_streaming() const noexcept { return stream_settings_; }
    [[nodiscard]] const TextureStreamingStats& texture_streaming_stats() const noexcept { return stream_stats_; }
    // Safely retires a previously uploaded texture after in-flight GPU frames finish (zero stall / zero VRAM leak).
    void retire_texture(rhi::TextureHandle tex);
    // Binds a seamless 4-channel photographic sea foam texture (R=dense crest, G=lacy web, B=micro bubbles, A=relief AO).
    void set_water_foam_texture(rhi::TextureHandle tex) noexcept { water_foam_atlas_ = tex; }
    // Loads ANY 360-deg HDRI environment map (.hdr, .exr [NONE/RLE/ZIPS/ZIP/PIZ/PXR24], .pfm, .dds, 16-bit/8-bit panorama)
    // directly into a mipmapped RGBA16F GPU texture driving Sky, 360° Diffuse & GGX Specular IBL, RT GI, Glass & Path Tracing!
    bool load_hdri_environment(const std::filesystem::path& path, HdriInfo* out_info = nullptr,
                               std::string* out_error = nullptr, u32 max_width = 4096u);
    // Zero-stall live HDRI upload for NOVA Interactive Studio HDRI Editor (retires old texture asynchronously!).
    bool set_hdri_image(const HdriImage& img);
    void clear_hdri_environment();
    [[nodiscard]] bool has_hdri_environment() const noexcept { return hdri_env_tex_.valid(); }
    [[nodiscard]] rhi::TextureHandle hdri_environment_texture() const noexcept { return hdri_env_tex_; }
    [[nodiscard]] rhi::TextureHandle cloud_vol_lut_texture() const noexcept { return cloud_vol_lut_; }
    [[nodiscard]] rhi::TextureHandle cloud_detail_lut_texture() const noexcept { return cloud_detail_lut_; }
    [[nodiscard]] const HdriInfo& hdri_info() const noexcept { return hdri_info_; }
    [[nodiscard]] MaterialId add_material(const PbrMaterial& material);
    void update_material(MaterialId id, const PbrMaterial& material);
    [[nodiscard]] const PbrMaterial* get_material(MaterialId id) const noexcept;
    // Read-only view of resident GPU RT geometry & materials for standalone drop-in renderers (zero VRAM copy).
    struct RtGeometrySlice {
        rhi::BufferHandle vertices;
        rhi::BufferHandle indices;
        rhi::BlasHandle blas;
        MaterialId material;
        u32 mesh_key = 0; // stable key for temporal motion-vector matching
    };
    void collect_rt_geometry(const WorldDrawItem& item, std::vector<RtGeometrySlice>& out) const;
    // Queries whether the camera is near or submerged below any GPU Ocean or MAT_WATER mesh in `items`.
    [[nodiscard]] bool query_underwater_state(const math::Vec3& cam_pos, const WorldSettings& settings,
                                              std::span<const WorldDrawItem> items,
                                              f32& out_water_y, bool& out_has_any_water) const;
    // Ensures dynamic RT BLASes exist (call before begin_frame) and returns a version hash of animated meshes.
    [[nodiscard]] u64 prepare_dynamic_rt_geometry(std::span<const WorldDrawItem> items);
    // Uploads pending dynamic vertex buffers (skinned characters, ragdolls, cloth) and refits/rebuilds their BLASes.
    bool sync_dynamic_rt_geometry(rhi::CommandList& cmd, std::span<const WorldDrawItem> items);
    // Resolves the current frame-slot VB & BLAS for a dynamic mesh_key right after begin_frame().
    bool resolve_dynamic_rt_slice(u32 mesh_key, rhi::BufferHandle& out_vb, rhi::BlasHandle& out_blas) const noexcept;
    [[nodiscard]] u32 material_count() const noexcept { return static_cast<u32>(materials_.size()); }
    [[nodiscard]] math::Vec3 material_effective_albedo(MaterialId id) const noexcept;
    // Uploads every image, material and primitive of `model` and returns ready-to-draw items
    // (transform = placement * node transform). Call before the first render_frame so the
    // contact-AO height map includes the model, or call invalidate_contact_ao() afterwards.
    [[nodiscard]] std::vector<WorldDrawItem> upload_model(const ModelData& model,
                                                          const math::Mat4& placement = math::Mat4::identity());
    // Streaming move overload: releases CPU texture pixels and mesh buffers progressively
    // right after each GPU upload to keep peak RAM minimal on large GLB assets.
    [[nodiscard]] std::vector<WorldDrawItem> upload_model(ModelData&& model,
                                                          const math::Mat4& placement = math::Mat4::identity());

    struct RawScreenshotConfig {
        std::string output_dir = "screenshots";
        u32 target_width = 3840;  // 0 = native back-buffer width; default = True 4K UHD (3840px wide, exact window aspect!)
        u32 target_height = 0;    // 0 = auto-computed from viewport aspect ratio (zero stretching!)
        bool save_png = true;     // Lossless 4K PNG with exact GPU ACES/AgX Tonemap + Bloom + DoF + Lens FX
        bool save_hdr = true;     // True 32-bit Linear Float RAW Radiance .hdr (RGBE) pre-tonemap!
        bool save_raw16_ppm = false; // Optional 48-bit Deep Color (16-bit/channel) uncompressed RAW .ppm
        u32 pt_extra_samples = 16;   // Extra Path Tracing accumulation frames at 4K before readback
        u32 rt_warmup_frames = 4;    // Hybrid RT temporal convergence frames at 4K before readback
        std::string file_stem;       // non-empty: files are named "<stem>.png/.hdr" (animation sequences) instead of timestamped
    };
    struct RawScreenshotResult {
        bool ok = false;
        u32 width = 0;
        u32 height = 0;
        f64 elapsed_ms = 0.0;
        std::string png_path;
        std::string hdr_path;
        std::string raw16_path;
    };

    using OverlayCallback = std::function<void(rhi::CommandList&)>;
    bool render_frame(const Camera& camera, const WorldSettings& settings, std::span<const WorldDrawItem> items,
                      const OverlayCallback& overlay = {});
    // Captures a clean, ZERO-UI, ZERO-HUD, ZERO-selection-outline True 4K RAW HD Screenshot
    // (Lossless 4K PNG + True 32-bit Linear Float RAW .hdr + optional 48-bit 16-bit/ch .ppm)!
    [[nodiscard]] RawScreenshotResult capture_raw_hd(const Camera& camera, const WorldSettings& settings,
                                                     std::span<const WorldDrawItem> items,
                                                     const RawScreenshotConfig& config);
    [[nodiscard]] RawScreenshotResult capture_raw_hd(const Camera& camera, const WorldSettings& settings,
                                                     std::span<const WorldDrawItem> items) {
        return capture_raw_hd(camera, settings, items, RawScreenshotConfig{});
    }

    // ---- Reference loop: renders the SAME camera twice, once with the current real-time settings and once with
    // the raw (undenoised) path tracer converged to `reference_frames` samples, then judges real-time against it:
    // HDR-FLIP perceptual error + exposure bias split into shadows / midtones / highlights + white-balance drift.
    // Writes reference/realtime .png + .hdr, flip.png, bias.png and report.md into a timestamped folder.
    // Blocks until done (the path tracer needs a few seconds to a minute). Needs hardware ray tracing.
    struct ReferenceCompareConfig {
        std::string output_dir = "captures/reference_compare";
        u32 width = 1280;              // capture width; height follows the viewport aspect
        u32 reference_frames = 1024;   // path-traced accumulation frames (16..16384)
        u32 reference_bounces = 8;
        u32 realtime_frames = 64;      // real-time convergence frames with the camera still (1..1024)
        f32 pixels_per_degree = 67.0206f;
    };
    struct ReferenceCompareResult {
        bool ok = false;
        std::string error;
        std::string folder;
        std::string report_path;
        u32 width = 0;
        u32 height = 0;
        f64 elapsed_ms = 0.0;
        imgcmp::ErrorStats flip{};
        imgcmp::BiasReport bias{};
    };
    [[nodiscard]] ReferenceCompareResult compare_with_reference(const Camera& camera, const WorldSettings& settings,
                                                                std::span<const WorldDrawItem> items,
                                                                const ReferenceCompareConfig& config);

    // Zero-stall real-time streaming video capture hook (uses persistent async Vulkan DMA ring!).
    // Callback receives completed RGBA8 sRGB pixels on the main thread two frames later with ZERO GPU stalls.
    using StreamFrameCallback = std::function<void(const u8* rgba, u32 width, u32 height, f64 time_sec)>;
    bool set_stream_recording(bool active, u32 width, u32 height, f32 target_fps, StreamFrameCallback on_frame);
    [[nodiscard]] bool stream_recording_active() const noexcept { return stream_active_; }

    // Hardware GPU LookDev Studio Preview (native 1:1 / SSAA resolution, full 4K PBR + Normal Maps + Glass + Wireframe).
    // Call before render_frame(); returns the live RGBA8_sRGB TextureHandle populated on GPU before overlay(*cmd)!
    struct StudioPreviewItem {
        MeshId mesh;
        VGeoId vgeo;
        u64 vgeo_slice_mask = ~0ull;
        MaterialId material;
        math::Mat4 transform = math::Mat4::identity();
        bool two_sided = false;
        f32 uv_tile = 1.0f;
    };
    struct StudioPreviewDesc {
        u32 slot = 0; // 0 = 3D Asset Studio, 1 = Material Ball, 2 = GridBox, 3 = Graph Model, 4 = Rig, 5 = Dual 3D Viewport
        u32 width = 512;
        u32 height = 512;
        math::Vec3 camera_pos{0.0f, 0.35f, 2.65f};
        math::Vec3 camera_target{0.0f, 0.0f, 0.0f};
        math::Vec3 camera_up{0.0f, 1.0f, 0.0f};
        f32 fov_y = 0.68f;
        f32 z_far = 260.0f;
        bool wireframe = false;
        bool transparent_bg = false;
        std::vector<StudioPreviewItem> items;
    };
    [[nodiscard]] rhi::TextureHandle queue_studio_preview(StudioPreviewDesc desc);
    [[nodiscard]] rhi::TextureHandle studio_preview_texture(u32 slot) const noexcept;

    // Live Secondary Full-World Viewport (Real Sky + Volumetric Clouds + Sun + 4K Shadows + PBR + Tonemap + Wireframe/Clay!)
    struct SecondaryViewDesc {
        bool enabled = false;
        u32 width = 0;
        u32 height = 0;
        Camera camera{};
        ViewportShading shading = ViewportShading::Lit;
        bool clay_override = false;
        bool skip_at_pos = false;
        math::Vec3 skip_pos{1e9f, 1e9f, 1e9f};
    };
    [[nodiscard]] rhi::TextureHandle queue_secondary_view(const SecondaryViewDesc& desc);
    [[nodiscard]] rhi::TextureHandle secondary_view_texture() const noexcept { return sec_ldr_; }

    [[nodiscard]] const WorldRenderStats& stats() const noexcept { return stats_; }
    // Live CPU OceanSimulation sharing the EXACT spectrum uploaded to the GPU (lazily updated only when buoyancy queries it!)
    [[nodiscard]] const physics::OceanSimulation* ocean_sim() const noexcept;
    // True when the device and renderer can run NOVA Lumina RT (WorldSettings::ray_tracing).
    [[nodiscard]] bool ray_tracing_available() const noexcept { return rt_ != nullptr; }

    // ---- GPU cloth (cloth Phase 3): one cloth simulated entirely on the GPU and written straight into its dynamic
    // mesh (no CPU round trip). `mesh` must be a dynamic mesh (upload_dynamic) with one vertex per node, row-major.
    // pos_invmass: per ORIGINAL (row-major) node, xyz local position, w inverse mass (0 = pinned).
    bool cloth_gpu_bind(MeshId mesh, const ClothGpuTopology& topo, std::span<const math::Vec4> pos_invmass);
    // Per frame: solver parameters, colliders (local space) and, when the pins moved, new pin targets per ORIGINAL
    // node (empty span = unchanged). Dispatched inside the next render_frame().
    void cloth_gpu_set_frame(const ClothFrameParams& params, std::span<const ClothGpuCollider> colliders,
                             std::span<const math::Vec4> anchors);
    void cloth_gpu_unbind();
    [[nodiscard]] bool cloth_gpu_active() const noexcept { return cloth_gpu_.ready; }
    [[nodiscard]] MeshId cloth_gpu_mesh() const noexcept { return cloth_gpu_.mesh; }

    // ---- Real-Time 3D Volumetric Explosions & Continuous 3D Fire (explosion.slang, 0.00ms when inactive!) ----
    struct ExplosionLookSettings {
        bool use_aaa_procedural = true; // true = Infinite-Res 128^3 Worley/Perlin AAA Volume; false = 3D Navier-Stokes Grid
        bool half_res_volume = true;    // true = 0.5x Half-Res Volume + Depth-Aware Bilateral Upsample (4x-8x faster!)
        f32 fire_intensity = 1.25f;     // HDR blackbody fire emission multiplier
        f32 subvoxel_detail = 0.74f;    // 0..1 3D FBM sub-voxel cauliflower turbulence
        f32 shadow_strength = 1.35f;    // 0..3 Beer-Lambert sun self-shadowing
        u8  fire_palette = 0u;          // 0=Natural Fire, 1=C4 White-Gold, 2=Napalm Oil, 3=Chemical Green, 4=Sci-Fi Plasma
        f32 extinction = 1.75f;         // smoke optical thickness multiplier
        f32 smoke_brightness = 1.00f;   // smoke albedo brightness
        f32 soot_darkness = 0.78f;      // 0..1 black carbon soot ratio
        f32 internal_glow = 1.30f;      // 0..3 fire-to-smoke internal subsurface glow
        f32 shock_strength = 0.90f;     // 0..2 supersonic shockwave dome visibility
        f32 thermal_expansion = 1.15f;  // 0..3 combustion expansion divergence
        f32 anisotropy = 0.54f;         // Henyey-Greenstein forward scattering g
        u32 ray_steps = 112u;           // 48..192 raymarch samples
        f32 soot_cover_mult = 1.00f;    // AAA soot crust multiplier over outer cauliflower bulges
        f32 dust_skirt_mult = 1.00f;    // AAA Mach-stem radial ground dust skirt multiplier
        f32 ejecta_jet_mult = 1.00f;    // AAA supersonic radial dirt/soil ejecta jet multiplier
        f32 flash_core_mult = 1.00f;    // AAA detonation core flash glow multiplier
        f32 crinkle_detail  = 1.00f;    // AAA micro-crinkle Worley cauliflower edge sharpness
        math::Vec3 wind_vel{0.0f, 0.0f, 0.0f}; // live scene wind velocity coupled into volume & fire
    };
    struct AaaExplosionInstance {
        math::Vec3 ground_pos{0.0f, 0.0f, 0.0f};
        f32 radius = 2.6f;
        f32 cy = 1.9f;
        f32 heat = 1.0f;
        f32 cover = 0.0f;
        f32 fade = 1.0f;
        f32 erode = 0.35f;
        f32 flash = 0.0f;
        f32 dust_radius = 4.5f;
        f32 dust_height = 0.5f;
        f32 dust_fade = 0.0f;
        f32 glow = 0.0f;
        f32 noise_scale = 0.4f;
        f32 age = 0.0f;
        f32 jet_len = 0.0f;
        f32 jet_fade = 0.0f;
        f32 alb_k = 1.0f;
        f32 jet_alb = 0.0f;
        f32 seed = 1.0f;
        f32 shock_radius = 0.0f;
        f32 shock_strength = 0.0f;
        bool dirt_mode = false;
        bool tower = false; // cinematic compound plume (flame neck + towering smoke crown)
    };
    struct VolumetricFireEmitter {
        math::Vec3 position{0.0f, 0.0f, 0.0f};
        f32 radius = 0.65f;
        f32 height = 1.90f;
        f32 intensity = 1.35f;
        f32 smoke_ratio = 0.65f;
        i32 palette = -1;
        f32 seed = 1.0f;
        f32 flicker_speed = 1.0f;
        f32 wind_bend = 1.0f;
        f32 soot_darkness = 0.72f;
    };
    struct alignas(16) ExplosionParticleGpu {
        f32 pos_a_size[4]{}; // xyz head, w radius (m)
        f32 pos_b_type[4]{}; // xyz tail, w kind (0=spark, 1=ember, 2=debris)
        f32 color_rot[4]{};  // rgb HDR color, w rotation (rad)
    };
    struct alignas(16) PyroSpriteGpu {
        f32 pos_size[4]{};     // xyz world pos, w billboard radius (m)
        f32 age_sd_ty_ex[4]{}; // x age (0..1), y seed (0..1), z type (0=fire,1=smoke,2=dust,3=spark,4=flash), w ex
        f32 vel_fireL[4]{};    // xyz velocity (m/s), w live firelight bounce (0..2)
    };
    void submit_explosion_frame(const physics::ExplosionFramePlan& plan,
                                const ExplosionLookSettings& look,
                                std::span<const physics::ExplosionVisual> visuals);
    void submit_aaa_explosions(std::span<const AaaExplosionInstance> explosions,
                               std::span<const VolumetricFireEmitter> fires,
                               std::span<const ExplosionParticleGpu> particles,
                               const ExplosionLookSettings& look);
    void submit_pyro_sprites(std::span<const PyroSpriteGpu> sprites,
                             const ExplosionLookSettings& look);
    void reset_explosion_gpu();
    [[nodiscard]] bool explosion_gpu_active() const noexcept {
        return exp_gpu_.frame_active || exp_gpu_.aaa_active || exp_gpu_.pyro_active;
    }
    // True once the path-tracing PSOs are compiled and usable (safe to read while a warm-up runs).
    [[nodiscard]] bool path_tracing_ready() const noexcept;
    // True while the one-time background rtPathTraceFS / PT pipeline forge is running.
    [[nodiscard]] bool path_tracing_warming_up() const noexcept;
    // The contact-AO height map & PRISM-VSM shadow cache auto-invalidate on scene/sun changes; call manually if needed.
    void invalidate_contact_ao() noexcept { height_dirty_ = true; shadow_hash_ = 0; }
    void invalidate_shadows() noexcept { shadow_hash_ = 0; }

private:
    struct GpuMesh {
        bool gpu_owned = false; // dynamic vertices written by a compute pass (GPU cloth): skip the CPU upload
        struct LodLevel {
            rhi::BufferHandle vertices;
            rhi::BufferHandle indices;
            u32 index_count = 0;
            f32 geometric_error = 0.0f;
        };
        rhi::BufferHandle vertices;
        rhi::BufferHandle indices;
        u32 vertex_count = 0;
        u32 index_count = 0;
        math::Vec3 bounds_center{0.0f, 0.0f, 0.0f};
        f32 bounds_radius = 0.0f;
        f32 uv_density = 0.0f; // UV units per object-space metre (texture streaming), 0 = unknown
        std::vector<LodLevel> lods; // LOD1..LOD3 (raster-only, DEVICE_LOCAL)
        // Dynamic meshes: one vertex buffer + one dynamic RT BLAS per frame in flight, refreshed from `pending`.
        std::vector<rhi::BufferHandle> dynamic;
        std::vector<u64> slot_version;
        std::vector<rhi::BlasHandle> dyn_blas;
        std::vector<u64> dyn_blas_version;
        std::vector<u32> dyn_blas_refits;
        std::vector<Vertex> pending;
        u64 version = 0;
        // Motion vectors: vertex version shown last frame / this frame (deformation = they differ).
        u64 frame_version = 0;
        u64 prev_frame_version = 0;
        u32 last_motion_frame = 0xFFFFFFFFu;
        rhi::BlasHandle blas; // static meshes on ray-tracing devices (built once on LOD0)
        bool has_dielectric = false; // true if procedural vertex colors contain MAT_GLASS(13)/LIQUID(14)/ICE(16)
        bool has_water = false;      // true if procedural vertex colors contain MAT_WATER(5)
        math::Vec3 water_min{0.0f, 0.0f, 0.0f};
        math::Vec3 water_max{0.0f, 0.0f, 0.0f};
        CollisionMeshProxy collision_proxy;
    };
    struct RtState;

    bool ensure_targets(rhi::Extent extent);
    [[nodiscard]] MeshId upload_mesh(const MeshData& mesh, bool build_blas, const void* precomputed_lods = nullptr);
    std::unique_ptr<RtState> build_rt_state_pipelines();
    bool ensure_pt_pipelines();
    bool compile_pt_pipelines();
    void start_pt_warmup();
    void join_pt_warmup();
    void init_ray_tracing();
    void poll_async_rt();
    bool ensure_rt_targets(rhi::Extent extent);
    void destroy_ray_tracing();

    rhi::Device& device_;
    std::unique_ptr<RtState> rt_; // null without ray-tracing support (or while async RT ignition is in flight)
    std::unique_ptr<RtState> pending_rt_;
    std::thread rt_init_thread_;
    std::atomic<bool> rt_async_active_{false};
    std::atomic<bool> rt_async_ready_{false};
    // Path Tracing PSOs compile on a background thread the first time PT is requested, so the
    // 13 s cold rtPathTraceFS ptxas run never freezes the frame. PT switches on automatically
    // as soon as the warm-up finishes; later launches load the dedicated PT PSO cache instead.
    std::thread pt_warm_thread_;
    std::atomic<bool> pt_warm_started_{false};
    std::atomic<bool> pt_warm_done_{false};
    f64 raster_compile_ms_ = 0.0;
    std::atomic<f64> rt_compile_ms_{0.0};
    std::vector<math::Vec3> material_albedo_;     // average linear base colour per material (RT hit shading)
    std::vector<math::Vec3> material_tex_albedo_; // base_color texture average (retained for update_material)
    u32 shadow_size_;
    bool valid_ = false;
    bool height_dirty_ = true;
    u64 shadow_hash_ = 0; // PRISM-VSM static shadow cache signature
    rhi::ShaderHandle shaders_[38]{};
    rhi::ShaderHandle lookdev_shaders_[5]{};
    rhi::PipelineHandle lookdev_bg_pipeline_;
    rhi::PipelineHandle lookdev_mesh_pipeline_;
    rhi::PipelineHandle lookdev_mesh_2s_pipeline_;
    rhi::PipelineHandle lookdev_blend_pipeline_;
    rhi::PipelineHandle lookdev_wire_pipeline_;
    struct StudioPreviewSlot {
        rhi::TextureHandle color;
        rhi::TextureHandle depth;
        u32 width = 0;
        u32 height = 0;
        bool pending = false;
        StudioPreviewDesc desc;
        std::vector<rhi::BufferHandle> ubos;
    };
    std::array<StudioPreviewSlot, 7> studio_previews_{}; // 0 stage, 1 graph ball, 2 grid box, 3 graph model, 4 rig, 5 right dual LookDev, 6 left dual LookDev
    struct RetiredPreviewTex {
        rhi::TextureHandle tex;
        u32 frames_left = 4;
    };
    std::vector<RetiredPreviewTex> retired_preview_tex_;
    void render_studio_previews(rhi::CommandList& cmd, usize frame_slot);
    // Dedicated offscreen targets for Secondary Full-World Viewport (Dual 3D Scene Lit / Lit+Wire / Wire / Clay)
    SecondaryViewDesc sec_desc_{};
    bool sec_pending_ = false;
    u32 sec_w_ = 0;
    u32 sec_h_ = 0;
    rhi::TextureHandle sec_hdr_{};
    rhi::TextureHandle sec_depth_{};
    rhi::TextureHandle sec_ldr_{};
    rhi::TextureHandle sec_cloud_{};
    std::vector<rhi::BufferHandle> sec_frame_buffers_;
    rhi::PipelineHandle shadow_pipeline_;
    rhi::PipelineHandle sky_trans_lut_pipeline_;
    rhi::PipelineHandle sky_ms_lut_pipeline_;
    rhi::PipelineHandle sky_view_lut_pipeline_;
    rhi::PipelineHandle sky_ibl_lut_pipeline_;
    rhi::PipelineHandle env_spec_lut_pipeline_;
    rhi::PipelineHandle cloud_render_pipeline_;
    rhi::PipelineHandle cloud_temporal_pipeline_;
    rhi::PipelineHandle sky_pipeline_;
    rhi::PipelineHandle main_pipeline_;
    rhi::PipelineHandle main_two_sided_pipeline_;
    rhi::PipelineHandle wireframe_pipeline_;
    rhi::PipelineHandle selection_mask_pipeline_;
    rhi::PipelineHandle particle_pipeline_;
    std::vector<rhi::BufferHandle> particle_vb_;
    std::vector<u32> particle_vb_cap_;
    rhi::PipelineHandle asset_shadow_pipeline_;
    rhi::PipelineHandle asset_opaque_pipeline_;
    rhi::PipelineHandle asset_opaque_two_sided_pipeline_;
    rhi::PipelineHandle asset_pipeline_;
    rhi::PipelineHandle asset_two_sided_pipeline_;
    rhi::PipelineHandle asset_blend_pipeline_;
    rhi::PipelineHandle asset_blend_two_sided_pipeline_;
    // NOVA Geometry Phase 2+3: Hardware VK_EXT_mesh_shader Task + Mesh Shader pipelines & Two-Pass HZB Occlusion
    rhi::ShaderHandle vgeo_task_shader_;
    rhi::ShaderHandle vgeo_mesh_shader_;
    rhi::PipelineHandle vgeo_mesh_asset_opaque_;
    rhi::PipelineHandle vgeo_mesh_asset_opaque_2s_;
    rhi::PipelineHandle vgeo_mesh_asset_;
    rhi::PipelineHandle vgeo_mesh_asset_2s_;
    bool vgeo_mesh_ready_ = false;
    rhi::ShaderHandle hzb_mip0_shader_;
    rhi::ShaderHandle hzb_down_shader_;
    rhi::PipelineHandle hzb_mip0_pipe_;
    rhi::PipelineHandle hzb_down_pipe_;
    std::array<rhi::TextureHandle, 2> hzb_tex_{};      // 768x256 R32_Float HZB atlas (ping-pong prev/cur)
    std::array<rhi::BufferHandle, 4> vgeo_hzb_ubos_{};    // static 32B UBOs for HZB modes 0..3 (sw_thresh=0)
    std::array<rhi::BufferHandle, 4> vgeo_hzb_sw_ubos_{}; // static 32B UBOs for HZB modes 0..3 (sw_thresh=40px)
    bool hzb_ready_ = false;
    bool hzb_valid_ = false;
    void build_hzb_pyramid(rhi::CommandList* cmd, rhi::TextureHandle depth_tex, u32 depth_w, u32 depth_h,
                           rhi::TextureHandle dst_hzb);
    // NOVA Geometry Phase 5: 64-bit Visibility Buffer + GPU Software Compute Micro-Triangle Rasterizer
    rhi::ShaderHandle sw_clear_shader_;
    rhi::ShaderHandle sw_classify_shader_;
    rhi::ShaderHandle sw_raster_shader_;
    rhi::ShaderHandle vis_prepass_vs_;
    rhi::ShaderHandle vis_prepass_fs_;
    rhi::PipelineHandle sw_clear_pipe_;
    rhi::PipelineHandle sw_classify_pipe_;
    rhi::PipelineHandle sw_raster_pipe_;
    rhi::PipelineHandle vis_prepass_pipe_;
    rhi::BufferHandle vis_buf_;
    rhi::Extent vis_extent_{};
    rhi::BufferHandle sw_queue_buf_;
    rhi::BufferHandle sw_indirect_buf_;
    bool vgeo_sw_ready_ = false;
    bool ensure_vis_buffer(u32 width, u32 height);
    rhi::PipelineHandle gi_ao_pipeline_;
    rhi::PipelineHandle gi_ao_denoise_pipeline_;
    rhi::PipelineHandle composite_pipeline_;
    rhi::PipelineHandle bloom_down_pipeline_;
    rhi::PipelineHandle bloom_blur_h_pipeline_;
    rhi::PipelineHandle bloom_blur_v_pipeline_;
    rhi::PipelineHandle dof_prefilter_pipeline_;
    rhi::PipelineHandle dof_gather_pipeline_;
    rhi::PipelineHandle dof_fill_pipeline_;
    rhi::PipelineHandle post_pipeline_;
    rhi::PipelineHandle post_capture_pipeline_;
    rhi::PipelineHandle taa_pipeline_;
    rhi::PipelineHandle motion_vec_pipeline_;
    rhi::PipelineHandle dlss_reactive_pipeline_; // DLSS Bias Current Color mask (water / glass)
    rhi::PipelineHandle velocity_pipeline_; // per-object motion vectors (rigid only; RT state adds deformation)
    rhi::PipelineHandle ae_adapt_pipeline_;
    rhi::TextureHandle ae_tex_[2];   // 1x1 RGBA32F eye-adaptation state (ping-pong)
    u32 ae_idx_ = 0;
    rhi::TextureHandle capture_ldr_target_;
    rhi::TextureHandle last_resolved_hdr_;
    rhi::Extent capture_extent_{};
    // Zero-stall async streaming video capture state (NOVA-CineStream):
    bool stream_active_ = false;
    u32 stream_w_ = 0;
    u32 stream_h_ = 0;
    f64 stream_interval_sec_ = 1.0 / 60.0;
    f64 stream_next_time_sec_ = 0.0;
    rhi::TextureHandle stream_ldr_;
    StreamFrameCallback stream_cb_;
    std::array<bool, 4> stream_slot_pending_{};
    std::array<f64, 4> stream_slot_time_{};
    rhi::TextureHandle shadow_map_;
    rhi::TextureHandle height_map_;
    rhi::TextureHandle hdr_target_;
    rhi::TextureHandle scene_depth_[2];
    rhi::TextureHandle gi_ao_raw_;
    rhi::TextureHandle gi_ao_blur_;
    rhi::TextureHandle lit_target_;
    rhi::TextureHandle bloom_a_;
    rhi::TextureHandle bloom_b_;
    rhi::TextureHandle dof_a_;
    rhi::TextureHandle dof_b_;
    rhi::TextureHandle sky_trans_lut_;
    rhi::TextureHandle sky_ms_lut_;
    rhi::TextureHandle sky_view_lut_;
    rhi::TextureHandle sky_ibl_lut_;
    rhi::TextureHandle env_spec_lut_;
    rhi::TextureHandle hdri_env_tex_;
    HdriInfo hdri_info_{};
    rhi::TextureHandle cloud_raw_;
    rhi::TextureHandle cloud_hist_[2];
    bool sky_static_luts_baked_ = false;
    math::Vec3 last_atmo_luts_{-1.0f, -1.0f, -1.0f};
    u64 sky_dynamic_luts_hash_ = 0;
    bool cloud_hist_valid_ = false;
    u32 cloud_frame_ = 0;
    rhi::TextureHandle taa_history_[2];
    rhi::TextureHandle dlss_mv_;
    rhi::TextureHandle dlss_reactive_; // R32_Float at render extent, see dlssReactiveFS
    // Per-object motion (RGBA16F, render resolution): rg = object uv motion, b = prev depth delta, a = coverage.
    rhi::TextureHandle object_motion_;
    std::unordered_map<u64, math::Mat4> motion_prev_xf_; // last frame's transform per motion key
    std::unordered_map<u64, math::Mat4> motion_cur_xf_;
    std::unordered_map<u64, u32> motion_key_count_;      // scratch: draw-order index per mesh (automatic keys)
    std::vector<u64> motion_item_key_;                   // per item: stable motion key (DIV mover tracking)
    std::vector<i32> motion_slot_;                       // per item: index into motion_prev_ (-1 = static)
    std::vector<math::Mat4> motion_prev_;
    std::vector<u8> motion_deform_;                      // per motion slot: 1 = vertices changed since last frame
    u32 motion_count_ = 0;
    u32 motion_scene_count_ = 0; // moving objects away from the camera (break idle accumulation)
    rhi::TextureHandle dlss_output_;
    rhi::TextureHandle selection_mask_;
    rhi::Extent dlss_output_extent_{};
    bool dlss_was_active_ = false;
    bool rr_was_active_ = false; // DLSS Ray Reconstruction temporal history continuity
    bool taa_valid_ = false;
    u32 taa_frame_ = 0;
    math::Mat4 prev_view_proj_ = math::Mat4::identity(); // unjittered, for reprojection
    bool prev_valid_ = false;
    rhi::Extent hdr_extent_{};
    ResizeDebounce resize_debounce_; // reallocate targets once a window / viewport drag settles, not every frame
    std::vector<rhi::BufferHandle> frame_buffers_;
    std::vector<rhi::BufferHandle> height_frame_buffers_; // one per frame in flight (avoids CPU/GPU race on height_dirty_)
    math::Mat4 height_view_proj_ = math::Mat4::identity();
    math::Vec3 height_params_{0.0f, 0.0f, 1.0f};
    u32 frame_counter_ = 0;
    struct GpuVGeo {
        f32 uv_density = 0.0f; // UV units per object-space metre (texture streaming), 0 = unknown
        struct Slice {
            MaterialId material;
            bool two_sided = false;
            u32 cluster_offset = 0;
            u32 cluster_count = 0;
            rhi::BufferHandle rt_indices; // static leaf index buffer referencing mega `vertices`
            u32 rt_index_count = 0;
            rhi::BlasHandle blas;
            CollisionMeshProxy collision_proxy; // compact per-slice CPU proxy for independent slice collision!
        };
        rhi::BufferHandle vertices;          // ONE Mega Vertex Buffer (DEVICE_LOCAL)
        rhi::BufferHandle indices;           // ONE Mega Index Buffer (DEVICE_LOCAL)
        rhi::BufferHandle gpu_clusters;      // VGeoCluster SSBO (144B/cluster, DEVICE_LOCAL)
        rhi::BufferHandle gpu_compact_verts; // VGeoCompactVertex SSBO (16B/vert, 4x smaller, DEVICE_LOCAL)
        rhi::BufferHandle gpu_compact_tris;  // u8 local meshlet triangle indices SSBO (4x smaller, DEVICE_LOCAL)
        u32 vertex_count = 0;
        std::vector<VGeoCluster> clusters;
        std::vector<Slice> slices;
        math::Vec3 bounds_min{0, 0, 0};
        math::Vec3 bounds_max{0, 0, 0};
        CollisionMeshProxy collision_proxy;
    };
    struct VisibleDraw {
        usize idx = 0;
        i32 lod = -1; // -1 = LOD0, 0..lods.size()-1 = simplified LOD
        f32 dist_sq = 0.0f;
    };
    struct VGeoSliceRange {
        u32 slice_idx = 0;
        u32 cmd_offset = 0;
        u32 cmd_count = 0;
        u32 triangles = 0;
        u32 cluster_count = 0;       // GPU Mesh Shader task dispatch cluster count
        u32 mesh_ubo_idx = ~0u;      // index into vgeo_mesh_draw_ubos_[slot] (~0u = MDI fallback)
        bool two_sided = false;
        bool alpha_tested = false;
        bool alpha_blend = false;
    };
    struct PreparedVGeo {
        usize item_idx = 0;
        u32 vgeo_idx = 0;
        u32 opaque_1s_off = 0, opaque_1s_cnt = 0, opaque_1s_tris = 0;
        u32 opaque_2s_off = 0, opaque_2s_cnt = 0, opaque_2s_tris = 0;
        u32 slice_begin = 0, slice_end = 0; // range into vgeo_slices_scratch_ (zero nested heap allocs!)
    };
    struct VGeoClusterCmd {
        f32 dist_sq = 0.0f;
        rhi::DrawIndexedIndirectCommand cmd{};
    };
    struct VGeoInstanceGpu {
        f32 lfrustum[6][4]{};
        f32 cam_local_proj[4]{};
        f32 err_params[4]{};
        u32 slice_info[4]{};
        math::Mat4 cur_mvp = math::Mat4::identity();
        math::Mat4 prev_mvp = math::Mat4::identity();
        math::Mat4 model = math::Mat4::identity();
    };
    static_assert(sizeof(VGeoInstanceGpu) == 336);
    struct VGeoMegaBatch {
        u32 vgeo_idx = 0;
        u32 slice_idx = 0;
        MaterialId material{};
        u32 base_instance = 0;
        u32 instance_count = 0;
        u32 cluster_offset = 0;
        u32 cluster_count = 0;
        u32 sample_item_idx = 0;
        bool two_sided = false;
        bool alpha_tested = false;
    };
    std::vector<GpuMesh> meshes_;
    std::vector<std::shared_ptr<const MeshData>> mesh_sources_; // parallel to meshes_ (see mesh_source())
    bool retain_mesh_sources_ = true;
    std::vector<GpuVGeo> vgeos_;
    VGeoStreamPool vgeo_stream_pool_;
    std::vector<rhi::BufferHandle> vgeo_indirect_buffers_; // shared MDI buffer per frame in flight
    std::vector<rhi::BufferHandle> vgeo_instance_ssbos_;   // ONE contiguous SSBO per frame slot (all Mega-Batch instances!)
    std::vector<usize> vgeo_instance_cap_;
    std::vector<VGeoInstanceGpu> vgeo_instances_scratch_;
    std::vector<VGeoMegaBatch> vgeo_batches_scratch_;
    std::vector<u64> vgeo_mesh_slot_hash_;
    std::vector<usize> vgeo_indirect_cap_;                 // command capacity per frame slot
    std::vector<u64> vgeo_slot_hash_;                      // indirect buffer cache signature per frame slot
    std::vector<rhi::DrawIndexedIndirectCommand> vgeo_indirect_scratch_;
    std::vector<VisibleDraw> visible_draws_scratch_;
    std::vector<std::vector<VisibleDraw>> cull_chunk_draws_; // per-batch lists of the parallel cull (render item 5)
    std::vector<u32> cull_chunk_counts_;                     // culled, lod_draws per batch
    std::vector<PreparedVGeo> prepared_vgeos_scratch_;
    std::vector<VGeoSliceRange> vgeo_slices_scratch_;
    std::vector<VGeoClusterCmd> vgeo_cmds_scratch_;
    std::vector<rhi::ResourceBinding> base_res_scratch_;
    std::vector<rhi::ResourceBinding> draw_res_scratch_;
    u64 vgeo_cut_hash_ = 0;
    u32 vgeo_cached_total_clusters_ = 0;
    u32 vgeo_cached_drawn_clusters_ = 0;
    u32 vgeo_cached_mesh_tris_ = 0;
    u32 vgeo_cached_culled_draws_ = 0;
    std::unordered_map<u32, math::Vec3> tex_albedo_cache_; // TextureHandle::id -> linear avg albedo for RT
    std::vector<PbrMaterial> materials_; // resolved: every texture valid
    std::vector<rhi::TextureHandle> owned_textures_;
    u32 texture_max_size_ = 0u; // see set_texture_max_size
    // Mesh streaming (world_renderer_mesh_streaming.cpp)
    struct MeshStreamIo;
    static void destroy_mesh_io(MeshStreamIo* io);
    struct MeshStreamState {
        bool streamable = false;
        bool proxy = false;       // only the coarsest LOD is resident
        bool loading = false;     // full chain being read from disk
        bool released = false;    // nothing resident: draws are dropped until a read lands
        bool had_blas = false;
        bool need_full = false;   // this frame
        u8 cache_state = 0;       // 0 writing, 1 on disk, 2 failed (never streams)
        u64 serial = 0;           // pending I/O of an older serial is ignored
        u64 hash = 0;
        std::filesystem::path path;
        u64 full_bytes = 0;       // LOD0 + every LOD
        u64 proxy_bytes = 0;
        u32 proxy_vertex_count = 0;
        u32 proxy_index_count = 0;
        f32 coarsest_error = 0.0f;
        u32 seen_frame = 0;
        u32 coarse_frames = 0;
        f32 min_dist = 0.0f;
    };
    void update_mesh_streaming(const Camera& camera, f32 screen_h, f32 lod_pixel_error,
                               std::span<const WorldDrawItem> items);
    void register_streamable_mesh(u32 index, const MeshData& mesh, const std::vector<MeshLod>& lods);
    void drop_mesh_streaming(u32 index);
    bool demote_mesh(u32 index);
    bool promote_mesh(u32 index, const MeshData& lod0, const std::vector<MeshLod>& lods);
    bool upload_mesh_chain(u32 index, const MeshData& lod0, const std::vector<MeshLod>& lods, bool full, GpuMesh& out);
    bool evict_mesh(u32 index);
    bool restore_mesh(u32 index, const MeshData& lod0, const std::vector<MeshLod>& lods, bool full);
    std::span<const WorldDrawItem> filter_released_items(std::span<const WorldDrawItem> items);
    u32 released_mesh_count_ = 0;
    std::vector<WorldDrawItem> stream_filtered_items_;
    std::vector<WorldDrawItem> stream_hints_;
    std::vector<WorldDrawItem> stream_demand_items_;
    std::vector<MeshStreamState> mesh_stream_;
    MeshStreamingSettings mesh_stream_settings_{.enabled = false}; // off until the app turns it on
    MeshStreamingStats mesh_stream_stats_{};
    std::unique_ptr<MeshStreamIo, void (*)(MeshStreamIo*)> mesh_io_{nullptr, &destroy_mesh_io};
    u64 mesh_stream_serial_ = 0;
    u32 mesh_stream_frame_ = 0;
    u64 mesh_pool_bytes_ = 0;
    // Texture mip streaming (world_renderer_streaming.cpp)
    void update_texture_streaming(const Camera& camera, f32 screen_h, std::span<const WorldDrawItem> items);
    struct StreamTex {
        bool streamable = false;
        u32 width = 0, height = 0, mips = 0, tail = 0, block_bytes = 0;
        u32 target = 0;          // last unbiased target
        u32 need = 0;            // this frame's sharpest wanted mip
        u32 seen_frame = 0;      // stream_frame_ when last drawn
        u32 coarser_frames = 0;  // consecutive frames it wanted fewer mips than resident
    };
    std::unordered_map<u32, StreamTex> stream_tex_; // TextureHandle::id
    TextureStreamingSettings stream_settings_{.enabled = false}; // off until the app turns it on
    TextureStreamingStats stream_stats_{};
    u32 stream_frame_ = 0;
    u64 stream_pool_bytes_ = 0;
    rhi::TextureHandle white_srgb_;
    rhi::TextureHandle white_linear_;
    rhi::TextureHandle flat_normal_;
    rhi::TextureHandle ies_lut_; // 256x8 RGBA8_Unorm hardware-bilinear IES photometric profile LUT
    rhi::TextureHandle cloud_vol_lut_;    // 512x512 RGBA8_Unorm = 64x64x64 3D Perlin-Worley Volume (8x8 tile sheet)
    rhi::TextureHandle cloud_detail_lut_; // 512x512 RGBA8_Unorm = 2D Seamless Weather + Cloud Type + Cirrus LUT
    // Clustered Forward+ (16x9x24 froxels) + MegaLights RT per-frame SSBOs & zero-alloc CPU culling scratch:
    struct LightGpu {
        f32 pos_range[4];  // xyz world pos, w max range (m)
        f32 color_type[4]; // rgb linear radiance, w asfloat(flags: bits 0..1=type, 2..5=ies, 6=casts_shadow)
        f32 dir_inner[4];  // xyz unit emit/spot/IES direction, w cos(inner_angle)
        f32 right_hw[4];   // xyz unit rect right axis, w half_width (Rect) or emitter_radius (Point/Spot)
        f32 up_hh[4];      // xyz unit rect up axis, w half_height (Rect) or cos(outer_angle) (Spot)
    };
    struct ClusteredLightBox {
        u32 light_idx = 0;
        i32 ix0 = 0, ix1 = 0, iy0 = 0, iy1 = 0, iz0 = 0, iz1 = 0;
        f32 vx = 0.0f, vy = 0.0f, vz = 0.0f, r2 = 0.0f;
    };
    std::vector<rhi::BufferHandle> lights_buffers_;
    std::vector<usize> lights_cap_;
    std::vector<rhi::BufferHandle> clusters_buffers_;
    std::vector<usize> clusters_cap_;
    std::vector<LightGpu> light_gpu_scratch_;
    std::vector<u32> cluster_counts_scratch_;
    std::vector<u32> cluster_offsets_scratch_;
    std::vector<u32> cluster_write_scratch_;
    std::vector<u32> cluster_gpu_scratch_;
    std::vector<ClusteredLightBox> light_boxes_scratch_;
    std::vector<std::pair<f32, u32>> light_order_scratch_; // importance-ordered binning (brightest-at-camera first)
    // ---- WP1: GPU Spectral Ocean (bindings 35-38) & GPU Shallow Water / Coast (bindings 39-42) ----
    struct OceanGpuState {
        bool ready = false;
        u32 resolution = 0;
        u64 params_hash = 0;
        bool need_foam_clear = true;
        std::array<rhi::ShaderHandle, 4> shaders{};
        std::array<rhi::PipelineHandle, 4> pipes{}; // 0=FoamClear, 1=Evolve, 2=Fft, 3=Assemble
        rhi::BufferHandle sim_ubo{};
        // One sim uniform per frame in flight (written by memcpy each frame); sim_ubo = this frame's slot.
        std::array<rhi::BufferHandle, 3> sim_ring{};
        std::array<rhi::TextureHandle, 6> textures{}; // h0, omega, spectrum, disp, slope, foam
    };
    struct SweGpuState {
        bool ready = false;
        u32 nx = 0, nz = 0;
        u32 prev_substeps = 1;
        bool need_reset = true;
        bool has_origin = false;   // grid origin / cell size the GPU state was simulated at
        f32 origin_x = 0.0f, origin_z = 0.0f, cell = 0.0f;
        std::array<rhi::BufferHandle, 3> sim_ring{}; // per-frame-in-flight copies of buffers[kSwBindSim]
        std::array<rhi::ShaderHandle, 11> shaders{};
        std::array<rhi::PipelineHandle, 11> pipes{};
        std::array<rhi::BufferHandle, 18> buffers{}; // bindings 0..17
        std::array<rhi::TextureHandle, 3> textures{}; // bindings 18=bathy, 19=surface, 20=aux
    };
    std::unique_ptr<physics::OceanSimulation> ocean_cpu_sim_;
    OceanGpuState ocean_gpu_{};
    SweGpuState swe_gpu_{};
    struct ClothGpuState {
        bool ready = false;
        bool pipes_ready = false;
        bool frame_pending = false;
        MeshId mesh{};
        u32 nodes = 0;
        ClothGpuTopology topo{};
        ClothGpuPlan plan{};
        std::array<rhi::ShaderHandle, kClothKernelCount> shaders{};
        std::array<rhi::PipelineHandle, kClothKernelCount> pipes{};
        std::array<rhi::BufferHandle, 3> sim_ring{};
        std::array<rhi::BufferHandle, kClothBindingCount> buffers{}; // 1..15, 17 (16 = mesh vertex buffer)
    };
    ClothGpuState cloth_gpu_{};
    bool ensure_cloth_gpu_pipelines();
    void dispatch_cloth_gpu(rhi::CommandList* cmd, usize frame_slot);
    void destroy_cloth_gpu_buffers();

    struct ExplosionGpuState {
        bool ready = false;
        bool pipes_ready = false;
        bool frame_active = false;
        bool need_clear = true;
        u32 resolution = 0;
        u32 cur_vel_slot = 0;
        u32 cur_state_slot = 0;
        u32 cur_press_slot = 0;
        u32 frame_idx = 0;
        physics::ExplosionFramePlan plan{};
        ExplosionLookSettings look{};
        std::array<physics::ExplosionVisual, 4> shocks{};
        u32 shock_count = 0;
        std::array<rhi::ShaderHandle, 10> shaders{};  // 8 compute + vol VS + vol FS
        std::array<rhi::PipelineHandle, 8> cpipes{};  // Init, Inject, Advect, Vort, Div, Press, Proj, Combust
        rhi::PipelineHandle volume_pipe{};
        std::array<rhi::TextureHandle, 2> vel{};      // 3D RGBA16F
        std::array<rhi::TextureHandle, 2> state{};    // 3D RGBA16F
        std::array<rhi::TextureHandle, 2> press{};    // 3D R32F
        rhi::TextureHandle divergence{};              // 3D R32F
        std::array<rhi::BufferHandle, 3> sim_ring{};
        std::array<rhi::BufferHandle, 3> src_ring{};
        std::array<rhi::BufferHandle, 3> vol_ring{};
        std::array<rhi::BufferHandle, 3> vol_sec_ring{};
        // AAA Infinite-Res 128^3 Worley/Perlin Cauliflower Volume + Continuous 3D Fire + GPU Velocity-Stretched Particles
        bool aaa_ready = false;
        bool aaa_active = false;
        rhi::TextureHandle noise_3d{}; // 128^3 RGBA8_Unorm tileable Worley+Perlin 3D LUT
        rhi::TextureHandle half_vol_tex{}; // 0.5x RGBA16F premultiplied HDR volume for bilateral upsample!
        rhi::Extent half_vol_extent{};
        rhi::ShaderHandle aaa_vol_fs{};
        rhi::ShaderHandle aaa_vol_half_fs{};
        rhi::ShaderHandle upsample_fs{};
        rhi::ShaderHandle part_vs{};
        rhi::ShaderHandle part_fs{};
        rhi::PipelineHandle aaa_vol_pipe{};
        rhi::PipelineHandle aaa_vol_half_pipe{};
        rhi::PipelineHandle upsample_pipe{};
        rhi::PipelineHandle part_pipe{};
        std::array<rhi::BufferHandle, 3> aaa_ring{};
        std::array<rhi::BufferHandle, 3> aaa_sec_ring{};
        std::array<rhi::BufferHandle, 3> part_ring{};
        std::array<AaaExplosionInstance, 6> aaa_exps{};
        u32 aaa_exp_count = 0;
        std::array<VolumetricFireEmitter, 8> aaa_fires{};
        u32 aaa_fire_count = 0;
        std::vector<ExplosionParticleGpu> aaa_parts{};
        u32 aaa_frame_idx = 0;
        // Hollywood Pyro Fireball & Pyroclastic Smoke Sprite Engine (0.15ms Full-Res, rock-strike-v25 inspired!)
        bool pyro_ready = false;
        bool pyro_active = false;
        rhi::TextureHandle pyro_noise_2d{}; // 256x256 RGBA8 tileable 4-ch 5-octave smooth FBM
        rhi::ShaderHandle pyro_vs{};
        rhi::ShaderHandle pyro_fs{};
        rhi::PipelineHandle pyro_pipe{};
        std::array<rhi::BufferHandle, 3> pyro_ring{};
        std::array<rhi::BufferHandle, 3> pyro_sec_ring{};
        std::vector<PyroSpriteGpu> pyro_sprites{};
    };
    ExplosionGpuState exp_gpu_{};
    bool ensure_explosion_gpu(u32 resolution);
    bool ensure_aaa_explosion_gpu();
    bool ensure_pyro_gpu();
    void ensure_explosion_half_target(rhi::Extent full_ext);
    void destroy_explosion_gpu();
    void dispatch_explosion_gpu(rhi::CommandList* cmd, usize frame_slot);
    void render_explosion_volume(rhi::CommandList* cmd, usize frame_slot, rhi::TextureHandle color_target,
                                 rhi::TextureHandle depth_target, const Camera& cam, const WorldSettings& settings,
                                 rhi::Extent vp_ext, bool secondary_view);
    rhi::BufferHandle ocean_render_ubo_{};
    rhi::BufferHandle coastal_render_ubo_{};
    // Water render uniforms are rewritten by memcpy every frame while up to 2 frames are in flight:
    // one copy per frame slot, and the *_ubo_ handles above point at the current slot's copy.
    std::array<rhi::BufferHandle, 3> ocean_render_ring_{};
    std::array<rhi::BufferHandle, 3> coastal_render_ring_{};
    void select_water_ubo_slot();
    rhi::TextureHandle dummy_ocean_arr_{}; // 1x1x3 RGBA16F storage+sampled fallback for bindings 36-38
    rhi::TextureHandle dummy_ocean_rg_{};  // 1x1x3 RG16F
    rhi::TextureHandle dummy_ocean_r_{};   // 1x1x3 R32F
    rhi::TextureHandle dummy_swe_surf_{};  // 1x1 RGBA32F fallback for binding 40
    rhi::TextureHandle dummy_swe_aux_{};   // 1x1 RGBA16F fallback for binding 41
    rhi::TextureHandle dummy_swe_bathy_{}; // 1x1 R32F fallback for binding 42
    rhi::TextureHandle dummy_foam_atlas_{}; // 1x1 RGBA8 zero fallback for binding 43
    rhi::TextureHandle water_foam_atlas_{}; // seamless photographic sea foam atlas (binding 43)
    f64 last_water_time_ = 0.0;
    bool has_water_time_ = false;
    f32 lens_wetness_ = 0.0f;
    f32 lens_splash_ = 0.0f;
    f32 lens_drip_time_ = 0.0f;
    f32 lens_prev_time_ = -1.0f;
    bool lens_prev_submerged_ = false;
    mutable f64 ocean_buoyancy_time_ = 0.0;
    mutable bool ocean_buoyancy_dirty_ = false;
    void init_water_gpu_dummies();
    void destroy_water_gpu();
    bool ensure_ocean_gpu(const physics::OceanParams& params);
    void dispatch_ocean_gpu(rhi::CommandList* cmd, const WorldSettings& settings, f64 time, f32 dt);
    bool ensure_swe_gpu(const physics::ShallowWaterConfig& cfg);
    void dispatch_swe_gpu(rhi::CommandList* cmd, const WorldSettings& settings, f64 time, f32 dt);
    void append_water_bindings(std::vector<rhi::BindingDesc>& out) const;
    void append_water_resources(std::vector<rhi::ResourceBinding>& out) const;
    WorldRenderStats stats_;
};

} // namespace nova::renderer
