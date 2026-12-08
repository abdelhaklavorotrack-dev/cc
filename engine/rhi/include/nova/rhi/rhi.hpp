#pragma once

// Render Hardware Interface: the engine's only view of the GPU. Backend types (Vulkan) never
// appear here (ADR 0003, 0005). Deliberately small: it grows with the renderer's needs.

#include "nova/core/types.hpp"

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace nova::platform {
class Window;
}

namespace nova::rhi {

// Typed 32-bit handles; 0 is invalid.
template <typename Tag>
struct Handle {
    u32 id = 0;
    [[nodiscard]] constexpr bool valid() const noexcept { return id != 0; }
    constexpr bool operator==(const Handle&) const noexcept = default;
};
using BufferHandle = Handle<struct BufferTag>;
using ShaderHandle = Handle<struct ShaderTag>;
using PipelineHandle = Handle<struct PipelineTag>;
using TextureHandle = Handle<struct TextureTag>;
using BlasHandle = Handle<struct BlasTag>; // bottom-level acceleration structure (one mesh)
using TlasHandle = Handle<struct TlasTag>; // top-level acceleration structure (scene instances)

// Storage: read-only shader storage buffer (std430), host-written like the other buffer kinds.
// Indirect: host-visible buffer of DrawIndexedIndirectCommand records for Multi-Draw Indirect.
enum class BufferUsage : u8 { Vertex, Index, Uniform, Storage, Indirect };

struct DrawIndexedIndirectCommand {
    u32 index_count = 0;
    u32 instance_count = 1;
    u32 first_index = 0;
    i32 vertex_offset = 0;
    u32 first_instance = 0;
};
enum class ShaderStage : u8 { Vertex, Fragment, Compute, Task, Mesh };
enum class VertexFormat : u8 { Float2, Float3, Float4 };
enum class CullMode : u8 { None, Back };

enum class Format : u8 {
    Undefined,  // "no attachment" in pipeline descriptions
    BackBuffer, // whatever format the swapchain / offscreen back buffer uses
    RGBA8_sRGB,
    RGBA8_Unorm,
    R32_Float,
    RG32_Float,
    RG16_Float,
    RGBA16_Float,
    R11G11B10_Float,
    RGBA32_Float,
    D32_Float,
};

enum class CompareOp : u8 { Less, LessOrEqual, Equal, Always };
// Linear/Nearest: clamp-to-edge, no mip filtering (render targets).
// Material: trilinear + anisotropic, repeat addressing (asset textures).
enum class Filter : u8 { Linear, Nearest, Material };

enum class TextureCompression : u8 {
    None = 0,     // Uncompressed RGBA8
    AutoColor,    // GPU Compute BC1 (8:1 opaque) or BC3 (4:1 alpha) -> 4x-8x less VRAM & L1/L2 bandwidth!
    NormalBC5,    // GPU Compute BC5 (4:1 8-bit XY precision normal map; shader reconstructs Z)
    LinearBC3,    // GPU Compute BC3 (4:1 linear PBR channels: Metallic-Roughness / AO)
    ColorBC7,     // GPU Compute BC7 sRGB/UNORM (4:1 Dual-Mode 6+5; cinema-grade color, zero 565 banding)
    LinearBC7,    // GPU Compute BC7 UNORM (4:1 Mode 5 channel rotation; zero PBR Metallic/Roughness/AO bleed)
};

struct TextureDesc {
    u32 width = 0;
    u32 height = 0;
    Format format = Format::RGBA8_sRGB;
    bool render_target = true; // usable as a colour or depth attachment
    bool sampled = true;       // readable from shaders after the pass that wrote it
    // Optional tightly packed RGBA8 pixels (RGBA8 formats only, render_target must be false). The
    // texture is shader-readable immediately; with `mipmaps` the full chain is generated on the GPU.
    const void* initial_data = nullptr;
    bool mipmaps = false;
    bool storage = false;      // usable as a compute storage image (e.g. DLSS output, ocean FFT, SWE)
    bool transfer_src = false; // usable as a GPU -> CPU readback source (RAW HD screenshots)
    u32 array_layers = 1;      // >1 creates a VK_IMAGE_VIEW_TYPE_2D_ARRAY (e.g. ocean cascades x3/x12)
    bool is_array = false;     // force VK_IMAGE_VIEW_TYPE_2D_ARRAY even when array_layers == 1
    TextureCompression compression = TextureCompression::None;
    u32 depth = 1;           // >1 creates a hardware VK_IMAGE_TYPE_3D / VK_IMAGE_VIEW_TYPE_3D volumetric texture
};

// AccelerationStructure and StorageBuffer require DeviceInfo::ray_tracing / are fragment-visible.
enum class BindingType : u8 { UniformBuffer, SampledTexture, StorageBuffer, AccelerationStructure, StorageImage };

// One descriptor in set 0, visible to vertex and fragment stages.
struct BindingDesc {
    u32 binding = 0;
    BindingType type = BindingType::UniformBuffer;
    Filter filter = Filter::Linear; // SampledTexture only
};

// Value for one BindingDesc at draw time.
struct ResourceBinding {
    u32 binding = 0;
    BufferHandle buffer;   // UniformBuffer, StorageBuffer
    TextureHandle texture; // SampledTexture
    TlasHandle tlas;       // AccelerationStructure
};

// Triangle geometry for a BLAS: positions are Float3 at offset 0 of each `vertex_stride` vertex,
// indices are u32. The buffers must stay alive (and unchanged) while the BLAS is in use.
struct BlasDesc {
    BufferHandle vertices;
    u32 vertex_count = 0;
    u32 vertex_stride = 0;
    BufferHandle indices;
    u32 index_count = 0;
    bool dynamic = false; // true => keeps persistent scratch buffer + PREFER_FAST_BUILD | ALLOW_UPDATE for per-frame refit
};

struct TlasInstance {
    BlasHandle blas;
    f32 transform[3][4]{}; // row-major 3x4 object-to-world
    u32 custom_index = 0;  // 24 bits, visible to shaders as the instance id
    u8 mask = 0xFF;
    bool non_opaque = false; // true => FORCE_NO_OPAQUE: ray queries see candidates (alpha test); default stays opaque
};

struct BufferDesc {
    usize size = 0;
    BufferUsage usage = BufferUsage::Vertex;
    const void* initial_data = nullptr; // optional, `size` bytes
    bool device_local = false;          // true => pure DEVICE_LOCAL VRAM uploaded via staging (immutable, optimal for large static geometry)
};

struct ShaderDesc {
    std::span<const u32> spirv;
    std::string entry_point = "main";
    ShaderStage stage = ShaderStage::Vertex;
};

struct VertexAttribute {
    u32 location = 0;
    VertexFormat format = VertexFormat::Float3;
    u32 offset = 0;
};

struct GraphicsPipelineDesc {
    ShaderHandle vertex_shader;
    ShaderHandle fragment_shader;
    ShaderHandle task_shader; // Optional VK_EXT_mesh_shader Task/Amplification shader
    ShaderHandle mesh_shader; // Optional VK_EXT_mesh_shader Mesh shader (when valid, replaces vertex_shader)
    u32 vertex_stride = 0;
    std::vector<VertexAttribute> attributes;
    u32 push_constant_size = 0; // visible to vertex and fragment stages, <= 128 bytes
    std::vector<BindingDesc> bindings;
    CullMode cull = CullMode::Back;
    bool depth_test = true;
    bool depth_write = true;
    CompareOp depth_compare = CompareOp::Less;
    bool depth_bias = false; // slope-scaled bias for shadow maps
    bool alpha_blend = false; // standard SRC_ALPHA / ONE_MINUS_SRC_ALPHA hardware blending
    bool wireframe = false;   // hardware VK_POLYGON_MODE_LINE when fillModeNonSolid is supported
    Format color_format = Format::BackBuffer; // Undefined => depth-only pipeline
    Format depth_format = Format::D32_Float;  // Undefined => no depth attachment
};

struct ComputePipelineDesc {
    ShaderHandle compute_shader;
    u32 push_constant_size = 0; // visible to compute stage, <= 128 bytes
    std::vector<BindingDesc> bindings;
    bool use_bindless_textures = false; // binds global Vulkan 1.4 bindless 2D texture array at set 1, binding 0
};

struct ClearValues {
    f32 color[4] = {0.0f, 0.0f, 0.0f, 1.0f}; // linear RGBA
    f32 depth = 1.0f;
};

// Attachments for a render pass. Attachments are cleared unless `load_color` preserves colour contents.
// Colour: the back buffer if `back_buffer`, else `color` if valid, else none.
// Depth: `depth` if valid, else the device's back-buffer-sized depth buffer if `default_depth`, else none.
struct RenderPassDesc {
    bool back_buffer = true;
    TextureHandle color;
    TextureHandle depth;
    bool default_depth = true;
    bool load_color = false; // preserve previous colour attachment contents (for UI overlays)
    bool load_depth = false; // preserve existing depth attachment contents (for Z-prepass reuse)
    ClearValues clear;
};

struct Extent {
    u32 width = 0;
    u32 height = 0;
};

enum class DlssQuality : u8 {
    Native = 0,           // DLAA (100% native resolution AI anti-aliasing)
    Quality = 1,          // ~66.7%
    Balanced = 2,         // ~58%
    Performance = 3,      // 50%
    UltraPerformance = 4, // 33.3%
};

struct DlssOptimalSettings {
    Extent render_extent{};
    bool valid = false;
};

struct DlssEvalDesc {
    TextureHandle color;          // HDR input at render_extent
    TextureHandle depth;          // D32_Float depth at render_extent
    TextureHandle motion_vectors; // RG16_Float (prev_px - cur_px) at render_extent
    TextureHandle output;         // HDR storage output at output_extent
    TextureHandle reactive_mask;  // optional R32_Float at render_extent: NGX "Bias Current Color" (1 = trust this frame)
    Extent render_extent{};
    Extent output_extent{};
    DlssQuality quality = DlssQuality::Quality;
    f32 jitter_x = 0.0f;          // sub-pixel jitter in render pixels [-0.5, 0.5]
    f32 jitter_y = 0.0f;
    f32 frame_time_ms = 16.6f;
    bool reset = false;
};

// NVIDIA DLSS Ray Reconstruction: neural denoiser + upscaler that replaces hand-written SVGF.
// All guide textures live at render_extent; `output` is at output_extent.
// Normals are world-space (RGBA16_Float, xyz in [-1,1]); roughness rides in normals.w
// (NGX packed-roughness mode) so no separate single-channel target is required.
struct DlssRREvalDesc {
    TextureHandle color;           // noisy HDR radiance at render_extent
    TextureHandle depth;           // D32_Float depth at render_extent
    TextureHandle motion_vectors;  // RG16_Float (prev_px - cur_px) at render_extent
    TextureHandle normals;         // RGBA16_Float world-space normal.xyz, roughness in .w
    TextureHandle diffuse_albedo;  // RGBA16_Float linear diffuse albedo at render_extent
    TextureHandle specular_albedo; // RGBA16_Float linear specular albedo (F0) at render_extent
    TextureHandle output;          // HDR storage output at output_extent
    Extent render_extent{};
    Extent output_extent{};
    DlssQuality quality = DlssQuality::Quality;
    f32 jitter_x = 0.0f;           // sub-pixel jitter in render pixels [-0.5, 0.5]
    f32 jitter_y = 0.0f;
    f32 frame_time_ms = 16.6f;
    bool reset = false;
};

// Records commands for the current frame. Valid between Device::begin_frame and end_frame.
class CommandList {
public:
    virtual ~CommandList() = default;

