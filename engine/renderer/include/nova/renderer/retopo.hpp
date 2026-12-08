#pragma once

#include "nova/renderer/mesh.hpp"
#include "nova/renderer/poly_mesh.hpp"

#include <vector>

namespace nova::renderer {

// ============================================================================
// NOVA SMART RETOPOLOGY / REMESH
// ----------------------------------------------------------------------------
// Turns an arbitrary triangle soup (sculpt, scan, boolean mess, triangulated
// CAD) into a clean, quad-dominant, evenly spaced surface mesh.
//
// Pipeline (all CPU, deterministic):
//   1. Exact closest-point BVH over the source triangles.
//   2. Signed distance field sampled on a narrow band around the surface
//      (sign propagated outwards from the nearest triangle plane, so open
//      meshes and non-watertight scans still work).
//   3. Dual Contouring: one vertex per surface cell, placed by a QEF built
//      from the triangle planes crossing that cell. Singular-value clamping
//      keeps creases and corners razor sharp instead of rounding them.
//   4. One quad per sign-changing grid edge -> quad-dominant topology.
//   5. Tangential relaxation (even quad spacing) + projection back onto the
//      source surface, so the silhouette does not shrink or drift.
//   6. Optional symmetry clamp, UV transfer from the source, and a
//      curvature-aware planar dissolve for adaptive polygon size.
// ============================================================================

struct RetopoSettings {
    // World-space edge length of the output quads. 0 = automatic:
    // derived from target_faces when set, otherwise from max_resolution.
    f32 voxel_size = 0.0f;
    // Upper bound on the SDF resolution along the longest bounding-box axis.
    u32 max_resolution = 128;
    // 0 = uniform quads, 1 = aggressively dissolve flat regions into n-gons.
    f32 adaptivity = 0.45f;
    // Desired face count. 0 = derive from voxel_size. Used to pick the voxel
    // size automatically when voxel_size is also 0.
    u32 target_faces = 0;
    // Keep hard edges / corners (QEF singular-value clamping). Off = rounded,
    // clay-like result.
    bool preserve_sharp = true;
    // Snap output vertices onto the source surface (prevents shrinking).
    bool project_to_surface = true;
    // Mirror-weld vertices across the local X = 0 plane.
    bool symmetry_x = false;
    // Copy texture coordinates from the source surface.
    bool transfer_uvs = true;
    // Tangential Laplacian smoothing passes (0..10).
    u32 relax_iterations = 4;
};

struct RetopoStats {
    u32 input_tris = 0;
    u32 output_verts = 0;
    u32 output_faces = 0;
    u32 output_quads = 0;
    u32 output_tris = 0;
    // Distance from the retopologised vertices to the source surface.
    f32 mean_error = 0.0f;
    f32 max_error = 0.0f;
    f32 surface_area = 0.0f;
    f32 elapsed_ms = 0.0f;
};

struct RetopoResult {
    PolyMesh mesh;
    RetopoStats stats;
    bool ok = false;
};

// Retopologises a triangle mesh. Material slot 0, box-projected UVs on export.
[[nodiscard]] RetopoResult smart_retopology(const MeshData& source,
                                            const RetopoSettings& settings = {});

// Retopologises a poly mesh, preserving per-face material slots and source UVs.
[[nodiscard]] RetopoResult smart_retopology(const PolyMesh& source,
                                            const RetopoSettings& settings = {});

} // namespace nova::renderer
