#include "ui_font_raster.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>

namespace nova::renderer::detail {

bool rasterize_face_gdi(int em_px, bool semibold, RasterFace& out) {
    out = {};
#ifndef _WIN32
    (void)em_px;
    (void)semibold;
    return false;
#else
    if (em_px <= 0) {
        return false;
    }

    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) {
        return false;
    }

    HFONT font = CreateFontW(
        -em_px, 0, 0, 0,
        semibold ? FW_SEMIBOLD : FW_NORMAL,
        FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        L"Segoe UI");
    if (!font) {
        DeleteDC(dc);
        return false;
    }

    HGDIOBJ old_font = SelectObject(dc, font);

    MAT2 m{};
    m.eM11.value = 1;
    m.eM22.value = 1;

    std::vector<u8> buf;
    for (int idx = 0; idx < 96; ++idx) {
        const UINT ch = static_cast<UINT>(32 + idx);
        GLYPHMETRICS gm{};
        const DWORD sz = GetGlyphOutlineW(dc, ch, GGO_GRAY8_BITMAP, &gm, 0, nullptr, &m);
        if (sz == GDI_ERROR) {
            continue;
        }

        RasterGlyph& g = out.glyphs[static_cast<usize>(idx)];
        g.x0 = static_cast<int>(gm.gmptGlyphOrigin.x);
        g.y0 = -static_cast<int>(gm.gmptGlyphOrigin.y);
        g.advance = static_cast<int>(gm.gmCellIncX);

        if (sz > 0u && gm.gmBlackBoxX > 0u && gm.gmBlackBoxY > 0u) {
            buf.resize(sz);
            const DWORD read_sz = GetGlyphOutlineW(dc, ch, GGO_GRAY8_BITMAP, &gm, sz, buf.data(), &m);
            if (read_sz != GDI_ERROR && read_sz > 0u) {
                g.w = static_cast<int>(gm.gmBlackBoxX);
                g.h = static_cast<int>(gm.gmBlackBoxY);
                const usize pitch = (static_cast<usize>(gm.gmBlackBoxX) + 3u) & ~usize{3u};
                g.alpha.assign(static_cast<usize>(g.w) * static_cast<usize>(g.h), 0u);
                for (int row = 0; row < g.h; ++row) {
                    const usize src_row = static_cast<usize>(row) * pitch;
                    const usize dst_row = static_cast<usize>(row) * static_cast<usize>(g.w);
                    if (src_row >= static_cast<usize>(read_sz)) {
                        break;
                    }
                    const usize avail = std::min(static_cast<usize>(g.w), static_cast<usize>(read_sz) - src_row);
                    for (usize col = 0; col < avail; ++col) {
                        const u32 v = static_cast<u32>(buf[src_row + col]);
                        g.alpha[dst_row + col] = static_cast<u8>(std::min<u32>(255u, (v * 255u) / 64u));
                    }
                }
            }
        }
    }

    out.cap_px = out.glyphs['M' - 32].h;
    out.ok = (out.cap_px > 0);

    SelectObject(dc, old_font);
    DeleteObject(font);
    DeleteDC(dc);
    return out.ok;
#endif
}

} // namespace nova::renderer::detail
