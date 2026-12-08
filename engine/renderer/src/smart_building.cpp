#include "nova/renderer/smart_building.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace nova::renderer {
namespace {

constexpr f32 kPi = 3.14159265359f;

struct QuantKey {
    i64 x, y, z;
    bool operator==(const QuantKey& o) const noexcept { return x == o.x && y == o.y && z == o.z; }
};

struct QuantKeyHash {
    usize operator()(const QuantKey& k) const noexcept {
        u64 h = static_cast<u64>(k.x) * 73856093ull ^
                static_cast<u64>(k.y) * 19349663ull ^
                static_cast<u64>(k.z) * 83492791ull;
        h ^= (h >> 33u);
        h *= 0xff51afd7ed558ccdull;
        return static_cast<usize>(h ^ (h >> 33u));
    }
};

f32 cross2(const math::Vec2& a, const math::Vec2& b) noexcept {
    return a.x * b.y - a.y * b.x;
}

f32 polygon_signed_area_xz(const std::vector<math::Vec2>& poly) noexcept {
    f32 area = 0.0f;
    const usize n = poly.size();
    for (usize i = 0; i < n; ++i) {
        const auto& a = poly[i];
        const auto& b = poly[(i + 1u) % n];
        area += a.x * b.y - b.x * a.y;
    }
    return 0.5f * area;
}

// Ensures polygon is CCW in XZ (positive signed area in X-Z plane) for consistent outward normals.
std::vector<math::Vec2> normalized_ccw_polygon(const std::vector<math::Vec2>& raw) {
    std::vector<math::Vec2> out = raw;
    if (out.size() >= 3u && polygon_signed_area_xz(out) < 0.0f) {
        std::reverse(out.begin(), out.end());
    }
    return out;
}

// Offsets a closed CCW polygon outward by `dist` using mitered corner intersections (clamped for sharp angles).
std::vector<math::Vec2> offset_polygon_outward(const std::vector<math::Vec2>& ccw, f32 dist) {
    const usize n = ccw.size();
    if (n < 3u || std::abs(dist) < 1e-5f) return ccw;
    std::vector<math::Vec2> out(n);
    for (usize i = 0; i < n; ++i) {
        const math::Vec2 prev = ccw[(i + n - 1u) % n];
        const math::Vec2 curr = ccw[i];
        const math::Vec2 next = ccw[(i + 1u) % n];
        const math::Vec2 e0{curr.x - prev.x, curr.y - prev.y};
        const math::Vec2 e1{next.x - curr.x, next.y - curr.y};
        const f32 l0 = std::max(1e-5f, std::sqrt(e0.x * e0.x + e0.y * e0.y));
        const f32 l1 = std::max(1e-5f, std::sqrt(e1.x * e1.x + e1.y * e1.y));
        // For CCW in (x, z), outward normal is (+dy, -dx)
        const math::Vec2 n0{e0.y / l0, -e0.x / l0};
        const math::Vec2 n1{e1.y / l1, -e1.x / l1};
        math::Vec2 bis{n0.x + n1.x, n0.y + n1.y};
        const f32 bl = std::sqrt(bis.x * bis.x + bis.y * bis.y);
        if (bl < 1e-4f) {
            out[i] = {curr.x + n0.x * dist, curr.y + n0.y * dist};
        } else {
            bis = {bis.x / bl, bis.y / bl};
            const f32 cos_half = std::max(0.35f, bis.x * n0.x + bis.y * n0.y);
            const f32 miter = std::min(dist / cos_half, std::abs(dist) * 2.5f);
            out[i] = {curr.x + bis.x * miter, curr.y + bis.y * miter};
        }
    }
    return out;
}

// Exact 2D Ear-Clipping Triangulation for arbitrary simple CCW polygons (L-shape, U-shape, courtyard, etc.).
std::vector<u32> ear_clip_ccw(const std::vector<math::Vec2>& poly) {
    std::vector<u32> tris;
    const usize n = poly.size();
    if (n < 3u) return tris;
    std::vector<u32> idx(n);
    for (usize i = 0; i < n; ++i) idx[i] = static_cast<u32>(i);

    auto pt_in_tri = [](const math::Vec2& p, const math::Vec2& a, const math::Vec2& b, const math::Vec2& c) -> bool {
        const f32 c1 = cross2({b.x - a.x, b.y - a.y}, {p.x - a.x, p.y - a.y});
        const f32 c2 = cross2({c.x - b.x, c.y - b.y}, {p.x - b.x, p.y - b.y});
        const f32 c3 = cross2({a.x - c.x, a.y - c.y}, {p.x - c.x, p.y - c.y});
        return c1 >= -1e-6f && c2 >= -1e-6f && c3 >= -1e-6f;
    };

    usize guard = n * n + 16u;
    while (idx.size() > 3u && guard-- > 0u) {
        bool found = false;
        const usize m = idx.size();
        for (usize i = 0; i < m; ++i) {
            const u32 ia = idx[(i + m - 1u) % m];
            const u32 ib = idx[i];
            const u32 ic = idx[(i + 1u) % m];
            const math::Vec2& a = poly[ia];
            const math::Vec2& b = poly[ib];
            const math::Vec2& c = poly[ic];
            if (cross2({b.x - a.x, b.y - a.y}, {c.x - b.x, c.y - b.y}) <= 1e-6f) continue;

            bool contains = false;
            for (usize j = 0; j < m; ++j) {
                const u32 ip = idx[j];
                if (ip == ia || ip == ib || ip == ic) continue;
                if (pt_in_tri(poly[ip], a, b, c)) { contains = true; break; }
            }
            if (contains) continue;
            tris.push_back(ia);
            tris.push_back(ib);
            tris.push_back(ic);
            idx.erase(idx.begin() + static_cast<ptrdiff_t>(i));
            found = true;
            break;
        }
        if (!found) break;
    }
    if (idx.size() == 3u) {
        tris.push_back(idx[0]);
        tris.push_back(idx[1]);
        tris.push_back(idx[2]);
    }
    return tris;
}

// Appends a watertight extruded prism from a CCW 2D polygon in XZ from y0 to y1.
void append_extruded_polygon(PolyMesh& pm, const std::vector<math::Vec2>& ccw_poly, f32 y0, f32 y1, u32 mat_slot = 0) {
    const usize n = ccw_poly.size();
    if (n < 3u || y1 <= y0 + 1e-4f) return;
    const std::vector<u32> tris = ear_clip_ccw(ccw_poly);
    if (tris.empty()) return;

    const u32 base = static_cast<u32>(pm.vertices.size());
    for (usize i = 0; i < n; ++i) pm.vertices.push_back({ccw_poly[i].x, y0, ccw_poly[i].y}); // 0..n-1 bottom
    for (usize i = 0; i < n; ++i) pm.vertices.push_back({ccw_poly[i].x, y1, ccw_poly[i].y}); // n..2n-1 top

    // Note: in right-handed (X right, Y up, Z forward), a CCW polygon in (x, z) has cross(e_x, e_z) = -Y!
    // So +Y top face winding is reversed (ic, ib, ia), and -Y bottom face winding is (ia, ib, ic).
    for (usize t = 0; t + 2 < tris.size(); t += 3) {
        const u32 a = tris[t], b = tris[t + 1], c = tris[t + 2];
        pm.faces.push_back({{base + static_cast<u32>(n) + c, base + static_cast<u32>(n) + b, base + static_cast<u32>(n) + a}, mat_slot});
        pm.faces.push_back({{base + a, base + b, base + c}, mat_slot});
    }
    // Side walls (outward normal is (+dz, 0, -dx))
    for (usize i = 0; i < n; ++i) {
        const u32 i0 = static_cast<u32>(i);
        const u32 i1 = static_cast<u32>((i + 1u) % n);
        const u32 b0 = base + i0;
        const u32 b1 = base + i1;
        const u32 t0 = base + static_cast<u32>(n) + i0;
        const u32 t1 = base + static_cast<u32>(n) + i1;
        pm.faces.push_back({{b0, t0, t1, b1}, mat_slot});
    }
}

// Appends a watertight oriented box in world space (center c, local axes u, v, w with (u x v) == w).
void append_oriented_box(PolyMesh& pm,
                         const math::Vec3& c,
                         const math::Vec3& ax_u,
                         const math::Vec3& ax_v,
                         const math::Vec3& ax_w,
                         f32 hu, f32 hv, f32 hw,
                         u32 mat_slot = 0) {
    const u32 base = static_cast<u32>(pm.vertices.size());
    const math::Vec3 u = ax_u * hu;
    const math::Vec3 v = ax_v * hv;
    const math::Vec3 w = ax_w * hw;

    pm.vertices.push_back(c - u - v - w); // 0
    pm.vertices.push_back(c + u - v - w); // 1
    pm.vertices.push_back(c + u + v - w); // 2
    pm.vertices.push_back(c - u + v - w); // 3
    pm.vertices.push_back(c - u - v + w); // 4
    pm.vertices.push_back(c + u - v + w); // 5
    pm.vertices.push_back(c + u + v + w); // 6
    pm.vertices.push_back(c - u + v + w); // 7

    auto add_q = [&](u32 a, u32 b, u32 cc, u32 d) {
        pm.faces.push_back({{base + a, base + b, base + cc, base + d}, mat_slot});
    };
    add_q(4, 5, 6, 7); // +w
    add_q(1, 0, 3, 2); // -w
    add_q(5, 1, 2, 6); // +u
    add_q(0, 4, 7, 3); // -u
    add_q(7, 6, 2, 3); // +v
    add_q(0, 1, 5, 4); // -v
}

// Appends a watertight N-sided tapered frustum/cylinder along local +Y (for planters, sconces, foliage).
void append_frustum_y(PolyMesh& pm, const math::Vec3& base_center, f32 r_bot, f32 r_top, f32 height, u32 sides, u32 mat_slot) {
    sides = std::max(5u, sides);
    const u32 base = static_cast<u32>(pm.vertices.size());
    for (u32 i = 0; i < sides; ++i) {
        const f32 a = (2.0f * kPi * static_cast<f32>(i)) / static_cast<f32>(sides);
        const f32 ca = std::cos(a), sa = std::sin(a);
        pm.vertices.push_back({base_center.x + ca * r_bot, base_center.y, base_center.z + sa * r_bot});
    }
    for (u32 i = 0; i < sides; ++i) {
        const f32 a = (2.0f * kPi * static_cast<f32>(i)) / static_cast<f32>(sides);
        const f32 ca = std::cos(a), sa = std::sin(a);
        pm.vertices.push_back({base_center.x + ca * r_top, base_center.y + height, base_center.z + sa * r_top});
    }
    const u32 bot_c = base + sides * 2u;
    const u32 top_c = bot_c + 1u;
    pm.vertices.push_back(base_center);
    pm.vertices.push_back({base_center.x, base_center.y + height, base_center.z});

    for (u32 i = 0; i < sides; ++i) {
        const u32 j = (i + 1u) % sides;
        // Outward side quad (since circle goes +X -> +Z, outward is (+ca, 0, +sa))
        pm.faces.push_back({{base + i, base + sides + i, base + sides + j, base + j}, mat_slot});
        // Bottom cap (-Y)
        pm.faces.push_back({{bot_c, base + i, base + j}, mat_slot});
        // Top cap (+Y)
        pm.faces.push_back({{top_c, base + sides + j, base + sides + i}, mat_slot});
    }
}

void compute_wall_frame(const math::Vec2& a, const math::Vec2& b,
                        math::Vec3& out_u, math::Vec3& out_v, math::Vec3& out_w, f32& out_len) noexcept {
    const math::Vec2 d{b.x - a.x, b.y - a.y};
    out_len = std::sqrt(d.x * d.x + d.y * d.y);
    const math::Vec2 dir = out_len > 1e-5f ? math::Vec2{d.x / out_len, d.y / out_len} : math::Vec2{1.0f, 0.0f};
    out_u = {dir.x, 0.0f, dir.y};
    out_v = {0.0f, 1.0f, 0.0f};
    out_w = math::cross(out_u, out_v); // (out_u x out_v) == out_w
}

// Appends a watertight wall segment with clean quad-subdivided openings + base plinth + top cornice trim.
void append_wall_segment(PolyMesh& pm,
                         const math::Vec2& a,
                         const math::Vec2& b,
                         f32 base_y,
                         f32 height,
                         f32 thickness,
                         const std::vector<BuildingOpening>& wall_openings,
                         u32 mat_slot = 0) {
    const math::Vec2 d2{b.x - a.x, b.y - a.y};
    const f32 len = std::sqrt(d2.x * d2.x + d2.y * d2.y);
    if (len < 0.05f || height < 0.05f || thickness < 0.02f) return;

    const math::Vec2 dir2{d2.x / len, d2.y / len};
    const math::Vec2 nrm2{dir2.y, -dir2.x};
    const math::Vec3 ax_u{dir2.x, 0.0f, dir2.y};
    const math::Vec3 ax_v{0.0f, 1.0f, 0.0f};
    const math::Vec3 ax_w{nrm2.x, 0.0f, nrm2.y};
    const f32 half_t = 0.5f * thickness;

    std::vector<f32> xs{0.0f, len};
    std::vector<f32> ys{0.0f, height};

    struct ClampedOp { f32 x0, x1, y0, y1; };
    std::vector<ClampedOp> ops;
    ops.reserve(wall_openings.size());

    constexpr f32 kMinMargin = 0.14f;
    for (const auto& op : wall_openings) {
        const f32 cx = std::clamp(op.u_center, 0.0f, 1.0f) * len;
        const f32 x0 = std::clamp(cx - 0.5f * op.width, kMinMargin, len - kMinMargin);
        const f32 x1 = std::clamp(cx + 0.5f * op.width, kMinMargin, len - kMinMargin);
        const f32 y0 = std::clamp(op.v_bottom, 0.0f, height - 0.15f);
        const f32 y1 = std::clamp(op.v_bottom + op.height, 0.15f, height - 0.12f);
        if (x1 - x0 < 0.15f || y1 - y0 < 0.15f) continue;
        ops.push_back({x0, x1, y0, y1});
        xs.push_back(x0);
        xs.push_back(x1);
        ys.push_back(y0);
        ys.push_back(y1);
    }

    auto dedup_sort = [](std::vector<f32>& vals) {
        std::sort(vals.begin(), vals.end());
        std::vector<f32> out;
        out.reserve(vals.size());
        for (f32 v : vals) {
            if (out.empty() || v - out.back() > 1e-3f) out.push_back(v);
        }
        vals = std::move(out);
    };
    dedup_sort(xs);
    dedup_sort(ys);

    const usize nx = xs.size() - 1u;
    const usize ny = ys.size() - 1u;
    if (nx == 0 || ny == 0) return;

    std::vector<u8> solid(nx * ny, 1u);
    for (usize iy = 0; iy < ny; ++iy) {
        const f32 cy = 0.5f * (ys[iy] + ys[iy + 1]);
        for (usize ix = 0; ix < nx; ++ix) {
            const f32 cx = 0.5f * (xs[ix] + xs[ix + 1]);
            for (const auto& op : ops) {
                if (cx > op.x0 && cx < op.x1 && cy > op.y0 && cy < op.y1) {
                    solid[iy * nx + ix] = 0u;
                    break;
                }
            }
        }
    }

    std::unordered_map<QuantKey, u32, QuantKeyHash> vert_map;
    const math::Vec3 origin{a.x, base_y, a.y};
    auto get_v = [&](usize ix, usize iy, int side) -> u32 {
        const QuantKey k{static_cast<i64>(ix), static_cast<i64>(iy), static_cast<i64>(side)};
        auto it = vert_map.find(k);
        if (it != vert_map.end()) return it->second;
        const f32 wz = (side == 0) ? -half_t : half_t;
        const math::Vec3 p = origin + ax_u * xs[ix] + ax_v * ys[iy] + ax_w * wz;
        const u32 idx = static_cast<u32>(pm.vertices.size());
        pm.vertices.push_back(p);
        vert_map.emplace(k, idx);
        return idx;
    };

    auto is_solid = [&](i64 ix, i64 iy) -> bool {
        if (ix < 0 || iy < 0 || ix >= static_cast<i64>(nx) || iy >= static_cast<i64>(ny)) return false;
        return solid[static_cast<usize>(iy) * nx + static_cast<usize>(ix)] != 0u;
    };
    auto add_q = [&](u32 v0, u32 v1, u32 v2, u32 v3) {
        pm.faces.push_back({{v0, v1, v2, v3}, mat_slot});
    };

    for (usize iy = 0; iy < ny; ++iy) {
        for (usize ix = 0; ix < nx; ++ix) {
            if (!is_solid(static_cast<i64>(ix), static_cast<i64>(iy))) continue;
            add_q(get_v(ix, iy, 1), get_v(ix, iy + 1, 1), get_v(ix + 1, iy + 1, 1), get_v(ix + 1, iy, 1));
            add_q(get_v(ix, iy, 0), get_v(ix + 1, iy, 0), get_v(ix + 1, iy + 1, 0), get_v(ix, iy + 1, 0));
            if (!is_solid(static_cast<i64>(ix) - 1, static_cast<i64>(iy))) {
                add_q(get_v(ix, iy, 0), get_v(ix, iy + 1, 0), get_v(ix, iy + 1, 1), get_v(ix, iy, 1));
            }
            if (!is_solid(static_cast<i64>(ix) + 1, static_cast<i64>(iy))) {
                add_q(get_v(ix + 1, iy, 1), get_v(ix + 1, iy + 1, 1), get_v(ix + 1, iy + 1, 0), get_v(ix + 1, iy, 0));
            }
            if (!is_solid(static_cast<i64>(ix), static_cast<i64>(iy) - 1)) {
                add_q(get_v(ix, iy, 0), get_v(ix, iy, 1), get_v(ix + 1, iy, 1), get_v(ix + 1, iy, 0));
            }
            if (!is_solid(static_cast<i64>(ix), static_cast<i64>(iy) + 1)) {
                add_q(get_v(ix, iy + 1, 1), get_v(ix, iy + 1, 0), get_v(ix + 1, iy + 1, 0), get_v(ix + 1, iy + 1, 1));
            }
        }
    }

    // Architectural Top Cornice Band (sleek stepped frieze just under the roof slab)
    math::Vec3 fu{}, fv{}, fw{};
    f32 flen = 0.0f;
    compute_wall_frame(a, b, fu, fv, fw, flen);
    const math::Vec3 mid_top = origin + fu * (0.5f * len) + fv * (height - 0.06f);
    append_oriented_box(pm, mid_top, fu, fv, fw, 0.5f * len + half_t + 0.03f, 0.06f, half_t + 0.035f, mat_slot);

    // Architectural Base Plinth Trim (segmented cleanly around any floor-level Door openings!)
    const f32 plinth_h = 0.14f;
    for (usize ix = 0; ix < nx; ++ix) {
        if (!is_solid(static_cast<i64>(ix), 0)) continue; // skip Door opening!
        const f32 sx0 = xs[ix], sx1 = xs[ix + 1];
        const f32 sw = sx1 - sx0;
        if (sw < 0.05f) continue;
        const math::Vec3 mid_bot = origin + fu * (0.5f * (sx0 + sx1)) + fv * (0.5f * plinth_h);
        append_oriented_box(pm, mid_bot, fu, fv, fw, 0.5f * sw, 0.5f * plinth_h, half_t + 0.028f, mat_slot);
    }
}

u32 storeys(const BuildingConfig& cfg) noexcept { return std::clamp(cfg.floors, 1u, 12u); }

// Opening rectangle clamped into ITS storey, returned with an absolute height above the wall base.
BuildingOpening opening_in_storey(const BuildingOpening& op, const BuildingConfig& cfg) noexcept {
    BuildingOpening o = op;
    const f32 wh = cfg.wall_height;
    const u32 fl = std::min(op.floor, storeys(cfg) - 1u);
    const f32 v0 = std::clamp(op.v_bottom, 0.0f, std::max(0.0f, wh - 0.37f));
    o.v_bottom = static_cast<f32>(fl) * wh + v0;
    o.height = std::max(0.0f, std::min(op.height, wh - v0 - 0.16f));
    o.floor = 0;
    return o;
}

// Signed area / rectangle decomposition used by the roofs.
struct RoofRect { math::Vec2 c; math::Vec2 ax; math::Vec2 az; f32 hx, hz; };

// Frame aligned with the longest footprint edge. A rectilinear footprint (every edge parallel to one of the two
// frame axes: rectangle, L, T, U, stepped) is split into rectangles by vertical slabs that are merged when they
// have the same extent; any other footprint gets its oriented bounding rectangle.
std::vector<RoofRect> footprint_rects(const std::vector<math::Vec2>& nodes, f32* fill_ratio = nullptr) {
    std::vector<RoofRect> out;
    const usize n = nodes.size();
    if (n < 3u) return out;
    usize longest = 0;
    f32 best = -1.0f;
    for (usize i = 0; i < n; ++i) {
        const math::Vec2 d{nodes[(i + 1) % n].x - nodes[i].x, nodes[(i + 1) % n].y - nodes[i].y};
        const f32 l = d.x * d.x + d.y * d.y;
        if (l > best) { best = l; longest = i; }
    }
    const math::Vec2 d0{nodes[(longest + 1) % n].x - nodes[longest].x, nodes[(longest + 1) % n].y - nodes[longest].y};
    const f32 l0 = std::max(1e-5f, std::sqrt(d0.x * d0.x + d0.y * d0.y));
    const math::Vec2 e{d0.x / l0, d0.y / l0};
    const math::Vec2 pz{-e.y, e.x};
    std::vector<math::Vec2> f(n);
    f32 x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
    for (usize i = 0; i < n; ++i) {
        f[i] = {nodes[i].x * e.x + nodes[i].y * e.y, nodes[i].x * pz.x + nodes[i].y * pz.y};
        x0 = std::min(x0, f[i].x); x1 = std::max(x1, f[i].x);
        z0 = std::min(z0, f[i].y); z1 = std::max(z1, f[i].y);
    }
    auto to_rect = [&](f32 ax0, f32 ax1, f32 az0, f32 az1) {
        const f32 cx = 0.5f * (ax0 + ax1), cz = 0.5f * (az0 + az1);
        RoofRect r{};
        r.c = {e.x * cx + pz.x * cz, e.y * cx + pz.y * cz};
        r.ax = e;
        r.az = pz;
        r.hx = 0.5f * (ax1 - ax0);
        r.hz = 0.5f * (az1 - az0);
        return r;
    };
    if (fill_ratio) {
        const f32 env = std::max(1e-4f, (x1 - x0) * (z1 - z0));
        *fill_ratio = std::abs(polygon_signed_area_xz(nodes)) / env;
    }
    constexpr f32 kEps = 0.03f;
    bool rectilinear = true;
    for (usize i = 0; i < n && rectilinear; ++i) {
        const math::Vec2 a = f[i], b = f[(i + 1) % n];
        if (std::abs(a.x - b.x) > kEps && std::abs(a.y - b.y) > kEps) rectilinear = false;
    }
    if (!rectilinear) {
        out.push_back(to_rect(x0, x1, z0, z1));
        return out;
    }
    std::vector<f32> xs;
    for (const auto& q : f) xs.push_back(q.x);
    std::sort(xs.begin(), xs.end());
    std::vector<f32> ux;
    for (f32 v : xs) if (ux.empty() || v - ux.back() > kEps) ux.push_back(v);
    struct Open { f32 xa, xb, za, zb; bool alive; };
    std::vector<Open> open;
    for (usize si = 0; si + 1 < ux.size(); ++si) {
        const f32 xm = 0.5f * (ux[si] + ux[si + 1]);
        std::vector<f32> zs;
        for (usize i = 0; i < n; ++i) {
            const math::Vec2 a = f[i], b = f[(i + 1) % n];
            if (std::abs(a.y - b.y) > kEps) continue; // edges along the frame x axis only
            if (xm > std::min(a.x, b.x) && xm < std::max(a.x, b.x)) zs.push_back(0.5f * (a.y + b.y));
        }
        std::sort(zs.begin(), zs.end());
        for (auto& o : open) o.alive = false;
        std::vector<Open> next;
        for (usize k = 0; k + 1 < zs.size(); k += 2) {
            const f32 za = zs[k], zb = zs[k + 1];
            bool merged = false;
            for (auto& o : open) {
                if (!o.alive && std::abs(o.za - za) < kEps && std::abs(o.zb - zb) < kEps && std::abs(o.xb - ux[si]) < kEps) {
                    o.xb = ux[si + 1];
                    o.alive = true;
                    merged = true;
                    break;
                }
            }
            if (!merged) next.push_back({ux[si], ux[si + 1], za, zb, true});
        }
        for (auto& o : open) if (!o.alive) out.push_back(to_rect(o.xa, o.xb, o.za, o.zb));
        std::erase_if(open, [](const Open& o) { return !o.alive; });
        for (auto& o : next) open.push_back(o);
    }
    for (auto& o : open) out.push_back(to_rect(o.xa, o.xb, o.za, o.zb));
    if (out.empty()) out.push_back(to_rect(x0, x1, z0, z1));
    return out;
}

// Closed convex roof solid over one rectangle: flat soffit, fascia rim of thickness rt, then two (gable) or four
// (hip) slopes up to the ridge, which runs along the longer side. Faces are oriented outward from the centroid.
void append_pitched_roof(PolyMesh& pm, const RoofRect& r0, f32 y0, f32 rt, f32 overhang, f32 pitch_deg, bool hip) {
    RoofRect r = r0;
    if (r.hz > r.hx) { std::swap(r.hx, r.hz); std::swap(r.ax, r.az); }
    const f32 hx = r.hx + overhang, hz = r.hz + overhang;
    if (hx < 0.1f || hz < 0.1f) return;
    const f32 rise = hz * std::tan(std::clamp(pitch_deg, 5.0f, 60.0f) * kPi / 180.0f);
    const f32 rl = hip ? std::max(hx - hz, 0.02f) : hx;
    auto P = [&](f32 x, f32 y, f32 z) {
        return math::Vec3{r.c.x + r.ax.x * x + r.az.x * z, y, r.c.y + r.ax.y * x + r.az.y * z};
    };
    const u32 b = static_cast<u32>(pm.vertices.size());
    const f32 sx[4] = {-1.0f, 1.0f, 1.0f, -1.0f}, sz[4] = {-1.0f, -1.0f, 1.0f, 1.0f};
    for (int i = 0; i < 4; ++i) pm.vertices.push_back(P(sx[i] * hx, y0, sz[i] * hz));        // b+0..3 soffit
    for (int i = 0; i < 4; ++i) pm.vertices.push_back(P(sx[i] * hx, y0 + rt, sz[i] * hz));   // b+4..7 eave top
    pm.vertices.push_back(P(-rl, y0 + rt + rise, 0.0f));                                      // b+8 ridge -x
    pm.vertices.push_back(P(rl, y0 + rt + rise, 0.0f));                                       // b+9 ridge +x
    math::Vec3 cen{};
    for (u32 i = 0; i < 10; ++i) cen = cen + pm.vertices[b + i];
    cen = cen * 0.1f;
    auto face = [&](std::vector<u32> ids) {
        for (u32& v : ids) v += b;
        const math::Vec3 p0 = pm.vertices[ids[0]], p1 = pm.vertices[ids[1]], p2 = pm.vertices[ids[2]];
        math::Vec3 fc{};
        for (u32 v : ids) fc = fc + pm.vertices[v];
        fc = fc * (1.0f / static_cast<f32>(ids.size()));
        if (math::dot(math::cross(p1 - p0, p2 - p0), fc - cen) < 0.0f) std::reverse(ids.begin(), ids.end());
        pm.faces.push_back({ids, 0u});
    };
    face({0, 1, 2, 3});
    for (u32 i = 0; i < 4; ++i) face({i, (i + 1) % 4, 4 + (i + 1) % 4, 4 + i});
    face({4, 5, 9, 8});   // slope -z
    face({6, 7, 8, 9});   // slope +z
    face({5, 6, 9});      // end +x (vertical gable triangle when rl == hx)
    face({7, 4, 8});      // end -x
}

} // namespace

