#pragma once

// CPU-side 3D asset data (decoded, renderer-agnostic) and the glTF 2.0 importer.

#include "nova/math/math.hpp"
#include "nova/renderer/mesh.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nova::renderer {

// Tightly packed RGBA8 pixels, top row first.
struct ImageData {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> rgba;
};

enum class AlphaMode : u8 { Opaque, Mask, Blend };

// glTF metallic-roughness material. Image indices refer to ModelData::images; -1 = none.
struct MaterialData {
    std::string name;
    math::Vec4 base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
    f32 metallic_factor = 1.0f;
    f32 roughness_factor = 1.0f;
    math::Vec3 emissive_factor{0.0f, 0.0f, 0.0f};
    f32 normal_scale = 1.0f;
    f32 occlusion_strength = 1.0f;
    AlphaMode alpha_mode = AlphaMode::Opaque;
    f32 alpha_cutoff = 0.5f;
    bool double_sided = false;
    // glTF 2.0 PBR extensions (KHR_materials_ior / specular / clearcoat / transmission / sheen)
    f32 ior = 1.5f;
    f32 specular_factor = 1.0f;
    f32 clearcoat_factor = 0.0f;
    f32 clearcoat_roughness = 0.0f;
    f32 transmission_factor = 0.0f;
    // KHR_materials_volume: light crossing the body keeps attenuation_color after attenuation_distance metres
    // (0 = clear). thin_walled: the extension says thickness 0, i.e. a sheet with no inside (window pane).
    math::Vec3 attenuation_color{1.0f, 1.0f, 1.0f};
    f32 attenuation_distance = 0.0f;
    f32 thickness_factor = 0.0f;
    bool thin_walled = false;
    f32 sheen_roughness = 0.0f;
    math::Vec3 sheen_color{0.0f, 0.0f, 0.0f};
    i32 base_color_image = -1;         // sRGB
    i32 metallic_roughness_image = -1; // linear: G = roughness, B = metallic
    i32 normal_image = -1;             // linear, tangent space
    i32 occlusion_image = -1;          // linear: R
    i32 emissive_image = -1;           // sRGB
};

// Conversion guard. Some exporters (e.g. Sketchfab spec/gloss -> metal/rough conversions) write a metallic map
// that is 100% metal over the WHOLE texture for cloth, skin or plastic; a genuinely all-metal surface uses
// metallic_factor alone. Such a map turns the material into a dark, noisy mirror (fur coat rendered as chrome).
// True when the material's metallic channel (B) is >= 0.96 at every one of 32x32 samples.
[[nodiscard]] inline bool metallic_map_uniformly_metal(const MaterialData& m, const std::vector<struct ImageData>& images) noexcept;
// metallic_factor to render with: 0 for a uniformly-metal map on a material not named as a metal, else unchanged.
[[nodiscard]] inline f32 effective_metallic_factor(const MaterialData& m, const std::vector<struct ImageData>& images) noexcept;

// One glTF primitive. Vertices are in mesh space; `transform` is the owning node's world matrix.
// Every vertex has a unit normal, a uv (0,0 if absent) and a tangent (generated when absent and
// the primitive has uvs). Vertex colour rgb = COLOR_0 (or white), a = 0.
// Skinned primitives (skin >= 0) ignore `transform`: positions come from the skin's joints
// (see animation.hpp), with up to four influences per vertex in `joints` / `weights`.
struct ModelPrimitive {
    MeshData mesh;
    i32 material = -1; // index into ModelData::materials; -1 = default material
    math::Mat4 transform = math::Mat4::identity();
    i32 node = -1;     // owning node
    i32 skin = -1;     // index into ModelData::skins
    std::vector<std::array<u16, 4>> joints; // skin-joint indices (into SkinData::joints)
    std::vector<math::Vec4> weights;         // normalized to sum 1
};

// Scene-graph node in its rest (non-animated) state. Matrix-only nodes are decomposed to TRS.
struct NodeData {
    std::string name;
    i32 parent = -1;
    math::Vec3 translation{0.0f, 0.0f, 0.0f};
    math::Quat rotation;
    math::Vec3 scale{1.0f, 1.0f, 1.0f};
};

struct SkinData {
    std::string name;
    std::vector<i32> joints;             // node indices
    std::vector<math::Mat4> inverse_bind; // one per joint
};

enum class AnimPath : u8 { Translation, Rotation, Scale };
enum class AnimInterpolation : u8 { Linear, Step, CubicSpline };

// Keyframes for one node property. Values are xyz (+w for rotations); for CubicSpline each key
// stores three values: in-tangent, value, out-tangent.
struct AnimChannel {
    i32 node = -1;
    AnimPath path = AnimPath::Translation;
    AnimInterpolation interpolation = AnimInterpolation::Linear;
    std::vector<f32> times;
    std::vector<math::Vec4> values;
};

struct AnimationData {
    std::string name;
    f32 duration = 0.0f; // last key time over all channels
    std::vector<AnimChannel> channels;
};

struct ModelData {
    std::vector<ImageData> images;
    std::vector<MaterialData> materials;
    std::vector<ModelPrimitive> primitives;
    std::vector<NodeData> nodes;
    std::vector<SkinData> skins;
    std::vector<AnimationData> animations;
    // Axis-aligned bounds of all primitives after their node transforms (rest pose).
    math::Vec3 bounds_min{0.0f, 0.0f, 0.0f};
    math::Vec3 bounds_max{0.0f, 0.0f, 0.0f};

    [[nodiscard]] i32 find_node(std::string_view name) const noexcept;
    [[nodiscard]] i32 find_animation(std::string_view name) const noexcept; // exact or suffix match
};

