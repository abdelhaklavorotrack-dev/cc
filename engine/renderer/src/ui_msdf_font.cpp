#include "ui_msdf_font.hpp"

#include <stb_truetype.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <thread>
#include <vector>

namespace nova::renderer::detail {

namespace {

struct P2 {
    f32 x = 0.0f;
    f32 y = 0.0f;
};

inline P2 operator+(P2 a, P2 b) noexcept { return {a.x + b.x, a.y + b.y}; }
inline P2 operator-(P2 a, P2 b) noexcept { return {a.x - b.x, a.y - b.y}; }
inline P2 operator*(P2 a, f32 s) noexcept { return {a.x * s, a.y * s}; }
inline f32 dot(P2 a, P2 b) noexcept { return a.x * b.x + a.y * b.y; }
inline f32 cross(P2 a, P2 b) noexcept { return a.x * b.y - a.y * b.x; }
inline f32 length(P2 v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y); }
inline P2 normalize_safe(P2 v) noexcept {
    const f32 l = length(v);
    return (l > 1e-6f) ? P2{v.x / l, v.y / l} : P2{1.0f, 0.0f};
}

enum EdgeColor : u8 {
    kRed     = 1u,
    kGreen   = 2u,
    kBlue    = 4u,
    kYellow  = kRed | kGreen,
    kCyan    = kGreen | kBlue,
    kMagenta = kRed | kBlue,
    kWhite   = kRed | kGreen | kBlue,
};

struct EdgeSeg {
    P2 p0{}, p1{}, p2{}; // p1 = control point if quadratic
    bool is_quad = false;
    u8 color = kWhite;

    [[nodiscard]] P2 point(f32 t) const noexcept {
        if (!is_quad) {
            return {p0.x + (p2.x - p0.x) * t, p0.y + (p2.y - p0.y) * t};
        }
        const f32 it = 1.0f - t;
        return {
            it * it * p0.x + 2.0f * it * t * p1.x + t * t * p2.x,
            it * it * p0.y + 2.0f * it * t * p1.y + t * t * p2.y,
        };
    }

    [[nodiscard]] P2 deriv(f32 t) const noexcept {
        if (!is_quad) return p2 - p0;
        const f32 it = 1.0f - t;
        return (p1 - p0) * (2.0f * it) + (p2 - p1) * (2.0f * t);
    }

    [[nodiscard]] P2 dir_start() const noexcept {
        const P2 d = is_quad ? (p1 - p0) : (p2 - p0);
        return (length(d) > 1e-5f) ? normalize_safe(d) : normalize_safe(p2 - p0);
    }

    [[nodiscard]] P2 dir_end() const noexcept {
        const P2 d = is_quad ? (p2 - p1) : (p2 - p0);
        return (length(d) > 1e-5f) ? normalize_safe(d) : normalize_safe(p2 - p0);
    }
};

struct SignedDist {
    f32 dist = 1e9f;   // signed distance (sign from cross product)
    f32 ortho = 0.0f;  // orthogonality tie-breaker

