#pragma once

// NOVA Geometry (VGEO) — Phase 1:
// Crack-free Hierarchical Cluster DAG (meshlets <= 64 verts / 124 tris),
// built with meshoptimizer (meshopt_buildMeshlets + meshopt_optimizeMeshlet +
// meshopt_partitionClusters + meshopt_simplifyWithAttributes with per-seam vertex_lock,
// LockBorder & Normal+UV attribute weights), backface normal cones, 16-byte quantized
// compact cluster vertices + 8-bit local meshlet indices, cached on disk as .vgeo v3.

#include "nova/math/math.hpp"
#include "nova/renderer/mesh.hpp"
#include "nova/renderer/model.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace nova::renderer {

struct VGeoSphere {
    math::Vec3 center{0.0f, 0.0f, 0.0f};
    f32 radius = 0.0f;
};

// 16-byte GPU-ready quantized cluster vertex (4.0x smaller than 64-byte Vertex).
// Positions are 16-bit UNORM within the cluster's local AABB (`quant_min + q/65535 * quant_extent`).
// Normals and tangents use octahedral SNORM8 encoding; UVs use IEEE-754 binary16 (float16).
struct VGeoCompactVertex {
    u16 pos[3]{0, 0, 0};        // 6B: quantized [0..65535] within cluster AABB
    u16 uv[2]{0, 0};            // 4B: IEEE-754 binary16 (half float)
    i8 oct_normal[2]{0, 0};     // 2B: octahedral SNORM8 unit normal
    i8 oct_tangent[2]{0, 0};    // 2B: octahedral SNORM8 unit tangent
    u8 tangent_sign = 255u;     // 1B: 0 -> -1.0f, 255 -> +1.0f
    u8 flags = 0u;              // 1B: bit 0 = has valid tangent
};
static_assert(sizeof(VGeoCompactVertex) == 16);

// One cluster node in the crack-free LOD DAG (144 bytes exact = 9 x vec4, std430-aligned for GPU Task/Mesh Shaders).
// Cut invariant: draw cluster iff project_error(lod_self, self_error) <= thresh
//                              && project_error(lod_parent, parent_error) > thresh.
struct VGeoCluster {
    VGeoSphere cull{};                  // tight meshlet bounding sphere (frustum & HZB culling)
    VGeoSphere lod_self{};              // shared group sphere that produced this cluster
    VGeoSphere lod_parent{};            // shared group sphere that simplified this cluster away
    math::Vec3 cone_apex{0, 0, 0};      // meshopt_Bounds perspective backface cone apex
    f32 cone_cutoff = 1.0f;             // >= 1.0f disables backface cone culling (degenerate cone)
    math::Vec3 cone_axis{0, 0, 0};      // unit cone axis (meshopt_Bounds)
    u32 cone_packed = 0x7F000000u;      // packed s8(axis.x, axis.y, axis.z, cutoff) for GPU shaders
    math::Vec3 quant_min{0, 0, 0};      // cluster AABB min for 16-bit position dequantization
    f32 self_error = 0.0f;              // 0 for leaf clusters
    math::Vec3 quant_extent{0, 0, 0};   // cluster AABB extent (max - min)
    f32 parent_error = 1.0e30f;         // >= 1e29 for roots
    u32 index_offset = 0;               // offset into VGeoAsset::indices (Mega Index Buffer)
    u32 index_count = 0;                // <= 124 * 3
    u32 compact_vertex_offset = 0;      // offset into VGeoAsset::compact_vertices
    u32 compact_vertex_count = 0;       // <= 64
    u32 compact_tri_offset = 0;         // offset into VGeoAsset::compact_triangles (u8 local indices)
    u32 material_slot = 0;              // index into VGeoAsset::slices
    u32 level = 0;
    u32 two_sided = 0;
};
static_assert(sizeof(VGeoCluster) == 144);

// One static material slice inside VGeoAsset (used for both RT BLAS construction and grouped rendering).
struct VGeoMaterialSlice {
    i32 source_material = -1;      // index into ModelData::materials (-1 = default)
    u32 two_sided = 0;
    u32 cluster_offset = 0;        // contiguous range in VGeoAsset::clusters
    u32 cluster_count = 0;
    u32 rt_index_offset = 0;       // leaf index range inside VGeoAsset::rt_indices for static BLAS
    u32 rt_index_count = 0;
    u32 rt_min_vertex = 0;
    u32 rt_vertex_count = 0;
};

// One 64 KB Virtual Cluster Streaming Page (Phase 6: Root pages stay permanently resident; detail pages stream on demand).
struct VGeoPageInfo {
    u32 cluster_offset = 0;      // contiguous cluster range in VGeoAsset::clusters
    u32 cluster_count = 0;
    u32 compact_vert_offset = 0; // range in VGeoAsset::compact_vertices
    u32 compact_vert_count = 0;
    u32 compact_tri_offset = 0;  // byte offset in VGeoAsset::compact_triangles
    u32 compact_tri_bytes = 0;
    u32 min_level = 0;
    u32 max_level = 0;
    u64 disk_offset = 0;         // byte offset inside .vgeo v4 file for O(1) direct page seek
    u32 disk_bytes = 0;          // total bytes on disk (compact_verts + compact_tris)
    u32 is_root = 0;             // 1 => permanently resident root page (never evicted!)
};

