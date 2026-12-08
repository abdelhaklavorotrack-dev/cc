// NextGenRenderer -- implementation. GPU work goes through nova::rhi only (no Vulkan headers, no vk*),
// and nothing here throws or needs exceptions.
#include "nova/renderer/nextgen_renderer.hpp"
#include "nova/renderer/resize_debounce.hpp"
#include "nova/renderer/water.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <vector>

#include "nextgen_renderer_spv.hpp"

namespace nova::renderer {

namespace {

// =====================================================================================================
// NOVA CONTRACT ADAPTER
//
// The renderer below never names a member of BufferDesc, TextureDesc, ShaderDesc, the pipeline descs,
// BlasDesc, RenderPassDesc, Camera, WorldSettings, SceneLight, WorldDrawItem, PbrMaterial, MeshData or
// math::Mat4, and never spells a generated SPIR-V symbol. Every such name lives in this block. The
// engine specification lists those types without their members, so the members used here are the
// renderer's working assumption; if a name differs in the engine, this block is the only edit.
// =====================================================================================================
namespace contract {

constexpr u32 kInvalidIndex = 0xFFFFFFFFu;

// ---- math: column-major Mat4 (m[column][row]), element (row, col)
inline f32 mat_at(const math::Mat4& m, u32 row, u32 col) noexcept { return m.m[col][row]; }

// ---- ids: 1-based sequential indices matching WorldRenderer (0 is invalid)
inline MeshId make_mesh_id(u32 index) noexcept { return index == kInvalidIndex ? MeshId{0u} : MeshId{index + 1u}; }
inline u32 mesh_index(MeshId id) noexcept { return id.id == 0u ? kInvalidIndex : (id.id - 1u); }
inline MaterialId make_material_id(u32 index) noexcept {
    return index == kInvalidIndex ? MaterialId{0u} : MaterialId{index + 1u};
}
inline u32 material_index(MaterialId id) noexcept { return id.id == 0u ? kInvalidIndex : (id.id - 1u); }

// ---- mesh
inline std::span<const Vertex> mesh_vertices(const MeshData& mesh) noexcept { return mesh.vertices; }
inline std::span<const u32> mesh_indices(const MeshData& mesh) noexcept { return mesh.indices; }

// ---- generated SPIR-V (nova_add_shader multi-entry module with -fvk-use-entrypoint-name)
inline std::span<const u32> spv_trace() noexcept { return std::span<const u32>{nextgen_renderer_spv}; }
inline std::span<const u32> spv_temporal() noexcept { return std::span<const u32>{nextgen_renderer_spv}; }
inline std::span<const u32> spv_atrous() noexcept { return std::span<const u32>{nextgen_renderer_spv}; }
inline std::span<const u32> spv_present_vs() noexcept { return std::span<const u32>{nextgen_renderer_spv}; }
inline std::span<const u32> spv_present_fs() noexcept { return std::span<const u32>{nextgen_renderer_spv}; }

// ---- rhi resources
enum class BufferKind {
    Uniform,   // rewritten every frame, bound as UniformBuffer
    Storage,   // rewritten every frame, bound as StorageBuffer
    Geometry,  // written once; BLAS build input and read in shaders through its device address
};

inline rhi::BufferHandle create_buffer(rhi::Device& device, usize size, BufferKind kind, const char* /*name*/) {
    rhi::BufferDesc desc{};
    desc.size = size;
    desc.device_local = false;
    switch (kind) {
        case BufferKind::Uniform:
            desc.usage = rhi::BufferUsage::Uniform;
            break;
        case BufferKind::Storage:
        case BufferKind::Geometry:
            desc.usage = rhi::BufferUsage::Storage;
            break;
    }
    return device.create_buffer(desc);
}

// Compute-written render target; `sampled` adds the usage the present pass needs.
inline rhi::TextureHandle create_target(rhi::Device& device, rhi::Extent extent, rhi::Format format, bool sampled,
                                        const char* /*name*/) {
    rhi::TextureDesc desc{};
    desc.width = extent.width;
    desc.height = extent.height;
    desc.format = format;
    desc.render_target = false;
    desc.sampled = sampled;
    desc.storage = true;
    desc.transfer_src = sampled;
    return device.create_texture(desc);
}

enum class Stage { Compute, Vertex, Fragment };

// NOVA's nova_add_shader compiles with -fvk-use-entrypoint-name, preserving Slang entry point names.
inline rhi::ShaderHandle create_shader(rhi::Device& device, Stage stage, std::span<const u32> spirv,
                                       const char* entry_point = "main") {
    rhi::ShaderDesc desc{};
    desc.stage = stage == Stage::Compute  ? rhi::ShaderStage::Compute
                 : stage == Stage::Vertex ? rhi::ShaderStage::Vertex
                                          : rhi::ShaderStage::Fragment;
    desc.spirv = spirv;
    desc.entry_point = entry_point;
    return device.create_shader(desc);
}

inline rhi::PipelineHandle create_compute_pipeline(rhi::Device& device, rhi::ShaderHandle shader,
                                                   std::span<const rhi::BindingDesc> bindings, u32 push_size,
                                                   bool use_bindless = false) {
    rhi::ComputePipelineDesc desc{};
    desc.compute_shader = shader;
    desc.bindings.assign(bindings.begin(), bindings.end());
    desc.push_constant_size = push_size;
    desc.use_bindless_textures = use_bindless;
    return device.create_compute_pipeline(desc);
}

// Fullscreen-triangle pipeline targeting the swapchain: no vertex input, no depth, no culling.
inline rhi::PipelineHandle create_present_pipeline(rhi::Device& device, rhi::ShaderHandle vs, rhi::ShaderHandle fs,
                                                   std::span<const rhi::BindingDesc> bindings, u32 push_size) {
    rhi::GraphicsPipelineDesc desc{};
    desc.vertex_shader = vs;
    desc.fragment_shader = fs;
    desc.bindings.assign(bindings.begin(), bindings.end());
    desc.push_constant_size = push_size;
    desc.cull = rhi::CullMode::None;
    desc.depth_test = false;
    desc.depth_write = false;
    desc.vertex_stride = 0;
    desc.color_format = rhi::Format::BackBuffer;
    desc.depth_format = rhi::Format::Undefined;
    return device.create_graphics_pipeline(desc);
}

// The BLAS is expected to be built by create_blas (CommandList::rebuild_blas exists for later rebuilds).
inline rhi::BlasHandle create_blas(rhi::Device& device, rhi::BufferHandle vertices, u32 vertex_count,
                                   rhi::BufferHandle indices, u32 index_count) {
    rhi::BlasDesc desc{};
    desc.vertices = vertices;
    desc.vertex_count = vertex_count;
    desc.vertex_stride = static_cast<u32>(sizeof(Vertex));
    desc.indices = indices;
    desc.index_count = index_count;
    return device.create_blas(desc);
}

// Backbuffer pass with no depth attachment.
inline void begin_backbuffer_pass(rhi::CommandList& cmd) {
    rhi::RenderPassDesc desc{};
    desc.back_buffer = true;
    desc.default_depth = false;
    desc.load_color = false;
    desc.load_depth = false;
    cmd.begin_render_pass(desc);
}

// ---- scene inputs
struct CameraBasis {
    f32 position[3];
    f32 right[3];    // unit right * tan(fov_x / 2)
    f32 up[3];       // unit up * tan(fov_y / 2)
    f32 forward[3];  // unit forward
    f32 z_near;
    f32 z_far;
};

// Built from NOVA Camera::view() and fov_y + aspect ratio. Camera looks down -Z in view space (right-handed).
inline CameraBasis camera_basis(const Camera& camera, rhi::Extent extent) noexcept {
    const math::Mat4 v = camera.view();
    const f32 aspect = extent.height > 0u ? static_cast<f32>(extent.width) / static_cast<f32>(extent.height) : 1.0f;
    const f32 tan_y = std::tan(camera.fov_y * 0.5f);
    const f32 tan_x = tan_y * aspect;
    CameraBasis b{};
    b.position[0] = camera.position.x;
    b.position[1] = camera.position.y;
    b.position[2] = camera.position.z;
    for (u32 i = 0; i < 3; ++i) {
        b.right[i] = mat_at(v, 0, i) * tan_x;
        b.up[i] = mat_at(v, 1, i) * tan_y;
        b.forward[i] = -mat_at(v, 2, i);
    }
    b.z_near = std::max(camera.z_near, 1.0e-3f);
    b.z_far = std::max(camera.z_far, b.z_near + 1.0f);
    return b;
}

// The exact authoring parameters; they reach the BSDF unchanged.
struct MaterialInput {
    f32 base_color[3];
    f32 metallic;
    f32 roughness;
    f32 ior;
    f32 transmission;
    f32 coat;
    f32 normal_scale;
    f32 emission[3];  // emitted radiance
    u32 tex_albedo;
    u32 tex_normal;
    u32 tex_mr;
    u32 tex_emissive;
    f32 alpha_cutoff = 0.0f;   // > 0 enables alpha testing (glTF MASK), same rule as WorldRenderer
    f32 alpha_factor = 1.0f;   // base_color_factor.w
    f32 coat_roughness = 0.0f; // clearcoat_roughness
    u32 tex_alpha = 0u;        // bindless index read for the alpha test (kept in clay mode)
    f32 volume_sigma[3] = {0.0f, 0.0f, 0.0f}; // Beer-Lambert sigma_a (1/m), KHR_materials_volume
    bool thin_walled = false;                 // sheet: transmission goes straight through, no inside
};

inline MaterialInput material_input(const PbrMaterial& m, const rhi::Device* dev = nullptr) noexcept {
    MaterialInput o{};
    o.base_color[0] = m.base_color_factor.x;
    o.base_color[1] = m.base_color_factor.y;
    o.base_color[2] = m.base_color_factor.z;
    o.metallic = m.metallic;
    o.roughness = m.roughness;
    o.ior = m.ior;
    o.transmission = m.transmission_factor;
    if (o.transmission <= 0.01f && m.alpha_blend && m.base_color_factor.w < 0.95f) {
        o.transmission = std::clamp(1.0f - m.base_color_factor.w, 0.25f, 0.96f);
    }
    o.coat = m.clearcoat_factor;
    o.coat_roughness = m.clearcoat_roughness;
    o.alpha_cutoff = m.alpha_cutoff > 0.0f ? m.alpha_cutoff : 0.0f;
    o.alpha_factor = m.base_color_factor.w;
    const math::Vec3 sa = volume_absorption(m);
    o.volume_sigma[0] = sa.x;
    o.volume_sigma[1] = sa.y;
    o.volume_sigma[2] = sa.z;
    o.thin_walled = m.thin_walled;
    o.normal_scale = m.normal_scale;
    o.emission[0] = m.emissive_factor.x;
    o.emission[1] = m.emissive_factor.y;
    o.emission[2] = m.emissive_factor.z;
    if (dev != nullptr && dev->info().bindless_textures) {
        o.tex_albedo = dev->bindless_texture_index(m.base_color);
        o.tex_normal = dev->bindless_texture_index(m.normal);
        o.tex_mr = dev->bindless_texture_index(m.metallic_roughness);
        o.tex_emissive = dev->bindless_texture_index(m.emissive);
        o.tex_alpha = o.tex_albedo;
    }
    return o;
}

struct ItemInput {
    u32 mesh;
    u32 material;
    f32 rows[12];  // 3x4 row-major object -> world, the layout TlasInstance::transform expects
    f32 uv_xform[4]; // tile_u, tile_v, off_u, off_v
    f32 uv_rotation; // radians, around the UV centre (0.5, 0.5) before tiling, as WorldRenderer does
    bool selected;
};

inline ItemInput item_input(const WorldDrawItem& item) noexcept {
    ItemInput o{};
    o.mesh = mesh_index(item.mesh);
    o.material = material_index(item.material);
    for (u32 r = 0; r < 3; ++r) {
        for (u32 c = 0; c < 4; ++c) {
            o.rows[r * 4u + c] = mat_at(item.transform, r, c);
        }
    }
    o.uv_xform[0] = item.uv_tile.x;
    o.uv_xform[1] = item.uv_tile.y;
    o.uv_xform[2] = item.uv_offset.x;
    o.uv_xform[3] = item.uv_offset.y;
    o.uv_rotation = math::radians(item.uv_rotation_deg);
    o.selected = item.selected;
    return o;
}

enum class LightKind { Point, Spot, Rect };

struct LightInput {
    LightKind kind;
    f32 position[3];
    f32 direction[3];  // spot: emission axis, rect: the side it emits towards
    f32 intensity[3];  // NOVA pi-free colour * intensity (rect: radiance)
    f32 range;         // smooth cutoff radius (m) for Point/Spot, <= 0 = infinite
    f32 inner_cone;    // radians
    f32 outer_cone;    // radians
    f32 width;
    f32 height;
};

inline usize light_count(const WorldSettings& settings) noexcept { return settings.lights.size(); }

inline LightInput light_input(const WorldSettings& settings, usize index) noexcept {
    const SceneLight& l = settings.lights[index];
    LightInput o{};
    o.kind = l.type == LightType::Rect ? LightKind::Rect : (l.type == LightType::Spot ? LightKind::Spot : LightKind::Point);
    o.position[0] = l.position.x;
    o.position[1] = l.position.y;
    o.position[2] = l.position.z;
    o.direction[0] = l.direction.x;
    o.direction[1] = l.direction.y;
    o.direction[2] = l.direction.z;
    o.intensity[0] = l.color.x * l.intensity;
    o.intensity[1] = l.color.y * l.intensity;
    o.intensity[2] = l.color.z * l.intensity;
    o.range = (o.kind == LightKind::Rect) ? 0.0f : l.range;
    o.inner_cone = math::radians(l.inner_angle_deg);
    o.outer_cone = math::radians(l.outer_angle_deg);
    // NOVA SceneLight stores half-width in `radius` and half-height in `height` for Rect lights.
    o.width = 2.0f * l.radius;
    o.height = 2.0f * l.height;
    return o;
}

struct FrameInput {
    f32 sun_direction[3];    // towards the sun
    f32 sun_irradiance[3];   // NOVA pi-free colour * intensity
    f32 sun_angular_radius;  // radians, <= 0 selects the physical 0.2666 degrees
    f32 sky_zenith[3];       // radiance
    f32 sky_horizon[3];
    f32 sky_ground[3];
    f32 exposure;
    bool reference;          // !pt_denoise
    u32 spp;
    u32 max_bounces;         // indirect bounces, real-time mode only
};

inline FrameInput frame_input(const WorldSettings& s) noexcept {
    FrameInput o{};
    o.sun_direction[0] = s.sun_direction.x;
    o.sun_direction[1] = s.sun_direction.y;
    o.sun_direction[2] = s.sun_direction.z;
    o.sun_irradiance[0] = s.sun_color.x * s.sun_intensity;
    o.sun_irradiance[1] = s.sun_color.y * s.sun_intensity;
    o.sun_irradiance[2] = s.sun_color.z * s.sun_intensity;
    o.sun_angular_radius = s.sun_angular_radius;
    o.sky_zenith[0] = s.sky_zenith.x * s.sky_gain;
    o.sky_zenith[1] = s.sky_zenith.y * s.sky_gain;
    o.sky_zenith[2] = s.sky_zenith.z * s.sky_gain;
    o.sky_horizon[0] = s.sky_horizon.x * s.sky_gain;
    o.sky_horizon[1] = s.sky_horizon.y * s.sky_gain;
    o.sky_horizon[2] = s.sky_horizon.z * s.sky_gain;
    o.sky_ground[0] = s.ground_color.x * s.sky_gain;
    o.sky_ground[1] = s.ground_color.y * s.sky_gain;
    o.sky_ground[2] = s.ground_color.z * s.sky_gain;
    o.exposure = s.exposure;
    o.reference = !s.pt_denoise;
    o.spp = s.pt_samples_per_frame;
    o.max_bounces = s.pt_max_bounces;
    return o;
}

}  // namespace contract

// =====================================================================================================
// GPU structs -- byte-for-byte mirrors of the structs in shaders/nextgen_renderer.slang
// =====================================================================================================
struct FrameGpu {
    f32 cam_pos[4];
    f32 cam_right[4];
    f32 cam_up[4];
    f32 cam_fwd[4];
    f32 prev_cam_pos[4];
    f32 prev_cam_right[4];
    f32 prev_cam_up[4];
    f32 prev_cam_fwd[4];
    f32 sun_dir[4];       // xyz towards the sun, w = 1 - cos(theta_max)
    f32 sun_radiance[4];  // rgb disc radiance, w = sin^2(theta_max)
    f32 sky_zenith[4];
    f32 sky_horizon[4];
    f32 sky_ground[4];
    f32 params[4];        // x firefly clamp, y regularisation roughness, z hdri intensity, w hdri rotation rad
    u32 dims[4];          // width, height, rng sample base, accumulated samples
    u32 counts[4];        // light count, flags, spp, max path segments
    u32 env_ids[4];       // x hdri, y cloud_vol_lut, z cloud_detail_lut, w flags (bit0 = NOVA procedural mat tags)
    f32 rr_params[4];     // xy Halton sub-pixel sample offset [-0.5, +0.5], z z_near, w z_far
    f32 grade_a[4];       // x temperature [-1..1], y tint [-1..1], z contrast [0.7..1.4], w shadow_lift [0..1]
    f32 grade_b[4];       // x auto_exposure [0..1], y lumina_living [0..1], z saturation [0.5..1.6], w vignette [0..1]
    f32 atmo_params[4];   // x air (Rayleigh), y dust (Mie), z ozone, w cloud_coverage [0..1]
    f32 cloud_params[4];  // x size, y spread, z altitude (km), w density
    f32 water_params[4];  // x wave_height (m), y wavelength (m), z choppiness, w time_sec
    f32 water_optics[4];  // rgb dissolved absorption (1/m), w wind_angle_rad
    f32 water_scatter[4]; // rgb turbidity / scattering (1/m), w foam [0..1]
    f32 focus_pos_rad[4];    // xyz focus world origin, w radius (m, <= 0 disables Smart Volume PT)
    f32 focus_dir_cfg[4];    // xyz unit focus cone axis, w cos(half_angle) (<= -0.99 = full 360 sphere)
    f32 underwater_params[4]; // x near_or_submerged (0/1), y water_level_y (m), z cam_depth (m), w water_active (0/1)
    f32 underwater_lens[4];   // x wetness (0..1), y splash (0..1), z drip_time (s), w submerged_now (0/1)
};
static_assert(sizeof(FrameGpu) == 464);
static_assert(offsetof(FrameGpu, prev_cam_pos) == 64);
static_assert(offsetof(FrameGpu, sun_dir) == 128);
static_assert(offsetof(FrameGpu, sun_radiance) == 144);
static_assert(offsetof(FrameGpu, sky_zenith) == 160);
static_assert(offsetof(FrameGpu, params) == 208);
static_assert(offsetof(FrameGpu, dims) == 224);
static_assert(offsetof(FrameGpu, counts) == 240);
static_assert(offsetof(FrameGpu, env_ids) == 256);
static_assert(offsetof(FrameGpu, rr_params) == 272);
static_assert(offsetof(FrameGpu, grade_a) == 288);
static_assert(offsetof(FrameGpu, grade_b) == 304);
static_assert(offsetof(FrameGpu, atmo_params) == 320);
static_assert(offsetof(FrameGpu, water_scatter) == 384);
static_assert(offsetof(FrameGpu, focus_pos_rad) == 400);
static_assert(offsetof(FrameGpu, focus_dir_cfg) == 416);
static_assert(offsetof(FrameGpu, underwater_params) == 432);
static_assert(offsetof(FrameGpu, underwater_lens) == 448);

struct InstanceGpu {
    u64 vertices;
    u64 indices;
    f32 world[12];  // rows r0, r1, r2
    f32 prev[12];
    u32 material;
    u32 flags;
    f32 uv_rotation; // radians
    u32 pad1;
    f32 uv_xform[4]; // x tile_u, y tile_v, z off_u, w off_v
};
static_assert(sizeof(InstanceGpu) == 144);
static_assert(offsetof(InstanceGpu, indices) == 8);
static_assert(offsetof(InstanceGpu, world) == 16);
static_assert(offsetof(InstanceGpu, prev) == 64);
static_assert(offsetof(InstanceGpu, material) == 112);
static_assert(offsetof(InstanceGpu, flags) == 116);
static_assert(offsetof(InstanceGpu, uv_xform) == 128);

struct MaterialGpu {
    f32 base_color_metallic[4];
    f32 emission_roughness[4];
    f32 ior_trans_coat[4]; // x ior, y transmission, z coat, w normal_scale
    u32 tex_ids[4];        // x albedo, y normal, z metallic_roughness, w emissive (0 = none)
    f32 alpha_coat[4];     // x alpha cutoff (0 = opaque), y alpha factor, z coat roughness, w alpha texture (u32 bits)
    f32 volume[4];         // rgb Beer-Lambert sigma_a (1/m), w = 1 thin-walled
};
static_assert(sizeof(MaterialGpu) == 96);

struct LightGpu {
    f32 position_type[4];
    f32 emission[4];
    f32 axis_u[4];
    f32 axis_v[4];
};
static_assert(sizeof(LightGpu) == 64);

struct PushGpu {
    f32 exposure;
    u32 flags;
    i32 step;
    f32 dt;
};
static_assert(sizeof(PushGpu) == 16 && sizeof(PushGpu) <= 128 && sizeof(PushGpu) % 16 == 0);

static_assert(sizeof(Vertex) == 64, "the shader reads vertices as 16 floats");
static_assert(offsetof(Vertex, position) == 0 && offsetof(Vertex, normal) == 12 && offsetof(Vertex, color) == 24);
static_assert(sizeof(rhi::TlasInstance::transform) == sizeof(InstanceGpu::world));

// Shader constants (keep in sync with the kNgr* constants in the .slang file).
constexpr u32 kFlagReference = 1u << 0;
constexpr u32 kFlagDielectric = 1u << 1;
constexpr u32 kFlagScene = 1u << 2;
constexpr u32 kFlagFurnace = 1u << 3;
constexpr u32 kFlagNeeOnly = 1u << 4;
constexpr u32 kFlagBsdfOnly = 1u << 5;
constexpr u32 kFlagResetHistory = 1u << 6;
constexpr u32 kFlagDlssRR = 1u << 7;
constexpr u32 kInstTransmissive = 1u << 0;
constexpr u32 kInstSelected = 1u << 1;
constexpr u32 kInstAlphaTest = 1u << 2; // TLAS instance is non-opaque; ray queries run the alpha test on it
// WorldRenderer multiplies emissive_factor by this (world_renderer_internal.hpp / 02_main_pbr.slang).
constexpr f32 kWorldEmissiveScale = 4.0f;
constexpr f32 kLightPoint = 0.0f;
constexpr f32 kLightSpot = 1.0f;
constexpr f32 kLightRect = 2.0f;
constexpr u32 kPushRemodulate = 1u << 0;
constexpr u32 kPushFurnaceView = 1u << 1;
constexpr u32 kPushRaw = 1u << 2;
constexpr u32 kPushTonemapShift = 3u;
constexpr u32 kPushHasSelection = 1u << 5;

constexpr u32 kGroupSize = 8;               // [numthreads(8, 8, 1)]
constexpr u32 kAtrousIterations = 4;        // even, so the result ends in filter[0]
constexpr u32 kMaxInstances = 1u << 24;     // TlasInstance::custom_index is 24 bits
constexpr u32 kMaxLights = 1024;            // O(1) per-pixel ReSTIR DI scales effortlessly to 1024+ lights
constexpr u32 kSharcEntries = 1u << 18;     // 262,144 spatial-hash radiance cache cells x 32 B = 8 MB VRAM
constexpr usize kSharcBytes = static_cast<usize>(kSharcEntries) * 32u;
constexpr u32 kMaxSpp = 256;
constexpr u32 kMaxAccumulated = 0xFFFF0000u;
constexpr f32 kPi = 3.14159265358979323846f;
constexpr f32 kPhysicalSunRadius = 0.004654f;   // radians
constexpr f32 kFireflyDisplayLimit = 16.0f;     // real-time clamp, in multiples of display white
constexpr f32 kRegularisationRoughness = 0.35f;

// Binding numbers of nextgen_renderer.slang.
constexpr u32 kBindFrame = 0;
constexpr u32 kBindTlas = 1;
constexpr u32 kBindInstances = 2;
constexpr u32 kBindMaterials = 3;
constexpr u32 kBindLights = 4;
constexpr u32 kBindAccum = 5;
constexpr u32 kBindNoisy = 6;
constexpr u32 kBindGuide = 7;
constexpr u32 kBindMotion = 8;
constexpr u32 kBindAlbedo = 9;
constexpr u32 kBindGuidePrev = 10;
constexpr u32 kBindHistColorPrev = 11;
constexpr u32 kBindHistMomentsPrev = 12;
constexpr u32 kBindHistColorOut = 13;
constexpr u32 kBindHistMomentsOut = 14;
constexpr u32 kBindFilterIn = 15;
constexpr u32 kBindFilterOut = 16;
constexpr u32 kBindPresentColor = 17;
constexpr u32 kBindPresentAlbedo = 18;
constexpr u32 kBindRrDepth = 19;
constexpr u32 kBindRrMv = 20;
constexpr u32 kBindRrNormals = 21;
constexpr u32 kBindRrDiffuse = 22;
constexpr u32 kBindRrSpecular = 23;
constexpr u32 kBindAeRw = 24;
constexpr u32 kBindAeRead = 25;
constexpr u32 kBindSharc = 26;
constexpr u32 kBindRestirPrev = 27;
constexpr u32 kBindRestirAuxPrev = 28;
constexpr u32 kBindRestirOut = 29;
constexpr u32 kBindRestirAuxOut = 30;

using BT = rhi::BindingType;
constexpr rhi::BindingDesc kTraceBindings[] = {
    {kBindFrame, BT::UniformBuffer},     {kBindTlas, BT::AccelerationStructure}, {kBindInstances, BT::StorageBuffer},
    {kBindMaterials, BT::StorageBuffer}, {kBindLights, BT::StorageBuffer},       {kBindAccum, BT::StorageImage},
    {kBindNoisy, BT::StorageImage},      {kBindGuide, BT::StorageImage},         {kBindMotion, BT::StorageImage},
    {kBindAlbedo, BT::StorageImage},     {kBindGuidePrev, BT::StorageImage},     {kBindRrDepth, BT::StorageImage},
    {kBindRrMv, BT::StorageImage},       {kBindRrNormals, BT::StorageImage},     {kBindRrDiffuse, BT::StorageImage},
    {kBindRrSpecular, BT::StorageImage}, {kBindSharc, BT::StorageBuffer},        {kBindRestirPrev, BT::StorageImage},
    {kBindRestirAuxPrev, BT::StorageImage}, {kBindRestirOut, BT::StorageImage},  {kBindRestirAuxOut, BT::StorageImage},
};
constexpr rhi::BindingDesc kTemporalBindings[] = {
    {kBindFrame, BT::UniformBuffer},        {kBindNoisy, BT::StorageImage},          {kBindGuide, BT::StorageImage},
    {kBindMotion, BT::StorageImage},        {kBindGuidePrev, BT::StorageImage},      {kBindHistColorPrev, BT::StorageImage},
    {kBindHistMomentsPrev, BT::StorageImage}, {kBindHistColorOut, BT::StorageImage}, {kBindHistMomentsOut, BT::StorageImage},
    {kBindFilterOut, BT::StorageImage},
};
constexpr rhi::BindingDesc kAtrousBindings[] = {
    {kBindFrame, BT::UniformBuffer},
    {kBindGuide, BT::StorageImage},
    {kBindFilterIn, BT::StorageImage},
    {kBindFilterOut, BT::StorageImage},
};
constexpr rhi::BindingDesc kAeBindings[] = {
    {kBindFrame, BT::UniformBuffer},
    {kBindPresentColor, BT::SampledTexture},
    {kBindPresentAlbedo, BT::SampledTexture},
    {kBindAeRw, BT::StorageImage},
};
constexpr rhi::BindingDesc kPresentBindings[] = {
    {kBindFrame, BT::UniformBuffer},
    {kBindPresentColor, BT::SampledTexture},
    {kBindPresentAlbedo, BT::SampledTexture},
    {kBindAeRead, BT::SampledTexture},
};

// ---- small math helpers on plain float triples
inline f32 dot3(const f32* a, const f32* b) noexcept { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

inline void cross3(const f32* a, const f32* b, f32* out) noexcept {
    const f32 x = a[1] * b[2] - a[2] * b[1];
    const f32 y = a[2] * b[0] - a[0] * b[2];
    const f32 z = a[0] * b[1] - a[1] * b[0];
    out[0] = x;
    out[1] = y;
    out[2] = z;
}

// Normalises in place; returns false (and leaves v untouched) for zero or non-finite input.
inline bool normalize3(f32* v) noexcept {
    const f32 l2 = dot3(v, v);
    if (!(l2 > 1.0e-30f) || !std::isfinite(l2)) {
        return false;
    }
    const f32 inv = 1.0f / std::sqrt(l2);
    v[0] *= inv;
    v[1] *= inv;
    v[2] *= inv;
    return true;
}

inline f32 clamp01(f32 v) noexcept { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

inline f32 finite_or(f32 v, f32 fallback) noexcept { return std::isfinite(v) ? v : fallback; }

inline f32 halton(u32 index, u32 base) noexcept {
    f32 f = 1.0f;
    f32 r = 0.0f;
    while (index > 0u) {
        f /= static_cast<f32>(base);
        r += f * static_cast<f32>(index % base);
        index /= base;
    }
    return r;
}

// Change detector for the reference accumulation (not a cryptographic hash).
inline u64 hash_bytes(u64 h, const void* data, usize size) noexcept {
    const u8* p = static_cast<const u8*>(data);
    usize i = 0;
    for (; i + 8 <= size; i += 8) {
        u64 w = 0;
        std::memcpy(&w, p + i, 8);
        h = (h ^ w) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 32;
    }
    u64 tail = 0;
    if (i < size) {
        std::memcpy(&tail, p + i, size - i);
    }
    h = (h ^ tail ^ (static_cast<u64>(size) << 56)) * 0x9E3779B97F4A7C15ull;
    h ^= h >> 32;
    return h;
}

inline MaterialGpu to_gpu(const contract::MaterialInput& m) noexcept {
    MaterialGpu g{};
    g.base_color_metallic[0] = finite_or(m.base_color[0], 0.0f);
    g.base_color_metallic[1] = finite_or(m.base_color[1], 0.0f);
    g.base_color_metallic[2] = finite_or(m.base_color[2], 0.0f);
    g.base_color_metallic[3] = finite_or(m.metallic, 0.0f);
    g.emission_roughness[0] = finite_or(m.emission[0], 0.0f);
    g.emission_roughness[1] = finite_or(m.emission[1], 0.0f);
    g.emission_roughness[2] = finite_or(m.emission[2], 0.0f);
    g.emission_roughness[3] = finite_or(m.roughness, 0.5f);
    g.ior_trans_coat[0] = finite_or(m.ior, 1.5f);
    g.ior_trans_coat[1] = finite_or(m.transmission, 0.0f);
    g.ior_trans_coat[2] = finite_or(m.coat, 0.0f);
    g.ior_trans_coat[3] = finite_or(m.normal_scale, 1.0f);
    g.tex_ids[0] = m.tex_albedo;
    g.tex_ids[1] = m.tex_normal;
    g.tex_ids[2] = m.tex_mr;
    g.tex_ids[3] = m.tex_emissive;
    g.alpha_coat[0] = std::max(finite_or(m.alpha_cutoff, 0.0f), 0.0f);
    g.alpha_coat[1] = finite_or(m.alpha_factor, 1.0f);
    g.alpha_coat[2] = clamp01(finite_or(m.coat_roughness, 0.0f));
    std::memcpy(&g.alpha_coat[3], &m.tex_alpha, sizeof(u32));
    for (u32 i = 0; i < 3; ++i) {
        g.volume[i] = std::max(finite_or(m.volume_sigma[i], 0.0f), 0.0f);
    }
    g.volume[3] = m.thin_walled ? 1.0f : 0.0f;
    return g;
}

inline bool is_alpha_tested(const MaterialGpu& m) noexcept { return m.alpha_coat[0] > 0.0f; }

// Same expression as NgrShading::trans_fraction in the shader.
inline bool is_transmissive(const MaterialGpu& m) noexcept {
    return (1.0f - clamp01(m.base_color_metallic[3])) * clamp01(m.ior_trans_coat[1]) > 0.0f;
}

// Converts one light to physical units. Returns false for lights that cannot emit.
inline bool to_gpu(const contract::LightInput& in, LightGpu& out) noexcept {
    out = LightGpu{};
    for (u32 i = 0; i < 3; ++i) {
        if (!std::isfinite(in.position[i]) || !std::isfinite(in.intensity[i]) || in.intensity[i] < 0.0f) {
            return false;
        }
        out.position_type[i] = in.position[i];
    }
    if (!(in.intensity[0] + in.intensity[1] + in.intensity[2] > 0.0f)) {
        return false;
    }

    f32 axis[3] = {in.direction[0], in.direction[1], in.direction[2]};
    const bool has_axis = normalize3(axis);

    if (in.kind == contract::LightKind::Rect) {
        if (!has_axis || !(in.width > 0.0f) || !(in.height > 0.0f)) {
            return false;
        }
        // U x V must equal the emitting direction.
        const f32 world_up[3] = {0.0f, 1.0f, 0.0f};
        const f32 world_x[3] = {1.0f, 0.0f, 0.0f};
        f32 u[3];
        cross3(std::fabs(axis[1]) < 0.999f ? world_up : world_x, axis, u);
        if (!normalize3(u)) {
            return false;
        }
        f32 v[3];
        cross3(axis, u, v);
        for (u32 i = 0; i < 3; ++i) {
            out.axis_u[i] = u[i] * in.width * 0.5f;
            out.axis_v[i] = v[i] * in.height * 0.5f;
            out.emission[i] = in.intensity[i];  // radiance
        }
        out.position_type[3] = kLightRect;
        return true;
    }

    // Point and spot lights: pi-free intensity -> radiant intensity (W / sr).
    for (u32 i = 0; i < 3; ++i) {
        out.emission[i] = in.intensity[i] * kPi;
    }
    out.emission[3] = (std::isfinite(in.range) && in.range > 0.0f) ? in.range : 0.0f;
    if (in.kind == contract::LightKind::Spot) {
        if (!has_axis) {
            return false;
        }
        const f32 outer = std::clamp(in.outer_cone, 1.0e-3f, 1.5607f);
        const f32 inner = std::clamp(in.inner_cone, 0.0f, outer);
        out.axis_u[0] = axis[0];
        out.axis_u[1] = axis[1];
        out.axis_u[2] = axis[2];
        out.axis_u[3] = std::cos(outer);
        out.axis_v[3] = std::cos(inner);
        out.position_type[3] = kLightSpot;
        return true;
    }
    out.position_type[3] = kLightPoint;
    return true;
}

}  // namespace

// =====================================================================================================
// Impl
// =====================================================================================================
struct NextGenRenderer::Impl {
    explicit Impl(rhi::Device& d) : device(d) {}

    struct Mesh {
        rhi::BufferHandle vertices;
        rhi::BufferHandle indices;
        rhi::BlasHandle blas;
        u64 vertex_address = 0;
        u64 index_address = 0;
    };

    // One buffer per frame in flight, all the same capacity.
    struct Ring {
        std::vector<rhi::BufferHandle> buffers;
        usize capacity = 0;
    };

    struct PrevInstance {
        u32 mesh = 0;
        f32 rows[12] = {};
    };

    rhi::Device& device;
    bool ok = false;
    u32 ring_size = 1;

    rhi::ShaderHandle sh_trace, sh_temporal, sh_atrous, sh_ae, sh_present_vs, sh_present_fs;
    rhi::PipelineHandle pp_trace, pp_temporal, pp_atrous, pp_ae, pp_present;

    std::vector<Mesh> meshes;
    std::vector<MaterialGpu> materials;
    rhi::TlasHandle tlas;
    u32 tlas_capacity = 0;

    Ring frame_ring, instance_ring, material_ring, light_ring;

    rhi::Extent extent{};
    ResizeDebounce resize_debounce; // one target reallocation (and wait_idle) per finished drag, not per frame
    rhi::TextureHandle accum, noisy, motion, albedo;
    rhi::TextureHandle guide[2], hist_color[2], hist_moments[2], filter[2];
    rhi::TextureHandle restir[2], restir_aux[2];
    rhi::BufferHandle sharc_buf;
    rhi::TextureHandle dummy_r32f, dummy_rg16f, dummy_rgba16f, ae_state;
    rhi::Extent rr_extent{};      // DLSS-RR inputs (= traced extent)
    rhi::Extent rr_out_extent{};  // DLSS-RR output (= viewport)
    rhi::TextureHandle rr_depth, rr_mv, rr_normals, rr_diffuse, rr_specular, rr_output;

    // Scratch reused across frames.
    std::vector<rhi::TlasInstance> tlas_instances;
    std::vector<InstanceGpu> instances;
    std::vector<LightGpu> lights;
    std::vector<PrevInstance> prev_instances, cur_instances;
    std::vector<MaterialGpu> world_materials;
    std::vector<WorldRenderer::RtGeometrySlice> world_slices;

    contract::CameraBasis prev_camera{};
    bool has_prev_camera = false;
    u32 history_index = 0;      // which guide / history slot is written this frame
    bool history_valid = false;
    bool was_reference = false;
    bool was_dlss_rr = false;
    bool ae_initialized = false;
    f32 ref_frozen_time = 0.0f;
    u32 rr_frame_index = 0;
    f32 lens_wetness = 0.0f;
    f32 lens_splash = 0.0f;
    f32 lens_drip_time = 0.0f;
    f32 lens_prev_time = -1.0f;
    bool lens_prev_submerged = false;
    bool force_reset = true;
    u64 scene_hash = 0;
    u32 accumulated = 0;
    u32 sample_base = 0;
    NextGenDebug debug{};
    NextGenStats stats{};

    bool init();
    void shutdown();
    bool ensure_targets(rhi::Extent wanted);
    void destroy_targets();
    bool ensure_rr_targets(rhi::Extent in_ext, rhi::Extent out_ext);
    void destroy_rr_targets();
    bool ensure_ring(Ring& ring, usize bytes, contract::BufferKind kind, const char* name);
    void destroy_ring(Ring& ring);
    bool ensure_tlas(u32 instance_count);
    bool render_frame_impl(WorldRenderer* shared_world,
                           const Camera& camera,
                           const WorldSettings& settings,
                           std::span<const WorldDrawItem> items,
                           const OverlayCallback& overlay);
};

bool NextGenRenderer::Impl::init() {
    if (!device.info().ray_tracing) {
        return false;  // inline ray queries are the only tracing path
    }
    ring_size = std::max<u32>(device.frames_in_flight(), 1u);

    sh_trace = contract::create_shader(device, contract::Stage::Compute, contract::spv_trace(), "ngr_trace");
    sh_temporal = contract::create_shader(device, contract::Stage::Compute, contract::spv_temporal(), "ngr_temporal");
    sh_atrous = contract::create_shader(device, contract::Stage::Compute, contract::spv_atrous(), "ngr_atrous");
    sh_ae = contract::create_shader(device, contract::Stage::Compute, contract::spv_trace(), "ngr_ae");
    sh_present_vs = contract::create_shader(device, contract::Stage::Vertex, contract::spv_present_vs(), "ngr_present_vs");
    sh_present_fs = contract::create_shader(device, contract::Stage::Fragment, contract::spv_present_fs(), "ngr_present_fs");
    if (!sh_trace.valid() || !sh_temporal.valid() || !sh_atrous.valid() || !sh_ae.valid() || !sh_present_vs.valid() || !sh_present_fs.valid()) {
        return false;
    }

    pp_trace = contract::create_compute_pipeline(device, sh_trace, kTraceBindings, 0, device.info().bindless_textures);
    pp_temporal = contract::create_compute_pipeline(device, sh_temporal, kTemporalBindings, 0);
    const u32 push_size = static_cast<u32>(sizeof(PushGpu));
    pp_atrous = contract::create_compute_pipeline(device, sh_atrous, kAtrousBindings, push_size);
    pp_ae = contract::create_compute_pipeline(device, sh_ae, kAeBindings, push_size);
    pp_present = contract::create_present_pipeline(device, sh_present_vs, sh_present_fs, kPresentBindings, push_size);
    if (!pp_trace.valid() || !pp_temporal.valid() || !pp_atrous.valid() || !pp_ae.valid() || !pp_present.valid()) {
        return false;
    }

    const rhi::Extent one{1u, 1u};
    dummy_r32f = contract::create_target(device, one, rhi::Format::R32_Float, false, "ngr.dummy.r32f");
    dummy_rg16f = contract::create_target(device, one, rhi::Format::RG16_Float, false, "ngr.dummy.rg16f");
    dummy_rgba16f = contract::create_target(device, one, rhi::Format::RGBA16_Float, false, "ngr.dummy.rgba16f");
    ae_state = contract::create_target(device, one, rhi::Format::RGBA32_Float, true, "ngr.ae");
    if (!dummy_r32f.valid() || !dummy_rg16f.valid() || !dummy_rgba16f.valid() || !ae_state.valid()) {
        return false;
    }

    sharc_buf = contract::create_buffer(device, kSharcBytes, contract::BufferKind::Storage, "ngr.sharc");
    if (!sharc_buf.valid()) {
        return false;
    }
    {
        std::vector<u32> zeros(kSharcBytes / sizeof(u32), 0u);
        device.update_buffer(sharc_buf, zeros.data(), kSharcBytes);
    }

    return ensure_tlas(1) && ensure_ring(frame_ring, sizeof(FrameGpu), contract::BufferKind::Uniform, "ngr.frame") &&
           ensure_ring(instance_ring, sizeof(InstanceGpu), contract::BufferKind::Storage, "ngr.instances") &&
           ensure_ring(material_ring, sizeof(MaterialGpu), contract::BufferKind::Storage, "ngr.materials") &&
           ensure_ring(light_ring, sizeof(LightGpu), contract::BufferKind::Storage, "ngr.lights");
}

void NextGenRenderer::Impl::shutdown() {
    device.wait_idle();
    destroy_targets();
    rhi::TextureHandle* dummies[] = {&dummy_r32f, &dummy_rg16f, &dummy_rgba16f, &ae_state};
    for (rhi::TextureHandle* d : dummies) {
        if (d->valid()) device.destroy(*d);
        *d = {};
    }
    destroy_ring(frame_ring);
    destroy_ring(instance_ring);
    destroy_ring(material_ring);
    destroy_ring(light_ring);
    if (sharc_buf.valid()) {
        device.destroy(sharc_buf);
        sharc_buf = {};
    }
    if (tlas.valid()) {
        device.destroy(tlas);
        tlas = {};
    }
    for (Mesh& m : meshes) {
        if (m.blas.valid()) device.destroy(m.blas);
        if (m.vertices.valid()) device.destroy(m.vertices);
        if (m.indices.valid()) device.destroy(m.indices);
    }
    meshes.clear();
    const rhi::PipelineHandle pipelines[] = {pp_trace, pp_temporal, pp_atrous, pp_ae, pp_present};
    for (rhi::PipelineHandle p : pipelines) {
        if (p.valid()) device.destroy(p);
    }
    const rhi::ShaderHandle shaders[] = {sh_trace, sh_temporal, sh_atrous, sh_ae, sh_present_vs, sh_present_fs};
    for (rhi::ShaderHandle s : shaders) {
        if (s.valid()) device.destroy(s);
    }
    pp_trace = pp_temporal = pp_atrous = pp_ae = pp_present = {};
    sh_trace = sh_temporal = sh_atrous = sh_ae = sh_present_vs = sh_present_fs = {};
    ok = false;
}

void NextGenRenderer::Impl::destroy_rr_targets() {
    rhi::TextureHandle* all[] = {&rr_depth, &rr_mv, &rr_normals, &rr_diffuse, &rr_specular, &rr_output};
    for (rhi::TextureHandle* t : all) {
        if (t->valid()) device.destroy(*t);
        *t = {};
    }
    rr_extent = {};
    rr_out_extent = {};
    was_dlss_rr = false;
}

bool NextGenRenderer::Impl::ensure_rr_targets(rhi::Extent wanted, rhi::Extent out_ext) {
    if (rr_output.valid() && wanted.width == rr_extent.width && wanted.height == rr_extent.height &&
        out_ext.width == rr_out_extent.width && out_ext.height == rr_out_extent.height) {
        return true;
    }
    device.wait_idle();
    destroy_rr_targets();

    using F = rhi::Format;
    rr_depth = contract::create_target(device, wanted, F::R32_Float, true, "ngr.rr.depth");
    rr_mv = contract::create_target(device, wanted, F::RG16_Float, true, "ngr.rr.mv");
    rr_normals = contract::create_target(device, wanted, F::RGBA16_Float, true, "ngr.rr.normals");
    rr_diffuse = contract::create_target(device, wanted, F::RGBA16_Float, true, "ngr.rr.diffuse");
    rr_specular = contract::create_target(device, wanted, F::RGBA16_Float, true, "ngr.rr.specular");
    rr_output = contract::create_target(device, out_ext, F::RGBA16_Float, true, "ngr.rr.output");
    if (!rr_depth.valid() || !rr_mv.valid() || !rr_normals.valid() || !rr_diffuse.valid() || !rr_specular.valid() ||
        !rr_output.valid()) {
        destroy_rr_targets();
        return false;
    }
    rr_extent = wanted;
    rr_out_extent = out_ext;
    was_dlss_rr = false;
    return true;
}

void NextGenRenderer::Impl::destroy_targets() {
    destroy_rr_targets();
    rhi::TextureHandle* all[] = {&accum,          &noisy,          &motion,           &albedo,           &guide[0],  &guide[1],
                                 &hist_color[0],  &hist_color[1],  &hist_moments[0],  &hist_moments[1],  &filter[0], &filter[1],
                                 &restir[0],      &restir[1],      &restir_aux[0],    &restir_aux[1]};
    for (rhi::TextureHandle* t : all) {
        if (t->valid()) device.destroy(*t);
        *t = {};
    }
    extent = {};
}

bool NextGenRenderer::Impl::ensure_targets(rhi::Extent wanted) {
    if (accum.valid() && wanted.width == extent.width && wanted.height == extent.height) {
        return true;
    }
    device.wait_idle();
    destroy_targets();

    using F = rhi::Format;
    accum = contract::create_target(device, wanted, F::RGBA32_Float, true, "ngr.accum");
    noisy = contract::create_target(device, wanted, F::RGBA16_Float, true, "ngr.noisy");
    motion = contract::create_target(device, wanted, F::RGBA16_Float, false, "ngr.motion");
    albedo = contract::create_target(device, wanted, F::RGBA8_Unorm, true, "ngr.albedo");
    bool all_valid = accum.valid() && noisy.valid() && motion.valid() && albedo.valid();
    for (u32 i = 0; i < 2; ++i) {
        guide[i] = contract::create_target(device, wanted, F::RGBA32_Float, false, "ngr.guide");
        hist_color[i] = contract::create_target(device, wanted, F::RGBA16_Float, false, "ngr.history.color");
        hist_moments[i] = contract::create_target(device, wanted, F::RG16_Float, false, "ngr.history.moments");
        filter[i] = contract::create_target(device, wanted, F::RGBA16_Float, true, "ngr.filter");
        restir[i] = contract::create_target(device, wanted, F::RGBA32_Float, false, "ngr.restir");
        restir_aux[i] = contract::create_target(device, wanted, F::RG32_Float, false, "ngr.restir.aux");
        all_valid = all_valid && guide[i].valid() && hist_color[i].valid() && hist_moments[i].valid() && filter[i].valid() &&
                    restir[i].valid() && restir_aux[i].valid();
    }
    if (!all_valid) {
        destroy_targets();
        return false;
    }
    extent = wanted;
    history_valid = false;
    force_reset = true;
    return true;
}

void NextGenRenderer::Impl::destroy_ring(Ring& ring) {
    for (rhi::BufferHandle b : ring.buffers) {
        if (b.valid()) device.destroy(b);
    }
    ring.buffers.clear();
    ring.capacity = 0;
}

// Grows geometrically; a ring is only ever replaced while the device is idle.
bool NextGenRenderer::Impl::ensure_ring(Ring& ring, usize bytes, contract::BufferKind kind, const char* name) {
    if (!ring.buffers.empty() && ring.capacity >= bytes) {
        return true;
    }
    const usize capacity = std::max(bytes, ring.capacity * 2);
    device.wait_idle();
    destroy_ring(ring);
    for (u32 i = 0; i < ring_size; ++i) {
        const rhi::BufferHandle b = contract::create_buffer(device, capacity, kind, name);
        if (!b.valid()) {
            destroy_ring(ring);
            return false;
        }
        ring.buffers.push_back(b);
    }
    ring.capacity = capacity;
    return true;
}

bool NextGenRenderer::Impl::ensure_tlas(u32 instance_count) {
    if (tlas.valid() && tlas_capacity >= instance_count) {
        return true;
    }
    const u32 capacity = std::min(kMaxInstances, std::max({instance_count, tlas_capacity * 2u, 256u}));
    device.wait_idle();
    if (tlas.valid()) {
        device.destroy(tlas);
    }
    tlas = device.create_tlas(capacity);
    tlas_capacity = tlas.valid() ? capacity : 0;
    return tlas.valid();
}

// =====================================================================================================
// Public API
// =====================================================================================================
NextGenRenderer::NextGenRenderer(rhi::Device& device) : impl_(std::make_unique<Impl>(device)) {
    impl_->ok = impl_->init();
}

NextGenRenderer::~NextGenRenderer() { impl_->shutdown(); }

bool NextGenRenderer::valid() const noexcept { return impl_->ok; }

MeshId NextGenRenderer::upload(const MeshData& mesh) {
    Impl& s = *impl_;
    const std::span<const Vertex> vertices = contract::mesh_vertices(mesh);
    const std::span<const u32> all_indices = contract::mesh_indices(mesh);
    const std::span<const u32> indices = all_indices.first(all_indices.size() - all_indices.size() % 3);
    if (!s.ok || vertices.empty() || indices.empty() || vertices.size() > 0xFFFFFFFFull || indices.size() > 0xFFFFFFFFull) {
        return contract::make_mesh_id(contract::kInvalidIndex);
    }
    // The shader dereferences these buffers through raw device addresses: an out-of-range index
    // would read outside the vertex buffer, so reject it here.
    for (const u32 i : indices) {
        if (i >= vertices.size()) {
            return contract::make_mesh_id(contract::kInvalidIndex);
        }
    }

    Impl::Mesh m;
    m.vertices = contract::create_buffer(s.device, vertices.size_bytes(), contract::BufferKind::Geometry, "ngr.mesh.vertices");
    m.indices = contract::create_buffer(s.device, indices.size_bytes(), contract::BufferKind::Geometry, "ngr.mesh.indices");
    if (m.vertices.valid() && m.indices.valid()) {
        s.device.update_buffer(m.vertices, vertices.data(), vertices.size_bytes());
        s.device.update_buffer(m.indices, indices.data(), indices.size_bytes());
        m.blas = contract::create_blas(s.device, m.vertices, static_cast<u32>(vertices.size()), m.indices,
                                       static_cast<u32>(indices.size()));
    }
    if (!m.blas.valid()) {
        if (m.vertices.valid()) s.device.destroy(m.vertices);
        if (m.indices.valid()) s.device.destroy(m.indices);
        return contract::make_mesh_id(contract::kInvalidIndex);
    }
    m.vertex_address = s.device.buffer_address(m.vertices);
    m.index_address = s.device.buffer_address(m.indices);
    s.meshes.push_back(m);
    return contract::make_mesh_id(static_cast<u32>(s.meshes.size() - 1));
}

MaterialId NextGenRenderer::add_material(const PbrMaterial& material) {
    Impl& s = *impl_;
    s.materials.push_back(to_gpu(contract::material_input(material, &s.device)));
    return contract::make_material_id(static_cast<u32>(s.materials.size() - 1));
}

void NextGenRenderer::update_material(MaterialId id, const PbrMaterial& material) {
    Impl& s = *impl_;
    const u32 index = contract::material_index(id);
    if (index < s.materials.size()) {
        s.materials[index] = to_gpu(contract::material_input(material, &s.device));  // picked up by the scene hash
    }
}

void NextGenRenderer::set_debug(const NextGenDebug& debug) noexcept { impl_->debug = debug; }

void NextGenRenderer::reset_accumulation() noexcept { impl_->force_reset = true; }

NextGenStats NextGenRenderer::stats() const noexcept { return impl_->stats; }

rhi::TextureHandle NextGenRenderer::reference_accumulation() const noexcept { return impl_->accum; }

bool NextGenRenderer::render_frame(const Camera& camera,
                                   const WorldSettings& settings,
                                   std::span<const WorldDrawItem> items,
                                   const OverlayCallback& overlay) {
    return impl_->render_frame_impl(nullptr, camera, settings, items, overlay);
}

bool NextGenRenderer::render_frame_from_world(WorldRenderer& world,
                                              const Camera& camera,
                                              const WorldSettings& settings,
                                              std::span<const WorldDrawItem> items,
                                              const OverlayCallback& overlay) {
    return impl_->render_frame_impl(&world, camera, settings, items, overlay);
}

bool NextGenRenderer::Impl::render_frame_impl(WorldRenderer* shared_world,
                                              const Camera& camera,
                                              const WorldSettings& settings,
                                              std::span<const WorldDrawItem> items,
                                              const OverlayCallback& overlay) {
    Impl& s = *this;
    if (!s.ok) {
        return false;
    }
    const rhi::Extent bb = s.device.back_buffer_extent();
    if (bb.width == 0 || bb.height == 0) {
        return false;
    }

    if (settings.skip_3d_viewport) {
        rhi::CommandList* cmd = s.device.begin_frame();
        if (cmd == nullptr) return false;
        contract::begin_backbuffer_pass(*cmd);
        cmd->end_render_pass();
        if (overlay) overlay(*cmd);
        s.device.end_frame();
        return true;
    }

    u32 vp_x = 0u, vp_y = 0u;
    rhi::Extent render_ext = bb;
    if (settings.viewport_rect.z > 64.0f && settings.viewport_rect.w > 64.0f) {
        vp_x = std::min(static_cast<u32>(std::max(0.0f, std::round(settings.viewport_rect.x))), bb.width - 1u);
        vp_y = std::min(static_cast<u32>(std::max(0.0f, std::round(settings.viewport_rect.y))), bb.height - 1u);
        render_ext.width = std::clamp(static_cast<u32>(std::round(settings.viewport_rect.z)), 64u, bb.width - vp_x);
        render_ext.height = std::clamp(static_cast<u32>(std::round(settings.viewport_rect.w)), 64u, bb.height - vp_y);
    }
    // `live_ext` is the real viewport (camera aspect + present rect); `render_ext` (targets, dispatch, DLSS-RR)
    // is held at its previous size until a window / viewport drag settles.
    const rhi::Extent live_ext = render_ext;
    const rhi::Extent out_ext = s.resize_debounce.update(live_ext, s.accum.valid(), false);

    const contract::FrameInput in = contract::frame_input(settings);
    const contract::CameraBasis cam = contract::camera_basis(camera, live_ext);
    const bool reference = in.reference || s.debug.white_furnace;
    const u32 spp = reference ? std::clamp<u32>(in.spp, 1u, kMaxSpp) : 1u;

    // DLSS-RR upscaling: paths are traced at a share of the viewport and Ray Reconstruction denoises and
    // upscales to the viewport. Reference / SVGF stay native.
    const bool want_dlss_rr = !reference && s.debug.dlss_rr && s.device.info().dlss_rr;
    static constexpr f32 kRrScale[5] = {1.0f, 2.0f / 3.0f, 0.58f, 0.5f, 1.0f / 3.0f};
    static constexpr rhi::DlssQuality kRrQuality[5] = {rhi::DlssQuality::Native, rhi::DlssQuality::Quality,
                                                       rhi::DlssQuality::Balanced, rhi::DlssQuality::Performance,
                                                       rhi::DlssQuality::UltraPerformance};
    const u32 rr_q = std::min<u32>(s.debug.rr_quality, 4u);
    const f32 rr_scale = want_dlss_rr ? kRrScale[rr_q] : 1.0f;
    render_ext = out_ext;
    if (rr_scale < 0.999f) {
        render_ext.width = std::max(64u, static_cast<u32>(std::lround(static_cast<f32>(out_ext.width) * rr_scale)));
        render_ext.height = std::max(64u, static_cast<u32>(std::lround(static_cast<f32>(out_ext.height) * rr_scale)));
    }
    if (!s.ensure_targets(render_ext)) {
        return false;
    }

    // Prepare NVIDIA DLSS Ray Reconstruction before begin_frame() when requested in real-time mode.
    bool use_dlss_rr = false;
    if (want_dlss_rr) {
        if (s.ensure_rr_targets(render_ext, out_ext) &&
            s.device.prepare_dlss_rr(render_ext, out_ext, rr_scale < 0.999f ? kRrQuality[rr_q] : rhi::DlssQuality::Native)) {
            use_dlss_rr = true;
        }
    } else if (s.rr_output.valid()) {
        s.device.wait_idle();
        s.destroy_rr_targets();
    }

    // ---- active material table (either standalone s.materials or zero-copy snapshot from WorldRenderer)
    const std::vector<MaterialGpu>* active_materials = &s.materials;
    if (shared_world != nullptr) {
        const u32 wmc = shared_world->material_count();
        s.world_materials.clear();
        s.world_materials.reserve(static_cast<usize>(wmc) + 1u);
        // Slot 0: default procedural vertex-color dielectric (used when WorldDrawItem::material.id == 0)
        contract::MaterialInput proc_mat{};
        proc_mat.base_color[0] = settings.clay_override ? 0.72f : 1.0f;
        proc_mat.base_color[1] = settings.clay_override ? 0.70f : 1.0f;
        proc_mat.base_color[2] = settings.clay_override ? 0.67f : 1.0f;
        proc_mat.metallic = 0.0f;
        proc_mat.roughness = settings.clay_override ? 0.65f : 0.55f;
        proc_mat.ior = 1.5f;
        s.world_materials.push_back(to_gpu(proc_mat));
        for (u32 mid = 1u; mid <= wmc; ++mid) {
            const PbrMaterial* pm = shared_world->get_material(MaterialId{mid});
            contract::MaterialInput mi = pm ? contract::material_input(*pm, &s.device) : proc_mat;
            if (pm != nullptr) {
                if (settings.clay_override) {
                    mi.base_color[0] = 0.72f;
                    mi.base_color[1] = 0.70f;
                    mi.base_color[2] = 0.67f;
                    mi.metallic = 0.0f;
                    mi.roughness = 0.65f;
                    mi.transmission = 0.0f;
                    mi.tex_albedo = mi.tex_normal = mi.tex_mr = mi.tex_emissive = 0u; // tex_alpha stays: cutouts keep their shape
                    mi.emission[0] = mi.emission[1] = mi.emission[2] = 0.0f;
                } else if (mi.tex_albedo == 0u) {
                    // Fallback to average linear albedo when no bindless texture is bound
                    const math::Vec3 eff = shared_world->material_effective_albedo(MaterialId{mid});
                    mi.base_color[0] = eff.x;
                    mi.base_color[1] = eff.y;
                    mi.base_color[2] = eff.z;
                }
                for (f32& e : mi.emission) e *= kWorldEmissiveScale; // same brightness as WorldRenderer
            }
            s.world_materials.push_back(to_gpu(mi));
        }
        active_materials = &s.world_materials;
    }

    // ---- instances: one TLAS instance + one NgrInstance per valid draw item (or VGEO slice)
    // ---- instances + TLAS descriptors (lazily ensure dynamic RT BLASes exist before collecting!)
    const u64 dyn_mesh_ver_hash = (shared_world != nullptr) ? shared_world->prepare_dynamic_rt_geometry(items) : 0ull;
    s.tlas_instances.clear();
    s.instances.clear();
    s.cur_instances.clear();
    bool has_dielectric = false;
    bool has_selection = false;
    auto push_instance = [&](u64 vb_addr, u64 ib_addr, rhi::BlasHandle blas, u32 mesh_key, u32 mat_idx,
                             const f32* rows, const f32* uv_xform, f32 uv_rotation, bool selected) {
        const u32 index = static_cast<u32>(s.instances.size());
        if (index >= kMaxInstances || vb_addr == 0 || ib_addr == 0 || !blas.valid() ||
            mat_idx >= active_materials->size()) {
            return;
        }
        InstanceGpu g{};
        g.vertices = vb_addr;
        g.indices = ib_addr;
        std::memcpy(g.world, rows, sizeof(g.world));
        const f32* prev_rows = rows;
        if (index < s.prev_instances.size() && s.prev_instances[index].mesh == mesh_key) {
            prev_rows = s.prev_instances[index].rows;
        }
        std::memcpy(g.prev, prev_rows, sizeof(g.prev));
        g.material = mat_idx;
        // Procedural WorldRenderer meshes (mat_idx == 0) may hold MAT_WATER/MAT_GLASS in Vertex::color.a.
        const bool transmissive = is_transmissive((*active_materials)[mat_idx]) || (shared_world != nullptr && mat_idx == 0u);
        const bool alpha_test = is_alpha_tested((*active_materials)[mat_idx]);
        g.flags = (transmissive ? kInstTransmissive : 0u) | (selected ? kInstSelected : 0u) |
                  (alpha_test ? kInstAlphaTest : 0u);
        g.uv_rotation = std::isfinite(uv_rotation) ? uv_rotation : 0.0f;
        std::memcpy(g.uv_xform, uv_xform, sizeof(g.uv_xform));
        has_dielectric = has_dielectric || transmissive;
        has_selection = has_selection || selected;
        s.instances.push_back(g);

        rhi::TlasInstance t{};
        t.blas = blas;
        std::memcpy(t.transform, rows, sizeof(t.transform));
        t.custom_index = index;
        t.mask = 0xFF;
        t.non_opaque = alpha_test; // only these instances produce candidates for the shader's alpha test
        s.tlas_instances.push_back(t);

        Impl::PrevInstance p;
        p.mesh = mesh_key;
        std::memcpy(p.rows, rows, sizeof(p.rows));
        s.cur_instances.push_back(p);
    };

    for (const WorldDrawItem& item : items) {
        const contract::ItemInput it = contract::item_input(item);
        bool finite = true;
        for (const f32 v : it.rows) {
            finite = finite && std::isfinite(v);
        }
        if (!finite) {
            continue;
        }
        if (shared_world != nullptr) {
            s.world_slices.clear();
            shared_world->collect_rt_geometry(item, s.world_slices);
            for (const WorldRenderer::RtGeometrySlice& sl : s.world_slices) {
                const u32 mat_idx =
                    (sl.material.valid() && sl.material.id < active_materials->size()) ? sl.material.id : 0u;
                push_instance(s.device.buffer_address(sl.vertices), s.device.buffer_address(sl.indices), sl.blas,
                              sl.mesh_key, mat_idx, it.rows, it.uv_xform, it.uv_rotation, it.selected);
            }
        } else {
            if (it.mesh >= s.meshes.size() || it.material >= active_materials->size()) {
                continue;
            }
            const Impl::Mesh& mesh = s.meshes[it.mesh];
            push_instance(mesh.vertex_address, mesh.index_address, mesh.blas, it.mesh, it.material, it.rows, it.uv_xform,
                          it.uv_rotation, it.selected);
        }
    }
    const u32 instance_count = static_cast<u32>(s.instances.size());

    // ---- lights
    s.lights.clear();
    const usize light_total = contract::light_count(settings);
    for (usize i = 0; i < light_total && s.lights.size() < kMaxLights; ++i) {
        LightGpu l;
        if (to_gpu(contract::light_input(settings, i), l)) {
            s.lights.push_back(l);
        }
    }
    const u32 light_count = static_cast<u32>(s.lights.size());

    // ---- frame constants
    FrameGpu frame{};
    const contract::CameraBasis& prev_cam = s.has_prev_camera ? s.prev_camera : cam;
    for (u32 i = 0; i < 3; ++i) {
        frame.cam_pos[i] = cam.position[i];
        frame.cam_right[i] = cam.right[i];
        frame.cam_up[i] = cam.up[i];
        frame.cam_fwd[i] = cam.forward[i];
        frame.prev_cam_pos[i] = prev_cam.position[i];
        frame.prev_cam_right[i] = prev_cam.right[i];
        frame.prev_cam_up[i] = prev_cam.up[i];
        frame.prev_cam_fwd[i] = prev_cam.forward[i];
        frame.sky_zenith[i] = std::max(finite_or(in.sky_zenith[i], 0.0f), 0.0f);
        frame.sky_horizon[i] = std::max(finite_or(in.sky_horizon[i], 0.0f), 0.0f);
        frame.sky_ground[i] = std::max(finite_or(in.sky_ground[i], 0.0f), 0.0f);
    }

    // Sun: a uniform disc of half-angle theta. NOVA's pi-free irradiance E means a white Lambertian
    // surface facing the sun shows radiance E, i.e. physical irradiance pi * E. A disc of radiance L
    // delivers pi * sin^2(theta) * L at normal incidence, hence L = E / sin^2(theta).
    // When a 360 HDRI or HDRI Studio dome is active, the HDRI texture ALREADY contains all sun/softbox
    // radiance, so suppress the analytical sun disc to prevent double-lighting and ghost shadows!
    const u32 hdri_tex = (shared_world != nullptr && shared_world->has_hdri_environment())
                             ? s.device.bindless_texture_index(shared_world->hdri_environment_texture())
                             : 0u;
    const f32 hdri_int = hdri_tex > 0u ? std::max(finite_or(settings.hdri_intensity, 1.0f), 0.0f) : 0.0f;
    const bool hdri_active = (hdri_tex > 0u && hdri_int > 0.0f);

    f32 sun_dir[3] = {in.sun_direction[0], in.sun_direction[1], in.sun_direction[2]};
    if (!hdri_active && normalize3(sun_dir)) {
        const f64 theta = std::clamp<f64>(in.sun_angular_radius > 0.0f ? in.sun_angular_radius : kPhysicalSunRadius, 5.0e-4, 0.5);
        const f64 sin_theta = std::sin(theta);
        const f64 half = std::sin(theta * 0.5);
        frame.sun_dir[0] = sun_dir[0];
        frame.sun_dir[1] = sun_dir[1];
        frame.sun_dir[2] = sun_dir[2];
        frame.sun_dir[3] = static_cast<f32>(2.0 * half * half);  // 1 - cos(theta) without cancellation
        frame.sun_radiance[3] = static_cast<f32>(sin_theta * sin_theta);
        for (u32 i = 0; i < 3; ++i) {
            const f64 e = std::max(finite_or(in.sun_irradiance[i], 0.0f), 0.0f);
            frame.sun_radiance[i] = static_cast<f32>(e / (sin_theta * sin_theta));
        }
    }

    const f32 exposure = std::max(finite_or(in.exposure, 1.0f), 1.0e-6f);
    frame.params[0] = kFireflyDisplayLimit / exposure;
    frame.params[1] = kRegularisationRoughness;
    const u32 cloud_vol_tex = (shared_world != nullptr)
                                  ? s.device.bindless_texture_index(shared_world->cloud_vol_lut_texture())
                                  : 0u;
    const u32 cloud_det_tex = (shared_world != nullptr)
                                  ? s.device.bindless_texture_index(shared_world->cloud_detail_lut_texture())
                                  : 0u;
    frame.params[2] = hdri_int;
    frame.params[3] = math::radians(finite_or(settings.hdri_rotation_deg, 0.0f));
    frame.env_ids[0] = hdri_tex;
    frame.env_ids[1] = cloud_vol_tex;
    frame.env_ids[2] = cloud_det_tex;
    u32 env_flags = (shared_world != nullptr) ? 1u : 0u;
    if (settings.smart_volume_pt && !s.debug.white_furnace) {
        env_flags |= 2u; // bit 1 = Smart Volume PT active
        if (settings.smart_volume_mode == 1u) env_flags |= 4u;  // bit 2 = Selected Actor mode
        if (settings.smart_volume_boost_2x)   env_flags |= 8u;  // bit 3 = Hero 2x SPP inside focus volume
        if (settings.smart_volume_preview)    env_flags |= 16u; // bit 4 = 3D holographic zone ring preview
        const f32 rad = std::clamp(finite_or(settings.smart_volume_radius, 10.0f), 1.5f, 120.0f);
        const f32 cone_deg = std::clamp(finite_or(settings.smart_volume_cone_deg, 120.0f), 20.0f, 360.0f);
        const bool actor_mode = (settings.smart_volume_mode == 1u);
        if (actor_mode) {
            frame.focus_pos_rad[0] = finite_or(settings.smart_volume_anchor.x, cam.position[0]);
            frame.focus_pos_rad[1] = finite_or(settings.smart_volume_anchor.y, cam.position[1]);
            frame.focus_pos_rad[2] = finite_or(settings.smart_volume_anchor.z, cam.position[2]);
        } else {
            frame.focus_pos_rad[0] = cam.position[0];
            frame.focus_pos_rad[1] = cam.position[1];
            frame.focus_pos_rad[2] = cam.position[2];
        }
        frame.focus_pos_rad[3] = rad;
        frame.focus_dir_cfg[0] = cam.forward[0];
        frame.focus_dir_cfg[1] = cam.forward[1];
        frame.focus_dir_cfg[2] = cam.forward[2];
        // Selected Actor mode uses a full 360-degree posing sphere around the actor/player; Camera Cone uses cone_deg.
        frame.focus_dir_cfg[3] = (actor_mode || cone_deg >= 355.0f) ? -1.0f : std::cos(math::radians(cone_deg * 0.5f));
    }
    frame.env_ids[3] = env_flags;

    frame.atmo_params[0] = std::clamp(finite_or(settings.atmo_air, 1.0f), 0.10f, 2.50f);
    frame.atmo_params[1] = std::clamp(finite_or(settings.atmo_dust, 0.8f), 0.02f, 2.50f);
    frame.atmo_params[2] = std::clamp(finite_or(settings.atmo_ozone, 1.0f), 0.0f, 4.0f);
    frame.atmo_params[3] = (shared_world != nullptr) ? std::clamp(finite_or(settings.cloud_coverage, 0.45f), 0.0f, 1.0f) : 0.0f;
    frame.cloud_params[0] = std::clamp(finite_or(settings.cloud_size, 1.0f), 0.35f, 3.0f);
    frame.cloud_params[1] = std::clamp(finite_or(settings.cloud_spread, 1.0f), 0.25f, 2.5f);
    frame.cloud_params[2] = std::clamp(finite_or(settings.cloud_altitude, 1.8f), 1.0f, 6.5f);
    frame.cloud_params[3] = std::clamp(finite_or(settings.cloud_density, 1.0f), 0.30f, 2.5f);

    const auto& wt = settings.water;
    // Same ranges as WorldRenderer's FrameData::water_params: both feed modules/water_waves.slang.
    f32 w_h = std::clamp(finite_or(wt.wave_height, 0.0f), 0.0f, 20.0f);
    f32 w_l = std::clamp(finite_or(wt.wavelength, 18.0f), 0.5f, 10000.0f);
    f32 w_c = std::clamp(finite_or(wt.choppiness, 0.75f), 0.0f, 1.5f);
    f32 w_a = math::radians(finite_or(wt.wind_direction_deg, 0.0f));
    if (settings.gpu_ocean_enabled) {
        const auto& op = settings.ocean_params;
        const f32 fft_h = std::clamp(finite_or(op.wind_speed, 10.0f) * 0.035f + finite_or(op.swell, 0.3f) * 0.35f, 0.12f, 2.5f);
        w_h = std::max(w_h, fft_h);
        w_l = std::clamp(finite_or(op.patch_size[1], 24.0f) * 0.65f, 6.0f, 60.0f);
        w_c = std::clamp(std::max(w_c, finite_or(op.choppiness, 0.95f)), 0.15f, 1.5f);
        w_a = math::radians(finite_or(op.wind_direction_deg, 0.0f));
    }
    frame.water_params[0] = w_h;
    frame.water_params[1] = w_l;
    frame.water_params[2] = w_c;
    frame.water_params[3] = finite_or(settings.time, 0.0f);
    frame.water_optics[0] = std::max(finite_or(wt.deep_color.x, 0.005f), 0.0f);
    frame.water_optics[1] = std::max(finite_or(wt.deep_color.y, 0.002f), 0.0f);
    frame.water_optics[2] = std::max(finite_or(wt.deep_color.z, 0.0f), 0.0f);
    frame.water_optics[3] = w_a;
    frame.water_scatter[0] = std::max(finite_or(wt.shallow_color.x, 0.006f), 0.0f);
    frame.water_scatter[1] = std::max(finite_or(wt.shallow_color.y, 0.022f), 0.0f);
    frame.water_scatter[2] = std::max(finite_or(wt.shallow_color.z, 0.030f), 0.0f);
    frame.water_scatter[3] = std::clamp(finite_or(wt.foam, 0.45f), 0.0f, 1.0f);

    // Underwater & Wet Camera Lens state machine (shared water detection with WorldRenderer!)
    {
        const math::Vec3 cpos{cam.position[0], cam.position[1], cam.position[2]};
        f32 best_water_y = settings.ocean_sea_level;
        bool has_any_water = settings.gpu_ocean_enabled;
        bool cam_near_or_under = false;
        if (shared_world != nullptr) {
            cam_near_or_under = shared_world->query_underwater_state(cpos, settings, items, best_water_y, has_any_water);
        } else if (settings.gpu_ocean_enabled) {
            const f32 wave_margin = std::max(0.55f, w_h * 1.45f + 0.35f);
            cam_near_or_under = (cpos.y < settings.ocean_sea_level + wave_margin);
        }
        const f32 depth = cam_near_or_under ? std::max(0.0f, best_water_y - cpos.y) : 0.0f;
        frame.underwater_params[0] = cam_near_or_under ? 1.0f : 0.0f;
        frame.underwater_params[1] = best_water_y;
        frame.underwater_params[2] = depth;
        frame.underwater_params[3] = has_any_water ? 1.0f : 0.0f;

        const f32 cur_t = finite_or(settings.time, 0.0f);
        const f32 dt_lens = (s.lens_prev_time >= 0.0f) ? std::clamp(cur_t - s.lens_prev_time, 0.0f, 0.08f) : 0.016f;
        s.lens_prev_time = cur_t;
        const f32 live_wave_y = cam_near_or_under
            ? (best_water_y + water_displacement(cpos, settings.water, cur_t).y)
            : -1e9f;
        const bool cam_in_water = cam_near_or_under && (cpos.y < live_wave_y + 0.03f);
        if (cam_in_water != s.lens_prev_submerged) {
            s.lens_splash = 1.0f;
            s.lens_wetness = 1.0f;
            s.lens_drip_time = 0.0f;
            s.lens_prev_submerged = cam_in_water;
        }
        if (cam_in_water) {
            s.lens_wetness = 1.0f;
            s.lens_splash = std::max(0.0f, s.lens_splash - dt_lens * 0.42f);
            s.lens_drip_time += dt_lens;
        } else {
            s.lens_splash = std::max(0.0f, s.lens_splash - dt_lens * 0.65f);
            s.lens_wetness = std::max(0.0f, s.lens_wetness - dt_lens * 0.11f);
            if (s.lens_wetness > 0.001f) {
                s.lens_drip_time += dt_lens;
            }
        }
        frame.underwater_lens[0] = s.lens_wetness;
        frame.underwater_lens[1] = s.lens_splash;
        frame.underwater_lens[2] = s.lens_drip_time;
        frame.underwater_lens[3] = cam_in_water ? 1.0f : 0.0f;
    }

    u32 flags = 0;
    if (reference) flags |= kFlagReference;
    if (has_dielectric) flags |= kFlagDielectric;
    if (instance_count > 0) flags |= kFlagScene;
    if (s.debug.white_furnace) flags |= kFlagFurnace;
    if (s.debug.mis == NextGenDebug::Mis::LightSamplingOnly) flags |= kFlagNeeOnly;
    if (s.debug.mis == NextGenDebug::Mis::BsdfSamplingOnly) flags |= kFlagBsdfOnly;
    if (use_dlss_rr) flags |= kFlagDlssRR;

    // 16-phase Halton(2, 3) sub-pixel offset [-0.5, +0.5] shared by primary rays and DLSS-RR.
    f32 rr_jitter_x = 0.0f;
    f32 rr_jitter_y = 0.0f;
    if (use_dlss_rr) {
        // NVIDIA: about 8 * (output / input)^2 jitter phases so every output pixel is covered when upscaling.
        const u32 phases = std::clamp(static_cast<u32>(std::ceil(8.0f / (rr_scale * rr_scale))), 16u, 72u);
        const u32 phase = (s.rr_frame_index % phases) + 1u;
        rr_jitter_x = halton(phase, 2u) - 0.5f;
        rr_jitter_y = halton(phase, 3u) - 0.5f;
    }
    frame.rr_params[0] = rr_jitter_x;
    frame.rr_params[1] = rr_jitter_y;
    frame.rr_params[2] = cam.z_near;
    frame.rr_params[3] = cam.z_far;

    // Cinema Color Grading parameters (deliberately excluded from scene_hash so live grading never resets Reference SPP!)
    const auto& pp = settings.post_pro;
    frame.grade_a[0] = std::clamp(finite_or(pp.temperature, 0.0f), -1.0f, 1.0f);
    frame.grade_a[1] = std::clamp(finite_or(pp.tint, 0.0f), -1.0f, 1.0f);
    frame.grade_a[2] = std::clamp(finite_or(pp.contrast, 1.0f), 0.70f, 1.40f);
    frame.grade_a[3] = std::clamp(finite_or(pp.shadow_lift, 0.0f), 0.0f, 1.0f);
    frame.grade_b[0] = std::clamp(finite_or(pp.auto_exposure, 0.0f), 0.0f, 1.0f);
    frame.grade_b[1] = std::clamp(finite_or(pp.lumina_living, 0.0f), 0.0f, 1.0f);
    frame.grade_b[2] = std::clamp(finite_or(settings.saturation, 1.0f), 0.50f, 1.60f);
    frame.grade_b[3] = std::clamp(finite_or(settings.camera_lens.vignette, 0.0f), 0.0f, 1.0f);

    // ---- reference accumulation: restart whenever anything that defines the image changes
    u64 hash = 0x6E67725F68617368ull;
    hash = hash_bytes(hash, &cam, sizeof(cam));
    // sun_dir .. sky_ground: the sun and sky constants are contiguous in FrameGpu
    hash = hash_bytes(hash, reinterpret_cast<const u8*>(&frame) + offsetof(FrameGpu, sun_dir),
                      offsetof(FrameGpu, params) - offsetof(FrameGpu, sun_dir));
    hash = hash_bytes(hash, &flags, sizeof(flags));
    hash = hash_bytes(hash, &frame.params[2], sizeof(f32) * 2u);
    hash = hash_bytes(hash, frame.env_ids, sizeof(frame.env_ids));
    hash = hash_bytes(hash, frame.atmo_params, sizeof(frame.atmo_params));
    hash = hash_bytes(hash, frame.cloud_params, sizeof(frame.cloud_params));
    hash = hash_bytes(hash, frame.water_params, sizeof(f32) * 3u); // exclude time so Reference mode accumulates smoothly
    hash = hash_bytes(hash, frame.water_optics, sizeof(frame.water_optics));
    hash = hash_bytes(hash, frame.water_scatter, sizeof(frame.water_scatter));
    hash = hash_bytes(hash, frame.focus_pos_rad, sizeof(frame.focus_pos_rad));
    hash = hash_bytes(hash, frame.focus_dir_cfg, sizeof(frame.focus_dir_cfg));
    hash = hash_bytes(hash, &dyn_mesh_ver_hash, sizeof(dyn_mesh_ver_hash));
    hash = hash_bytes(hash, s.lights.data(), s.lights.size() * sizeof(LightGpu));
    hash = hash_bytes(hash, active_materials->data(), active_materials->size() * sizeof(MaterialGpu));
    for (const InstanceGpu& g : s.instances) {
        // Geometry addresses and the current transform; previous transform & editor selection never change radiance.
        hash = hash_bytes(hash, &g, offsetof(InstanceGpu, prev));
        const u32 tail[2] = {g.material, g.flags & ~kInstSelected};
        hash = hash_bytes(hash, tail, sizeof(tail));
        hash = hash_bytes(hash, g.uv_xform, sizeof(g.uv_xform));
        hash = hash_bytes(hash, &g.uv_rotation, sizeof(g.uv_rotation));
    }
    const bool mode_changed = (reference != s.was_reference) || (use_dlss_rr != s.was_dlss_rr);
    if (hash != s.scene_hash || mode_changed || s.force_reset) {
        s.accumulated = 0;
        s.ref_frozen_time = frame.water_params[3];
    }
    if (reference) {
        frame.water_params[3] = s.ref_frozen_time;
    }
    s.scene_hash = hash;
    const bool reset_history = !reference && (mode_changed || !s.history_valid || s.force_reset);
    if (reset_history) flags |= kFlagResetHistory;
    const bool reset_rr = use_dlss_rr && (mode_changed || !s.was_dlss_rr || s.force_reset || !s.has_prev_camera);
    s.force_reset = false;

    frame.dims[0] = render_ext.width;
    frame.dims[1] = render_ext.height;
    frame.dims[2] = s.sample_base;
    frame.dims[3] = s.accumulated;
    frame.counts[0] = light_count;
    frame.counts[1] = flags;
    frame.counts[2] = spp;
    frame.counts[3] = std::clamp<u32>(in.max_bounces, 0u, 62u) + 2u;  // camera segment + direct + indirect bounces

    // ---- storage (a ring is only replaced while the device is idle, i.e. before begin_frame)
    const usize instance_bytes = std::max<usize>(instance_count, 1) * sizeof(InstanceGpu);
    const usize material_bytes = std::max<usize>(active_materials->size(), 1) * sizeof(MaterialGpu);
    const usize light_bytes = std::max<usize>(light_count, 1) * sizeof(LightGpu);
    if (!s.ensure_ring(s.instance_ring, instance_bytes, contract::BufferKind::Storage, "ngr.instances") ||
        !s.ensure_ring(s.material_ring, material_bytes, contract::BufferKind::Storage, "ngr.materials") ||
        !s.ensure_ring(s.light_ring, light_bytes, contract::BufferKind::Storage, "ngr.lights") || !s.ensure_tlas(instance_count)) {
        return false;
    }

    rhi::CommandList* cmd = s.device.begin_frame();
    if (cmd == nullptr) {
        return false;  // minimised
    }
    const u32 slot = s.device.current_frame_slot() % s.ring_size;
    const bool timing = s.device.info().gpu_timing;

    // Upload live dynamic vertex buffers (skinned player character, ragdoll, AI, cloth) & refit their BLASes
    // on the exact current frame slot BEFORE updating instance buffers and building the TLAS!
    if (shared_world != nullptr) {
        shared_world->sync_dynamic_rt_geometry(*cmd, items);
        for (usize i = 0; i < s.instances.size(); ++i) {
            rhi::BufferHandle dvb{};
            rhi::BlasHandle dblas{};
            if (shared_world->resolve_dynamic_rt_slice(s.cur_instances[i].mesh, dvb, dblas)) {
                s.instances[i].vertices = s.device.buffer_address(dvb);
                s.tlas_instances[i].blas = dblas;
            }
        }
    }

    s.device.update_buffer(s.frame_ring.buffers[slot], &frame, sizeof(frame));
    if (instance_count > 0) {
        s.device.update_buffer(s.instance_ring.buffers[slot], s.instances.data(), instance_count * sizeof(InstanceGpu));
    }
    if (!active_materials->empty()) {
        s.device.update_buffer(s.material_ring.buffers[slot], active_materials->data(), active_materials->size() * sizeof(MaterialGpu));
    }
    if (light_count > 0) {
        s.device.update_buffer(s.light_ring.buffers[slot], s.lights.data(), light_count * sizeof(LightGpu));
    }

    cmd->build_tlas(s.tlas, s.tlas_instances);

    const u32 groups_x = (render_ext.width + kGroupSize - 1) / kGroupSize;
    const u32 groups_y = (render_ext.height + kGroupSize - 1) / kGroupSize;
    const u32 cur = s.history_index;
    const u32 prev = cur ^ 1u;
    using RB = rhi::ResourceBinding;
    const auto rb_buf = [](u32 b, rhi::BufferHandle h) noexcept { return RB{b, h, {}, {}}; };
    const auto rb_tex = [](u32 b, rhi::TextureHandle h) noexcept { return RB{b, {}, h, {}}; };
    const auto rb_tlas = [](u32 b, rhi::TlasHandle h) noexcept { return RB{b, {}, {}, h}; };

    // ---- pass 1: path tracing
    {
        if (timing) cmd->begin_pass_timer("ngr.trace");
        const RB resources[] = {
            rb_buf(kBindFrame, s.frame_ring.buffers[slot]),
            rb_tlas(kBindTlas, s.tlas),
            rb_buf(kBindInstances, s.instance_ring.buffers[slot]),
            rb_buf(kBindMaterials, s.material_ring.buffers[slot]),
            rb_buf(kBindLights, s.light_ring.buffers[slot]),
            rb_tex(kBindAccum, s.accum),
            rb_tex(kBindNoisy, s.noisy),
            rb_tex(kBindGuide, s.guide[cur]),
            rb_tex(kBindMotion, s.motion),
            rb_tex(kBindAlbedo, s.albedo),
            rb_tex(kBindGuidePrev, s.guide[prev]),
            rb_tex(kBindRrDepth, use_dlss_rr ? s.rr_depth : s.dummy_r32f),
            rb_tex(kBindRrMv, use_dlss_rr ? s.rr_mv : s.dummy_rg16f),
            rb_tex(kBindRrNormals, use_dlss_rr ? s.rr_normals : s.dummy_rgba16f),
            rb_tex(kBindRrDiffuse, use_dlss_rr ? s.rr_diffuse : s.dummy_rgba16f),
            rb_tex(kBindRrSpecular, use_dlss_rr ? s.rr_specular : s.dummy_rgba16f),
            rb_buf(kBindSharc, s.sharc_buf),
            rb_tex(kBindRestirPrev, s.restir[prev]),
            rb_tex(kBindRestirAuxPrev, s.restir_aux[prev]),
            rb_tex(kBindRestirOut, s.restir[cur]),
            rb_tex(kBindRestirAuxOut, s.restir_aux[cur]),
        };
        cmd->bind_pipeline(s.pp_trace);
        cmd->bind_resources(resources);
        cmd->dispatch(groups_x, groups_y, 1);
        cmd->compute_barrier();
        if (timing) cmd->end_pass_timer();
    }

    bool rr_ok = false;
    if (use_dlss_rr) {
        // ---- pass 2 (neural): NVIDIA DLSS Ray Reconstruction (denoise + upscale to the viewport)
        rhi::DlssRREvalDesc rr{};
        rr.color = s.noisy;
        rr.depth = s.rr_depth;
        rr.motion_vectors = s.rr_mv;
        rr.normals = s.rr_normals;
        rr.diffuse_albedo = s.rr_diffuse;
        rr.specular_albedo = s.rr_specular;
        rr.output = s.rr_output;
        rr.render_extent = render_ext;
        rr.output_extent = out_ext;
        rr.quality = rr_scale < 0.999f ? kRrQuality[rr_q] : rhi::DlssQuality::Native;
        rr.jitter_x = rr_jitter_x;
        rr.jitter_y = rr_jitter_y;
        rr.frame_time_ms = s.device.last_gpu_frame_ms() > 0.0 ? static_cast<f32>(s.device.last_gpu_frame_ms()) : 16.6f;
        rr.reset = reset_rr;
        if (timing) cmd->begin_pass_timer("ngr.dlss_rr");
        rr_ok = cmd->evaluate_dlss_rr(rr);
        if (timing) cmd->end_pass_timer();
    } else if (!reference) {
        // ---- pass 2 (SVGF): temporal reprojection
        {
            if (timing) cmd->begin_pass_timer("ngr.temporal");
            const RB resources[] = {
                rb_buf(kBindFrame, s.frame_ring.buffers[slot]),
                rb_tex(kBindNoisy, s.noisy),
                rb_tex(kBindGuide, s.guide[cur]),
                rb_tex(kBindMotion, s.motion),
                rb_tex(kBindGuidePrev, s.guide[prev]),
                rb_tex(kBindHistColorPrev, s.hist_color[prev]),
                rb_tex(kBindHistMomentsPrev, s.hist_moments[prev]),
                rb_tex(kBindHistColorOut, s.hist_color[cur]),
                rb_tex(kBindHistMomentsOut, s.hist_moments[cur]),
                rb_tex(kBindFilterOut, s.filter[0]),
            };
            cmd->bind_pipeline(s.pp_temporal);
            cmd->bind_resources(resources);
            cmd->dispatch(groups_x, groups_y, 1);
            cmd->compute_barrier();
            if (timing) cmd->end_pass_timer();
        }
        // ---- pass 3 (SVGF): a-trous filter, ping-pong filter[0] <-> filter[1]
        if (timing) cmd->begin_pass_timer("ngr.atrous");
        cmd->bind_pipeline(s.pp_atrous);
        for (u32 i = 0; i < kAtrousIterations; ++i) {
            const RB resources[] = {
                rb_buf(kBindFrame, s.frame_ring.buffers[slot]),
                rb_tex(kBindGuide, s.guide[cur]),
                rb_tex(kBindFilterIn, s.filter[i & 1u]),
                rb_tex(kBindFilterOut, s.filter[(i & 1u) ^ 1u]),
            };
            PushGpu push{};
            push.step = static_cast<i32>(1u << i);
            cmd->bind_resources(resources);
            cmd->push_constants(&push, static_cast<u32>(sizeof(push)));
            cmd->dispatch(groups_x, groups_y, 1);
            cmd->compute_barrier();
        }
        if (timing) cmd->end_pass_timer();
    }

    // ---- pass 4: optional 1x1 temporal eye adaptation + cinema color grading & present to swapchain
    {
        const rhi::TextureHandle present_tex =
            reference ? s.accum : (use_dlss_rr ? (rr_ok ? s.rr_output : s.noisy) : s.filter[0]);
        PushGpu push{};
        push.exposure = exposure;
        if (!reference && !use_dlss_rr) push.flags |= kPushRemodulate;
        if (s.debug.white_furnace) push.flags |= kPushFurnaceView;
        if (s.debug.raw_output) push.flags |= kPushRaw;
        if (has_selection && !s.debug.white_furnace && !s.debug.raw_output) push.flags |= kPushHasSelection;
        push.flags |= (static_cast<u32>(std::min<u8>(pp.tonemap_mode, 3u)) << kPushTonemapShift);
        const f64 last_ms = s.device.last_gpu_frame_ms();
        push.dt = (last_ms > 0.5 && last_ms < 250.0) ? static_cast<f32>(last_ms * 0.001) : (1.0f / 60.0f);

        if (frame.grade_b[0] > 0.004f && !s.debug.white_furnace && !s.debug.raw_output) {
            if (timing) cmd->begin_pass_timer("ngr.ae");
            push.step = s.ae_initialized ? 0 : 1;
            const RB ae_res[] = {
                rb_buf(kBindFrame, s.frame_ring.buffers[slot]),
                rb_tex(kBindPresentColor, present_tex),
                rb_tex(kBindPresentAlbedo, s.albedo),
                rb_tex(kBindAeRw, s.ae_state),
            };
            cmd->bind_pipeline(s.pp_ae);
            cmd->bind_resources(ae_res);
            cmd->push_constants(&push, static_cast<u32>(sizeof(push)));
            cmd->dispatch(1, 1, 1);
            cmd->compute_barrier();
            if (timing) cmd->end_pass_timer();
            s.ae_initialized = true;
        } else {
            s.ae_initialized = false;
        }

        if (timing) cmd->begin_pass_timer("ngr.present");
        const RB resources[] = {
            rb_buf(kBindFrame, s.frame_ring.buffers[slot]),
            rb_tex(kBindPresentColor, present_tex),
            rb_tex(kBindPresentAlbedo, s.albedo),
            rb_tex(kBindAeRead, s.ae_state),
        };
        contract::begin_backbuffer_pass(*cmd);
        cmd->set_viewport(static_cast<f32>(vp_x), static_cast<f32>(vp_y),
                          static_cast<f32>(live_ext.width), static_cast<f32>(live_ext.height));
        cmd->set_scissor(static_cast<i32>(vp_x), static_cast<i32>(vp_y), live_ext.width, live_ext.height);
        cmd->bind_pipeline(s.pp_present);
        cmd->bind_resources(resources);
        cmd->push_constants(&push, static_cast<u32>(sizeof(push)));
        cmd->draw(3);
        cmd->end_render_pass();
        if (timing) cmd->end_pass_timer();
    }

    // NOVA's UiOverlay opens its own backbuffer pass (load_color = true), matching WorldRenderer::render_frame.
    if (overlay) {
        if (timing) cmd->begin_pass_timer("ui_overlay");
        overlay(*cmd);
        if (timing) cmd->end_pass_timer();
    }

    s.device.end_frame();

    // ---- bookkeeping for the next frame
    s.prev_camera = cam;
    s.has_prev_camera = true;
    s.prev_instances.swap(s.cur_instances);
    s.sample_base += spp;  // wraps; only used to decorrelate random streams
    s.was_reference = reference;
    s.was_dlss_rr = rr_ok;
    if (rr_ok) {
        ++s.rr_frame_index;
    }
    if (reference) {
        s.accumulated = std::min(s.accumulated + spp, kMaxAccumulated);
        s.history_valid = false;
    } else if (!use_dlss_rr) {
        s.history_index = prev;
        s.history_valid = true;
    } else {
        s.history_valid = false;
    }
    s.stats.accumulated_samples = reference ? s.accumulated : 0u;
    s.stats.instance_count = instance_count;
    s.stats.light_count = light_count;
    s.stats.reference_mode = reference;
    s.stats.has_dielectric = has_dielectric;
    s.stats.dlss_rr_active = rr_ok;
    return true;
}

}  // namespace nova::renderer