f32 building_total_wall_height(const BuildingConfig& cfg) noexcept {
    return cfg.wall_height * static_cast<f32>(storeys(cfg));
}

WallHitResult raycast_building_walls(const BuildingBlueprint& bp,
                                     const math::Vec3& ray_origin,
                                     const math::Vec3& ray_dir) noexcept {
    WallHitResult best{};
    best.t_ray = 1e9f;
    if (bp.nodes.size() < 2u) return best;

    const usize seg_count = bp.closed ? bp.nodes.size() : (bp.nodes.size() - 1u);
    const f32 y_min = bp.base_y + (bp.cfg.show_foundations ? bp.cfg.foundation_height : 0.0f);
    const f32 total_h = building_total_wall_height(bp.cfg);
    const f32 y_max = y_min + total_h;
    const f32 half_t = 0.5f * bp.cfg.wall_thickness;

    for (usize wi = 0; wi < seg_count; ++wi) {
        const math::Vec2 a = bp.nodes[wi];
        const math::Vec2 b = bp.nodes[(wi + 1u) % bp.nodes.size()];
        math::Vec3 ax_u{}, ax_v{}, ax_w{};
        f32 len = 0.0f;
        compute_wall_frame(a, b, ax_u, ax_v, ax_w, len);
        if (len < 0.05f) continue;

        const math::Vec3 center{0.5f * (a.x + b.x), 0.5f * (y_min + y_max), 0.5f * (a.y + b.y)};
        const math::Vec3 he{0.5f * len, 0.5f * total_h, half_t + 0.03f};

        const math::Vec3 rel = ray_origin - center;
        const math::Vec3 ro{math::dot(rel, ax_u), math::dot(rel, ax_v), math::dot(rel, ax_w)};
        const math::Vec3 rd{math::dot(ray_dir, ax_u), math::dot(ray_dir, ax_v), math::dot(ray_dir, ax_w)};

        f32 tmin = 0.0f;
        f32 tmax = best.t_ray;
        int hit_axis = -1;
        f32 hit_sign = 1.0f;

        auto slab = [&](f32 o, f32 d, f32 ext, int axis) -> bool {
            if (std::abs(d) < 1e-7f) return std::abs(o) <= ext;
            f32 t0 = (-ext - o) / d;
            f32 t1 = ( ext - o) / d;
            f32 s = -1.0f;
            if (t0 > t1) { std::swap(t0, t1); s = 1.0f; }
            if (t0 > tmin) { tmin = t0; hit_axis = axis; hit_sign = s; }
            tmax = std::min(tmax, t1);
            return tmin <= tmax;
        };

        if (!slab(ro.x, rd.x, he.x, 0) || !slab(ro.y, rd.y, he.y, 1) || !slab(ro.z, rd.z, he.z, 2)) continue;
        if (tmin <= 0.05f || tmin >= best.t_ray) continue;

        const math::Vec3 hit_p = ray_origin + ray_dir * tmin;
        const math::Vec3 hit_rel = hit_p - math::Vec3{a.x, y_min, a.y};
        best.hit = true;
        best.wall_index = static_cast<u32>(wi);
        best.t_ray = tmin;
        best.point = hit_p;
        best.wall_length = len;
        best.u_norm = std::clamp(math::dot(hit_rel, ax_u) / len, 0.05f, 0.95f);
        best.v_height = std::clamp(hit_p.y - y_min, 0.0f, total_h); // absolute; storey = v_height / wall_height
        if (hit_axis == 2)      best.normal = ax_w * hit_sign;
        else if (hit_axis == 0) best.normal = ax_u * hit_sign;
        else                    best.normal = ax_v * hit_sign;
    }
    return best;
}

