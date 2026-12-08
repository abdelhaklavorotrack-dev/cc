#pragma once

#include "nova/core/types.hpp"
#include "nova/renderer/model.hpp"

namespace nova::renderer {

// Configuration for the procedural seamless Limestone Paver Floor PBR generator.
// Exact 1:1 port of the running-bond 8x4 limestone slab shader (0.9m x 0.45m slabs per 3.6m tile).
struct LimestonePaverConfig {
    u32 resolution = 1024;    // 512, 1024, or 2048 px seamless tile
    f32 tile_metres = 3.6f;   // physical metres covered by 1 tile (8 rows x 4 cols)
    f32 seed = 1.0f;          // layout/variation seed
};

// Complete seamless PBR map set ready for WorldRenderer::upload_texture() + add_material().
struct ProceduralPbrMaps {
    ImageData albedo;             // sRGB RGBA8 (upload with srgb = true)
    ImageData normal;             // Linear tangent-space RGBA8 (upload with srgb = false)
    ImageData metallic_roughness; // Linear RGBA8: R=AO, G=Roughness, B=Metallic(0), A=255 (glTF ORM layout)
    ImageData occlusion;          // Linear RGBA8: R=AO/cavity height (powers AO + NOVA Steep POM!)
};

// Generates tileable Albedo, Normal, Roughness, and AO maps in parallel across CPU cores.
[[nodiscard]] ProceduralPbrMaps make_limestone_paver_maps(const LimestonePaverConfig& cfg = {});

} // namespace nova::renderer