    virtual void begin_render_pass(const RenderPassDesc& desc) = 0;
    // Back buffer + default depth.
    void begin_render_pass(const ClearValues& clear) {
        RenderPassDesc desc;
        desc.clear = clear;
        begin_render_pass(desc);
    }
    // Sampled render targets become shader-readable when their pass ends.
    virtual void end_render_pass() = 0;

    virtual void bind_pipeline(PipelineHandle pipeline) = 0;
    // Binds descriptor set 0 of the current pipeline. Textures must not be attachments of the open pass.
    virtual void bind_resources(std::span<const ResourceBinding> resources) = 0;
    virtual void bind_vertex_buffer(BufferHandle buffer, usize offset = 0) = 0;
    virtual void bind_index_buffer(BufferHandle buffer, usize offset = 0) = 0; // u32 indices
    virtual void push_constants(const void* data, u32 size) = 0;
    virtual void set_viewport(f32 x, f32 y, f32 width, f32 height) = 0;
    virtual void set_scissor(i32 x, i32 y, u32 width, u32 height) = 0;
    virtual void draw(u32 vertex_count, u32 first_vertex = 0) = 0;
    virtual void draw_indexed(u32 index_count, u32 first_index = 0, i32 vertex_offset = 0) = 0;
    // Multi-Draw Indirect: draws `draw_count` commands starting at `offset` bytes in `buffer`.
    virtual void draw_indexed_indirect(BufferHandle buffer, usize offset, u32 draw_count,
                                       u32 stride = sizeof(DrawIndexedIndirectCommand)) = 0;
    // Hardware Mesh Shader dispatch (DeviceInfo::mesh_shaders). Inside a render pass with a mesh pipeline bound.
    virtual void draw_mesh_tasks(u32 /*group_count_x*/, u32 /*group_count_y*/ = 1, u32 /*group_count_z*/ = 1) {}
    virtual void draw_mesh_tasks_indirect(BufferHandle /*buffer*/, usize /*offset*/, u32 /*draw_count*/,
                                          u32 /*stride*/ = 12) {}