PolyMesh build_building_foundations(const BuildingBlueprint& bp) {
    PolyMesh pm;
    if (bp.nodes.size() < 2u || !bp.cfg.show_foundations) return pm;
    const usize seg_count = bp.closed ? bp.nodes.size() : (bp.nodes.size() - 1u);
    const f32 fh = std::max(bp.cfg.foundation_height, 0.08f);
    const f32 ft = bp.cfg.wall_thickness + 2.0f * bp.cfg.foundation_outset;
    const f32 cy = bp.base_y + 0.5f * fh;

    // Segmented precast architectural concrete foundation blocks along each wall (like the concept video!)
    for (usize wi = 0; wi < seg_count; ++wi) {
        const math::Vec2 a = bp.nodes[wi];
        const math::Vec2 b = bp.nodes[(wi + 1u) % bp.nodes.size()];
        math::Vec3 ax_u{}, ax_v{}, ax_w{};
        f32 len = 0.0f;
        compute_wall_frame(a, b, ax_u, ax_v, ax_w, len);
        if (len < 0.05f) continue;

        const int blocks = std::max(1, static_cast<int>(std::round(len / 1.45f)));
        const f32 step = len / static_cast<f32>(blocks);
        for (int bi = 0; bi < blocks; ++bi) {
            const f32 u0 = static_cast<f32>(bi) * step;
            const f32 u1 = u0 + step - 0.025f; // crisp 2.5cm architectural expansion joint between foundation pads
            const f32 bw = std::max(0.10f, u1 - u0);
            const math::Vec3 c = math::Vec3{a.x, cy, a.y} + ax_u * (u0 + 0.5f * bw);
            append_oriented_box(pm, c, ax_u, ax_v, ax_w, 0.5f * bw, 0.5f * fh, 0.5f * ft, 0u);
        }
        // Corner anchor pier
        append_oriented_box(pm, {a.x, cy, a.y}, ax_u, ax_v, ax_w, 0.5f * ft + 0.03f, 0.5f * fh + 0.01f, 0.5f * ft + 0.03f, 0u);
    }

    // Exact ear-clipped interior floor slab (supports L-shape, U-shape, any simple polygon!)
    if (bp.closed && bp.nodes.size() >= 3u) {
        const auto ccw = normalized_ccw_polygon(bp.nodes);
        append_extruded_polygon(pm, ccw, bp.base_y, bp.base_y + fh - 0.01f, 0u);
        // Upper storeys: floor slabs between the walls (inset by half a wall so they never poke through the facade)
        const u32 fl = storeys(bp.cfg);
        if (fl > 1u && bp.cfg.show_walls) {
            const auto inner = offset_polygon_outward(ccw, -0.5f * bp.cfg.wall_thickness + 0.01f);
            const f32 slab = std::clamp(bp.cfg.floor_slab, 0.08f, 0.6f);
            for (u32 i = 1; i < fl; ++i) {
                const f32 y = bp.base_y + bp.cfg.foundation_height + static_cast<f32>(i) * bp.cfg.wall_height;
                append_extruded_polygon(pm, inner, y - slab, y, 0u);
            }
        }
    }

    // Automatic Architectural Entry Porch & 2-Step Staircase for every Door opening!
    if (bp.cfg.show_openings) {
        for (const auto& op : bp.openings) {
            if (op.kind != OpeningKind::Door || op.wall_index >= seg_count) continue;
            const math::Vec2 a = bp.nodes[op.wall_index];
            const math::Vec2 b = bp.nodes[(op.wall_index + 1u) % bp.nodes.size()];
            math::Vec3 ax_u{}, ax_v{}, ax_w{};
            f32 len = 0.0f;
            compute_wall_frame(a, b, ax_u, ax_v, ax_w, len);
            if (len < 0.8f) continue;

            // Determine outward direction (pointing away from footprint centroid)
            math::Vec2 cent{0.0f, 0.0f};
            for (const auto& n : bp.nodes) { cent.x += n.x; cent.y += n.y; }
            cent.x /= static_cast<f32>(bp.nodes.size());
            cent.y /= static_cast<f32>(bp.nodes.size());
            const math::Vec2 mid{0.5f * (a.x + b.x), 0.5f * (a.y + b.y)};
            const f32 out_s = ((mid.x - cent.x) * ax_w.x + (mid.y - cent.y) * ax_w.z >= 0.0f) ? 1.0f : -1.0f;
            const math::Vec3 n_out = ax_w * out_s;

            const f32 half_t = 0.5f * bp.cfg.wall_thickness;
            const f32 porch_w = len + 2.0f * bp.cfg.foundation_outset + bp.cfg.wall_thickness;
            const f32 porch_d = 1.08f;
            const f32 step_d  = 0.34f;

            // Upper landing platform (full foundation height, crisp overhanging nosing)
            const math::Vec3 land_c = math::Vec3{a.x, bp.base_y + 0.5f * fh, a.y}
                                    + ax_u * (0.5f * len) + n_out * (half_t + 0.5f * porch_d);
            append_oriented_box(pm, land_c, ax_u, ax_v, n_out, 0.5f * porch_w, 0.5f * fh, 0.5f * porch_d, 0u);
            // Lower wide architectural step (half foundation height, projecting forward)
            const math::Vec3 step_c = math::Vec3{a.x, bp.base_y + 0.25f * fh, a.y}
                                    + ax_u * (0.5f * len) + n_out * (half_t + porch_d + 0.5f * step_d);
            append_oriented_box(pm, step_c, ax_u, ax_v, n_out, 0.5f * porch_w, 0.25f * fh, 0.5f * step_d, 0u);
        }
    }

    // Automatic Raised Concrete Terrace Plinth underneath every Railing prop!
    if (bp.cfg.show_props) {
        for (const auto& pr : bp.props) {
            if (pr.kind != BuildingPropKind::Railing || pr.wall_index >= seg_count) continue;
            const math::Vec2 a = bp.nodes[pr.wall_index];
            const math::Vec2 b = bp.nodes[(pr.wall_index + 1u) % bp.nodes.size()];
            math::Vec3 ax_u{}, ax_v{}, ax_w{};
            f32 len = 0.0f;
            compute_wall_frame(a, b, ax_u, ax_v, ax_w, len);
            if (len < 0.4f) continue;

            const math::Vec3 wall_anchor = math::Vec3{a.x, bp.base_y, a.y} + ax_u * (pr.u_center * len);
            const f32 proj = math::dot(pr.world_pos - wall_anchor, ax_w);
            const f32 abs_proj = std::abs(proj);
            if (abs_proj < 0.15f) continue;
            const math::Vec3 n_out = ax_w * (proj >= 0.0f ? 1.0f : -1.0f);
            const f32 plinth_d = abs_proj + 0.10f;
            const f32 plinth_w = std::min(pr.length + 0.18f, len + 0.22f);
            const math::Vec3 pc = math::Vec3{a.x, bp.base_y + 0.5f * fh, a.y}
                                + ax_u * (pr.u_center * len) + n_out * (0.5f * plinth_d);
            append_oriented_box(pm, pc, ax_u, ax_v, n_out, 0.5f * plinth_w, 0.5f * fh, 0.5f * plinth_d, 0u);
        }
    }

    pm.mark_sharp_by_angle(35.0f);
    return pm;
}

