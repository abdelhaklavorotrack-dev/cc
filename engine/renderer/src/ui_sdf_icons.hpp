#pragma once

// NOVA UI Rendering v2 — Analytic 2D SDF Icon Atlas Generator
// Generates a single 512x384 (8x6 grid of 64x64 cells) signed-distance atlas covering
// all 43 UiIcon symbols with uniform stroke weight and resolution-independent crispness.

#include "nova/core/types.hpp"
#include "nova/renderer/model.hpp"
#include "nova/renderer/ui_overlay.hpp"

#include <array>

namespace nova::renderer::detail {

struct SdfIconAtlas {
    static constexpr u32 kCols = 8u;
    static constexpr u32 kRows = 6u;
    static constexpr u32 kCellPx = 64u;
    static constexpr u32 kIconCount = 43u; // UiIcon::Move (0) .. UiIcon::Save (42)
    static constexpr f32 kPxRange = 8.0f;

    ImageData image; // RGBA8: RGB=255, A = encoded SDF (0.5 = edge, >0.5 = inside)

    struct UvRect {
        f32 u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
    };
    std::array<UvRect, kIconCount> uvs{};
};

[[nodiscard]] SdfIconAtlas bake_sdf_icon_atlas();

} // namespace nova::renderer::detail
