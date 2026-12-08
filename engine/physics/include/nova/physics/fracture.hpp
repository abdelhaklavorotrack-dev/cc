#pragma once

// NOVA Fracture — offline/editor fracture authoring (the "bake" step).
//
// Replaces the box-only shatterers (voronoi_destruction.hpp, DestructionWorld::fracture,
// DestructibleWall, LayeredDestructibleWall patterns) with one pipeline:
//
//   convex source parts ──► seed pattern ──► exact Voronoi clipping (f64) ──► pieces
//                                                    │
//                                                    └──► exact contact bonds (shared face area)
//
// Non-convex art is supported by passing its convex decomposition (e.g. CoACD / V-HACD output)
// as several ConvexMesh parts: every Voronoi cell is clipped against every part, and bonds are
// found between ANY two pieces whose faces are coplanar and overlap (so pieces from adjacent
// parts are bonded too).
//
// Guarantees (checked by FractureAsset::validate()):
//  - Volume conservation: sum(piece volume) == sum(source volume) to 1e-6 relative.
//  - Every piece is a closed, convex, outward-wound triangle mesh (each edge used exactly twice).
//  - Bonds are symmetric contact patches with exact polygon area, centroid and normal.
//  - Deterministic: identical inputs + seed produce bit-identical output on one platform.
//
// Units: metres, kilograms, seconds, pascals, joules.

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"
#include "nova/physics/mass_properties.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace nova::physics {

// ---- Material: real engineering quantities drive breakage --------------------------------------
struct FractureMaterialSpec {
    f32 density = 2400.0f;          // kg/m^3
    f32 tensile_strength = 3.0e6f;  // Pa. Bond force capacity = tensile_strength * bond area.
    f32 fracture_energy = 120.0f;   // J/m^2. Bond energy capacity = fracture_energy * bond area.
    f32 fatigue_threshold = 0.35f;  // stress ratio below which repeated loads cause no damage
    f32 friction = 0.6f;
    f32 restitution = 0.1f;
};

enum class FractureMaterialPreset : u8 { Concrete, Brick, Stone, Wood, Glass, Ice, Plaster };

// Order-of-magnitude engineering values (tensile strength, fracture energy).
[[nodiscard]] FractureMaterialSpec fracture_material(FractureMaterialPreset preset) noexcept;

// ---- Seed patterns -----------------------------------------------------------------------------
enum class FracturePattern : u8 {
    Uniform,   // stratified random cells
    Clustered, // cluster_fraction of the cells packed (r ~ u^2) around impact_point
    Radial,    // glass: rings x spokes around impact_point in the plane of radial_normal
    Brick,     // running-bond masonry: one cell per brick, courses offset by half a brick
    Splinter,  // wood: cells stretched grain_stretch times along grain_axis (anisotropic metric)
};

struct FractureParams {
    FracturePattern pattern = FracturePattern::Uniform;
    u32 cell_count = 32;                      // [2, 4096]; Radial/Brick derive their own count
    u64 seed = 0x5EED5EEDull;

    math::Vec3 impact_point{0.0f, 0.0f, 0.0f}; // asset local space
    f32 impact_radius = 0.5f;                  // m
    f32 cluster_fraction = 0.6f;               // [0, 1]

    u32 radial_rings = 4;
    u32 radial_spokes = 10;
    math::Vec3 radial_normal{0.0f, 0.0f, 1.0f};

    math::Vec3 brick_size{0.24f, 0.075f, 0.12f}; // m (length along X, height along Y, depth along Z)

    math::Vec3 grain_axis{0.0f, 1.0f, 0.0f};
    f32 grain_stretch = 4.0f;                  // >= 1

    f32 min_seed_separation = 1e-3f;           // relative to the source bounding diagonal
    f32 interior_uv_scale = 1.0f;              // texture repeats per metre on fracture faces
};

// Closed convex triangle mesh, outward CCW winding.
struct ConvexMesh {
    std::vector<math::Vec3> vertices;
    std::vector<u32> indices;
};

[[nodiscard]] ConvexMesh make_box_mesh(const math::Vec3& half_extents, const math::Vec3& center = {});

// Flat-shaded render vertex (one per triangle corner; fracture faces flagged for interior material).
struct FractureRenderVertex {
    math::Vec3 position;   // asset local space
    math::Vec3 normal;
    math::Vec2 uv;         // world-continuous planar UVs (metres * interior_uv_scale on inner faces)
    math::Vec4 tangent;    // xyz + handedness
    u32 interior = 0;      // 1 on fracture faces
};

struct FracturePiece {
    std::vector<math::Vec3> vertices;   // collision hull, asset local space, deduplicated
    std::vector<u32> indices;           // closed convex triangle mesh, outward CCW
    std::vector<u8> triangle_interior;  // per triangle: 1 = fracture face, 0 = original surface
    std::vector<FractureRenderVertex> render_vertices; // 3 per triangle, same order as indices
    MassProperties mass;                // unit density, asset local space
    math::Vec3 bounds_min{0.0f, 0.0f, 0.0f};
    math::Vec3 bounds_max{0.0f, 0.0f, 0.0f};
    f32 exterior_area = 0.0f;           // m^2 of original surface (blast loading)
    f32 total_area = 0.0f;              // m^2
    u32 source_part = 0;
    u32 seed_index = 0;
};

// Contact patch between two pieces. normal points from piece a towards piece b.
struct FractureBond {
    u32 a = 0;
    u32 b = 0;
    f32 area = 0.0f;                    // m^2
    math::Vec3 centroid{0.0f, 0.0f, 0.0f};
    math::Vec3 normal{0.0f, 0.0f, 0.0f};
};

struct FractureAsset {
    static constexpr u32 kVersion = 1;
    u32 version = kVersion;
    FractureMaterialSpec material{};
    std::vector<FracturePiece> pieces;
    std::vector<FractureBond> bonds;    // sorted by (a, b), a < b
    f64 source_volume = 0.0;
    math::Vec3 bounds_min{0.0f, 0.0f, 0.0f};
    math::Vec3 bounds_max{0.0f, 0.0f, 0.0f};

    // Empty string when every guarantee above holds; otherwise a human-readable reason.
    [[nodiscard]] std::string validate() const;
    [[nodiscard]] f64 total_piece_volume() const noexcept;
};

// Bakes `parts` into `out`. Returns false (and sets *error) on invalid input.
[[nodiscard]] bool fracture(std::span<const ConvexMesh> parts, const FractureParams& params,
                            const FractureMaterialSpec& material, FractureAsset& out,
                            std::string* error = nullptr);

// Little-endian binary `.nfrac` file. load() rejects other versions and truncated files.
[[nodiscard]] bool save_fracture_asset(const FractureAsset& asset, const std::filesystem::path& path,
                                       std::string* error = nullptr);
[[nodiscard]] bool load_fracture_asset(FractureAsset& asset, const std::filesystem::path& path,
                                       std::string* error = nullptr);

} // namespace nova::physics
