#pragma once

// NOVA Engine — Smart Contextual Building Tool (SGB) Procedural Architecture Generator
// Generates 100% Watertight 2-Manifold PolyMesh geometry for:
//   - Stepped Perimeter Foundations
//   - Parametric Walls with Clean Quad-Subdivided Openings (Windows, Doors, Glass Walls)
//   - Overhanging Architectural Roof Slabs
//   - Multi-Material Window/Door Inserts (Frames, Glass Panes, Timber Doors)
//   - Contextual Props (Wall Sconces with light anchors, Metal Railings, Potted Plants)

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"
#include "nova/renderer/poly_mesh.hpp"

#include <vector>

namespace nova::renderer {

enum class BuildingStyle : u8 {
    ModernConcrete = 0,
    WarmSandstone  = 1,
    NordicTimber   = 2,
    IndustrialSteel = 3,
};

enum class RoofKind : u8 {
    Flat  = 0, // cantilevered slab (envelope for compact footprints, follows the outline for L / U / T shapes)
    Gable = 1, // two slopes, ridge along the long side of every rectangular wing
    Hip   = 2, // four slopes
};

enum class OpeningKind : u8 {
    Window     = 0,
    Door       = 1,
    LargeGlass = 2,
};

enum class BuildingPropKind : u8 {
    WallSconce  = 0,
    Railing     = 1,
    PottedPlant = 2,
};

struct BuildingConfig {
    f32 wall_height       = 3.00f;
    f32 wall_thickness    = 0.28f;
    f32 foundation_height = 0.26f;
    f32 foundation_outset = 0.14f;
    f32 roof_thickness    = 0.22f;
    f32 roof_overhang     = 0.40f;
    f32 snap_step         = 0.25f;
    u32 floors            = 1;      // storeys; wall_height is the height of ONE storey
    f32 floor_slab        = 0.22f;  // thickness of the slabs between storeys
    RoofKind roof_kind    = RoofKind::Flat;
    f32 roof_pitch_deg    = 32.0f;  // Gable / Hip
    BuildingStyle style   = BuildingStyle::ModernConcrete;
    bool show_foundations = true;
    bool show_walls       = true;
    bool show_openings    = true;
    bool show_roof        = true;
    bool show_props       = true;
};

struct BuildingOpening {
    u32 wall_index    = 0;
    OpeningKind kind  = OpeningKind::Window;
    f32 u_center      = 0.5f;   // normalized [0..1] along wall segment (a -> b)
    f32 v_bottom      = 0.90f;  // height above floor (0 for Door)
    f32 width         = 1.50f;
    f32 height        = 1.35f;
    u32 floor         = 0;      // storey index; v_bottom is measured from that storey's floor
};

struct BuildingProp {
    u32 wall_index        = 0;
    BuildingPropKind kind = BuildingPropKind::WallSconce;
    f32 u_center          = 0.5f;
    f32 v_height          = 2.15f;
    math::Vec3 world_pos{};
    math::Vec3 normal{0.0f, 0.0f, 1.0f};
    f32 length            = 1.80f; // used by Railing
};

struct BuildingBlueprint {
    std::vector<math::Vec2> nodes; // XZ footprint vertices
    bool closed = true;
    f32 base_y = 0.0f;
    BuildingConfig cfg{};
    std::vector<BuildingOpening> openings;
    std::vector<BuildingProp> props;
};

struct WallHitResult {
    bool hit = false;
    u32 wall_index = 0;
    f32 u_norm = 0.5f;
    f32 v_height = 1.0f;
    f32 t_ray = 0.0f;
    math::Vec3 point{};
    math::Vec3 normal{};
    f32 wall_length = 0.0f;
};

// Total wall height of all storeys.
[[nodiscard]] f32 building_total_wall_height(const BuildingConfig& cfg) noexcept;

// Distributes windows on every wall and storey plus one entry door on the ground floor, sized and spaced by the
// building style (deterministic for a given seed). Replaces nothing: returns the new opening list.
[[nodiscard]] std::vector<BuildingOpening> auto_place_openings(const BuildingBlueprint& bp, u32 seed);

// One-click building: footprint (rectangle / L / T / U), storeys, style, roof, openings and entry props from a
// seed, centred on `center` (XZ), snapped to `snap`.
[[nodiscard]] BuildingBlueprint generate_building(u32 seed, math::Vec2 center, f32 base_y, f32 snap);

// Raycasts a world-space ray against all wall segments in a blueprint.
[[nodiscard]] WallHitResult raycast_building_walls(const BuildingBlueprint& bp,
                                                   const math::Vec3& ray_origin,
                                                   const math::Vec3& ray_dir) noexcept;

// Generates watertight PolyMesh for the perimeter foundation pads/curbs.
[[nodiscard]] PolyMesh build_building_foundations(const BuildingBlueprint& bp);

// Generates watertight PolyMesh for all walls with clean quad-subdivided openings (no CSG artifacts).
[[nodiscard]] PolyMesh build_building_walls(const BuildingBlueprint& bp);

// Generates watertight PolyMesh for the overhanging roof slab.
[[nodiscard]] PolyMesh build_building_roof(const BuildingBlueprint& bp);

// Generates multi-slot PolyMesh for windows, frames, glass panes, and wooden doors.
// Slot 0 = frame/metal, Slot 1 = physical glass, Slot 2 = timber door leaf.
[[nodiscard]] PolyMesh build_building_inserts(const BuildingBlueprint& bp);

// Generates multi-slot PolyMesh for contextual props (sconce housings, railings, potted plants).
// Slot 0 = dark metal, Slot 1 = emissive lamp bulb, Slot 2 = planter/foliage.
[[nodiscard]] PolyMesh build_building_props(const BuildingBlueprint& bp,
                                            std::vector<math::Vec3>* out_sconce_light_positions = nullptr);

} // namespace nova::renderer