PolyMesh build_building_walls(const BuildingBlueprint& bp) {
    PolyMesh pm;
    if (bp.nodes.size() < 2u || !bp.cfg.show_walls) return pm;
    const usize seg_count = bp.closed ? bp.nodes.size() : (bp.nodes.size() - 1u);
    const f32 wall_y0 = bp.base_y + (bp.cfg.show_foundations ? bp.cfg.foundation_height : 0.0f);
    const f32 half_t = 0.5f * bp.cfg.wall_thickness;

    const f32 total_h = building_total_wall_height(bp.cfg);
    const u32 fl = storeys(bp.cfg);
    for (usize wi = 0; wi < seg_count; ++wi) {
        const math::Vec2 a = bp.nodes[wi];
        const math::Vec2 b = bp.nodes[(wi + 1u) % bp.nodes.size()];
        std::vector<BuildingOpening> wall_ops;
        if (bp.cfg.show_openings) {
            for (const auto& op : bp.openings) {
                if (op.wall_index == static_cast<u32>(wi)) wall_ops.push_back(opening_in_storey(op, bp.cfg));
            }
        }
        append_wall_segment(pm, a, b, wall_y0, total_h, bp.cfg.wall_thickness, wall_ops, 0u);

        // Stepped architectural corner pilaster column
        math::Vec3 ax_u{}, ax_v{}, ax_w{};
        f32 len = 0.0f;
        compute_wall_frame(a, b, ax_u, ax_v, ax_w, len);
        append_oriented_box(pm, {a.x, wall_y0 + 0.5f * total_h, a.y},
                            ax_u, ax_v, ax_w, half_t + 0.015f, 0.5f * total_h, half_t + 0.015f, 0u);
        // Belt course (string course) on every storey line: reads the floors from outside
        if (len > 0.05f) {
            for (u32 i = 1; i < fl; ++i) {
                const math::Vec3 c = math::Vec3{a.x, wall_y0 + static_cast<f32>(i) * bp.cfg.wall_height, a.y} + ax_u * (0.5f * len);
                append_oriented_box(pm, c, ax_u, ax_v, ax_w, 0.5f * len + half_t + 0.02f, 0.07f, half_t + 0.045f, 0u);
            }
        }
    }
    pm.mark_sharp_by_angle(35.0f);
    return pm;
}