    // Ray tracing (DeviceInfo::ray_tracing). Outside render passes only.
    // Rebuilds or refits a dynamic BLAS (`BlasDesc::dynamic = true`) in-place on the current frame's command buffer.
    virtual void rebuild_blas(BlasHandle blas, BufferHandle vertices, u32 vertex_count, u32 vertex_stride,
                              BufferHandle indices, u32 index_count, bool update = false) = 0;
    // Rebuilds `tlas` from `instances` (<= its capacity); later passes in this frame may trace against it.
    virtual void build_tlas(TlasHandle tlas, std::span<const TlasInstance> instances) = 0;

    // Per-pass GPU timestamp markers (outside render passes only; no-op when !gpu_timing).
    virtual void begin_pass_timer(const char* name) = 0;
    virtual void end_pass_timer() = 0;

    // NVIDIA DLSS Super Resolution / DLAA (DeviceInfo::dlss). Outside render passes only.
    virtual bool evaluate_dlss(const DlssEvalDesc& desc) = 0;
    // NVIDIA DLSS Ray Reconstruction (DeviceInfo::dlss_rr). Outside render passes only.
    virtual bool evaluate_dlss_rr(const DlssRREvalDesc& /*desc*/) { return false; }

    // Compute dispatch & memory barrier (outside render passes only).
    virtual void dispatch(u32 group_count_x, u32 group_count_y = 1, u32 group_count_z = 1) = 0;
    virtual void dispatch_indirect(BufferHandle /*buffer*/, usize /*offset*/ = 0) {}
    virtual void compute_barrier() = 0;

