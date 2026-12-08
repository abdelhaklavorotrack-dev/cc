#pragma once

#include "nova/core/types.hpp"

#include <array>
#include <vector>

namespace nova::renderer::detail {

struct RasterGlyph {
    int x0 = 0, y0 = 0, w = 0, h = 0;
    int advance = 0;
    std::vector<u8> alpha; // x0/y0 relative to pen/baseline, y down; alpha 0..255, row-major w*h
};

struct RasterFace {
    std::array<RasterGlyph, 96> glyphs{}; // ASCII 32..127; cap_px = black-box height of 'M'
    int cap_px = 0;
    bool ok = false;
};

// Windows: GDI hinted grayscale. Returns false on non-Windows or failure.
[[nodiscard]] bool rasterize_face_gdi(int em_px, bool semibold, RasterFace& out);

} // namespace nova::renderer::detail