PolyMesh build_building_roof(const BuildingBlueprint& bp) {
    PolyMesh pm;
    if (bp.nodes.size() < 3u || !bp.cfg.show_roof) return pm;
    const f32 wall_y0 = bp.base_y + (bp.cfg.show_foundations ? bp.cfg.foundation_height : 0.0f);
    const f32 roof_y0 = wall_y0 + building_total_wall_height(bp.cfg);
    const f32 rt = std::max(bp.cfg.roof_thickness, 0.24f);
    const f32 ov = bp.cfg.roof_overhang + 0.5f * bp.cfg.wall_thickness;

    f32 fill = 1.0f;
    const auto rects = footprint_rects(bp.nodes, &fill);
    if (bp.cfg.roof_kind != RoofKind::Flat && bp.closed) {
        // Pitched: one gable / hip solid per rectangular wing (L, T, U and stepped footprints get intersecting
        // wings, like real cross-gabled houses).
        for (const auto& r : rects)
            append_pitched_roof(pm, r, roof_y0, rt * 0.7f, ov, bp.cfg.roof_pitch_deg, bp.cfg.roof_kind == RoofKind::Hip);
        pm.mark_sharp_by_angle(35.0f);
        return pm;
    }
    if (bp.closed && fill < 0.82f) {
        // L / T / U footprint: follow the real outline. The bounding envelope used to roof over the empty corner.
        const auto ccw = normalized_ccw_polygon(bp.nodes);
        append_extruded_polygon(pm, offset_polygon_outward(ccw, std::max(0.10f, ov - 0.14f)), roof_y0, roof_y0 + rt * 0.28f, 0u);
        append_extruded_polygon(pm, offset_polygon_outward(ccw, ov), roof_y0 + rt * 0.28f, roof_y0 + rt * 0.72f, 0u);
        append_extruded_polygon(pm, offset_polygon_outward(ccw, ov + 0.075f), roof_y0 + rt * 0.72f, roof_y0 + rt + 0.05f, 0u);
        pm.mark_sharp_by_angle(35.0f);
        return pm;
    }

    // Unified clean architectural flat roof slab:
    // For stepped rectangular pavilions, span the clean bounding envelope so recessed entry bays sit under a
    // dramatic continuous cantilevered concrete overhang (matching modern ArchViz pavilions 1:1!).
    f32 min_x = bp.nodes[0].x, max_x = bp.nodes[0].x;
    f32 min_z = bp.nodes[0].y, max_z = bp.nodes[0].y;
    for (const auto& n : bp.nodes) {
        min_x = std::min(min_x, n.x); max_x = std::max(max_x, n.x);
        min_z = std::min(min_z, n.y); max_z = std::max(max_z, n.y);
    }
    const std::vector<math::Vec2> env_ccw = {
        {min_x, min_z}, {max_x, min_z}, {max_x, max_z}, {min_x, max_z}
    };
    const auto soffit_poly = offset_polygon_outward(env_ccw, std::max(0.10f, ov - 0.14f));
    const auto fascia_poly = offset_polygon_outward(env_ccw, ov);
    const auto coping_poly = offset_polygon_outward(env_ccw, ov + 0.075f);
    append_extruded_polygon(pm, soffit_poly, roof_y0,              roof_y0 + rt * 0.28f, 0u);
    append_extruded_polygon(pm, fascia_poly, roof_y0 + rt * 0.28f, roof_y0 + rt * 0.72f, 0u);
    append_extruded_polygon(pm, coping_poly, roof_y0 + rt * 0.72f, roof_y0 + rt + 0.05f, 0u);
    pm.mark_sharp_by_angle(35.0f);
    return pm;
}