    // Non-blocking GPU DMA copy from an RGBA8 texture (`transfer_src = true`) into an async readback slot.
    // Outside render passes only; zero GPU stall — completed pixels are read when that frame's fence completes!
    virtual void copy_texture_to_readback(TextureHandle /*texture*/, u32 /*slot*/) {}
};

struct GpuPassTiming {
    const char* name = "";
    f64 ms = 0.0;
};

struct UploadTelemetry {
    usize ring_capacity_bytes = 0;
    usize ring_peak_bytes = 0;
    usize total_dma_bytes = 0;
    u64 total_dma_batches = 0;
    f64 total_dma_ms = 0.0;
};

struct PipelineCacheStats {
    bool loaded_from_disk = false;
    usize disk_bytes = 0;
    u32 pipelines_compiled = 0;
    u32 batch_threads = 1;
    f64 total_compile_ms = 0.0;
};

// Which persistent binary PSO cache a pipeline batch belongs to. Path tracing gets its own
// cache file because its 14 mega-shaders add hundreds of MB of driver SASS; keeping them in
// the boot cache pushes it past the size guard and silently invalidates *everything* on the
// next launch (the "rtPathTraceFS took 13028 ms" cold-compile loop).
enum class PipelineCacheKind : u8 {
    Main,
    PathTracing,
};

struct DeviceDesc {
    // nullptr => headless: render into an offscreen target of width x height.
    platform::Window* window = nullptr;
    u32 width = 1280;
    u32 height = 720;
    bool vsync = true;
    bool validation = false; // Vulkan validation layers + debug messenger, if installed
    bool ray_tracing = true; // use hardware ray queries when available (NOVA_NO_RT=1 also disables)
};

struct DeviceInfo {
    std::string backend;    // "Vulkan"
    std::string device_name;
    std::string api_version;
    bool software = false;  // CPU implementation (e.g. lavapipe)
    bool validation = false;
    bool gpu_timing = false; // timestamp queries supported
    bool ray_tracing = false;  // acceleration structures + inline ray queries in fragment shaders
    bool mesh_shaders = false; // VK_EXT_mesh_shader (hardware Task + Mesh shaders)
    bool int64_atomics = false; // Vulkan 1.2 shaderBufferInt64Atomics (64-bit Visibility Buffer SW Rasterizer)
    bool cluster_acceleration_structure = false; // VK_NV_cluster_acceleration_structure (RTX Mega Geometry)
    bool dlss = false;         // NVIDIA NGX DLSS Super Resolution / DLAA supported and initialized
    bool dlss_rr = false;      // NVIDIA NGX DLSS Ray Reconstruction (neural denoiser) available
    bool bindless_textures = false; // Vulkan 1.2+ descriptor indexing global bindless 2D texture array (set 1, binding 0)
};

class Device {
public:
    // Returns nullptr (logged) when no suitable GPU/driver is available.
    [[nodiscard]] static std::unique_ptr<Device> create(const DeviceDesc& desc);
    virtual ~Device() = default;

