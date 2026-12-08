#pragma once

// NOVA Engine — Native Grid Material Box Asset & Procedural PBR Map Generator
// Reusable modular material-testing object (default 1x1x1 m beveled metric box) with:
//   - Adjustable dimensions (W x H x D m), bevel width, grid density, UV tiling & world-lock
//   - Multi-slot material assignment (Unified 1-slot, Top/Sides/Bottom 3-slot, or Per-Face 6-slot)
//   - 10 authentic PBR material variants (Clean, Worn, Cracked, Broken, Mossy, Paint, Rusty, Concrete, Metal, Sci-Fi)
//   - Full tileable PBR map set (Albedo, Normal, Height, Roughness, AO, Metallic, packed ORM, Emissive)
//   - Seamless multi-tile strip generator for seam & repetition inspection

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"
#include "nova/renderer/mesh.hpp"
#include "nova/renderer/model.hpp"

#include <array>
#include <string_view>
#include <vector>

namespace nova::renderer {

enum class GridBoxVariant : u8 {
    Clean    = 0,
    Worn     = 1,
    Cracked  = 2,
    Broken   = 3,
    Mossy    = 4,
    Paint    = 5,
    Rusty    = 6,
    Concrete = 7,
    Metal    = 8,
    SciFi    = 9,
    Count    = 10,
};

[[nodiscard]] constexpr const char* grid_box_variant_name(GridBoxVariant v) noexcept {
    switch (v) {
        case GridBoxVariant::Clean:    return "Clean";
        case GridBoxVariant::Worn:     return "Worn";
        case GridBoxVariant::Cracked:  return "Cracked";
        case GridBoxVariant::Broken:   return "Broken";
        case GridBoxVariant::Mossy:    return "Mossy";
        case GridBoxVariant::Paint:    return "Paint";
        case GridBoxVariant::Rusty:    return "Rusty";
        case GridBoxVariant::Concrete: return "Concrete";
        case GridBoxVariant::Metal:    return "Metal";
        case GridBoxVariant::SciFi:    return "Sci-Fi";
        default:                       return "Clean";
    }
}

[[nodiscard]] constexpr math::Vec3 grid_box_variant_swatch(GridBoxVariant v) noexcept {
    switch (v) {
        case GridBoxVariant::Clean:    return {0.34f, 0.36f, 0.40f};
        case GridBoxVariant::Worn:     return {0.42f, 0.40f, 0.38f};
        case GridBoxVariant::Cracked:  return {0.36f, 0.34f, 0.33f};
        case GridBoxVariant::Broken:   return {0.46f, 0.42f, 0.39f};
        case GridBoxVariant::Mossy:    return {0.34f, 0.56f, 0.20f};
        case GridBoxVariant::Paint:    return {0.86f, 0.68f, 0.14f};
        case GridBoxVariant::Rusty:    return {0.66f, 0.30f, 0.14f};
        case GridBoxVariant::Concrete: return {0.62f, 0.62f, 0.61f};
        case GridBoxVariant::Metal:    return {0.50f, 0.56f, 0.66f};
        case GridBoxVariant::SciFi:    return {0.14f, 0.78f, 0.96f};
        default:                       return {0.34f, 0.36f, 0.40f};
    }
}

enum class GridBoxSlotMode : u8 {
    Unified        = 0, // 1 material slot for all 6 faces
    TopSidesBottom = 1, // 3 material slots: 0=Top (+Y), 1=Sides (+-X, +-Z), 2=Bottom (-Y)
    PerFace6       = 2, // 6 material slots: 0=+Z Front, 1=-Z Back, 2=+X Right, 3=-X Left, 4=+Y Top, 5=-Y Bottom
};

[[nodiscard]] constexpr u32 grid_box_slot_count(GridBoxSlotMode mode) noexcept {
    switch (mode) {
        case GridBoxSlotMode::Unified:        return 1u;
        case GridBoxSlotMode::TopSidesBottom: return 3u;
        case GridBoxSlotMode::PerFace6:       return 6u;
    }
    return 1u;
}

[[nodiscard]] constexpr const char* grid_box_slot_name(GridBoxSlotMode mode, u32 slot) noexcept {
    if (mode == GridBoxSlotMode::Unified) return "All Faces";
    if (mode == GridBoxSlotMode::TopSidesBottom) {
        switch (slot) {
            case 0u: return "Top (+Y)";
            case 1u: return "Sides (4)";
            default: return "Bottom (-Y)";
        }
    }
    switch (slot) {
        case 0u: return "Front (+Z)";
        case 1u: return "Back (-Z)";
        case 2u: return "Right (+X)";
        case 3u: return "Left (-X)";
        case 4u: return "Top (+Y)";
        default: return "Bottom (-Y)";
    }
}

struct GridBoxConfig {
    math::Vec3 size{1.0f, 1.0f, 1.0f};      // Physical dimensions in metres (default 1x1x1 m)
    f32 bevel = 0.026f;                     // Chamfered edge bevel radius in metres (0 = razor-sharp box)
    u32 grid_density = 8u;                  // Sub-grid divisions per metre (2, 4, 8, 10, 16)
    math::Vec2 uv_tile{1.0f, 1.0f};         // Extra texture tiling multiplier
    bool world_lock_uv = true;              // Keeps metric 1m grid unstretched when W/H/D changes
    GridBoxVariant variant = GridBoxVariant::Worn;
    f32 damage = 0.42f;                     // 0..1 edge chipping / crack / spall intensity
    f32 wear = 0.36f;                       // 0..1 surface scuff / dust / weathering intensity
    f32 pom_depth = 0.024f;                 // Steep Parallax Occlusion depth for cracks & seams
    f32 normal_strength = 1.15f;            // Normal map intensity multiplier
    bool nova_orange_accents = true;        // NOVA corner brackets & identity highlights
    bool show_crosshair = true;             // Center metric '+' reticle
    bool show_watermark = true;             // "NOVA ENGINE" stamp in lower-right
    bool show_hazard_stripes = true;        // Bottom-right diagonal caution stripe
    math::Vec3 accent_color{0.96f, 0.44f, 0.08f}; // NOVA signature orange
    u32 resolution = 1024u;                 // 256, 512, 1024, 2048 (2K), or 4096 (4K) px tileable PBR maps
    u32 quality = 2u;                       // 0 = Fast (3 oct), 1 = High (4 oct), 2 = Ultra 4K PBR (5 oct + 128x micro)
    u32 seed = 1u;                          // Procedural variation seed
    GridBoxSlotMode slot_mode = GridBoxSlotMode::Unified;
    std::array<GridBoxVariant, 6> slot_variants{
        GridBoxVariant::Worn, GridBoxVariant::Worn, GridBoxVariant::Worn,
        GridBoxVariant::Worn, GridBoxVariant::Worn, GridBoxVariant::Worn};
    bool operator==(const GridBoxConfig&) const = default;
};

// Complete tileable PBR map bundle for the Grid Material Box.
// Includes packed glTF ORM (`metallic_roughness`) for runtime shading PLUS individual
// `height`, `roughness`, `ao`, and `metallic` RGBA8 maps for live UI inspection & PNG export.
struct GridBoxPbrMaps {
    ImageData albedo;             // sRGB RGBA8
    ImageData normal;             // Linear tangent-space RGBA8
    ImageData height;             // Linear grayscale RGBA8 (0 = deep crack/seam, 255 = raised trim)
    ImageData roughness;          // Linear grayscale RGBA8
    ImageData ao;                 // Linear grayscale RGBA8 (drives AO + NOVA Steep POM!)
    ImageData metallic;           // Linear grayscale RGBA8
    ImageData metallic_roughness; // Linear glTF ORM: R=AO, G=Roughness, B=Metallic, A=255
    ImageData emissive;           // sRGB RGBA8 (glowing cyan circuits for Sci-Fi, black otherwise)
    bool has_emissive = false;
};

// Builds a single beveled metric Grid Material Box mesh (origin at bottom center y=0..size.y,
// or centered at origin when `centered == true`).
[[nodiscard]] MeshData make_grid_box_mesh(const GridBoxConfig& cfg, bool centered = false);

// Builds per-slot sub-meshes according to `cfg.slot_mode` (1, 3, or 6 meshes).
// Slot ordering matches `grid_box_slot_name(cfg.slot_mode, slot)`.
[[nodiscard]] std::vector<MeshData> make_grid_box_slot_meshes(const GridBoxConfig& cfg, bool centered = false);

// Generates all tileable PBR maps in parallel across CPU cores.
[[nodiscard]] GridBoxPbrMaps make_grid_box_maps(const GridBoxConfig& cfg);

// Generates a horizontal N-tile seamless preview strip (default 5 tiles) showing
// seam continuity and progressive wear/damage variation across repeated tiles.
[[nodiscard]] ImageData make_grid_box_tile_preview(const GridBoxConfig& cfg, u32 tiles = 5u, u32 tile_px = 128u);

} // namespace nova::renderer