PolyMesh build_building_inserts(const BuildingBlueprint& bp) {
    PolyMesh pm;
    if (bp.nodes.size() < 2u || !bp.cfg.show_openings) return pm;
    const usize seg_count = bp.closed ? bp.nodes.size() : (bp.nodes.size() - 1u);
    const f32 wall_y0 = bp.base_y + (bp.cfg.show_foundations ? bp.cfg.foundation_height : 0.0f);
    const f32 ht = 0.5f * bp.cfg.wall_thickness;

    math::Vec2 cent{0.0f, 0.0f};
    for (const auto& n : bp.nodes) { cent.x += n.x; cent.y += n.y; }
    cent.x /= static_cast<f32>(bp.nodes.size());
    cent.y /= static_cast<f32>(bp.nodes.size());

    for (const auto& op : bp.openings) {
        if (op.wall_index >= seg_count) continue;
        const math::Vec2 a = bp.nodes[op.wall_index];
        const math::Vec2 b = bp.nodes[(op.wall_index + 1u) % bp.nodes.size()];
        math::Vec3 ax_u{}, ax_v{}, ax_w{};
        f32 len = 0.0f;
        compute_wall_frame(a, b, ax_u, ax_v, ax_w, len);
        if (len < 0.25f) continue;

        const math::Vec2 mid{0.5f * (a.x + b.x), 0.5f * (a.y + b.y)};
        const f32 out_s = ((mid.x - cent.x) * ax_w.x + (mid.y - cent.y) * ax_w.z >= 0.0f) ? 1.0f : -1.0f;
        const math::Vec3 n_out = ax_w * out_s;

        const f32 cx = std::clamp(op.u_center, 0.05f, 0.95f) * len;
        const f32 w = std::min(op.width, len - 0.24f);
        const BuildingOpening so = opening_in_storey(op, bp.cfg);
        const f32 y0 = so.v_bottom;
        const f32 h = so.height;
        if (w < 0.22f || h < 0.22f) continue;

        const math::Vec3 center = math::Vec3{a.x, wall_y0 + y0 + 0.5f * h, a.y} + ax_u * cx;
        constexpr f32 kFrameT = 0.065f;
        const f32 frame_d = ht * 0.82f;

        if (op.kind == OpeningKind::Door) {
            // Modern Designer Oak Entry Door (matches reference 1:1):
            // Warm Oak surround trim casing (Slot 2) proud of the wall face
            constexpr f32 kTrimW = 0.085f;
            const f32 trim_d = ht + 0.025f;
            append_oriented_box(pm, center + ax_v * (0.5f * h - 0.5f * kTrimW + 0.02f), ax_u, ax_v, ax_w, 0.5f * w + kTrimW * 0.65f, 0.5f * kTrimW, trim_d, 2u);
            append_oriented_box(pm, center - ax_u * (0.5f * w - 0.5f * kTrimW + 0.01f), ax_u, ax_v, ax_w, 0.5f * kTrimW, 0.5f * h, trim_d, 2u);
            append_oriented_box(pm, center + ax_u * (0.5f * w - 0.5f * kTrimW + 0.01f), ax_u, ax_v, ax_w, 0.5f * kTrimW, 0.5f * h, trim_d, 2u);

            // Inner dark metal threshold strip (Slot 0)
            append_oriented_box(pm, center - ax_v * (0.5f * h - 0.012f), ax_u, ax_v, ax_w, 0.5f * w, 0.014f, ht + 0.03f, 0u);

            const f32 inner_w = w - 2.0f * kTrimW + 0.02f;
            const f32 inner_h = h - kTrimW;
            const f32 glass_w = std::clamp(inner_w * 0.20f, 0.14f, 0.26f);
            const f32 wood_w  = inner_w - glass_w - 0.028f;
            const math::Vec3 leaf_c = center - ax_v * (0.5f * kTrimW);
            // Viewer-aligned horizontal axis when standing outside facing the door:
            // ax_view_r points to the viewer's RIGHT, -ax_view_r points to the viewer's LEFT!
            const math::Vec3 ax_view_r = math::cross(ax_v, n_out);
            const f32 left_x = -0.5f * inner_w;

            // Vertical frosted-glass sidelight strip on the VIEWER'S LEFT side of the door (Slot 1) + dark divider (Slot 0)
            append_oriented_box(pm, leaf_c + ax_view_r * (left_x + 0.5f * glass_w), ax_view_r, ax_v, n_out, 0.5f * glass_w, 0.5f * inner_h, 0.016f, 1u);
            append_oriented_box(pm, leaf_c + ax_view_r * (left_x + glass_w + 0.014f), ax_view_r, ax_v, n_out, 0.014f, 0.5f * inner_h, 0.028f, 0u);

            // Horizontal-grain modern oak door leaf with 5 recessed horizontal panel bands (Slot 2)
            const f32 wood_cx = left_x + glass_w + 0.028f + 0.5f * wood_w;
            append_oriented_box(pm, leaf_c + ax_view_r * wood_cx, ax_view_r, ax_v, n_out, 0.5f * wood_w, 0.5f * inner_h, 0.024f, 2u);
            const int h_panels = 5;
            const f32 ph = (inner_h - 0.06f) / static_cast<f32>(h_panels);
            for (int pi = 0; pi < h_panels; ++pi) {
                const f32 py = -0.5f * inner_h + 0.03f + (static_cast<f32>(pi) + 0.5f) * ph;
                append_oriented_box(pm, leaf_c + ax_view_r * wood_cx + ax_v * py, ax_view_r, ax_v, n_out, 0.48f * wood_w, 0.45f * ph, 0.031f, 2u);
            }

            // Sleek modern brushed-steel lever handles on VIEWER'S RIGHT side (both faces, Slot 0)
            for (f32 sgn : {-1.0f, 1.0f}) {
                const math::Vec3 hbase = leaf_c + ax_view_r * (0.5f * inner_w - 0.11f) - ax_v * 0.08f + n_out * (sgn * 0.042f);
                append_oriented_box(pm, hbase, ax_view_r, ax_v, n_out, 0.022f, 0.022f, 0.010f, 0u);
                append_oriented_box(pm, hbase + n_out * (sgn * 0.026f) - ax_view_r * 0.055f, ax_view_r, ax_v, n_out, 0.065f, 0.010f, 0.010f, 0u);
            }
        } else {
            // Deep recessed dark bronze/charcoal aluminum window perimeter frame (Slot 0)
            append_oriented_box(pm, center + ax_v * (0.5f * h - 0.5f * kFrameT), ax_u, ax_v, ax_w, 0.5f * w, 0.5f * kFrameT, frame_d, 0u);
            append_oriented_box(pm, center - ax_v * (0.5f * h - 0.5f * kFrameT), ax_u, ax_v, ax_w, 0.5f * w, 0.5f * kFrameT, frame_d, 0u);
            append_oriented_box(pm, center - ax_u * (0.5f * w - 0.5f * kFrameT), ax_u, ax_v, ax_w, 0.5f * kFrameT, 0.5f * h, frame_d, 0u);
            append_oriented_box(pm, center + ax_u * (0.5f * w - 0.5f * kFrameT), ax_u, ax_v, ax_w, 0.5f * kFrameT, 0.5f * h, frame_d, 0u);

            // Thick protruding precast concrete windowsill + under-sill shadow drip molding (Slot 3)
            const math::Vec3 sill_c = center - ax_v * (0.5f * h + 0.032f) + n_out * 0.065f;
            append_oriented_box(pm, sill_c, ax_u, ax_v, n_out, 0.5f * w + 0.12f, 0.048f, ht + 0.105f, 3u);
            append_oriented_box(pm, sill_c - ax_v * 0.058f - n_out * 0.025f, ax_u, ax_v, n_out, 0.5f * w + 0.07f, 0.020f, ht + 0.070f, 3u);

            // Solid flush 3-tier architectural concrete header cornice directly above LargeGlass (zero floating gap!)
            if (op.kind == OpeningKind::LargeGlass) {
                const f32 cw = 0.5f * len + 0.02f;
                const f32 top_y = wall_y0 + static_cast<f32>(std::min(op.floor, storeys(bp.cfg) - 1u) + 1u) * bp.cfg.wall_height;
                const math::Vec3 wall_top = math::Vec3{a.x, top_y, a.y} + ax_u * (0.5f * len);
                append_oriented_box(pm, wall_top - ax_v * 0.24f + n_out * (ht + 0.015f), ax_u, ax_v, n_out, cw, 0.055f, 0.035f, 3u);
                append_oriented_box(pm, wall_top - ax_v * 0.14f + n_out * (ht + 0.035f), ax_u, ax_v, n_out, cw + 0.03f, 0.055f, 0.055f, 3u);
                append_oriented_box(pm, wall_top - ax_v * 0.045f + n_out * (ht + 0.055f), ax_u, ax_v, n_out, cw + 0.06f, 0.050f, 0.075f, 3u);
            }

            // Crisp vertical mullions (3 equal panes for LargeGlass, 2 for standard windows, NO extra transom bar)
            const f32 iw = 0.5f * w - kFrameT;
            const f32 ih = 0.5f * h - kFrameT;
            const int panes = (op.kind == OpeningKind::LargeGlass && w >= 1.8f) ? 3 : (w >= 1.1f ? 2 : 1);
            for (int mi = 1; mi < panes; ++mi) {
                const f32 mu = -iw + (2.0f * iw) * (static_cast<f32>(mi) / static_cast<f32>(panes));
                append_oriented_box(pm, center + ax_u * mu, ax_u, ax_v, ax_w, 0.026f, ih, frame_d * 0.72f, 0u);
            }

            // Recessed physical architectural glass pane (Slot 1)
            append_oriented_box(pm, center, ax_u, ax_v, ax_w, iw, ih, 0.012f, 1u);
        }
    }
    pm.mark_sharp_by_angle(35.0f);
    return pm;
}