    [[nodiscard]] virtual const DeviceInfo& info() const noexcept = 0;
    [[nodiscard]] virtual Extent back_buffer_extent() const noexcept = 0;

    [[nodiscard]] virtual BufferHandle create_buffer(const BufferDesc& desc) = 0;
    // Host-visible write / readback; caller must ensure the GPU is not reading/writing the range this frame.
    virtual void update_buffer(BufferHandle buffer, const void* data, usize size, usize offset = 0) = 0;
    virtual void read_buffer(BufferHandle buffer, void* dst, usize size, usize offset = 0) = 0;
    [[nodiscard]] virtual ShaderHandle create_shader(const ShaderDesc& desc) = 0;
    [[nodiscard]] virtual PipelineHandle create_graphics_pipeline(const GraphicsPipelineDesc& desc) = 0;
    [[nodiscard]] virtual PipelineHandle create_compute_pipeline(const ComputePipelineDesc& desc) = 0;
    // Uploads tightly-packed raw pixel/layer data to a storage/sampled texture (outside begin_frame/end_frame).
    virtual void upload_texture_raw(TextureHandle texture, const void* data, usize bytes) = 0;
    // Compiles a batch of graphics pipelines in parallel across CPU cores using the persistent binary PSO cache.
    // `kind` selects the cache file: path-tracing pipelines live in their own cache so they never evict the
    // boot-time RT/raster entries (and vice versa).
    [[nodiscard]] virtual std::vector<PipelineHandle>
    create_graphics_pipelines_batch(std::span<const GraphicsPipelineDesc> descs,
                                    PipelineCacheKind kind = PipelineCacheKind::Main) = 0;
    [[nodiscard]] virtual PipelineCacheStats pipeline_cache_stats() const noexcept = 0;
    virtual void flush_pipeline_cache(PipelineCacheKind kind = PipelineCacheKind::Main) = 0;
    // Signals any background parallel PSO batch compile to stop picking up new pipelines (fast clean exit).
    virtual void cancel_pipeline_builds() noexcept {}
    // Re-enables parallel PSO batch builds after all cancelled workers have joined (e.g. creating a new WorldRenderer).
    virtual void reset_pipeline_builds() noexcept {}
    [[nodiscard]] virtual TextureHandle create_texture(const TextureDesc& desc) = 0;
    // Destruction waits for the GPU to go idle (simple and safe; fine outside the hot path).
    virtual void destroy(BufferHandle handle) = 0;
    virtual void destroy(ShaderHandle handle) = 0;
    virtual void destroy(PipelineHandle handle) = 0;
    virtual void destroy(TextureHandle handle) = 0;

