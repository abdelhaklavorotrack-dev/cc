#pragma once

// NOVA Auto-LOD: fast O(V + T) Quadric-Error-Minimizing (QEM) spatial vertex clustering
// with normal-axis preservation for crisp architectural corners and tight bounding spheres.

#include "nova/math/math.hpp"
#include "nova/renderer/mesh.hpp"

#include <vector>

namespace nova::renderer {

struct BoundingSphere {
    math::Vec3 center{0.0f, 0.0f, 0.0f};
    f32 radius = 0.0f;
};

struct MeshLod {
    MeshData mesh;
    f32 geometric_error = 0.0f; // local-space error in metres for screen-space pixel projection
};

// Computes a tight bounding sphere (centroid + max vertex distance) for `mesh`.
[[nodiscard]] BoundingSphere compute_bounding_sphere(const MeshData& mesh) noexcept;

// Generates up to 3 progressively coarser LODs (LOD1..LOD3) for `src` using QEM vertex clustering.
// Returns an empty vector for small meshes (< min_triangles) where LODs do not pay off.
[[nodiscard]] std::vector<MeshLod> generate_mesh_lods(const MeshData& src, u32 min_triangles = 600);

} // namespace nova::renderer