PolyMesh build_building_props(const BuildingBlueprint& bp,
                              std::vector<math::Vec3>* out_sconce_light_positions) {
    PolyMesh pm;
    if (out_sconce_light_positions) out_sconce_light_positions->clear();
    if (!bp.cfg.show_props) return pm;

    const usize seg_count = bp.closed ? bp.nodes.size() : (bp.nodes.size() > 1 ? bp.nodes.size() - 1u : 0u);

    for (const auto& pr : bp.props) {
        if (pr.kind == BuildingPropKind::WallSconce && pr.wall_index < seg_count) {
            const math::Vec2 a = bp.nodes[pr.wall_index];
            const math::Vec2 b = bp.nodes[(pr.wall_index + 1u) % bp.nodes.size()];
            math::Vec3 ax_u{}, ax_v{}, ax_w{};
            f32 len = 0.0f;
            compute_wall_frame(a, b, ax_u, ax_v, ax_w, len);
            const f32 side_sign = (math::dot(pr.normal, ax_w) >= 0.0f) ? 1.0f : -1.0f;
            const math::Vec3 n_out = ax_w * side_sign;
            const math::Vec3 p = pr.world_pos + n_out * 0.175f;

            // Classic Black Wrought-Iron Coach Lantern (1.3x architectural scale, crisp gooseneck + pyramidal cap):
            append_oriented_box(pm, pr.world_pos + n_out * 0.016f + ax_v * 0.05f, ax_u, ax_v, n_out, 0.052f, 0.130f, 0.016f, 0u);
            append_oriented_box(pm, pr.world_pos + n_out * 0.082f + ax_v * 0.175f, ax_u, ax_v, n_out, 0.016f, 0.016f, 0.082f, 0u);
            append_oriented_box(pm, pr.world_pos + n_out * 0.165f + ax_v * 0.135f, ax_u, ax_v, n_out, 0.016f, 0.052f, 0.016f, 0u);
            // 4-sided stepped pyramidal lantern roof hood + crisp top finial (Slot 0)
            append_frustum_y(pm, p + ax_v * 0.078f, 0.165f, 0.048f, 0.095f, 4u, 0u);
            append_frustum_y(pm, p + ax_v * 0.173f, 0.028f, 0.006f, 0.072f, 6u, 0u);
            // 4-sided downward-tapered warm glowing frosted glass lantern body (Slot 1)
            append_frustum_y(pm, p - ax_v * 0.155f, 0.075f, 0.122f, 0.235f, 4u, 1u);
            // Bottom wrought-iron collar + hanging finial drop (Slot 0)
            append_frustum_y(pm, p - ax_v * 0.192f, 0.050f, 0.082f, 0.040f, 4u, 0u);
            append_frustum_y(pm, p - ax_v * 0.268f, 0.006f, 0.022f, 0.078f, 6u, 0u);
            // 4 slim black corner cage ribs around glass body (Slot 0)
            for (int ci = 0; ci < 4; ++ci) {
                const f32 ang = (static_cast<f32>(ci) + 0.5f) * 1.5707963f;
                const math::Vec3 dir_c = ax_u * std::cos(ang) + n_out * std::sin(ang);
                append_oriented_box(pm, p - ax_v * 0.038f + dir_c * 0.098f, ax_u, ax_v, n_out, 0.010f, 0.120f, 0.010f, 0u);
            }
            if (out_sconce_light_positions) {
                out_sconce_light_positions->push_back(p + n_out * 0.12f - ax_v * 0.05f);
            }
        } else if (pr.kind == BuildingPropKind::Railing && pr.wall_index < seg_count) {
            const math::Vec2 a = bp.nodes[pr.wall_index];
            const math::Vec2 b = bp.nodes[(pr.wall_index + 1u) % bp.nodes.size()];
            math::Vec3 ax_u{}, ax_v{}, ax_w{};
            f32 len = 0.0f;
            compute_wall_frame(a, b, ax_u, ax_v, ax_w, len);
            const f32 rlen = std::max(0.6f, pr.length);
            const f32 rh = 0.76f;
            const math::Vec3 base_p = pr.world_pos + ax_v * (0.5f * rh);

            // Square wrought-iron newel posts at ends AND mid-spans with flat caps
            const int spans = std::max(1, static_cast<int>(std::round(rlen / 1.45f)));
            for (int si = 0; si <= spans; ++si) {
                const f32 u = -0.5f * rlen + rlen * (static_cast<f32>(si) / static_cast<f32>(spans));
                append_oriented_box(pm, base_p + ax_u * u, ax_u, ax_v, ax_w, 0.026f, 0.5f * rh, 0.026f, 0u);
                append_oriented_box(pm, pr.world_pos + ax_u * u + ax_v * (rh + 0.020f), ax_u, ax_v, ax_w, 0.036f, 0.014f, 0.036f, 0u);
            }
            // Top handrail + upper decorative sub-rail + bottom rail
            append_oriented_box(pm, pr.world_pos + ax_v * rh,          ax_u, ax_v, ax_w, 0.5f * rlen, 0.018f, 0.024f, 0u);
            append_oriented_box(pm, pr.world_pos + ax_v * (rh - 0.10f), ax_u, ax_v, ax_w, 0.5f * rlen, 0.011f, 0.014f, 0u);
            append_oriented_box(pm, pr.world_pos + ax_v * 0.09f,       ax_u, ax_v, ax_w, 0.5f * rlen, 0.013f, 0.015f, 0u);
            // Dense vertical wrought-iron pickets/balusters every ~10.5 cm!
            const int posts = std::max(6, static_cast<int>(std::round(rlen / 0.105f)));
            for (int pi = 1; pi < posts; ++pi) {
                const f32 u = -0.5f * rlen + rlen * (static_cast<f32>(pi) / static_cast<f32>(posts));
                append_oriented_box(pm, pr.world_pos + ax_u * u + ax_v * (0.5f * (rh + 0.09f)), ax_u, ax_v, ax_w, 0.008f, 0.5f * (rh - 0.09f), 0.008f, 0u);
            }
        } else if (pr.kind == BuildingPropKind::PottedPlant) {
            const math::Vec3 p = pr.world_pos;
            // Smooth 14-sided sculpted ovoid light-grey ceramic planter (Slot 3)
            append_frustum_y(pm, p + math::Vec3{0.0f, 0.00f, 0.0f}, 0.145f, 0.215f, 0.15f, 14u, 3u);
            append_frustum_y(pm, p + math::Vec3{0.0f, 0.15f, 0.0f}, 0.215f, 0.228f, 0.15f, 14u, 3u);
            append_frustum_y(pm, p + math::Vec3{0.0f, 0.30f, 0.0f}, 0.228f, 0.198f, 0.11f, 14u, 3u);
            // Dark soil bed + short woody stem (Slot 0)
            append_frustum_y(pm, p + math::Vec3{0.0f, 0.39f, 0.0f}, 0.185f, 0.185f, 0.025f, 12u, 0u);
            append_frustum_y(pm, p + math::Vec3{0.0f, 0.40f, 0.0f}, 0.028f, 0.022f, 0.24f, 8u, 0u);
            // Lush 26-cluster organic rounded Mediterranean olive/boxwood crown (10-sided smooth domes -> zero blocky facets!)
            auto append_leaf_puff = [&](const math::Vec3& c, f32 r) {
                append_frustum_y(pm, c + math::Vec3{0.0f, -r * 0.85f, 0.0f}, r * 0.45f, r,         r * 0.85f, 10u, 2u);
                append_frustum_y(pm, c,                                      r,         r * 0.35f, r * 0.85f, 10u, 2u);
            };
            struct Puff { f32 dx, dy, dz, r; };
            static constexpr Puff kPuffs[] = {
                { 0.00f, 0.72f,  0.00f, 0.21f},
                { 0.18f, 0.68f,  0.08f, 0.12f}, {-0.18f, 0.69f,  0.07f, 0.12f},
                { 0.07f, 0.68f,  0.19f, 0.12f}, {-0.07f, 0.70f, -0.18f, 0.12f},
                { 0.16f, 0.70f, -0.14f, 0.11f}, {-0.16f, 0.71f, -0.13f, 0.11f},
                { 0.14f, 0.82f,  0.11f, 0.11f}, {-0.14f, 0.83f,  0.10f, 0.11f},
                { 0.04f, 0.84f, -0.15f, 0.11f}, {-0.05f, 0.82f,  0.15f, 0.11f},
                { 0.24f, 0.74f, -0.02f, 0.09f}, {-0.24f, 0.75f, -0.01f, 0.09f},
                { 0.00f, 0.75f,  0.24f, 0.09f}, { 0.01f, 0.76f, -0.23f, 0.09f},
                { 0.10f, 0.92f,  0.05f, 0.10f}, {-0.09f, 0.93f, -0.06f, 0.10f},
                {-0.06f, 0.91f,  0.08f, 0.09f}, { 0.08f, 0.90f, -0.08f, 0.09f},
                { 0.00f, 0.97f,  0.01f, 0.09f},
                { 0.15f, 0.59f,  0.02f, 0.09f}, {-0.15f, 0.60f, -0.03f, 0.09f},
                { 0.02f, 0.59f,  0.15f, 0.09f}, {-0.03f, 0.60f, -0.15f, 0.09f},
            };
            for (const auto& pf : kPuffs) {
                append_leaf_puff(p + math::Vec3{pf.dx, pf.dy, pf.dz}, pf.r);
            }
        }
    }
    pm.mark_sharp_by_angle(48.0f);
    return pm;
}