    // Ray tracing (DeviceInfo::ray_tracing); invalid handles / 0 otherwise. BLAS builds complete
    // before returning (outside begin_frame/end_frame). Buffer addresses are for shader pointers.
    [[nodiscard]] virtual BlasHandle create_blas(const BlasDesc& desc) = 0;
    // Batched zero-stall BLAS creation + compaction (1-2 GPU submissions, zero vkDeviceWaitIdle!).
    [[nodiscard]] virtual std::vector<BlasHandle> create_blases_batch(std::span<const BlasDesc> descs) {
        std::vector<BlasHandle> out;
        out.reserve(descs.size());
        for (const BlasDesc& d : descs) {
            out.push_back(create_blas(d));
        }
        return out;
    }
    [[nodiscard]] virtual TlasHandle create_tlas(u32 max_instances) = 0;
    [[nodiscard]] virtual u64 buffer_address(BufferHandle buffer) = 0;
    // Returns the global bindless descriptor index (set 1, binding 0) for a sampled 2D texture, or 0 if unavailable.
    [[nodiscard]] virtual u32 bindless_texture_index(TextureHandle /*handle*/) const noexcept { return 0; }
    virtual void destroy(BlasHandle handle) = 0;
    virtual void destroy(TlasHandle handle) = 0;

    // Frames the CPU may record ahead of the GPU; per-frame buffers need this many copies.
    [[nodiscard]] virtual u32 frames_in_flight() const noexcept = 0;

    // Waits until the next frame-in-flight GPU slot is ready. Call right before polling input
    // so mouse/camera samples are latched just in time instead of queuing behind GPU stalls.
    virtual void wait_frame_ready() = 0;

    // Returns nullptr when the frame must be skipped (e.g. minimized window).
    [[nodiscard]] virtual CommandList* begin_frame() = 0;
    virtual void end_frame() = 0;
    // Call after the window size changes; the swapchain is also recreated lazily when stale.
    virtual void resize(u32 width, u32 height) = 0;
    virtual void wait_idle() = 0;
    // Batches subsequent buffer/texture/BLAS uploads (outside begin_frame/end_frame) into a single
    // command buffer submission instead of stalling per resource. Safe to nest.
    // `initial_data` pointers passed to create_buffer/create_texture are memcpy'd into staging memory
    // immediately before returning, so callers may safely free CPU source buffers before end_upload_batch().
    virtual void begin_upload_batch() = 0;
    virtual void end_upload_batch() = 0;