    [[nodiscard]] bool closer_than(const SignedDist& o) const noexcept {
        const f32 da = std::abs(dist);
        const f32 db = std::abs(o.dist);
        if (std::abs(da - db) > 1e-4f) return da < db;
        return ortho > o.ortho;
    }
};

// Solve real roots of a*t^3 + b*t^2 + c*t + d = 0 (for exact point-to-quadratic-Bezier distance).
int solve_cubic(f32 a, f32 b, f32 c, f32 d, f32 roots[3]) noexcept {
    if (std::abs(a) < 1e-6f) {
        if (std::abs(b) < 1e-6f) {
            if (std::abs(c) < 1e-6f) return 0;
            roots[0] = -d / c;
            return 1;
        }
        const f32 disc = c * c - 4.0f * b * d;
        if (disc < 0.0f) return 0;
        const f32 sd = std::sqrt(disc);
        roots[0] = (-c - sd) / (2.0f * b);
        roots[1] = (-c + sd) / (2.0f * b);
        return 2;
    }
    const f32 inv_a = 1.0f / a;
    const f32 bn = b * inv_a, cn = c * inv_a, dn = d * inv_a;
    const f32 p = cn - bn * bn / 3.0f;
    const f32 q = 2.0f * bn * bn * bn / 27.0f - bn * cn / 3.0f + dn;
    const f32 disc = q * q * 0.25f + p * p * p / 27.0f;
    const f32 shift = bn / 3.0f;
    if (disc > 1e-8f) {
        const f32 sd = std::sqrt(disc);
        const f32 u = std::cbrt(-q * 0.5f + sd);
        const f32 v = std::cbrt(-q * 0.5f - sd);
        roots[0] = u + v - shift;
        return 1;
    }
    if (disc < -1e-8f) {
        const f32 r = std::sqrt(std::max(0.0f, -p * p * p / 27.0f));
        const f32 phi = std::acos(std::clamp(-q / (2.0f * std::max(r, 1e-8f)), -1.0f, 1.0f));
        const f32 m = 2.0f * std::cbrt(r);
        roots[0] = m * std::cos(phi / 3.0f) - shift;
        roots[1] = m * std::cos((phi + 6.2831853f) / 3.0f) - shift;
        roots[2] = m * std::cos((phi + 12.5663706f) / 3.0f) - shift;
        return 3;
    }
    const f32 u = std::cbrt(-q * 0.5f);
    roots[0] = 2.0f * u - shift;
    roots[1] = -u - shift;
    return 2;
}

[[nodiscard]] SignedDist signed_distance_edge(const EdgeSeg& e, P2 p) noexcept {
    if (!e.is_quad) {
        const P2 ab = e.p2 - e.p0;
        const f32 ab2 = std::max(dot(ab, ab), 1e-8f);
        const f32 t = std::clamp(dot(p - e.p0, ab) / ab2, 0.0f, 1.0f);
        const P2 q = e.p0 + ab * t;
        const P2 pq = p - q;
        const f32 d = length(pq);
        const f32 sgn = (cross(ab, pq) >= 0.0f) ? 1.0f : -1.0f;
        const f32 ortho = (d > 1e-6f) ? std::abs(cross(normalize_safe(ab), pq * (1.0f / d))) : 0.0f;
        return {sgn * d, ortho};
    }

    // Quadratic Bezier: B(t) = p0 + 2*t*B1 + t^2*B2 where B1 = p1 - p0, B2 = p2 - 2*p1 + p0
    const P2 qa = e.p0 - p;
    const P2 b1 = e.p1 - e.p0;
    const P2 b2 = (e.p2 - e.p1) - b1;
    const f32 a = dot(b2, b2);
    const f32 b = 3.0f * dot(b1, b2);
    const f32 c = 2.0f * dot(b1, b1) + dot(qa, b2);
    const f32 d = dot(qa, b1);

    f32 cand[5] = {0.0f, 1.0f, 0.0f, 0.0f, 0.0f};
    f32 roots[3]{};
    const int nr = solve_cubic(a, b, c, d, roots);
    int nc = 2;
    for (int i = 0; i < nr; ++i) {
        if (roots[i] > 0.0f && roots[i] < 1.0f) {
            cand[nc++] = roots[i];
        }
    }

    SignedDist best{};
    for (int i = 0; i < nc; ++i) {
        const f32 t = cand[i];
        const P2 q = e.point(t);
        const P2 pq = p - q;
        const f32 dist = length(pq);
        const P2 der = normalize_safe(e.deriv(t));
        const f32 sgn = (cross(der, pq) >= 0.0f) ? 1.0f : -1.0f;
        const f32 ortho = (dist > 1e-6f) ? std::abs(cross(der, pq * (1.0f / dist))) : 0.0f;
        const SignedDist cur{sgn * dist, ortho};
        if (cur.closer_than(best)) best = cur;
    }
    return best;
}

// Horizontal ray-casting winding number to determine exact inside/outside polarity for MSDF sign correction.
[[nodiscard]] int contour_winding(const std::vector<EdgeSeg>& edges, P2 p) noexcept {
    int winding = 0;
    auto check_seg = [&](P2 a, P2 b) {
        if (a.y <= p.y) {
            if (b.y > p.y && cross(b - a, p - a) > 0.0f) ++winding;
        } else {
            if (b.y <= p.y && cross(b - a, p - a) < 0.0f) --winding;
        }
    };
    for (const EdgeSeg& e : edges) {
        if (!e.is_quad) {
            check_seg(e.p0, e.p2);
        } else {
            // Subdivide quadratic curve into 6 chords (plenty for exact winding at glyph scale)
            P2 prev = e.p0;
            for (int s = 1; s <= 6; ++s) {
                const P2 cur = e.point(static_cast<f32>(s) / 6.0f);
                check_seg(prev, cur);
                prev = cur;
            }
        }
    }
    return winding;
}

void color_contour_edges(std::vector<EdgeSeg>& contour) {
    if (contour.empty()) return;
    if (contour.size() == 1u) {
        contour[0].color = kWhite;
        return;
    }
    // Identify sharp corners where consecutive edge directions form an angle > ~3 degrees
    constexpr f32 kSinThresh = 0.052f;
    std::vector<usize> corners;
    for (usize i = 0; i < contour.size(); ++i) {
        const EdgeSeg& prev = contour[(i + contour.size() - 1u) % contour.size()];
        const EdgeSeg& cur  = contour[i];
        const P2 d0 = prev.dir_end();
        const P2 d1 = cur.dir_start();
        if (dot(d0, d1) <= 0.0f || std::abs(cross(d0, d1)) > kSinThresh) {
            corners.push_back(i);
        }
    }
    if (corners.empty()) {
        // Smooth loop (e.g. 'O'): all white
        for (auto& e : contour) e.color = kWhite;
        return;
    }
    if (corners.size() == 1u) {
        // Teardrop with 1 sharp corner: alternate Cyan / Yellow / Magenta
        const u8 cols[3] = {kMagenta, kWhite, kYellow};
        for (usize i = 0; i < contour.size(); ++i) {
            const usize idx = (corners[0] + i) % contour.size();
            contour[idx].color = cols[(i * 3u) / std::max<usize>(contour.size(), 1u) % 3u];
        }
        return;
    }

    // Multiple corners: cycle Cyan -> Magenta -> Yellow at every corner
    const u8 palette[3] = {kMagenta, kYellow, kCyan};
    u32 cidx = 0u;
    usize next_corner = 0u;
    const usize start = corners[0];
    for (usize step = 0; step < contour.size(); ++step) {
        const usize ei = (start + step) % contour.size();
        if (next_corner < corners.size() && ei == corners[next_corner]) {
            cidx = (cidx + 1u) % 3u;
            ++next_corner;
        }
        contour[ei].color = palette[cidx];
    }
    // Ensure last corner segment doesn't share color with first segment
    if (contour[start].color == contour[(start + contour.size() - 1u) % contour.size()].color) {
        contour[(start + contour.size() - 1u) % contour.size()].color =
            (contour[start].color == kCyan) ? kYellow : kCyan;
    }
}

[[nodiscard]] inline f32 median3(f32 a, f32 b, f32 c) noexcept {
    return std::max(std::min(a, b), std::min(std::max(a, b), c));
}

} // namespace