struct VGeoAsset {
    std::vector<Vertex> vertices;                   // Mega Vertex Buffer (for RT BLAS & MDI path)
    std::vector<u32> indices;                       // Mega Index Buffer (all DAG levels packed)
    std::vector<VGeoCluster> clusters;              // sorted contiguously by material_slot
    std::vector<u32> rt_indices;                    // static leaf indices for RT BLAS
    std::vector<VGeoMaterialSlice> slices;          // one per unique (material, two_sided)
    std::vector<VGeoCompactVertex> compact_vertices; // 16-byte quantized per-cluster vertices (4x smaller)
    std::vector<u8> compact_triangles;              // 8-bit local meshlet triangle indices (4x smaller)
    std::vector<VGeoPageInfo> pages;                // Phase 6: 64 KB virtual streaming pages (root + detail)
    math::Vec3 bounds_min{0.0f, 0.0f, 0.0f};
    math::Vec3 bounds_max{0.0f, 0.0f, 0.0f};
    u32 leaf_triangles = 0;
    u32 total_triangles = 0;
    u32 max_level = 0;
};

// Fixed-VRAM-budget LRU Virtual Cluster Streaming Pool (Phase 6).
struct VGeoStreamStats {
    u32 total_pages = 0;
    u32 resident_pages = 0;
    usize resident_bytes = 0;
    usize vram_budget_bytes = 0;
    u64 page_faults = 0;
    u64 evictions = 0;
};

class VGeoStreamPool {
public:
    explicit VGeoStreamPool(usize vram_budget_bytes = 256ull * 1024ull * 1024ull) noexcept;

    void set_budget(usize vram_budget_bytes) noexcept { budget_bytes_ = vram_budget_bytes; }
    // Registers an asset's page table and pins its root page(s) immediately (zero frame-0 pop-in).
    void register_asset(u32 asset_id, std::span<const VGeoPageInfo> pages,
                        std::filesystem::path cache_path = {});
    // Touches a page for `frame_idx`; returns true if resident (or faulted in within budget), false if deferred.
    bool request_page(u32 asset_id, u32 page_idx, u64 frame_idx);
    [[nodiscard]] bool is_page_resident(u32 asset_id, u32 page_idx) const noexcept;
    // Evicts oldest non-root pages until resident_bytes <= budget_bytes_. Returns number of evicted pages.
    u32 evict_to_budget(u64 current_frame) noexcept;
    [[nodiscard]] VGeoStreamStats stats() const noexcept;

private:
    struct PageEntry {
        u32 asset_id = 0;
        u32 page_idx = 0;
        u32 bytes = 0;
        bool is_root = false;
        bool resident = false;
        u64 last_used_frame = 0;
    };
    usize budget_bytes_ = 256ull * 1024ull * 1024ull;
    usize resident_bytes_ = 0;
    u64 page_faults_ = 0;
    u64 evictions_ = 0;
    std::vector<PageEntry> entries_;
};

// Direct O(1) disk read of a single 64 KB virtual streaming page from a .vgeo v4 cache file.
[[nodiscard]] bool read_vgeo_page(const std::filesystem::path& cache_path, const VGeoPageInfo& page,
                                  std::vector<VGeoCompactVertex>& out_verts, std::vector<u8>& out_tris);

using VGeoProgressFn = std::function<void(f32 progress, std::string_view stage)>;

// Pack / unpack a single cluster vertex with cluster-local 16-bit position quantization,
// octahedral SNORM8 normal/tangent encoding, and IEEE-754 half-float UVs.
[[nodiscard]] VGeoCompactVertex pack_vgeo_compact_vertex(const Vertex& v, const math::Vec3& quant_min,
                                                         const math::Vec3& quant_extent) noexcept;
[[nodiscard]] Vertex unpack_vgeo_compact_vertex(const VGeoCompactVertex& cv, const math::Vec3& quant_min,
                                                const math::Vec3& quant_extent) noexcept;

// Exact perspective backface cone rejection test (meshoptimizer convention, object space).
// Returns true iff every triangle in the cluster faces away from `cam_local`.
[[nodiscard]] inline bool vgeo_cluster_backface_culled(const VGeoCluster& c, const math::Vec3& cam_local) noexcept {
    if (c.two_sided != 0u || c.cone_cutoff >= 1.0f) {
        return false;
    }
    const math::Vec3 v = c.cone_apex - cam_local;
    const f32 vlen = math::length(v);
    return vlen > 1e-6f && math::dot(v, c.cone_axis) >= c.cone_cutoff * vlen;
}

// Cooks a ModelData (already loaded from GLB/glTF) into a crack-free NOVA Geometry Cluster DAG,
// baking `norm_xf * prim.transform` into vertices while preserving normals, UVs, tangents & materials.
[[nodiscard]] VGeoAsset cook_vgeo(ModelData& model, const math::Mat4& norm_xf,
                                  const VGeoProgressFn& on_progress = {},
                                  const std::atomic<bool>* cancel = nullptr);

// Binary disk cache (.vgeo v3) keyed by source file size + mtime + scale fingerprint.
struct VGeoCacheInfo {
    f32 scale_fingerprint = 1.0f;
    math::Vec3 bounds_min{0.0f, 0.0f, 0.0f};
    math::Vec3 bounds_max{0.0f, 0.0f, 0.0f};
};
[[nodiscard]] bool peek_vgeo_cache_info(const std::filesystem::path& cache_path, u64 source_size,
                                        i64 source_mtime, VGeoCacheInfo& out);
[[nodiscard]] bool save_vgeo_cache(const std::filesystem::path& cache_path, u64 source_size,
                                   i64 source_mtime, f32 scale_fingerprint, const VGeoAsset& asset);
[[nodiscard]] bool load_vgeo_cache(const std::filesystem::path& cache_path, u64 source_size,
                                   i64 source_mtime, f32 scale_fingerprint, VGeoAsset& out);

} // namespace nova::renderer