    // GPU time of the most recently completed frame in ms (negative until available).
    [[nodiscard]] virtual f64 last_gpu_frame_ms() const noexcept = 0;
    // Per-pass GPU timings of the most recently completed frame (empty until available).
    [[nodiscard]] virtual std::span<const GpuPassTiming> last_gpu_pass_timings() const noexcept = 0;
    // Persistent GPU Ring Staging & DMA throughput telemetry (NOVA HYPER-FORGE).
    [[nodiscard]] virtual UploadTelemetry upload_telemetry() const noexcept { return {}; }
    // Live hardware VRAM consumption & budget (queried via VK_EXT_memory_budget when supported).
    struct VramStats {
        u64 used_bytes = 0;
        u64 budget_bytes = 0;
        u64 total_bytes = 0;
    };
    [[nodiscard]] virtual VramStats vram_stats() const noexcept { return {}; }
    // Texture VRAM breakdown + projected savings of mip streaming (always-resident mip tail <= N px).
    // "Asset" textures = sampled 2D textures created from initial data (the streaming candidates).
    struct TextureMemoryStats {
        u32 total_textures = 0;
        u64 total_bytes = 0;            // every live texture allocation (render targets included)
        u32 asset_textures = 0;
        u64 asset_bytes = 0;            // resident footprint of asset textures today (full mip chains)
        u32 asset_textures_over_1k = 0; // asset textures whose largest side > 1024
        u64 asset_bytes_cap_2048 = 0;   // projected asset footprint if mips > 2048 px were not resident
        u64 asset_bytes_cap_1024 = 0;
        u64 asset_bytes_cap_512 = 0;
        u64 asset_bytes_cap_256 = 0;
        // Mip streaming (render item 4.B): BC asset textures whose full mip chain is in the .ntex cache.
        u32 streamable_textures = 0;
        u64 streamable_full_bytes = 0;     // their size with every mip resident
        u64 streamable_resident_bytes = 0; // what they occupy now
    };
    [[nodiscard]] virtual TextureMemoryStats texture_memory_stats() const noexcept { return {}; }
    // Buffer and acceleration-structure memory (mesh streaming, render item 6: where does geometry VRAM go?).
    struct GeometryMemoryStats {
        u64 vertex_bytes = 0;   // device-local, by BufferUsage
        u64 index_bytes = 0;
        u64 storage_bytes = 0;
        u64 uniform_bytes = 0;
        u64 indirect_bytes = 0;
        u64 host_visible_bytes = 0; // every host-visible buffer (system RAM on most GPUs)
        u32 blas_count = 0;
        u64 blas_bytes = 0;
        u64 blas_scratch_bytes = 0; // kept for refittable (dynamic) BLASes
        u32 tlas_count = 0;
        u64 tlas_bytes = 0;         // storage + scratch + instance arrays
    };
    [[nodiscard]] virtual GeometryMemoryStats geometry_memory_stats() const noexcept { return {}; }
    [[nodiscard]] virtual u64 buffer_bytes(BufferHandle /*buffer*/) const noexcept { return 0; }
    [[nodiscard]] virtual u64 blas_bytes(BlasHandle /*blas*/) const noexcept { return 0; }

    // ---- Texture mip streaming (render item 4.B) ----
    // A streamable texture keeps only mips [resident_first_mip, mip_levels) of its full chain in VRAM. Mip indices
    // here always count from the full-resolution image (0 = full size). Sharper mips are read back from the .ntex
    // cache on a worker thread; dropping mips reallocates the image smaller. The texture handle and its bindless
    // index never change, so materials need no update.
    struct TextureStreamInfo {
        bool streamable = false;
        u32 full_width = 0;
        u32 full_height = 0;
        u32 mip_levels = 0;          // full chain
        u32 resident_first_mip = 0;  // largest mip in VRAM now
        u32 target_first_mip = 0;    // last request (== resident when idle)
        u32 tail_first_mip = 0;      // the always-resident tail starts here (requests are clamped to it)
        u32 block_bytes = 0;         // bytes per 4x4 block (8 = BC1, 16 = BC3/BC5/BC7)
        bool busy = false;           // a load or swap is in flight
    };
    [[nodiscard]] virtual TextureStreamInfo texture_stream_info(TextureHandle /*texture*/) const noexcept { return {}; }
    // Asks for mips [first_mip, mip_levels) to be resident (clamped to [0, tail_first_mip]). Cheap; the work happens
    // in pump_texture_streaming(). A new request replaces an older one that has not started yet.
    virtual void request_texture_mips(TextureHandle /*texture*/, u32 /*first_mip*/) {}
    struct TextureStreamPump {
        u32 promoted = 0;          // textures that got sharper this call
        u32 evicted = 0;           // textures that dropped mips this call
        u64 uploaded_bytes = 0;    // new mip data copied to VRAM this call
        u32 loads_in_flight = 0;   // disk reads still running
        u32 swaps_pending = 0;     // reallocated images waiting for in-flight frames before the old one is freed
        u64 disk_bytes_read = 0;   // cumulative .ntex bytes read for streaming
        u32 missing_sources = 0;   // cumulative requests refused because the .ntex file is gone
    };
    // Applies finished loads and pending mip drops. Call outside begin_frame/end_frame, once per frame.
    // max_upload_bytes caps the new mip data copied to VRAM by this call (finished loads beyond it wait).
    virtual TextureStreamPump pump_texture_streaming(u64 /*max_upload_bytes*/) { return {}; }
    // On: BC textures that hit the .ntex cache are created with only their mip tail (largest side <= tail_px)
    // resident, and every BC texture becomes streamable once its .ntex file exists. Off: textures load whole
    // (requests still work for textures created while it was on).
    virtual void set_texture_streaming(bool /*enabled*/, u32 /*tail_px*/ = 256u) {}