MsdfFontAtlas bake_msdf_font_atlas(std::span<const u8> ttf_bytes) {
    MsdfFontAtlas atlas{};
    if (ttf_bytes.empty()) return atlas;

    stbtt_fontinfo info{};
    if (!stbtt_InitFont(&info, ttf_bytes.data(), stbtt_GetFontOffsetForIndex(ttf_bytes.data(), 0))) {
        return atlas;
    }

    // Measure capital 'M' height to normalize metrics identically to UiOverlay's GDI cache (base_px = cap_h * 1.24)
    int mx0 = 0, my0 = 0, mx1 = 0, my1 = 0;
    if (!stbtt_GetCodepointBox(&info, 'M', &mx0, &my0, &mx1, &my1) || my1 <= my0) {
        return atlas;
    }
    const f32 em_scale = stbtt_ScaleForMappingEmToPixels(&info, 36.0f);
    const f32 cap_h_px = static_cast<f32>(my1 - my0) * em_scale;
    if (cap_h_px < 4.0f) return atlas;

    atlas.base_px = cap_h_px * 1.24f;
    atlas.ascent  = cap_h_px + (atlas.base_px - cap_h_px) * 0.46f;

    // 10x10 grid of 48x48 cells inside 512x512 atlas (fits all 96 ASCII glyphs comfortably with 4px margin)
    constexpr u32 kCols = 10u;
    constexpr u32 kCell = 48u;
    constexpr f32 kPad  = 5.0f;

    atlas.image.width = MsdfFontAtlas::kAtlasW;
    atlas.image.height = MsdfFontAtlas::kAtlasH;
    atlas.image.rgba.assign(static_cast<usize>(MsdfFontAtlas::kAtlasW) * MsdfFontAtlas::kAtlasH * 4u, 0u);
    for (usize k = 3u; k < atlas.image.rgba.size(); k += 4u) atlas.image.rgba[k] = 255u;

    const f32 inv_w = 1.0f / static_cast<f32>(MsdfFontAtlas::kAtlasW);
    const f32 inv_h = 1.0f / static_cast<f32>(MsdfFontAtlas::kAtlasH);

    auto bake_range = [&](int i0, int i1) {
        for (int idx = i0; idx < i1; ++idx) {
            const int ch = 32 + idx;
            int adv = 0, lsb = 0;
            stbtt_GetCodepointHMetrics(&info, ch, &adv, &lsb);
            MsdfGlyphMetric& gm = atlas.glyphs[static_cast<usize>(idx)];
            gm.advance = static_cast<f32>(adv) * em_scale;

            stbtt_vertex* verts = nullptr;
            const int nverts = stbtt_GetCodepointShape(&info, ch, &verts);
            if (nverts <= 0 || !verts) {
                if (verts) stbtt_FreeShape(&info, verts);
                continue;
            }

            // Convert stb_truetype contours (y-up font units -> y-down glyph pixels)
            std::vector<EdgeSeg> all_edges;
            std::vector<EdgeSeg> contour;
            P2 cur_pt{};
            f32 min_x = 1e9f, min_y = 1e9f, max_x = -1e9f, max_y = -1e9f;
            auto expand_box = [&](P2 p) {
                min_x = std::min(min_x, p.x); max_x = std::max(max_x, p.x);
                min_y = std::min(min_y, p.y); max_y = std::max(max_y, p.y);
            };

            auto flush_contour = [&]() {
                if (!contour.empty()) {
                    color_contour_edges(contour);
                    all_edges.insert(all_edges.end(), contour.begin(), contour.end());
                    contour.clear();
                }
            };

            for (int vi = 0; vi < nverts; ++vi) {
                const stbtt_vertex& v = verts[vi];
                const P2 p{static_cast<f32>(v.x) * em_scale, -static_cast<f32>(v.y) * em_scale};
                if (v.type == STBTT_vmove) {
                    flush_contour();
                    cur_pt = p;
                    expand_box(p);
                } else if (v.type == STBTT_vline) {
                    if (length(p - cur_pt) > 1e-4f) {
                        contour.push_back({cur_pt, {}, p, false, kWhite});
                        expand_box(p);
                        cur_pt = p;
                    }
                } else if (v.type == STBTT_vcurve) {
                    const P2 c{static_cast<f32>(v.cx) * em_scale, -static_cast<f32>(v.cy) * em_scale};
                    if (length(p - cur_pt) > 1e-4f || length(c - cur_pt) > 1e-4f) {
                        contour.push_back({cur_pt, c, p, true, kWhite});
                        expand_box(c);
                        expand_box(p);
                        cur_pt = p;
                    }
                }
            }
            flush_contour();
            stbtt_FreeShape(&info, verts);

            if (all_edges.empty() || max_x <= min_x || max_y <= min_y) continue;

            // Fit glyph + kPad inside kCell x kCell texels
            const f32 bw = max_x - min_x;
            const f32 bh = max_y - min_y;
            const f32 avail = static_cast<f32>(kCell) - 2.0f * kPad;
            const f32 fit = std::min(1.0f, avail / std::max(bw, bh));
            const f32 cell_w = std::min(static_cast<f32>(kCell), bw * fit + 2.0f * kPad);
            const f32 cell_h = std::min(static_cast<f32>(kCell), bh * fit + 2.0f * kPad);

            const u32 col_i = static_cast<u32>(idx) % kCols;
            const u32 row_i = static_cast<u32>(idx) / kCols;
            const u32 ox = col_i * kCell;
            const u32 oy = row_i * kCell;
            const u32 cw = static_cast<u32>(std::ceil(cell_w));
            const u32 ch_px = static_cast<u32>(std::ceil(cell_h));

            const f32 inv_fit = 1.0f / std::max(fit, 1e-4f);
            const f32 inv_range = 1.0f / (MsdfFontAtlas::kPxRange * inv_fit);

            for (u32 py = 0; py < ch_px; ++py) {
                const f32 gy = min_y + (static_cast<f32>(py) + 0.5f - kPad) * inv_fit;
                for (u32 px = 0; px < cw; ++px) {
                    const f32 gx = min_x + (static_cast<f32>(px) + 0.5f - kPad) * inv_fit;
                    const P2 q{gx, gy};

                    SignedDist dr{}, dg{}, db{};
                    for (const EdgeSeg& e : all_edges) {
                        const SignedDist sd = signed_distance_edge(e, q);
                        if ((e.color & kRed)   && sd.closer_than(dr)) dr = sd;
                        if ((e.color & kGreen) && sd.closer_than(dg)) dg = sd;
                        if ((e.color & kBlue)  && sd.closer_than(db)) db = sd;
                    }

                    // Exact winding sign correction so interior is ALWAYS positive (> 0.5) and exterior negative (< 0.5)
                    const bool inside = (contour_winding(all_edges, q) != 0);
                    f32 sr = dr.dist;
                    f32 sg = dg.dist;
                    f32 sb = db.dist;
                    const f32 med = median3(sr, sg, sb);
                    if ((med > 0.0f) != inside) {
                        sr = -sr;
                        sg = -sg;
                        sb = -sb;
                    }

                    const auto enc = [&](f32 d) -> u8 {
                        const f32 v = std::clamp(0.5f + d * inv_range, 0.0f, 1.0f);
                        return static_cast<u8>(v * 255.0f + 0.5f);
                    };

                    const usize dst = (static_cast<usize>(oy + py) * MsdfFontAtlas::kAtlasW + (ox + px)) * 4u;
                    atlas.image.rgba[dst + 0u] = enc(sr);
                    atlas.image.rgba[dst + 1u] = enc(sg);
                    atlas.image.rgba[dst + 2u] = enc(sb);
                    atlas.image.rgba[dst + 3u] = 255u;
                }
            }

            gm.x0 = min_x - kPad * inv_fit;
            gm.y0 = min_y - kPad * inv_fit;
            gm.x1 = gm.x0 + static_cast<f32>(cw) * inv_fit;
            gm.y1 = gm.y0 + static_cast<f32>(ch_px) * inv_fit;
            gm.u0 = static_cast<f32>(ox) * inv_w;
            gm.v0 = static_cast<f32>(oy) * inv_h;
            gm.u1 = static_cast<f32>(ox + cw) * inv_w;
            gm.v1 = static_cast<f32>(oy + ch_px) * inv_h;
        }
    };

    const u32 hw = std::max(1u, std::thread::hardware_concurrency());
    const u32 n_threads = std::min(hw, 8u);
    if (n_threads <= 1u) {
        bake_range(0, 96);
    } else {
        std::vector<std::thread> workers;
        workers.reserve(n_threads);
        const int chunk = (96 + static_cast<int>(n_threads) - 1) / static_cast<int>(n_threads);
        for (u32 ti = 0; ti < n_threads; ++ti) {
            const int a = static_cast<int>(ti) * chunk;
            const int b = std::min(96, a + chunk);
            if (a < b) workers.emplace_back(bake_range, a, b);
        }
        for (auto& th : workers) th.join();
    }

    atlas.ok = true;
    return atlas;
}

} // namespace nova::renderer::detail