namespace {
struct SgbRng {
    u32 s;
    u32 next() noexcept { s ^= s << 13u; s ^= s >> 17u; s ^= s << 5u; return s; }
    f32 unit() noexcept { return static_cast<f32>(next() & 0xFFFFFFu) / 16777216.0f; }
    f32 range(f32 a, f32 b) noexcept { return a + (b - a) * unit(); }
};

math::Vec2 footprint_centroid(const std::vector<math::Vec2>& nodes) noexcept {
    math::Vec2 c{0.0f, 0.0f};
    for (const auto& n : nodes) { c.x += n.x; c.y += n.y; }
    const f32 k = 1.0f / static_cast<f32>(std::max<usize>(nodes.size(), 1u));
    return {c.x * k, c.y * k};
}
} // namespace

std::vector<BuildingOpening> auto_place_openings(const BuildingBlueprint& bp, u32 seed) {
    std::vector<BuildingOpening> out;
    const usize n = bp.nodes.size();
    if (n < 2u) return out;
    const usize seg_count = bp.closed ? n : n - 1u;
    const f32 wh = bp.cfg.wall_height;
    const u32 fl = storeys(bp.cfg);

    // Style rhythm: window size, sill height and bay spacing (centre to centre)
    f32 ww = 1.45f, hh = 1.45f, sill = 0.85f, bay = 3.0f;
    OpeningKind kind = OpeningKind::Window;
    switch (bp.cfg.style) {
    case BuildingStyle::ModernConcrete:  ww = 1.60f; hh = 1.50f; sill = 0.80f; bay = 3.10f; break;
    case BuildingStyle::WarmSandstone:   ww = 1.05f; hh = 1.55f; sill = 0.90f; bay = 2.30f; break;
    case BuildingStyle::NordicTimber:    ww = 1.20f; hh = 1.30f; sill = 0.95f; bay = 2.60f; break;
    case BuildingStyle::IndustrialSteel: ww = 2.30f; hh = 1.80f; sill = 0.55f; bay = 3.20f; kind = OpeningKind::LargeGlass; break;
    }
    hh = std::min(hh, wh - sill - 0.40f);
    if (hh < 0.5f) return out;

    // Entry door: on one of the two longest walls (seed picks), centred on the bay nearest the wall middle
    std::vector<usize> by_len(seg_count);
    for (usize i = 0; i < seg_count; ++i) by_len[i] = i;
    auto wall_len = [&](usize i) {
        const math::Vec2 a = bp.nodes[i], b = bp.nodes[(i + 1u) % n];
        return std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
    };
    std::sort(by_len.begin(), by_len.end(), [&](usize x, usize y) { return wall_len(x) > wall_len(y); });
    const usize door_wall = by_len[(seg_count > 1u && (seed & 1u)) ? 1u : 0u];

    for (usize wi = 0; wi < seg_count; ++wi) {
        const f32 len = wall_len(wi);
        const f32 usable = len - 0.9f; // keep ~45 cm of solid wall at each corner
        if (usable < ww * 0.8f) continue;
        const u32 bays = std::max(1u, static_cast<u32>(std::floor(usable / bay)) + 0u);
        const u32 count = std::max(1u, std::min(bays, static_cast<u32>(std::floor(usable / (ww + 0.45f)))));
        const f32 w_fit = std::min(ww, usable / static_cast<f32>(count) - 0.45f);
        if (w_fit < 0.5f) continue;
        u32 door_k = ~0u;
        if (wi == door_wall) door_k = count / 2u;
        for (u32 f = 0; f < fl; ++f) {
            for (u32 k = 0; k < count; ++k) {
                const f32 u = (0.45f + usable * (static_cast<f32>(k) + 0.5f) / static_cast<f32>(count)) / len;
                if (f == 0u && k == door_k) {
                    out.push_back({static_cast<u32>(wi), OpeningKind::Door, u, 0.0f, std::min(1.2f, w_fit + 0.1f), std::min(2.25f, wh - 0.45f), 0u});
                    continue;
                }
                // upper storeys of glass styles: windows instead of full glass walls
                const OpeningKind kk = (kind == OpeningKind::LargeGlass && f > 0u) ? OpeningKind::Window : kind;
                const f32 hk = (kk == OpeningKind::Window && kind == OpeningKind::LargeGlass) ? std::min(1.5f, hh) : hh;
                const f32 sk = (kk == OpeningKind::Window && kind == OpeningKind::LargeGlass) ? 0.85f : sill;
                out.push_back({static_cast<u32>(wi), kk, u, sk, w_fit, hk, f});
            }
        }
    }
    return out;
}

BuildingBlueprint generate_building(u32 seed, math::Vec2 center, f32 base_y, f32 snap) {
    SgbRng rng{seed * 2654435761u + 0x9E3779B9u};
    for (int i = 0; i < 4; ++i) (void)rng.next();
    BuildingBlueprint bp{};
    bp.base_y = base_y;
    bp.closed = true;
    snap = std::max(snap, 0.05f);
    auto q = [&](f32 v) { return std::round(v / snap) * snap; };

    bp.cfg.style = static_cast<BuildingStyle>(rng.next() % 4u);
    const bool pitched_style = bp.cfg.style == BuildingStyle::WarmSandstone || bp.cfg.style == BuildingStyle::NordicTimber;
    bp.cfg.floors = 1u + rng.next() % (pitched_style ? 2u : 4u);
    bp.cfg.wall_height = q(rng.range(2.95f, 3.35f));
    bp.cfg.wall_thickness = bp.cfg.style == BuildingStyle::WarmSandstone ? 0.36f : 0.28f;
    bp.cfg.foundation_height = q(rng.range(0.25f, 0.45f));
    const u32 rk = rng.next() % 10u;
    if (pitched_style) bp.cfg.roof_kind = rk < 6u ? RoofKind::Gable : RoofKind::Hip;
    else bp.cfg.roof_kind = rk < 7u ? RoofKind::Flat : (rk < 9u ? RoofKind::Hip : RoofKind::Gable);
    bp.cfg.roof_pitch_deg = std::round(rng.range(24.0f, 40.0f));
    bp.cfg.roof_overhang = bp.cfg.roof_kind == RoofKind::Flat ? rng.range(0.30f, 0.80f) : rng.range(0.35f, 0.60f);
    bp.cfg.roof_thickness = 0.26f;

    const f32 W = q(rng.range(7.0f, 13.0f)), D = q(rng.range(6.0f, 10.0f));
    const f32 hw = 0.5f * W, hd = 0.5f * D;
    const f32 cw = q(W * rng.range(0.35f, 0.5f)), cd = q(D * rng.range(0.35f, 0.5f));
    const u32 shape = rng.next() % 4u; // 0 rectangle, 1 L, 2 T, 3 U
    std::vector<math::Vec2> f;
    switch (shape) {
    case 1: f = {{-hw, -hd}, {hw, -hd}, {hw, hd - cd}, {hw - cw, hd - cd}, {hw - cw, hd}, {-hw, hd}}; break;
    case 2: { const f32 t = q(W * 0.25f); f = {{-hw, -hd}, {hw, -hd}, {hw, 0.0f}, {t, 0.0f}, {t, hd}, {-t, hd}, {-t, 0.0f}, {-hw, 0.0f}}; break; }
    case 3: { const f32 t = q(W / 6.0f); f = {{-hw, -hd}, {hw, -hd}, {hw, hd}, {t, hd}, {t, hd - cd}, {-t, hd - cd}, {-t, hd}, {-hw, hd}}; break; }
    default: f = {{-hw, -hd}, {hw, -hd}, {hw, hd}, {-hw, hd}}; break;
    }
    const f32 cx = q(center.x), cz = q(center.y);
    for (auto& p : f) bp.nodes.push_back({cx + p.x, cz + p.y});

    bp.openings = auto_place_openings(bp, rng.next());

    // Entry lanterns + planters flanking the door
    const math::Vec2 cen = footprint_centroid(bp.nodes);
    const f32 fy = base_y + bp.cfg.foundation_height;
    for (const auto& op : bp.openings) {
        if (op.kind != OpeningKind::Door) continue;
        const math::Vec2 a = bp.nodes[op.wall_index], b = bp.nodes[(op.wall_index + 1u) % bp.nodes.size()];
        math::Vec3 ax_u{}, ax_v{}, ax_w{};
        f32 len = 0.0f;
        compute_wall_frame(a, b, ax_u, ax_v, ax_w, len);
        const math::Vec2 mid{0.5f * (a.x + b.x), 0.5f * (a.y + b.y)};
        const f32 s = ((mid.x - cen.x) * ax_w.x + (mid.y - cen.y) * ax_w.z >= 0.0f) ? 1.0f : -1.0f;
        const math::Vec3 nout = ax_w * s;
        const f32 ht = 0.5f * bp.cfg.wall_thickness;
        for (f32 side : {-1.0f, 1.0f}) {
            const f32 du = side * (0.5f * op.width + 0.42f);
            const f32 u = std::clamp(op.u_center + du / std::max(len, 0.1f), 0.03f, 0.97f);
            const math::Vec3 wp = math::Vec3{a.x, fy, a.y} + ax_u * (u * len);
            bp.props.push_back({op.wall_index, BuildingPropKind::WallSconce, u, 2.02f, wp + ax_v * 2.02f + nout * (ht + 0.14f), nout, 1.0f});
            bp.props.push_back({op.wall_index, BuildingPropKind::PottedPlant, u, 0.0f, wp + nout * (ht + 0.55f), nout, 0.5f});
        }
        break;
    }
    return bp;
}


} // namespace nova::renderer