    // Present mode, switched at the next begin_frame (the swapchain is recreated). On: FIFO, every frame waits for
    // the display's refresh, so a frame that misses one refresh waits for the next (on a 165 Hz screen 6.1 ms
    // becomes 12.1 ms). Off: MAILBOX (uncapped, no tearing) or IMMEDIATE where MAILBOX is missing.
    virtual void set_vsync(bool /*on*/) {}
    [[nodiscard]] virtual bool vsync() const noexcept { return true; }
    [[nodiscard]] virtual const char* present_mode_name() const noexcept { return "none"; }
    [[nodiscard]] virtual bool texture_streaming() const noexcept { return false; }
    // Validation-layer errors reported so far (always 0 without validation).
    [[nodiscard]] virtual u32 validation_error_count() const noexcept = 0;
    // True once the GPU is lost (driver reset, GPU fault, TDR). Vulkan cannot recover from it: every later
    // begin_frame() returns nullptr, so the app should save what it can and exit instead of showing a frozen image.
    [[nodiscard]] virtual bool is_device_lost() const noexcept { return false; }

    // Headless only: copies the last rendered frame as tightly packed RGBA8 (sRGB) pixels.
    [[nodiscard]] virtual bool read_back(std::vector<u8>& rgba) = 0;

    // Copies any texture created with `transfer_src = true` (windowed or headless) back to CPU memory.
    // Supports RGBA8_sRGB/Unorm (4 Bpp), RGBA16_Float (8 Bpp), and RGBA32_Float (16 Bpp).
    [[nodiscard]] virtual bool readback_texture(TextureHandle /*texture*/, std::vector<u8>& /*bytes*/,
                                                u32& /*width*/, u32& /*height*/, Format& /*format*/) {
        return false;
    }

    // Zero-stall async persistent-mapped RGBA8 readback ring for real-time streaming video recording.
    [[nodiscard]] virtual bool init_async_readback(u32 /*width*/, u32 /*height*/) { return false; }
    virtual void shutdown_async_readback() {}
    [[nodiscard]] virtual u32 current_frame_slot() const noexcept { return 0; }
    [[nodiscard]] virtual const u8* map_async_readback(u32 /*slot*/, u32& /*width*/, u32& /*height*/) const noexcept {
        return nullptr;
    }

    // Queries NVIDIA NGX DLSS optimal internal render resolution for the given output size & quality.
    [[nodiscard]] virtual DlssOptimalSettings dlss_optimal_settings(Extent output_extent, DlssQuality quality) = 0;
    // Create/recreate the DLSS feature safely outside begin_frame/end_frame on a dedicated one-shot command buffer.
    virtual bool prepare_dlss(Extent render_extent, Extent output_extent, DlssQuality quality) {
        (void)render_extent; (void)output_extent; (void)quality;
        return false;
    }
    // Create/recreate the DLSS Ray Reconstruction feature (same safe one-shot pattern as prepare_dlss).
    virtual bool prepare_dlss_rr(Extent render_extent, Extent output_extent, DlssQuality quality) {
        (void)render_extent; (void)output_extent; (void)quality;
        return false;
    }
};

} // namespace nova::rhi
