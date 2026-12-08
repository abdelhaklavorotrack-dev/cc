#pragma once

#include "nova/math/math.hpp"
#include "nova/renderer/mesh.hpp"

#include <utility>
#include <vector>

namespace nova::renderer {

// Canonical undirected edge (always a < b).
struct PolyEdge {
    u32 a = 0;
    u32 b = 0;

    static constexpr PolyEdge make(u32 u, u32 v) noexcept {
        return (u < v) ? PolyEdge{u, v} : PolyEdge{v, u};
    }
    [[nodiscard]] constexpr bool valid() const noexcept { return a != b; }
    constexpr bool operator==(const PolyEdge&) const noexcept = default;
    constexpr bool operator<(const PolyEdge& o) const noexcept {
        return (a < o.a) || (a == o.a && b < o.b);
    }
};

// A polygon face (triangle, quad, or n-gon) with CCW vertex winding.
struct PolyFace {
    std::vector<u32> verts;
    u32 material_slot = 0;
    // Optional per-corner texture coordinates (same length as `verts`). Empty or mismatched = box projection.
    // Filled for meshes converted from textured assets; faces built by edit ops get UVs via transfer_uvs_from().
    std::vector<math::Vec2> uvs;
    [[nodiscard]] bool has_uvs() const noexcept { return !uvs.empty() && uvs.size() == verts.size(); }
    bool operator==(const PolyFace&) const = default;
};

// Result of an edit operation (newly created elements to auto-select).
struct PolyEditResult {
    bool ok = false;
    std::vector<u32> new_faces;
    std::vector<PolyEdge> new_edges;
    std::vector<u32> new_verts;
};

// Blender-style editable quad/n-gon polygon mesh for live 3D modeling inside NOVA PRISM.
// Supports Loop Cut, Extrude, Inset, Bevel, Subdivide, Delete, Fill, Edge Loops, and
// automatic box-projected UV + tangent generation for real-time PBR & Ray Tracing.
struct PolyMesh {
    std::vector<math::Vec3> vertices;
    std::vector<PolyFace> faces;

    // ---- Shading & subdivision (non-destructive; applied by to_mesh_data) ----
    // false: every edge is hard (faceted). true: smart smoothing, split by the rules below.
    bool smooth_shading = false;
    // Auto Smooth: edges whose dihedral angle exceeds this stay hard. 180 = smooth everything.
    f32 auto_smooth_angle_deg = 30.0f;
    // Weighted Normals: corner normals weighted by face area x corner angle, so large flat faces
    // stay flat next to small bevel/chamfer faces (hard-surface look). false: angle weighting only.
    bool weighted_normals = true;
    // Catmull-Clark levels (0..4) applied at export. Sharp edges become full creases.
    u32 subdivision_levels = 0;
    // Edges marked sharp: always hard in shading and fully creased in subdivision. Sorted, unique.
    std::vector<PolyEdge> sharp_edges;

    bool operator==(const PolyMesh&) const = default;

    // ---- Editable Primitive Generators ----
    [[nodiscard]] static PolyMesh make_box(f32 sx = 1.0f, f32 sy = 1.0f, f32 sz = 1.0f);
    [[nodiscard]] static PolyMesh make_plane(f32 sx = 2.0f, f32 sz = 2.0f);
    // Plane split into nx * nz quads. Use for large floors: kilometre-sized triangles lose precision in
    // ray / triangle tests (false self-shadowing that flickers per triangle) and in vertex interpolation.
    [[nodiscard]] static PolyMesh make_plane_grid(f32 sx, f32 sz, u32 nx, u32 nz);
    [[nodiscard]] static PolyMesh make_cylinder(u32 segments = 12, f32 radius = 0.5f, f32 height = 1.0f);
    // Smooth-shaded curved primitives (auto smooth keeps caps / rims hard, curved surfaces seamless).
    [[nodiscard]] static PolyMesh make_sphere(u32 segments = 32, u32 rings = 16, f32 radius = 0.5f);
    [[nodiscard]] static PolyMesh make_cone(u32 segments = 32, f32 radius = 0.5f, f32 height = 1.0f);
    [[nodiscard]] static PolyMesh make_torus(u32 segments = 32, u32 sides = 16, f32 radius = 0.5f, f32 tube = 0.15f);
    // Welds vertices of an existing triangle MeshData and merges coplanar adjacent triangles into quads.
    [[nodiscard]] static PolyMesh from_mesh_data(const MeshData& mesh, f32 weld_eps = 1e-4f);
    // Same, keeping the source UVs per face corner and a material slot per source triangle
    // (`tri_slots` may be null or shorter than the triangle count: missing entries use slot 0).
    [[nodiscard]] static PolyMesh from_mesh_data_textured(const MeshData& mesh, f32 weld_eps,
                                                          const std::vector<u32>* tri_slots);
    // True if any face carries real UVs.
    [[nodiscard]] bool has_uvs() const noexcept;
    // Highest material slot used + 1 (>= 1 for a non-empty mesh).
    [[nodiscard]] u32 material_slot_count() const noexcept;
    // Gives faces without UVs (created by an edit op) UVs interpolated from the face of `before`
    // (the mesh as it was before the op) they lie on. Faces far off the old surface keep box projection.
    void transfer_uvs_from(const PolyMesh& before);

