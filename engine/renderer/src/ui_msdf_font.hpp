#pragma once

// NOVA UI Rendering v2 — Native 3-Channel MSDF Font Atlas Generator
// Extracts exact TrueType quadratic Bezier contours via stb_truetype, applies Chlumsky
// corner edge-coloring (R/G/B), and bakes a 512x512 RGBA8 MSDF atlas in parallel across CPU cores
// for razor-sharp resolution-independent display/header/zoomable typography.

#include "nova/core/types.hpp"
#include "nova/renderer/model.hpp"

#include <array>
#include <span>

namespace nova::renderer::detail {

struct MsdfGlyphMetric {
    f32 x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f; // normalized to 1.0 cap_base_px
    f32 u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
    f32 advance = 0.5f;
};

struct MsdfFontAtlas {
    static constexpr u32 kAtlasW = 512u;
    static constexpr u32 kAtlasH = 512u;
    static constexpr f32 kPxRange = 6.0f;

    ImageData image; // RGBA8: RGB = 3-channel MSDF, A = 255
    std::array<MsdfGlyphMetric, 96> glyphs{}; // ASCII 32..127
    f32 base_px = 1.0f;
    f32 ascent = 0.8f;
    bool ok = false;
};

[[nodiscard]] MsdfFontAtlas bake_msdf_font_atlas(std::span<const u8> ttf_bytes);

} // namespace nova::renderer::detail