using LoadProgressFn = std::function<void(f32 progress, std::string_view stage)>;

// Live telemetry for NOVA HYPER-FORGE heterogeneous loading (Zero-Copy MMAP + Multi-Core CPU DAG + GPU Ring DMA).
struct HyperForgeStats {
    u64 file_bytes = 0;
    u32 cpu_workers = 1;
    bool zero_copy_mmap = false;
    u32 total_textures = 0;
    u32 decoded_textures = 0;
    u32 total_primitives = 0;
    f64 mmap_ms = 0.0;
    f64 geometry_ms = 0.0;
    f64 textures_ms = 0.0;
};

struct StreamedTexture {
    i32 image_index = -1;
    ImageData image;
};

// NOVA HYPER-FORGE Cooperative Progressive GLB/glTF Streamer:
//   1. Zero-Copy Windows Memory-Mapped I/O (maps GLB BIN chunk directly into virtual memory in <0.5 ms).
//   2. Lane 0 (All CPU cores): parallel work-stealing primitive extraction + normal/tangent + AABB reduction.
//   3. Lane 1 (Background CPU pool): priority-ordered (BaseColor -> Normal -> MR -> Emissive -> AO) parallel texture
//      decoding streaming directly to the GPU Ring Staging Buffer while the 3D model is ALREADY live on screen!
class GlbHyperStream {
public:
    GlbHyperStream();
    ~GlbHyperStream();
    GlbHyperStream(const GlbHyperStream&) = delete;
    GlbHyperStream& operator=(const GlbHyperStream&) = delete;

    bool start(const std::filesystem::path& path, u32 max_texture_dim = 4096,
               const LoadProgressFn& on_progress = {}, std::atomic<bool>* external_cancel = nullptr,
               bool skip_geometry = false, bool defer_textures = false);

    // Releases deferred Lane 1 background texture decoding (idempotent; no-op if already running).
    void start_texture_streaming();

    [[nodiscard]] bool geometry_ready() const noexcept;
    [[nodiscard]] bool failed() const noexcept;
    [[nodiscard]] std::string error() const;

    // Moves the extracted geometry + materials metadata (images[] empty; textures stream via pop_decoded_texture).
    [[nodiscard]] ModelData take_geometry();

    // Non-blocking pop of the next priority-decoded texture ready for GPU Ring DMA hot-swap.
    bool pop_decoded_texture(StreamedTexture& out);

    [[nodiscard]] bool all_textures_done() const noexcept;
    [[nodiscard]] HyperForgeStats stats() const noexcept;

    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Loads a .gltf (external or data-URI buffers/images) or .glb file (Zero-Copy mmap + multi-core primitives & textures).
// Supports triangle primitives, indexed or not, any accessor component type, and PNG/JPEG images. Images larger than
// `max_texture_dim` (0 = unlimited) are box-downscaled on load to keep RAM/VRAM bounded.
// On failure returns nullopt and, if `error` is non-null, a human-readable reason.
// FBX (binary + ASCII, 6.x-7.x) and OBJ (+ .mtl) importer (ufbx). Same ModelData as load_gltf, in glTF conventions
// (Y-up, meters, uv v=0 at top): meshes split per material, PBR materials with embedded or nearby textures, node
// hierarchy, skins (top-4 weights) and every animation stack baked to TRS keys. Animation-only FBX (Mixamo
// "Without Skin") load with no primitives.
[[nodiscard]] std::optional<ModelData> load_fbx_or_obj(const std::filesystem::path& path, std::string* error = nullptr,
                                                       u32 max_texture_dim = 4096);
// Any supported 3D file, chosen by extension: .glb .gltf .fbx .obj
[[nodiscard]] std::optional<ModelData> load_model(const std::filesystem::path& path, std::string* error = nullptr,
                                                  u32 max_texture_dim = 4096, const LoadProgressFn& on_progress = {});
[[nodiscard]] bool is_supported_model_file(const std::filesystem::path& path);

[[nodiscard]] std::optional<ModelData> load_gltf(const std::filesystem::path& path, std::string* error = nullptr,
                                                 u32 max_texture_dim = 4096,
                                                 const LoadProgressFn& on_progress = {});

inline bool metallic_map_uniformly_metal(const MaterialData& m, const std::vector<ImageData>& images) noexcept {
    if (m.metallic_factor <= 0.5f || m.metallic_roughness_image < 0 ||
        static_cast<std::size_t>(m.metallic_roughness_image) >= images.size()) {
        return false;
    }
    const ImageData& im = images[static_cast<std::size_t>(m.metallic_roughness_image)];
    if (im.width == 0u || im.height == 0u || im.rgba.size() < static_cast<std::size_t>(im.width) * im.height * 4u) return false;
    for (u32 gy = 0; gy < 32u; ++gy) {
        const u32 y = std::min(im.height - 1u, (gy * im.height + im.height / 2u) / 32u);
        for (u32 gx = 0; gx < 32u; ++gx) {
            const u32 x = std::min(im.width - 1u, (gx * im.width + im.width / 2u) / 32u);
            if (im.rgba[(static_cast<std::size_t>(y) * im.width + x) * 4u + 2u] < 245u) return false;
        }
    }
    return true;
}

inline f32 effective_metallic_factor(const MaterialData& m, const std::vector<ImageData>& images) noexcept {
    if (!metallic_map_uniformly_metal(m, images)) return m.metallic_factor;
    std::string n = m.name;
    for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (const char* kw : {"metal", "chrome", "steel", "iron", "gold", "silver", "copper", "alumin", "brass", "bronze"}) {
        if (n.find(kw) != std::string::npos) return m.metallic_factor;
    }
    return 0.0f;
}

} // namespace nova::renderer