    // ---- Topology & Geometry Queries ----
    [[nodiscard]] bool empty() const noexcept { return vertices.empty() || faces.empty(); }
    [[nodiscard]] math::Vec3 face_normal(u32 fi) const noexcept;
    [[nodiscard]] math::Vec3 face_center(u32 fi) const noexcept;
    [[nodiscard]] f32 face_area(u32 fi) const noexcept;
    [[nodiscard]] std::vector<PolyEdge> unique_edges() const;
    [[nodiscard]] std::vector<u32> edge_faces(PolyEdge e) const;

    // Quad edge-ring traversal (used by Loop Cut Ctrl+R).
    [[nodiscard]] std::vector<PolyEdge> edge_ring(PolyEdge start) const;
    // Valence-4 edge-loop traversal (used by Alt+Click edge loop select).
    [[nodiscard]] std::vector<PolyEdge> edge_loop(PolyEdge start) const;
    // Live 3D line segments previewing where a Loop Cut will slice the mesh.
    [[nodiscard]] std::vector<std::pair<math::Vec3, math::Vec3>>
    loop_cut_preview(PolyEdge edge, f32 slide = 0.5f, u32 cuts = 1) const;

    void compute_bounds(math::Vec3& out_center, math::Vec3& out_half_extents) const noexcept;
    // Local-space raycast against all faces. Returns hit face index or -1.
    [[nodiscard]] i32 raycast_face(const math::Vec3& ray_origin, const math::Vec3& ray_dir, f32& out_t) const noexcept;

    // ---- Blender-Style Modeling Operations ----
    // Extrudes selected faces along their average normal by `distance`, creating clean side quads.
    PolyEditResult extrude_faces(const std::vector<u32>& face_indices, f32 distance = 0.5f);
    // Extrudes selected faces outward along each vertex's averaged normal (Alt+E -> Along Normals).
    // Optionally outputs per-new-vertex unit normal into `out_vert_normals` for O(N) live modal drag.
    PolyEditResult extrude_along_normals(const std::vector<u32>& face_indices, f32 distance = 0.0f,
                                         std::vector<math::Vec3>* out_vert_normals = nullptr);
    // Extrudes each selected face independently along its own face normal (Alt+E -> Individual Faces).
    PolyEditResult extrude_individual_faces(const std::vector<u32>& face_indices, f32 distance = 0.0f,
                                            std::vector<math::Vec3>* out_vert_normals = nullptr);
    // Duplicates selected faces & vertices into detached geometry (Shift+D).
    PolyEditResult duplicate_faces(const std::vector<u32>& face_indices);
    // Insets each selected face inward by `thickness` (0.02..0.90 of radius) and optional normal `depth`.
    PolyEditResult inset_faces(const std::vector<u32>& face_indices, f32 thickness = 0.18f, f32 depth = 0.0f);
    // Slices the quad ring crossing `edge` into `cuts + 1` bands (`slide` in 0.05..0.95 for 1 cut).
    PolyEditResult loop_cut(PolyEdge edge, f32 slide = 0.5f, u32 cuts = 1);
    // Bevels selected edges by `width` with `segments` (1..6) smooth chamfer/fillet steps.
    PolyEditResult bevel_edges(const std::vector<PolyEdge>& selected_edges, f32 width = 0.08f, u32 segments = 1);
    // Subdivides selected faces (or all faces if empty) into a finer quad grid without cracks.
    PolyEditResult subdivide_faces(const std::vector<u32>& face_indices, u32 cuts = 1);
    // Deletes selected faces and compacts orphan vertices.
    bool delete_faces(const std::vector<u32>& face_indices);
    // Creates a new face from 3+ selected vertices (F key).
    PolyEditResult fill_face(const std::vector<u32>& vertex_indices);
    // Removes unreferenced vertices and remaps face indices (and sharp edges).
    void compact_vertices();

    // ---- Sharp edges / creases ----
    [[nodiscard]] bool is_sharp(PolyEdge e) const noexcept;
    void set_sharp(const std::vector<PolyEdge>& edges, bool sharp);
    // Marks every edge whose dihedral angle exceeds `angle_deg` (plus open boundaries) as sharp.
    // Returns the number of edges marked.
    u32 mark_sharp_by_angle(f32 angle_deg);
    // Drops sharp entries that are no longer edges of the mesh.
    void prune_sharp_edges();

    // ---- Smooth subdivision ----
    // Catmull-Clark with sharp/boundary creases (Pixar crease rules). Returns a new mesh; all faces quads.
    [[nodiscard]] PolyMesh catmull_clark(u32 levels = 1) const;
    // Destructive version (Apply Subdivision). Resets subdivision_levels to 0.
    PolyEditResult subdivide_smooth(u32 levels = 1);

    // ---- GPU Export ----
    // Converts to triangle MeshData: applies subdivision_levels, smart split normals (auto smooth,
    // sharp edges, weighted normals), quality triangulation (beauty quads, ear-clipped n-gons),
    // shared vertices, box-projected UVs and UV-derived tangents.
    // `only_slot` >= 0 emits just the faces of that material slot (one GPU mesh per material).
    [[nodiscard]] MeshData to_mesh_data(const math::Vec4& default_color = {1.0f, 1.0f, 1.0f, 0.0f},
                                        i32 only_slot = -1) const;
};

} // namespace nova::renderer
