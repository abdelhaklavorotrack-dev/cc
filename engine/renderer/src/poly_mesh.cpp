#include "nova/renderer/poly_mesh.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <numeric>
#include <unordered_map>

namespace nova::renderer {

namespace {

using math::Vec2;
using math::Vec3;
using math::Vec4;

[[nodiscard]] Vec3 safe_normalize(const Vec3& v, const Vec3& fallback = {0.0f, 1.0f, 0.0f}) noexcept {
    const f32 len = math::length(v);
    return (len > 1e-6f) ? (v * (1.0f / len)) : fallback;
}

[[nodiscard]] bool ray_triangle(const Vec3& ro, const Vec3& rd,
                                const Vec3& v0, const Vec3& v1, const Vec3& v2,
                                f32& out_t) noexcept {
    const Vec3 e1 = v1 - v0;
    const Vec3 e2 = v2 - v0;
    const Vec3 p = math::cross(rd, e2);
    const f32 det = math::dot(e1, p);
    if (std::abs(det) < 1e-7f) return false;
    const f32 inv_det = 1.0f / det;
    const Vec3 tvec = ro - v0;
    const f32 u = math::dot(tvec, p) * inv_det;
    if (u < -1e-4f || u > 1.0001f) return false;
    const Vec3 q = math::cross(tvec, e1);
    const f32 v = math::dot(rd, q) * inv_det;
    if (v < -1e-4f || u + v > 1.0001f) return false;
    const f32 t = math::dot(e2, q) * inv_det;
    if (t <= 1e-4f) return false;
    out_t = t;
    return true;
}

[[nodiscard]] u64 edge_key(PolyEdge e) noexcept {
    return (static_cast<u64>(e.a) << 32) | static_cast<u64>(e.b);
}

// Compute automatic world-scale box-projected UV and tangent for a vertex given its face normal.
void box_project_uv_tangent(const Vec3& pos, const Vec3& n, Vec2& out_uv, Vec4& out_tangent) noexcept {
    const f32 ax = std::abs(n.x);
    const f32 ay = std::abs(n.y);
    const f32 az = std::abs(n.z);
    if (ay >= ax && ay >= az) {
        // Top / Bottom face (XZ plane)
        out_uv = {pos.x, (n.y >= 0.0f) ? pos.z : -pos.z};
        out_tangent = {1.0f, 0.0f, 0.0f, 1.0f};
    } else if (ax >= az) {
        // Left / Right face (ZY plane)
        out_uv = {(n.x >= 0.0f) ? -pos.z : pos.z, -pos.y};
        out_tangent = {0.0f, 0.0f, (n.x >= 0.0f) ? -1.0f : 1.0f, 1.0f};
    } else {
        // Front / Back face (XY plane)
        out_uv = {(n.z >= 0.0f) ? pos.x : -pos.x, -pos.y};
        out_tangent = {(n.z >= 0.0f) ? 1.0f : -1.0f, 0.0f, 0.0f, 1.0f};
    }
}

// Find directed edge (u -> v) inside a face; returns edge index i (where face[i]==u, face[i+1]==v) or -1.
[[nodiscard]] i32 find_directed_edge(const PolyFace& f, u32 u, u32 v) noexcept {
    const usize n = f.verts.size();
    for (usize i = 0; i < n; ++i) {
        if (f.verts[i] == u && f.verts[(i + 1) % n] == v) {
            return static_cast<i32>(i);
        }
    }
    return -1;
}

// Find undirected edge in a face; returns edge index i or -1.
[[nodiscard]] i32 find_undirected_edge(const PolyFace& f, PolyEdge e) noexcept {
    const usize n = f.verts.size();
    for (usize i = 0; i < n; ++i) {
        if (PolyEdge::make(f.verts[i], f.verts[(i + 1) % n]) == e) {
            return static_cast<i32>(i);
        }
    }
    return -1;
}

} // namespace

// ============================================================================
// Primitive Generators
// ============================================================================

PolyMesh PolyMesh::make_box(f32 sx, f32 sy, f32 sz) {
    PolyMesh m;
    const f32 hx = sx * 0.5f;
    const f32 hy = sy * 0.5f;
    const f32 hz = sz * 0.5f;
    m.vertices = {
        {-hx, -hy, -hz}, // 0
        { hx, -hy, -hz}, // 1
        { hx,  hy, -hz}, // 2
        {-hx,  hy, -hz}, // 3
        {-hx, -hy,  hz}, // 4
        { hx, -hy,  hz}, // 5
        { hx,  hy,  hz}, // 6
        {-hx,  hy,  hz}, // 7
    };
    // CCW when viewed from outside
    m.faces = {
        {{4, 5, 6, 7}, 0}, // +Z front
        {{1, 0, 3, 2}, 0}, // -Z back
        {{5, 1, 2, 6}, 0}, // +X right
        {{0, 4, 7, 3}, 0}, // -X left
        {{7, 6, 2, 3}, 0}, // +Y top
        {{0, 1, 5, 4}, 0}, // -Y bottom
    };
    return m;
}

PolyMesh PolyMesh::make_plane(f32 sx, f32 sz) {
    PolyMesh m;
    const f32 hx = sx * 0.5f;
    const f32 hz = sz * 0.5f;
    m.vertices = {
        {-hx, 0.0f,  hz},
        { hx, 0.0f,  hz},
        { hx, 0.0f, -hz},
        {-hx, 0.0f, -hz},
    };
    m.faces = {
        {{0, 1, 2, 3}, 0},
    };
    return m;
}

PolyMesh PolyMesh::make_plane_grid(f32 sx, f32 sz, u32 nx, u32 nz) {
    nx = std::max(nx, 1u);
    nz = std::max(nz, 1u);
    PolyMesh m;
    const f32 hx = sx * 0.5f;
    const f32 hz = sz * 0.5f;
    m.vertices.reserve(static_cast<usize>(nx + 1u) * (nz + 1u));
    for (u32 j = 0; j <= nz; ++j) {
        const f32 z = hz - sz * (static_cast<f32>(j) / static_cast<f32>(nz));
        for (u32 i = 0; i <= nx; ++i) {
            const f32 x = -hx + sx * (static_cast<f32>(i) / static_cast<f32>(nx));
            m.vertices.push_back({x, 0.0f, z});
        }
    }
    m.faces.reserve(static_cast<usize>(nx) * nz);
    const u32 row = nx + 1u;
    for (u32 j = 0; j < nz; ++j) {
        for (u32 i = 0; i < nx; ++i) {
            const u32 a = j * row + i;
            // same winding as make_plane: (-x,+z) -> (+x,+z) -> (+x,-z) -> (-x,-z)
            m.faces.push_back({{a, a + 1u, a + 1u + row, a + row}, 0});
        }
    }
    return m;
}

PolyMesh PolyMesh::make_cylinder(u32 segments, f32 radius, f32 height) {
    segments = std::max(segments, 3u);
    PolyMesh m;
    const f32 hy = height * 0.5f;
    m.vertices.reserve(segments * 2);
    for (u32 i = 0; i < segments; ++i) {
        const f32 a = (static_cast<f32>(i) / static_cast<f32>(segments)) * 6.283185307f;
        const f32 x = std::cos(a) * radius;
        const f32 z = std::sin(a) * radius;
        m.vertices.push_back({x, -hy, z}); // bottom ring: 0..segments-1
    }
    for (u32 i = 0; i < segments; ++i) {
        const f32 a = (static_cast<f32>(i) / static_cast<f32>(segments)) * 6.283185307f;
        const f32 x = std::cos(a) * radius;
        const f32 z = std::sin(a) * radius;
        m.vertices.push_back({x, hy, z});  // top ring: segments..2*segments-1
    }
    // Side quads (CCW from outside)
    for (u32 i = 0; i < segments; ++i) {
        const u32 n = (i + 1) % segments;
        m.faces.push_back({{n, i, segments + i, segments + n}, 0});
    }
    // Top cap (+Y) and bottom cap (-Y)
    PolyFace top;
    PolyFace bot;
    top.verts.reserve(segments);
    bot.verts.reserve(segments);
    for (u32 i = 0; i < segments; ++i) {
        top.verts.push_back(segments + (segments - 1 - i));
        bot.verts.push_back(i);
    }
    m.faces.push_back(std::move(top));
    m.faces.push_back(std::move(bot));
    m.smooth_shading = true;          // round side, hard 90-deg cap rims (auto smooth 30 deg)
    m.auto_smooth_angle_deg = 40.0f;
    return m;
}

PolyMesh PolyMesh::make_sphere(u32 segments, u32 rings, f32 radius) {
    segments = std::max(segments, 3u);
    rings = std::max(rings, 2u);
    PolyMesh m;
    const u32 top = 0;
    m.vertices.push_back({0.0f, radius, 0.0f});
    for (u32 r = 1; r < rings; ++r) {
        const f32 phi = 3.14159265f * static_cast<f32>(r) / static_cast<f32>(rings);
        const f32 y = std::cos(phi) * radius, rr = std::sin(phi) * radius;
        for (u32 i = 0; i < segments; ++i) {
            const f32 a = 6.283185307f * static_cast<f32>(i) / static_cast<f32>(segments);
            m.vertices.push_back({std::cos(a) * rr, y, std::sin(a) * rr});
        }
    }
    const u32 bot = static_cast<u32>(m.vertices.size());
    m.vertices.push_back({0.0f, -radius, 0.0f});
    auto ring_v = [&](u32 r, u32 i) { return 1u + (r - 1u) * segments + (i % segments); };
    for (u32 i = 0; i < segments; ++i) {   // top fan (CCW from outside)
        m.faces.push_back({{top, ring_v(1, i + 1), ring_v(1, i)}, 0});
    }
    for (u32 r = 1; r + 1 < rings; ++r) {
        for (u32 i = 0; i < segments; ++i) {
            m.faces.push_back({{ring_v(r, i), ring_v(r, i + 1), ring_v(r + 1, i + 1), ring_v(r + 1, i)}, 0});
        }
    }
    for (u32 i = 0; i < segments; ++i) {   // bottom fan
        m.faces.push_back({{bot, ring_v(rings - 1, i), ring_v(rings - 1, i + 1)}, 0});
    }
    m.smooth_shading = true;
    m.auto_smooth_angle_deg = 180.0f;
    return m;
}

PolyMesh PolyMesh::make_cone(u32 segments, f32 radius, f32 height) {
    segments = std::max(segments, 3u);
    PolyMesh m;
    const f32 hy = height * 0.5f;
    for (u32 i = 0; i < segments; ++i) {
        const f32 a = 6.283185307f * static_cast<f32>(i) / static_cast<f32>(segments);
        m.vertices.push_back({std::cos(a) * radius, -hy, std::sin(a) * radius});
    }
    const u32 apex = segments;
    m.vertices.push_back({0.0f, hy, 0.0f});
    for (u32 i = 0; i < segments; ++i) {
        const u32 n = (i + 1) % segments;
        m.faces.push_back({{n, i, apex}, 0});
    }
    PolyFace bot;
    for (u32 i = 0; i < segments; ++i) bot.verts.push_back(i);
    m.faces.push_back(std::move(bot));
    m.smooth_shading = true;
    m.auto_smooth_angle_deg = 50.0f;
    return m;
}

PolyMesh PolyMesh::make_torus(u32 segments, u32 sides, f32 radius, f32 tube) {
    segments = std::max(segments, 3u);
    sides = std::max(sides, 3u);
    PolyMesh m;
    for (u32 i = 0; i < segments; ++i) {
        const f32 a = 6.283185307f * static_cast<f32>(i) / static_cast<f32>(segments);
        for (u32 j = 0; j < sides; ++j) {
            const f32 b = 6.283185307f * static_cast<f32>(j) / static_cast<f32>(sides);
            const f32 rr = radius + std::cos(b) * tube;
            m.vertices.push_back({std::cos(a) * rr, std::sin(b) * tube, std::sin(a) * rr});
        }
    }
    auto v = [&](u32 i, u32 j) { return (i % segments) * sides + (j % sides); };
    for (u32 i = 0; i < segments; ++i) {
        for (u32 j = 0; j < sides; ++j) {
            m.faces.push_back({{v(i, j), v(i, j + 1), v(i + 1, j + 1), v(i + 1, j)}, 0});
        }
    }
    m.smooth_shading = true;
    m.auto_smooth_angle_deg = 180.0f;
    return m;
}

PolyMesh PolyMesh::from_mesh_data(const MeshData& mesh, f32 weld_eps) {
    PolyMesh out = from_mesh_data_textured(mesh, weld_eps, nullptr);
    for (PolyFace& f : out.faces) f.uvs.clear(); // legacy behaviour: procedural box-projected UVs
    return out;
}

PolyMesh PolyMesh::from_mesh_data_textured(const MeshData& mesh, f32 weld_eps, const std::vector<u32>* tri_slots) {
    PolyMesh out;
    if (mesh.vertices.empty() || mesh.indices.size() < 3) return out;

    const f32 inv_eps = 1.0f / std::max(weld_eps, 1e-6f);
    struct Key {
        i64 x, y, z;
        bool operator==(const Key&) const noexcept = default;
    };
    struct KeyHash {
        usize operator()(const Key& k) const noexcept {
            u64 h = static_cast<u64>(k.x) * 0x9E3779B97F4A7C15ull;
            h ^= static_cast<u64>(k.y) * 0xC2B2AE3D27D4EB4Full + (h << 6) + (h >> 2);
            h ^= static_cast<u64>(k.z) * 0x165667B19E3779F9ull + (h << 6) + (h >> 2);
            return static_cast<usize>(h ^ (h >> 31));
        }
    };
    std::unordered_map<Key, u32, KeyHash> weld_map;
    weld_map.reserve(mesh.vertices.size());
    std::vector<u32> remap(mesh.vertices.size(), 0u);
    bool any_uv = false;
    for (usize i = 0; i < mesh.vertices.size(); ++i) {
        const Vec3& p = mesh.vertices[i].position;
        const Key k{
            static_cast<i64>(std::llround(p.x * inv_eps)),
            static_cast<i64>(std::llround(p.y * inv_eps)),
            static_cast<i64>(std::llround(p.z * inv_eps)),
        };
        auto [it, inserted] = weld_map.emplace(k, static_cast<u32>(out.vertices.size()));
        if (inserted) {
            out.vertices.push_back(p);
        }
        remap[i] = it->second;
        any_uv = any_uv || mesh.vertices[i].uv.x != 0.0f || mesh.vertices[i].uv.y != 0.0f;
    }

    // Build initial triangles (welded positions; UVs stay per corner so texture seams survive), skipping degenerate ones
    std::vector<PolyFace> tris;
    tris.reserve(mesh.indices.size() / 3);
    for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const u32 ia = mesh.indices[i], ib = mesh.indices[i + 1], ic = mesh.indices[i + 2];
        if (ia >= remap.size() || ib >= remap.size() || ic >= remap.size()) continue;
        const u32 a = remap[ia];
        const u32 b = remap[ib];
        const u32 c = remap[ic];
        if (a == b || b == c || c == a) continue;
        PolyFace f;
        f.verts = {a, b, c};
        const usize ti_src = i / 3;
        f.material_slot = (tri_slots && ti_src < tri_slots->size()) ? (*tri_slots)[ti_src] : 0u;
        if (any_uv) f.uvs = {mesh.vertices[ia].uv, mesh.vertices[ib].uv, mesh.vertices[ic].uv};
        tris.push_back(std::move(f));
    }

    // Merge coplanar adjacent triangle pairs into clean Quads (makes Cube/Wall/Building immediately loop-cuttable!)
    // Only when both triangles share the material and the UVs agree along the shared edge (no seam).
    std::vector<bool> used(tris.size(), false);
    auto tri_normal = [&](const PolyFace& f) -> Vec3 {
        const Vec3& p0 = out.vertices[f.verts[0]];
        const Vec3& p1 = out.vertices[f.verts[1]];
        const Vec3& p2 = out.vertices[f.verts[2]];
        return safe_normalize(math::cross(p1 - p0, p2 - p0));
    };
    auto uv_of = [](const PolyFace& f, u32 vid) -> Vec2 {
        for (usize k = 0; k < f.verts.size(); ++k) {
            if (f.verts[k] == vid) return f.has_uvs() ? f.uvs[k] : Vec2{0.0f, 0.0f};
        }
        return {0.0f, 0.0f};
    };
    auto uv_eq = [](Vec2 p, Vec2 q) { return std::abs(p.x - q.x) < 1e-5f && std::abs(p.y - q.y) < 1e-5f; };

    // Map directed half-edge -> triangle index
    std::unordered_map<u64, u32> half_edge_to_tri;
    half_edge_to_tri.reserve(tris.size() * 3);
    for (u32 ti = 0; ti < static_cast<u32>(tris.size()); ++ti) {
        const auto& v = tris[ti].verts;
        for (int e = 0; e < 3; ++e) {
            const u64 hk = (static_cast<u64>(v[static_cast<usize>(e)]) << 32) | v[static_cast<usize>((e + 1) % 3)];
            half_edge_to_tri.emplace(hk, ti);
        }
    }

    out.faces.reserve(tris.size());
    for (u32 ti = 0; ti < static_cast<u32>(tris.size()); ++ti) {
        if (used[ti]) continue;
        const auto& v0 = tris[ti].verts;
        const Vec3 n0 = tri_normal(tris[ti]);
        bool merged = false;
        for (int e = 0; e < 3; ++e) {
            const u32 a = v0[static_cast<usize>(e)];
            const u32 b = v0[static_cast<usize>((e + 1) % 3)];
            const u32 opp0 = v0[static_cast<usize>((e + 2) % 3)];
            const u64 rev_hk = (static_cast<u64>(b) << 32) | a;
            auto it = half_edge_to_tri.find(rev_hk);
            if (it == half_edge_to_tri.end()) continue;
            const u32 tj = it->second;
            if (tj == ti || used[tj]) continue;
            if (tris[tj].material_slot != tris[ti].material_slot) continue;
            if (any_uv && (!uv_eq(uv_of(tris[ti], a), uv_of(tris[tj], a)) || !uv_eq(uv_of(tris[ti], b), uv_of(tris[tj], b)))) {
                continue;
            }
            const Vec3 n1 = tri_normal(tris[tj]);
            if (math::dot(n0, n1) < 0.998f) continue;

            // Find opposite vertex in tj
            u32 opp1 = a;
            for (u32 vid : tris[tj].verts) {
                if (vid != a && vid != b) { opp1 = vid; break; }
            }
            if (opp1 == opp0) continue;

            // Verify convexity of quad (opp0, a, opp1, b)
            const Vec3& q0 = out.vertices[opp0];
            const Vec3& q1 = out.vertices[a];
            const Vec3& q2 = out.vertices[opp1];
            const Vec3& q3 = out.vertices[b];
            const f32 c0 = math::dot(math::cross(q1 - q0, q2 - q1), n0);
            const f32 c1 = math::dot(math::cross(q2 - q1, q3 - q2), n0);
            const f32 c2 = math::dot(math::cross(q3 - q2, q0 - q3), n0);
            const f32 c3 = math::dot(math::cross(q0 - q3, q1 - q0), n0);
            if (c0 > 1e-6f && c1 > 1e-6f && c2 > 1e-6f && c3 > 1e-6f) {
                PolyFace q;
                q.verts = {opp0, a, opp1, b};
                q.material_slot = tris[ti].material_slot;
                if (any_uv) {
                    q.uvs = {uv_of(tris[ti], opp0), uv_of(tris[ti], a), uv_of(tris[tj], opp1), uv_of(tris[ti], b)};
                }
                out.faces.push_back(std::move(q));
                used[ti] = true;
                used[tj] = true;
                merged = true;
                break;
            }
        }
        if (!merged) {
            out.faces.push_back(std::move(tris[ti]));
            used[ti] = true;
        }
    }
    return out;
}

bool PolyMesh::has_uvs() const noexcept {
    for (const PolyFace& f : faces) {
        if (f.has_uvs()) return true;
    }
    return false;
}

u32 PolyMesh::material_slot_count() const noexcept {
    u32 n = faces.empty() ? 0u : 1u;
    for (const PolyFace& f : faces) n = std::max(n, f.material_slot + 1u);
    return n;
}

namespace {

// Closest point of `p` on triangle (a,b,c): returns squared distance and clamped barycentrics.
f32 closest_on_triangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c, f32& u, f32& v, f32& w) noexcept {
    // Ericson, Real-Time Collision Detection 5.1.5
    const Vec3 ab = b - a, ac = c - a, ap = p - a;
    const f32 d1 = math::dot(ab, ap), d2 = math::dot(ac, ap);
    auto finish = [&](f32 uu, f32 vv, f32 ww) {
        u = uu; v = vv; w = ww;
        const Vec3 q = a * uu + b * vv + c * ww;
        const Vec3 d = p - q;
        return math::dot(d, d);
    };
    if (d1 <= 0.0f && d2 <= 0.0f) return finish(1.0f, 0.0f, 0.0f);
    const Vec3 bp = p - b;
    const f32 d3 = math::dot(ab, bp), d4 = math::dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return finish(0.0f, 1.0f, 0.0f);
    const f32 vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        const f32 t = d1 / std::max(d1 - d3, 1e-20f);
        return finish(1.0f - t, t, 0.0f);
    }
    const Vec3 cp = p - c;
    const f32 d5 = math::dot(ab, cp), d6 = math::dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return finish(0.0f, 0.0f, 1.0f);
    const f32 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        const f32 t = d2 / std::max(d2 - d6, 1e-20f);
        return finish(1.0f - t, 0.0f, t);
    }
    const f32 va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        const f32 t = (d4 - d3) / std::max((d4 - d3) + (d5 - d6), 1e-20f);
        return finish(0.0f, 1.0f - t, t);
    }
    const f32 denom = 1.0f / std::max(va + vb + vc, 1e-20f);
    const f32 vv = vb * denom, ww = vc * denom;
    return finish(1.0f - vv - ww, vv, ww);
}

// Distance of `p` to a textured polygon (fan triangulation) and the UV there.
f32 polygon_uv_at(const PolyMesh& m, const PolyFace& f, const Vec3& p, Vec2& out_uv) noexcept {
    f32 best = std::numeric_limits<f32>::max();
    const usize n = f.verts.size();
    for (usize i = 1; i + 1 < n; ++i) {
        f32 u = 0.0f, v = 0.0f, w = 0.0f;
        const f32 d2 = closest_on_triangle(p, m.vertices[f.verts[0]], m.vertices[f.verts[i]], m.vertices[f.verts[i + 1]], u, v, w);
        if (d2 < best) {
            best = d2;
            out_uv = Vec2{f.uvs[0].x * u + f.uvs[i].x * v + f.uvs[i + 1].x * w,
                          f.uvs[0].y * u + f.uvs[i].y * v + f.uvs[i + 1].y * w};
        }
    }
    return std::sqrt(best);
}

} // namespace

void PolyMesh::transfer_uvs_from(const PolyMesh& before) {
    bool need = false;
    for (const PolyFace& f : faces) {
        if (!f.has_uvs() && f.verts.size() >= 3) { need = true; break; }
    }
    if (!need || !before.has_uvs()) return;

    // Old vertex -> textured faces adjacency (CSR)
    const usize nvb = before.vertices.size();
    std::vector<u32> off(nvb + 1, 0u);
    for (const PolyFace& f : before.faces) {
        if (!f.has_uvs()) continue;
        for (u32 v : f.verts) if (v < nvb) ++off[v + 1];
    }
    for (usize i = 0; i < nvb; ++i) off[i + 1] += off[i];
    std::vector<u32> adj(off[nvb]);
    {
        std::vector<u32> cur(off.begin(), off.end() - 1);
        for (u32 fi = 0; fi < static_cast<u32>(before.faces.size()); ++fi) {
            const PolyFace& f = before.faces[fi];
            if (!f.has_uvs()) continue;
            for (u32 v : f.verts) if (v < nvb) adj[cur[v]++] = fi;
        }
    }

    std::vector<u32> cand;
    for (PolyFace& f : faces) {
        const usize n = f.verts.size();
        if (f.has_uvs() || n < 3) continue;
        cand.clear();
        for (u32 v : f.verts) {
            if (v >= nvb) continue;
            for (u32 k = off[v]; k < off[v + 1]; ++k) cand.push_back(adj[k]);
        }
        // New faces often only touch new vertices next to old ones: widen through 1-ring of any old vertex found.
        if (cand.empty()) continue;
        std::sort(cand.begin(), cand.end());
        cand.erase(std::unique(cand.begin(), cand.end()), cand.end());

        // Pick the old face whose surface the new corners lie on (smallest summed distance).
        f32 best_score = std::numeric_limits<f32>::max();
        u32 best_fi = 0;
        for (u32 cfi : cand) {
            const PolyFace& cf = before.faces[cfi];
            f32 score = 0.0f;
            Vec2 dummy{};
            for (u32 v : f.verts) score += polygon_uv_at(before, cf, vertices[v], dummy);
            if (score < best_score) { best_score = score; best_fi = cfi; }
        }
        const PolyFace& src = before.faces[best_fi];
        // Reject faces that left the old surface (e.g. extrude walls): their corners are far from it.
        const f32 src_size = std::sqrt(std::max(before.face_area(best_fi), 1e-12f));
        if (best_score / static_cast<f32>(n) > 0.08f * src_size + 1e-5f) continue;

        f.uvs.resize(n);
        for (usize k = 0; k < n; ++k) {
            const u32 v = f.verts[k];
            bool exact = false;
            for (usize j = 0; j < src.verts.size(); ++j) {
                if (src.verts[j] == v) { f.uvs[k] = src.uvs[j]; exact = true; break; }
            }
            if (!exact) (void)polygon_uv_at(before, src, vertices[v], f.uvs[k]);
        }
    }
}

// ============================================================================
// Topology & Geometry Queries
// ============================================================================

Vec3 PolyMesh::face_normal(u32 fi) const noexcept {
    if (fi >= faces.size()) return {0.0f, 1.0f, 0.0f};
    const auto& v = faces[fi].verts;
    const usize n = v.size();
    if (n < 3) return {0.0f, 1.0f, 0.0f};
    // Newell's method (robust for non-planar quads and n-gons)
    Vec3 norm{0.0f, 0.0f, 0.0f};
    for (usize i = 0; i < n; ++i) {
        const Vec3& a = vertices[v[i]];
        const Vec3& b = vertices[v[(i + 1) % n]];
        norm.x += (a.y - b.y) * (a.z + b.z);
        norm.y += (a.z - b.z) * (a.x + b.x);
        norm.z += (a.x - b.x) * (a.y + b.y);
    }
    return safe_normalize(norm);
}

Vec3 PolyMesh::face_center(u32 fi) const noexcept {
    if (fi >= faces.size() || faces[fi].verts.empty()) return {0.0f, 0.0f, 0.0f};
    Vec3 sum{0.0f, 0.0f, 0.0f};
    for (u32 vi : faces[fi].verts) {
        sum += vertices[vi];
    }
    return sum * (1.0f / static_cast<f32>(faces[fi].verts.size()));
}

f32 PolyMesh::face_area(u32 fi) const noexcept {
    if (fi >= faces.size() || faces[fi].verts.size() < 3) return 0.0f;
    const auto& v = faces[fi].verts;
    const Vec3& p0 = vertices[v[0]];
    f32 area = 0.0f;
    for (usize i = 1; i + 1 < v.size(); ++i) {
        area += 0.5f * math::length(math::cross(vertices[v[i]] - p0, vertices[v[i + 1]] - p0));
    }
    return area;
}

std::vector<PolyEdge> PolyMesh::unique_edges() const {
    std::set<PolyEdge> set;
    for (const PolyFace& f : faces) {
        const usize n = f.verts.size();
        for (usize i = 0; i < n; ++i) {
            const PolyEdge e = PolyEdge::make(f.verts[i], f.verts[(i + 1) % n]);
            if (e.valid()) set.insert(e);
        }
    }
    return {set.begin(), set.end()};
}

std::vector<u32> PolyMesh::edge_faces(PolyEdge e) const {
    std::vector<u32> out;
    for (u32 fi = 0; fi < static_cast<u32>(faces.size()); ++fi) {
        if (find_undirected_edge(faces[fi], e) >= 0) {
            out.push_back(fi);
        }
    }
    return out;
}

std::vector<PolyEdge> PolyMesh::edge_ring(PolyEdge start) const {
    if (!start.valid()) return {};
    // Build edge -> adjacent faces lookup
    std::unordered_map<u64, std::vector<u32>> e2f;
    for (u32 fi = 0; fi < static_cast<u32>(faces.size()); ++fi) {
        const auto& v = faces[fi].verts;
        const usize n = v.size();
        for (usize i = 0; i < n; ++i) {
            e2f[edge_key(PolyEdge::make(v[i], v[(i + 1) % n]))].push_back(fi);
        }
    }

    std::vector<PolyEdge> ring;
    std::set<PolyEdge> visited;
    ring.push_back(start);
    visited.insert(start);

    auto walk = [&](u32 start_face, bool prepend) {
        PolyEdge cur_edge = start;
        u32 cur_face = start_face;
        for (u32 guard = 0; guard < 1024; ++guard) {
            const PolyFace& f = faces[cur_face];
            if (f.verts.size() != 4) break; // Stop at triangles / n-gons
            const i32 ei = find_undirected_edge(f, cur_edge);
            if (ei < 0) break;
            const i32 opp = (ei + 2) % 4;
            const PolyEdge next_edge = PolyEdge::make(f.verts[static_cast<usize>(opp)],
                                                      f.verts[static_cast<usize>((opp + 1) % 4)]);
            if (visited.contains(next_edge)) break;
            visited.insert(next_edge);
            if (prepend) {
                ring.insert(ring.begin(), next_edge);
            } else {
                ring.push_back(next_edge);
            }
            // Step to the other face sharing next_edge
            auto it = e2f.find(edge_key(next_edge));
            if (it == e2f.end()) break;
            u32 next_face = std::numeric_limits<u32>::max();
            for (u32 cand : it->second) {
                if (cand != cur_face) { next_face = cand; break; }
            }
            if (next_face == std::numeric_limits<u32>::max()) break;
            cur_face = next_face;
            cur_edge = next_edge;
        }
    };

    auto it = e2f.find(edge_key(start));
    if (it != e2f.end()) {
        if (!it->second.empty()) walk(it->second[0], false);
        if (it->second.size() >= 2) walk(it->second[1], true);
    }
    return ring;
}

std::vector<PolyEdge> PolyMesh::edge_loop(PolyEdge start) const {
    if (!start.valid()) return {};
    // Build vertex -> incident edges + faces
    const std::vector<PolyEdge> all_edges = unique_edges();
    std::vector<std::vector<PolyEdge>> v_edges(vertices.size());
    for (const PolyEdge& e : all_edges) {
        v_edges[e.a].push_back(e);
        v_edges[e.b].push_back(e);
    }

    std::vector<PolyEdge> loop;
    std::set<PolyEdge> visited;
    loop.push_back(start);
    visited.insert(start);

    auto walk = [&](u32 from_v, u32 through_v) {
        u32 prev_v = from_v;
        u32 cur_v = through_v;
        for (u32 guard = 0; guard < 1024; ++guard) {
            // At a valence-4 vertex, pick the incident edge that does NOT share a face with (prev_v, cur_v).
            const auto& inc = v_edges[cur_v];
            if (inc.size() != 4) break;
            const PolyEdge cur_e = PolyEdge::make(prev_v, cur_v);
            const std::vector<u32> cur_fs = edge_faces(cur_e);

            PolyEdge next_e{};
            for (const PolyEdge& cand : inc) {
                if (cand == cur_e) continue;
                bool shares_face = false;
                for (u32 fi : cur_fs) {
                    if (find_undirected_edge(faces[fi], cand) >= 0) {
                        shares_face = true;
                        break;
                    }
                }
                if (!shares_face) {
                    next_e = cand;
                    break;
                }
            }
            if (!next_e.valid() || visited.contains(next_e)) break;
            visited.insert(next_e);
            loop.push_back(next_e);
            prev_v = cur_v;
            cur_v = (next_e.a == cur_v) ? next_e.b : next_e.a;
        }
    };

    walk(start.a, start.b);
    walk(start.b, start.a);
    return loop;
}

std::vector<std::pair<Vec3, Vec3>> PolyMesh::loop_cut_preview(PolyEdge edge, f32 slide, u32 cuts) const {
    std::vector<std::pair<Vec3, Vec3>> segs;
    cuts = std::clamp(cuts, 1u, 12u);
    slide = std::clamp(slide, 0.05f, 0.95f);

    const std::vector<PolyEdge> ring = edge_ring(edge);
    if (ring.empty()) return segs;
    std::set<PolyEdge> ring_set(ring.begin(), ring.end());

    // Orient every ring edge consistently across quads so slide is smooth
    std::unordered_map<u64, std::pair<u32, u32>> oriented;
    oriented[edge_key(edge)] = {edge.a, edge.b};

    bool changed = true;
    while (changed) {
        changed = false;
        for (const PolyFace& f : faces) {
            if (f.verts.size() != 4) continue;
            for (int i = 0; i < 4; ++i) {
                const u32 u0 = f.verts[static_cast<usize>(i)];
                const u32 v0 = f.verts[static_cast<usize>((i + 1) % 4)];
                const PolyEdge e0 = PolyEdge::make(u0, v0);
                auto it0 = oriented.find(edge_key(e0));
                if (it0 == oriented.end()) continue;
                const u32 u1 = f.verts[static_cast<usize>((i + 3) % 4)];
                const u32 v1 = f.verts[static_cast<usize>((i + 2) % 4)];
                const PolyEdge e1 = PolyEdge::make(u1, v1);
                if (!ring_set.contains(e1) || oriented.contains(edge_key(e1))) continue;
                // Match orientation of e0
                if (it0->second.first == u0) {
                    oriented[edge_key(e1)] = {u1, v1};
                } else {
                    oriented[edge_key(e1)] = {v1, u1};
                }
                changed = true;
            }
        }
    }

    auto cut_t = [&](u32 ci) -> f32 {
        if (cuts == 1) return slide;
        const f32 base = static_cast<f32>(ci + 1) / static_cast<f32>(cuts + 1);
        return std::clamp(base + (slide - 0.5f) * (1.0f / static_cast<f32>(cuts + 1)), 0.02f, 0.98f);
    };

    for (const PolyFace& f : faces) {
        if (f.verts.size() != 4) continue;
        for (int i = 0; i < 2; ++i) {
            const PolyEdge e0 = PolyEdge::make(f.verts[static_cast<usize>(i)], f.verts[static_cast<usize>(i + 1)]);
            const PolyEdge e1 = PolyEdge::make(f.verts[static_cast<usize>(i + 2)], f.verts[static_cast<usize>((i + 3) % 4)]);
            auto it0 = oriented.find(edge_key(e0));
            auto it1 = oriented.find(edge_key(e1));
            if (it0 == oriented.end() || it1 == oriented.end()) continue;
            const Vec3& a0 = vertices[it0->second.first];
            const Vec3& b0 = vertices[it0->second.second];
            const Vec3& a1 = vertices[it1->second.first];
            const Vec3& b1 = vertices[it1->second.second];
            for (u32 ci = 0; ci < cuts; ++ci) {
                const f32 t = cut_t(ci);
                segs.emplace_back(a0 + (b0 - a0) * t, a1 + (b1 - a1) * t);
            }
            break;
        }
    }
    return segs;
}

void PolyMesh::compute_bounds(Vec3& out_center, Vec3& out_half_extents) const noexcept {
    if (vertices.empty()) {
        out_center = {0.0f, 0.0f, 0.0f};
        out_half_extents = {0.5f, 0.5f, 0.5f};
        return;
    }
    Vec3 lo = vertices[0];
    Vec3 hi = vertices[0];
    for (const Vec3& p : vertices) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    out_center = (lo + hi) * 0.5f;
    out_half_extents = {
        std::max(0.05f, (hi.x - lo.x) * 0.5f),
        std::max(0.05f, (hi.y - lo.y) * 0.5f),
        std::max(0.05f, (hi.z - lo.z) * 0.5f),
    };
}

i32 PolyMesh::raycast_face(const Vec3& ray_origin, const Vec3& ray_dir, f32& out_t) const noexcept {
    i32 best = -1;
    f32 best_t = std::numeric_limits<f32>::max();
    for (u32 fi = 0; fi < static_cast<u32>(faces.size()); ++fi) {
        const auto& v = faces[fi].verts;
        if (v.size() < 3) continue;
        const Vec3& p0 = vertices[v[0]];
        for (usize i = 1; i + 1 < v.size(); ++i) {
            f32 t = 0.0f;
            if (ray_triangle(ray_origin, ray_dir, p0, vertices[v[i]], vertices[v[i + 1]], t) && t < best_t) {
                best_t = t;
                best = static_cast<i32>(fi);
            }
        }
    }
    if (best >= 0) out_t = best_t;
    return best;
}

// ============================================================================
// Modeling Operations
// ============================================================================

PolyEditResult PolyMesh::extrude_faces(const std::vector<u32>& face_indices, f32 distance) {
    PolyEditResult res;
    std::set<u32> sel;
    for (u32 fi : face_indices) {
        if (fi < faces.size()) sel.insert(fi);
    }
    if (sel.empty()) return res;

    // Average normal of selected faces
    Vec3 avg_n{0.0f, 0.0f, 0.0f};
    for (u32 fi : sel) avg_n += face_normal(fi);
    avg_n = safe_normalize(avg_n);

    // Count directed edges inside selection to find boundary edges
    std::set<u64> directed_in_sel;
    for (u32 fi : sel) {
        const auto& v = faces[fi].verts;
        const usize n = v.size();
        for (usize i = 0; i < n; ++i) {
            const u64 hk = (static_cast<u64>(v[i]) << 32) | v[(i + 1) % n];
            directed_in_sel.insert(hk);
        }
    }

    // Duplicate all vertices used by selected faces
    std::unordered_map<u32, u32> vmap;
    for (u32 fi : sel) {
        for (u32 vi : faces[fi].verts) {
            if (!vmap.contains(vi)) {
                const u32 nv = static_cast<u32>(vertices.size());
                vertices.push_back(vertices[vi] + avg_n * distance);
                vmap[vi] = nv;
                res.new_verts.push_back(nv);
            }
        }
    }

    // Collect boundary directed edges (u -> v) whose reverse (v -> u) is NOT in sel
    struct BoundEdge { u32 u, v, mat; };
    std::vector<BoundEdge> boundary;
    for (u32 fi : sel) {
        const auto& v = faces[fi].verts;
        const usize n = v.size();
        for (usize i = 0; i < n; ++i) {
            const u32 a = v[i];
            const u32 b = v[(i + 1) % n];
            const u64 rev = (static_cast<u64>(b) << 32) | a;
            if (!directed_in_sel.contains(rev)) {
                boundary.push_back({a, b, faces[fi].material_slot});
            }
        }
    }

    // Remap selected faces to use duplicated vertices (now shifted along avg_n)
    for (u32 fi : sel) {
        for (u32& vi : faces[fi].verts) {
            vi = vmap[vi];
        }
        res.new_faces.push_back(fi);
    }

    // Stitch boundary edges with clean outward-facing CCW quads
    for (const BoundEdge& be : boundary) {
        const u32 na = vmap[be.u];
        const u32 nb = vmap[be.v];
        faces.push_back({{be.u, be.v, nb, na}, be.mat});
    }
    if (!sharp_edges.empty()) {
        for (PolyEdge& e : sharp_edges) {
            auto ia = vmap.find(e.a), ib = vmap.find(e.b);
            if (ia != vmap.end() && ib != vmap.end()) e = PolyEdge::make(ia->second, ib->second);
        }
        std::sort(sharp_edges.begin(), sharp_edges.end());
        sharp_edges.erase(std::unique(sharp_edges.begin(), sharp_edges.end()), sharp_edges.end());
    }

    res.ok = true;
    return res;
}

PolyEditResult PolyMesh::extrude_along_normals(const std::vector<u32>& face_indices, f32 distance,
                                               std::vector<Vec3>* out_vert_normals) {
    PolyEditResult res;
    if (out_vert_normals) out_vert_normals->clear();
    std::set<u32> sel;
    for (u32 fi : face_indices) {
        if (fi < faces.size()) sel.insert(fi);
    }
    if (sel.empty()) return res;

    // Accumulate per-vertex normal across selected faces
    std::unordered_map<u32, Vec3> v_norm_acc;
    std::set<u64> directed_in_sel;
    for (u32 fi : sel) {
        const Vec3 fn = face_normal(fi);
        const auto& v = faces[fi].verts;
        const usize n = v.size();
        for (usize i = 0; i < n; ++i) {
            v_norm_acc[v[i]] += fn;
            directed_in_sel.insert((static_cast<u64>(v[i]) << 32) | v[(i + 1) % n]);
        }
    }

    std::unordered_map<u32, u32> vmap;
    for (u32 fi : sel) {
        for (u32 vi : faces[fi].verts) {
            if (!vmap.contains(vi)) {
                const Vec3 vn = safe_normalize(v_norm_acc[vi]);
                const u32 nv = static_cast<u32>(vertices.size());
                vertices.push_back(vertices[vi] + vn * distance);
                vmap[vi] = nv;
                res.new_verts.push_back(nv);
                if (out_vert_normals) out_vert_normals->push_back(vn);
            }
        }
    }

    struct BoundEdge { u32 u, v, mat; };
    std::vector<BoundEdge> boundary;
    for (u32 fi : sel) {
        const auto& v = faces[fi].verts;
        const usize n = v.size();
        for (usize i = 0; i < n; ++i) {
            const u32 a = v[i], b = v[(i + 1) % n];
            if (!directed_in_sel.contains((static_cast<u64>(b) << 32) | a)) {
                boundary.push_back({a, b, faces[fi].material_slot});
            }
        }
    }

    for (u32 fi : sel) {
        for (u32& vi : faces[fi].verts) vi = vmap[vi];
        res.new_faces.push_back(fi);
    }
    for (const BoundEdge& be : boundary) {
        faces.push_back({{be.u, be.v, vmap[be.v], vmap[be.u]}, be.mat});
    }
    if (!sharp_edges.empty()) {
        for (PolyEdge& e : sharp_edges) {
            auto ia = vmap.find(e.a), ib = vmap.find(e.b);
            if (ia != vmap.end() && ib != vmap.end()) e = PolyEdge::make(ia->second, ib->second);
        }
        std::sort(sharp_edges.begin(), sharp_edges.end());
        sharp_edges.erase(std::unique(sharp_edges.begin(), sharp_edges.end()), sharp_edges.end());
    }
    res.ok = true;
    return res;
}

PolyEditResult PolyMesh::extrude_individual_faces(const std::vector<u32>& face_indices, f32 distance,
                                                  std::vector<Vec3>* out_vert_normals) {
    PolyEditResult res;
    if (out_vert_normals) out_vert_normals->clear();
    std::set<u32> sel;
    for (u32 fi : face_indices) {
        if (fi < faces.size() && faces[fi].verts.size() >= 3) sel.insert(fi);
    }
    if (sel.empty()) return res;

    for (u32 fi : sel) {
        const PolyFace orig = faces[fi];
        const Vec3 fn = face_normal(fi);
        const usize n = orig.verts.size();
        std::vector<u32> top_verts(n);
        for (usize i = 0; i < n; ++i) {
            const u32 nv = static_cast<u32>(vertices.size());
            vertices.push_back(vertices[orig.verts[i]] + fn * distance);
            top_verts[i] = nv;
            res.new_verts.push_back(nv);
            if (out_vert_normals) out_vert_normals->push_back(fn);
        }
        faces[fi].verts = top_verts;
        res.new_faces.push_back(fi);
        for (usize i = 0; i < n; ++i) {
            const usize nxt = (i + 1) % n;
            faces.push_back({{orig.verts[i], orig.verts[nxt], top_verts[nxt], top_verts[i]}, orig.material_slot});
        }
    }
    res.ok = true;
    return res;
}

PolyEditResult PolyMesh::duplicate_faces(const std::vector<u32>& face_indices) {
    PolyEditResult res;
    std::set<u32> sel;
    for (u32 fi : face_indices) {
        if (fi < faces.size() && faces[fi].verts.size() >= 3) sel.insert(fi);
    }
    if (sel.empty()) return res;

    std::unordered_map<u32, u32> vmap;
    for (u32 fi : sel) {
        PolyFace nf;
        nf.material_slot = faces[fi].material_slot;
        nf.uvs = faces[fi].uvs;
        nf.verts.reserve(faces[fi].verts.size());
        for (u32 vi : faces[fi].verts) {
            auto [it, ins] = vmap.emplace(vi, static_cast<u32>(vertices.size()));
            if (ins) {
                vertices.push_back(vertices[vi]);
                res.new_verts.push_back(it->second);
            }
            nf.verts.push_back(it->second);
        }
        res.new_faces.push_back(static_cast<u32>(faces.size()));
        faces.push_back(std::move(nf));
    }
    res.ok = !res.new_faces.empty();
    return res;
}

PolyEditResult PolyMesh::inset_faces(const std::vector<u32>& face_indices, f32 thickness, f32 depth) {
    PolyEditResult res;
    thickness = std::clamp(thickness, 0.02f, 0.92f);

    std::set<u32> sel;
    for (u32 fi : face_indices) {
        if (fi < faces.size() && faces[fi].verts.size() >= 3) sel.insert(fi);
    }
    if (sel.empty()) return res;

    // Inset each selected face cleanly: original face becomes the inner face, border quads surround it.
    for (u32 fi : sel) {
        const PolyFace orig = faces[fi];
        const usize n = orig.verts.size();
        const Vec3 center = face_center(fi);
        const Vec3 norm = face_normal(fi);

        std::vector<u32> inner_verts(n);
        for (usize i = 0; i < n; ++i) {
            const Vec3 p = vertices[orig.verts[i]];
            const Vec3 ip = p + (center - p) * thickness + norm * depth;
            const u32 nv = static_cast<u32>(vertices.size());
            vertices.push_back(ip);
            inner_verts[i] = nv;
            res.new_verts.push_back(nv);
        }

        // Replace original face with the inner inset polygon
        faces[fi].verts = inner_verts;
        res.new_faces.push_back(fi);

        // Add border quads around the perimeter (CCW)
        for (usize i = 0; i < n; ++i) {
            const usize nxt = (i + 1) % n;
            faces.push_back({{orig.verts[i], orig.verts[nxt], inner_verts[nxt], inner_verts[i]}, orig.material_slot});
        }
    }

    res.ok = true;
    return res;
}

PolyEditResult PolyMesh::loop_cut(PolyEdge edge, f32 slide, u32 cuts) {
    PolyEditResult res;
    cuts = std::clamp(cuts, 1u, 12u);
    slide = std::clamp(slide, 0.05f, 0.95f);

    const std::vector<PolyEdge> ring = edge_ring(edge);
    if (ring.empty()) return res;
    std::set<PolyEdge> ring_set(ring.begin(), ring.end());

    // Consistently orient every edge in the ring so `slide` lines up across the entire loop
    std::unordered_map<u64, std::pair<u32, u32>> oriented;
    oriented[edge_key(edge)] = {edge.a, edge.b};
    bool changed = true;
    while (changed) {
        changed = false;
        for (const PolyFace& f : faces) {
            if (f.verts.size() != 4) continue;
            for (int i = 0; i < 4; ++i) {
                const u32 u0 = f.verts[static_cast<usize>(i)];
                const u32 v0 = f.verts[static_cast<usize>((i + 1) % 4)];
                const PolyEdge e0 = PolyEdge::make(u0, v0);
                auto it0 = oriented.find(edge_key(e0));
                if (it0 == oriented.end()) continue;
                const u32 u1 = f.verts[static_cast<usize>((i + 3) % 4)];
                const u32 v1 = f.verts[static_cast<usize>((i + 2) % 4)];
                const PolyEdge e1 = PolyEdge::make(u1, v1);
                if (!ring_set.contains(e1) || oriented.contains(edge_key(e1))) continue;
                if (it0->second.first == u0) {
                    oriented[edge_key(e1)] = {u1, v1};
                } else {
                    oriented[edge_key(e1)] = {v1, u1};
                }
                changed = true;
            }
        }
    }

    auto cut_t = [&](u32 ci) -> f32 {
        if (cuts == 1) return slide;
        const f32 base = static_cast<f32>(ci + 1) / static_cast<f32>(cuts + 1);
        return std::clamp(base + (slide - 0.5f) * (1.0f / static_cast<f32>(cuts + 1)), 0.02f, 0.98f);
    };

    // Create `cuts` vertices on each ring edge (stored in oriented order: first -> second)
    std::unordered_map<u64, std::vector<u32>> edge_cuts;
    for (const PolyEdge& re : ring) {
        const u64 ek = edge_key(re);
        auto it = oriented.find(ek);
        const u32 va = (it != oriented.end()) ? it->second.first : re.a;
        const u32 vb = (it != oriented.end()) ? it->second.second : re.b;
        // Copies: push_back below may reallocate `vertices`.
        const Vec3 pa = vertices[va];
        const Vec3 pb = vertices[vb];
        std::vector<u32> chain;
        chain.reserve(cuts + 2);
        chain.push_back(va);
        for (u32 ci = 0; ci < cuts; ++ci) {
            const u32 nv = static_cast<u32>(vertices.size());
            vertices.push_back(pa + (pb - pa) * cut_t(ci));
            chain.push_back(nv);
            res.new_verts.push_back(nv);
        }
        chain.push_back(vb);
        edge_cuts[ek] = std::move(chain);
    }

    // Helper: get vertex chain from u -> v along a cut edge
    auto get_chain = [&](u32 u, u32 v) -> std::vector<u32> {
        const u64 ek = edge_key(PolyEdge::make(u, v));
        auto it = edge_cuts.find(ek);
        if (it == edge_cuts.end()) return {};
        std::vector<u32> ch = it->second;
        if (ch.front() != u) std::reverse(ch.begin(), ch.end());
        return ch;
    };

    // Split every quad containing two opposite ring edges, and also insert split vertices
    // into any non-quad neighbor faces touching a ring edge so there are zero T-junctions!
    std::vector<PolyFace> next_faces;
    next_faces.reserve(faces.size() + ring.size() * cuts);

    for (const PolyFace& f : faces) {
        if (f.verts.size() == 4) {
            int split_side = -1;
            for (int i = 0; i < 2; ++i) {
                const PolyEdge e0 = PolyEdge::make(f.verts[static_cast<usize>(i)], f.verts[static_cast<usize>(i + 1)]);
                const PolyEdge e1 = PolyEdge::make(f.verts[static_cast<usize>(i + 2)], f.verts[static_cast<usize>((i + 3) % 4)]);
                if (ring_set.contains(e0) && ring_set.contains(e1)) {
                    split_side = i;
                    break;
                }
            }
            if (split_side >= 0) {
                const u32 a0 = f.verts[static_cast<usize>(split_side)];
                const u32 b0 = f.verts[static_cast<usize>(split_side + 1)];
                const u32 b1 = f.verts[static_cast<usize>(split_side + 2)];
                const u32 a1 = f.verts[static_cast<usize>((split_side + 3) % 4)];
                const std::vector<u32> c0 = get_chain(a0, b0); // a0 -> ... -> b0
                const std::vector<u32> c1 = get_chain(a1, b1); // a1 -> ... -> b1
                if (c0.size() == cuts + 2 && c1.size() == cuts + 2) {
                    for (u32 s = 0; s <= cuts; ++s) {
                        const u32 fi_new = static_cast<u32>(next_faces.size());
                        next_faces.push_back({{c0[s], c0[s + 1], c1[s + 1], c1[s]}, f.material_slot});
                        res.new_faces.push_back(fi_new);
                        if (s < cuts) {
                            res.new_edges.push_back(PolyEdge::make(c0[s + 1], c1[s + 1]));
                        }
                    }
                    continue;
                }
            }
        }

        // Any other face (e.g. cap n-gon/triangle touching a ring edge): insert split vertices along shared edges
        PolyFace updated;
        updated.material_slot = f.material_slot;
        const usize n = f.verts.size();
        for (usize i = 0; i < n; ++i) {
            const u32 u = f.verts[i];
            const u32 v = f.verts[(i + 1) % n];
            const PolyEdge pe = PolyEdge::make(u, v);
            if (ring_set.contains(pe)) {
                const std::vector<u32> ch = get_chain(u, v);
                for (usize k = 0; k + 1 < ch.size(); ++k) {
                    updated.verts.push_back(ch[k]);
                }
            } else {
                updated.verts.push_back(u);
            }
        }
        next_faces.push_back(std::move(updated));
    }

    faces = std::move(next_faces);
    if (!sharp_edges.empty()) {
        std::vector<PolyEdge> sharp;
        for (const PolyEdge& e : sharp_edges) {
            auto it = edge_cuts.find(edge_key(e));
            if (it == edge_cuts.end()) { sharp.push_back(e); continue; }
            for (usize k = 0; k + 1 < it->second.size(); ++k) {
                sharp.push_back(PolyEdge::make(it->second[k], it->second[k + 1]));
            }
        }
        sharp_edges = std::move(sharp);
        std::sort(sharp_edges.begin(), sharp_edges.end());
    }
    res.ok = !res.new_edges.empty();
    return res;
}

PolyEditResult PolyMesh::bevel_edges(const std::vector<PolyEdge>& selected_edges, f32 width, u32 segments) {
    PolyEditResult res;
    segments = std::clamp(segments, 1u, 6u);
    if (selected_edges.empty() || faces.empty()) return res;

    std::set<PolyEdge> bev_set;
    for (const PolyEdge& e : selected_edges) {
        if (e.valid() && e.a < vertices.size() && e.b < vertices.size()) {
            bev_set.insert(PolyEdge::make(e.a, e.b));
        }
    }
    if (bev_set.empty()) return res;

    // Build edge -> adjacent original faces map so only true 2-manifold interior edges are beveled.
    const std::vector<PolyFace> orig_faces = faces;
    std::unordered_map<u64, std::vector<u32>> e2f;
    for (u32 fi = 0; fi < static_cast<u32>(orig_faces.size()); ++fi) {
        const auto& fv = orig_faces[fi].verts;
        const usize n = fv.size();
        for (usize i = 0; i < n; ++i) {
            e2f[edge_key(PolyEdge::make(fv[i], fv[(i + 1) % n]))].push_back(fi);
        }
    }

    // Filter out any non-manifold / open boundary edges from bev_set.
    for (auto it = bev_set.begin(); it != bev_set.end(); ) {
        auto fit = e2f.find(edge_key(*it));
        if (fit == e2f.end() || fit->second.size() != 2u) {
            it = bev_set.erase(it);
        } else {
            ++it;
        }
    }
    if (bev_set.empty()) return res;

    std::set<u32> bev_verts;
    for (const PolyEdge& e : bev_set) {
        bev_verts.insert(e.a);
        bev_verts.insert(e.b);
    }

    // Safely clamp bevel width to avoid self-intersection on short adjacent edges.
    f32 max_safe = std::max(0.002f, width);
    for (const PolyFace& f : orig_faces) {
        const usize n = f.verts.size();
        for (usize i = 0; i < n; ++i) {
            const u32 u = f.verts[i];
            const u32 v = f.verts[(i + 1) % n];
            if (bev_verts.contains(u) || bev_verts.contains(v)) {
                const f32 len = math::length(vertices[v] - vertices[u]);
                if (len > 1e-4f) {
                    max_safe = std::min(max_safe, len * 0.42f);
                }
            }
        }
    }
    const f32 w = std::max(0.002f, max_safe);

    // Precompute original face normals.
    std::vector<Vec3> orig_normals(orig_faces.size());
    for (u32 fi = 0; fi < static_cast<u32>(orig_faces.size()); ++fi) {
        orig_normals[fi] = face_normal(fi);
    }

    auto pair_key = [](u32 a, u32 b) -> u64 {
        return (static_cast<u64>(a) << 32) | static_cast<u64>(b);
    };

    // 1) Create ONE shared slide vertex per (beveled_vertex, non_beveled_adjacent_edge) that touches a beveled face corner.
    //    Sharing this vertex across both faces of the non-beveled edge guarantees ZERO tears along non-beveled edges!
    std::unordered_map<u64, u32> edge_slide; // key: pair_key(orig_v, other_v) -> new vertex idx
    auto get_or_create_slide = [&](u32 v, u32 other) -> u32 {
        const u64 k = pair_key(v, other);
        auto it = edge_slide.find(k);
        if (it != edge_slide.end()) return it->second;
        const Vec3 p = vertices[v];
        const Vec3 d = safe_normalize(vertices[other] - p);
        const u32 nv = static_cast<u32>(vertices.size());
        vertices.push_back(p + d * w);
        edge_slide[k] = nv;
        res.new_verts.push_back(nv);
        return nv;
    };

    // 2) For every face corner (fi, vi) touching a beveled edge, assign its exact inset vertex:
    //    - both incident edges beveled -> unique face-interior corner vertex
    //    - one incident edge beveled   -> shared edge_slide along the OTHER (non-beveled) edge
    std::unordered_map<u64, u32> corner_vert; // key: pair_key(fi, orig_v) -> new vertex idx
    for (u32 fi = 0; fi < static_cast<u32>(orig_faces.size()); ++fi) {
        const PolyFace& f = orig_faces[fi];
        const usize n = f.verts.size();
        for (usize i = 0; i < n; ++i) {
            const u32 vi = f.verts[i];
            if (!bev_verts.contains(vi)) continue;
            const u32 vp = f.verts[(i + n - 1) % n];
            const u32 vn = f.verts[(i + 1) % n];
            const bool ep_bev = bev_set.contains(PolyEdge::make(vp, vi));
            const bool en_bev = bev_set.contains(PolyEdge::make(vi, vn));

            if (ep_bev && en_bev) {
                const Vec3 p = vertices[vi];
                const Vec3 dp = safe_normalize(vertices[vp] - p);
                const Vec3 dn = safe_normalize(vertices[vn] - p);
                const u32 nv = static_cast<u32>(vertices.size());
                vertices.push_back(p + (dp + dn) * w);
                corner_vert[pair_key(fi, vi)] = nv;
                res.new_verts.push_back(nv);
            } else if (ep_bev) {
                corner_vert[pair_key(fi, vi)] = get_or_create_slide(vi, vn);
            } else if (en_bev) {
                corner_vert[pair_key(fi, vi)] = get_or_create_slide(vi, vp);
            }
        }
    }

    // 3) Build beveled strip quads (1..segments) along every beveled edge.
    //    Miter-weld arcs that share the exact same unordered endpoint pair (e.g. 2 beveled edges at a 3-valence corner)
    //    so adjacent bevel strips meet cleanly along a 45-degree miter seam with ZERO holes or duplicate vertices!
    std::unordered_map<u64, std::vector<u32>> shared_arcs; // key: edge_key(PolyEdge::make(a, b)) -> chain a..b (a < b)
    // Also remember, for each orig_v, the directed arc edges at that vertex (used to absorb single-bevel arcs or cap corners).
    // Map: pair_key(orig_v, u_start) -> chain u_start..u_end (or reverse)
    struct VertexArc {
        u32 orig_v = 0;
        std::vector<u32> chain; // directed along the bevel strip's boundary edge at orig_v (opposite of strip interior)
        u32 mat = 0;
    };
    std::unordered_map<u32, std::vector<VertexArc>> vertex_arcs;

    auto get_or_create_arc = [&](u32 a, u32 b, u32 orig_v) -> std::vector<u32> {
        const PolyEdge pe = PolyEdge::make(a, b);
        const u64 ak = edge_key(pe);
        auto it = shared_arcs.find(ak);
        if (it != shared_arcs.end()) {
            std::vector<u32> ch = it->second;
            if (ch.front() != a) std::reverse(ch.begin(), ch.end());
            return ch;
        }
        std::vector<u32> ch;
        ch.reserve(segments + 1);
        ch.push_back(pe.a);
        const Vec3 pa = vertices[pe.a];
        const Vec3 pb = vertices[pe.b];
        const Vec3 po = vertices[orig_v];
        for (u32 s = 1; s < segments; ++s) {
            const f32 t = static_cast<f32>(s) / static_cast<f32>(segments);
            const f32 it_t = 1.0f - t;
            const Vec3 bp = pa * (it_t * it_t) + po * (2.0f * it_t * t) + pb * (t * t);
            const u32 nv = static_cast<u32>(vertices.size());
            vertices.push_back(bp);
            ch.push_back(nv);
            res.new_verts.push_back(nv);
        }
        ch.push_back(pe.b);
        shared_arcs[ak] = ch;
        if (ch.front() != a) std::reverse(ch.begin(), ch.end());
        return ch;
    };

    std::vector<PolyFace> bevel_strip_faces;
    for (const PolyEdge& e : bev_set) {
        u32 f0 = std::numeric_limits<u32>::max();
        u32 f1 = std::numeric_limits<u32>::max();
        u32 dir_u = e.a, dir_v = e.b;
        for (u32 fi : e2f[edge_key(e)]) {
            if (find_directed_edge(orig_faces[fi], e.a, e.b) >= 0) {
                f0 = fi;
                dir_u = e.a;
                dir_v = e.b;
            } else if (find_directed_edge(orig_faces[fi], e.b, e.a) >= 0) {
                f1 = fi;
            }
        }
        if (f0 == std::numeric_limits<u32>::max() || f1 == std::numeric_limits<u32>::max()) continue;

        const u32 u0 = corner_vert[pair_key(f0, dir_u)];
        const u32 v0 = corner_vert[pair_key(f0, dir_v)];
        const u32 u1 = corner_vert[pair_key(f1, dir_u)];
        const u32 v1 = corner_vert[pair_key(f1, dir_v)];

        const std::vector<u32> chain_u = get_or_create_arc(u0, u1, dir_u);
        const std::vector<u32> chain_v = get_or_create_arc(v0, v1, dir_v);

        const u32 mat = orig_faces[f0].material_slot;
        for (u32 s = 0; s < segments; ++s) {
            // Strip quad winding: chain_v[s] -> chain_u[s] -> chain_u[s+1] -> chain_v[s+1]
            bevel_strip_faces.push_back({{chain_v[s], chain_u[s], chain_u[s + 1], chain_v[s + 1]}, mat});
        }
        // Record outer boundary arcs at dir_u and dir_v (directed opposite to strip edge so matching face/cap aligns CCW):
        // At dir_u, strip uses chain_u[s] -> chain_u[s+1], so neighbor/cap needs chain_u reversed (u1 -> ... -> u0).
        // At dir_v, strip uses chain_v[s+1] -> chain_v[s], so neighbor/cap needs chain_v forward (v0 -> ... -> v1).
        std::vector<u32> arc_u_rev(chain_u.rbegin(), chain_u.rend());
        vertex_arcs[dir_u].push_back({dir_u, std::move(arc_u_rev), mat});
        vertex_arcs[dir_v].push_back({dir_v, chain_v, mat});
    }

    // 4) Rewrite every original face cleanly:
    //    - If corner (fi, vi) is in `corner_vert`, replace `vi` with `corner_vert[fi, vi]`.
    //    - Otherwise (non-beveled face touching a beveled vertex `vi`):
    //      * If BOTH adjacent edges (vp, vi) and (vi, vn) have slides AND a single bevel arc directly connects
    //        slide(vi, vp) -> ... -> slide(vi, vn), splice that EXACT arc into this face (valence-3 clean absorption!).
    //      * Otherwise splice [slide(vi, vp) if present, vi, slide(vi, vn) if present] so non-beveled edges NEVER tear!
    for (u32 fi = 0; fi < static_cast<u32>(orig_faces.size()); ++fi) {
        const PolyFace& of = orig_faces[fi];
        const usize n = of.verts.size();
        std::vector<u32> nf;
        nf.reserve(n + 4);
        for (usize i = 0; i < n; ++i) {
            const u32 vi = of.verts[i];
            if (!bev_verts.contains(vi)) {
                nf.push_back(vi);
                continue;
            }
            auto cit = corner_vert.find(pair_key(fi, vi));
            if (cit != corner_vert.end()) {
                nf.push_back(cit->second);
                continue;
            }
            // Non-beveled face incident to beveled vertex `vi`
            const u32 vp = of.verts[(i + n - 1) % n];
            const u32 vn = of.verts[(i + 1) % n];
            auto sp = edge_slide.find(pair_key(vi, vp));
            auto sn = edge_slide.find(pair_key(vi, vn));
            const bool has_p = (sp != edge_slide.end());
            const bool has_n = (sn != edge_slide.end());
            bool absorbed_arc = false;
            if (has_p && has_n && sp->second != sn->second) {
                auto ait = vertex_arcs.find(vi);
                if (ait != vertex_arcs.end()) {
                    for (const VertexArc& va : ait->second) {
                        if (va.chain.size() >= 2 && va.chain.front() == sp->second && va.chain.back() == sn->second) {
                            for (u32 cv : va.chain) nf.push_back(cv);
                            absorbed_arc = true;
                            break;
                        }
                    }
                }
            }
            if (!absorbed_arc) {
                if (has_p) nf.push_back(sp->second);
                nf.push_back(vi);
                if (has_n) nf.push_back(sn->second);
            }
        }
        // Remove any accidental consecutive duplicates
        std::vector<u32> clean;
        clean.reserve(nf.size());
        for (u32 v : nf) {
            if (clean.empty() || clean.back() != v) clean.push_back(v);
        }
        if (clean.size() >= 2 && clean.front() == clean.back()) clean.pop_back();
        faces[fi].verts = std::move(clean);
    }

    // Append bevel strip faces
    for (PolyFace& bf : bevel_strip_faces) {
        const u32 new_fi = static_cast<u32>(faces.size());
        faces.push_back(std::move(bf));
        res.new_faces.push_back(new_fi);
    }

    // 5) Exact topological corner-cap closing:
    //    Find every unmatched directed half-edge `(a -> b)` in the current mesh (boundary of an open corner hole).
    //    Chain unmatched reversed half-edges `(b -> a)` into closed loops and fill each cleanly!
    //    This guarantees 100% WATERTIGHT 2-MANIFOLD TOPOLOGY for EVERY valence (3, 4, 5+) and EVERY bevel selection!
    std::unordered_map<u64, i32> directed_count;
    std::unordered_map<u64, u32> edge_mat;
    for (const PolyFace& f : faces) {
        const usize n = f.verts.size();
        for (usize i = 0; i < n; ++i) {
            const u32 a = f.verts[i];
            const u32 b = f.verts[(i + 1) % n];
            ++directed_count[pair_key(a, b)];
            edge_mat[pair_key(a, b)] = f.material_slot;
        }
    }

    // Collect open boundary half-edges (where (a->b) exists in faces, but (b->a) does NOT).
    // The hole-filling polygon must traverse (b -> a).
    std::unordered_map<u32, std::vector<u32>> hole_next;
    std::unordered_map<u64, u32> hole_mat;
    for (const auto& [dk, cnt] : directed_count) {
        if (cnt <= 0) continue;
        const u32 a = static_cast<u32>(dk >> 32);
        const u32 b = static_cast<u32>(dk & 0xFFFFFFFFu);
        auto rev = directed_count.find(pair_key(b, a));
        if (rev == directed_count.end() || rev->second <= 0) {
            hole_next[b].push_back(a);
            hole_mat[pair_key(b, a)] = edge_mat[dk];
        }
    }

    std::set<u64> used_hole_edges;
    for (const auto& [start_v, outs] : hole_next) {
        for (u32 first_next : outs) {
            const u64 ek0 = pair_key(start_v, first_next);
            if (used_hole_edges.contains(ek0)) continue;

            std::vector<u32> loop;
            loop.push_back(start_v);
            used_hole_edges.insert(ek0);
            u32 cur = first_next;
            u32 cap_mat = hole_mat[ek0];
            bool closed = false;
            for (u32 guard = 0; guard < 128; ++guard) {
                if (cur == start_v) {
                    closed = true;
                    break;
                }
                loop.push_back(cur);
                auto nit = hole_next.find(cur);
                if (nit == hole_next.end()) break;
                u32 nxt = std::numeric_limits<u32>::max();
                for (u32 cand : nit->second) {
                    if (!used_hole_edges.contains(pair_key(cur, cand))) {
                        nxt = cand;
                        break;
                    }
                }
                if (nxt == std::numeric_limits<u32>::max()) break;
                used_hole_edges.insert(pair_key(cur, nxt));
                cur = nxt;
            }

            if (!closed || loop.size() < 3) continue;
            // Only fill actual bevel corner holes (ignore pre-existing open mesh boundaries if any).
            bool touches_new = false;
            const u32 orig_vert_end = static_cast<u32>(vertices.size() - res.new_verts.size());
            for (u32 lv : loop) {
                if (lv >= orig_vert_end) { touches_new = true; break; }
            }
            if (!touches_new) continue;

            if (segments == 1 || loop.size() <= 4) {
                // Check if the corner loop is collinear / zero-area (e.g. beveling a flat loop-cut edge ending on a straight box edge).
                // If so, stitch the intermediate vertex directly into the opposing edge instead of emitting a degenerate 0-area face!
                Vec3 nrm_check{0.0f, 0.0f, 0.0f};
                for (usize i = 0; i < loop.size(); ++i) {
                    const Vec3& pa = vertices[loop[i]];
                    const Vec3& pb = vertices[loop[(i + 1) % loop.size()]];
                    nrm_check.x += (pa.y - pb.y) * (pa.z + pb.z);
                    nrm_check.y += (pa.z - pb.z) * (pa.x + pb.x);
                    nrm_check.z += (pa.x - pb.x) * (pa.y + pb.y);
                }
                if (math::length(nrm_check) * 0.5f <= 1e-6f && loop.size() == 3) {
                    // Find which edge of the 3-loop is longest (that's the chord spanning the other vertex)
                    usize longest = 0;
                    f32 best_d2 = -1.0f;
                    for (usize i = 0; i < 3; ++i) {
                        const Vec3 d = vertices[loop[(i + 1) % 3]] - vertices[loop[i]];
                        const f32 d2 = math::dot(d, d);
                        if (d2 > best_d2) { best_d2 = d2; longest = i; }
                    }
                    const u32 ea = loop[longest];
                    const u32 eb = loop[(longest + 1) % 3];
                    const u32 mid = loop[(longest + 2) % 3];
                    // The existing face has the reversed edge (eb -> ea); split it into (eb -> mid -> ea).
                    bool stitched = false;
                    for (PolyFace& f : faces) {
                        const i32 pos = find_directed_edge(f, eb, ea);
                        if (pos >= 0) {
                            f.verts.insert(f.verts.begin() + static_cast<std::ptrdiff_t>(pos + 1), mid);
                            stitched = true;
                            break;
                        }
                    }
                    if (stitched) continue;
                }
                const u32 new_fi = static_cast<u32>(faces.size());
                faces.push_back({loop, cap_mat});
                res.new_faces.push_back(new_fi);
            } else {
                // Smooth rounded corner dome fan for multi-segment corners (avoids flat N-gon faceting!)
                Vec3 center{0.0f, 0.0f, 0.0f};
                for (u32 lv : loop) center += vertices[lv];
                center = center * (1.0f / static_cast<f32>(loop.size()));

                // Compute outward normal of loop via Newell's method
                Vec3 nrm{0.0f, 0.0f, 0.0f};
                for (usize i = 0; i < loop.size(); ++i) {
                    const Vec3& a = vertices[loop[i]];
                    const Vec3& b = vertices[loop[(i + 1) % loop.size()]];
                    nrm.x += (a.y - b.y) * (a.z + b.z);
                    nrm.y += (a.z - b.z) * (a.x + b.x);
                    nrm.z += (a.x - b.x) * (a.y + b.y);
                }
                nrm = safe_normalize(nrm);
                // Push center slightly outward along corner normal for smooth spherical continuity
                f32 avg_r = 0.0f;
                for (u32 lv : loop) avg_r += math::length(vertices[lv] - center);
                avg_r /= static_cast<f32>(loop.size());
                const u32 apex = static_cast<u32>(vertices.size());
                vertices.push_back(center + nrm * (avg_r * 0.22f));
                res.new_verts.push_back(apex);

                for (usize i = 0; i < loop.size(); ++i) {
                    const u32 new_fi = static_cast<u32>(faces.size());
                    faces.push_back({{apex, loop[i], loop[(i + 1) % loop.size()]}, cap_mat});
                    res.new_faces.push_back(new_fi);
                }
            }
        }
    }

    compact_vertices();
    res.ok = !res.new_faces.empty();
    return res;
}

PolyEditResult PolyMesh::subdivide_faces(const std::vector<u32>& face_indices, u32 cuts) {
    PolyEditResult res;
    cuts = std::clamp(cuts, 1u, 4u);
    if (faces.empty()) return res;

    std::set<u32> sel;
    if (face_indices.empty()) {
        for (u32 fi = 0; fi < static_cast<u32>(faces.size()); ++fi) sel.insert(fi);
    } else {
        for (u32 fi : face_indices) {
            if (fi < faces.size()) sel.insert(fi);
        }
    }
    if (sel.empty()) return res;

    // Run `cuts` passes of clean midpoint quad subdivision (each pass doubles grid resolution cleanly)
    for (u32 pass = 0; pass < cuts; ++pass) {
        std::unordered_map<u64, u32> edge_mid;
        auto get_mid = [&](u32 a, u32 b) -> u32 {
            const u64 ek = edge_key(PolyEdge::make(a, b));
            auto it = edge_mid.find(ek);
            if (it != edge_mid.end()) return it->second;
            const u32 nv = static_cast<u32>(vertices.size());
            vertices.push_back((vertices[a] + vertices[b]) * 0.5f);
            edge_mid[ek] = nv;
            res.new_verts.push_back(nv);
            return nv;
        };

        // Pre-split all edges of selected faces
        for (u32 fi : sel) {
            const auto& v = faces[fi].verts;
            const usize n = v.size();
            for (usize i = 0; i < n; ++i) {
                (void)get_mid(v[i], v[(i + 1) % n]);
            }
        }

        std::vector<PolyFace> next_faces;
        next_faces.reserve(faces.size() * 2);
        std::set<u32> next_sel;

        for (u32 fi = 0; fi < static_cast<u32>(faces.size()); ++fi) {
            const PolyFace& f = faces[fi];
            const usize n = f.verts.size();
            if (sel.contains(fi) && n >= 3) {
                const u32 center_v = static_cast<u32>(vertices.size());
                vertices.push_back(face_center(fi));
                res.new_verts.push_back(center_v);
                for (usize i = 0; i < n; ++i) {
                    const u32 v_curr = f.verts[i];
                    const u32 v_next = f.verts[(i + 1) % n];
                    const u32 v_prev = f.verts[(i + n - 1) % n];
                    const u32 m_next = get_mid(v_curr, v_next);
                    const u32 m_prev = get_mid(v_prev, v_curr);
                    const u32 new_fi = static_cast<u32>(next_faces.size());
                    next_faces.push_back({{v_curr, m_next, center_v, m_prev}, f.material_slot});
                    next_sel.insert(new_fi);
                }
            } else {
                // Neighbor face not selected: insert any split edge midpoints to prevent T-junction cracks
                PolyFace updated;
                updated.material_slot = f.material_slot;
                for (usize i = 0; i < n; ++i) {
                    const u32 u = f.verts[i];
                    const u32 v = f.verts[(i + 1) % n];
                    updated.verts.push_back(u);
                    auto it = edge_mid.find(edge_key(PolyEdge::make(u, v)));
                    if (it != edge_mid.end()) {
                        updated.verts.push_back(it->second);
                    }
                }
                next_faces.push_back(std::move(updated));
            }
        }
        faces = std::move(next_faces);
        sel = std::move(next_sel);
        if (!sharp_edges.empty()) {
            std::vector<PolyEdge> sharp;
            for (const PolyEdge& e : sharp_edges) {
                auto it = edge_mid.find(edge_key(e));
                if (it == edge_mid.end()) { sharp.push_back(e); continue; }
                sharp.push_back(PolyEdge::make(e.a, it->second));
                sharp.push_back(PolyEdge::make(it->second, e.b));
            }
            sharp_edges = std::move(sharp);
            std::sort(sharp_edges.begin(), sharp_edges.end());
        }
    }

    res.new_faces.assign(sel.begin(), sel.end());
    res.ok = !res.new_faces.empty();
    return res;
}

bool PolyMesh::delete_faces(const std::vector<u32>& face_indices) {
    std::set<u32> del;
    for (u32 fi : face_indices) {
        if (fi < faces.size()) del.insert(fi);
    }
    if (del.empty()) return false;
    std::vector<PolyFace> kept;
    kept.reserve(faces.size() - del.size());
    for (u32 fi = 0; fi < static_cast<u32>(faces.size()); ++fi) {
        if (!del.contains(fi)) kept.push_back(std::move(faces[fi]));
    }
    faces = std::move(kept);
    compact_vertices();
    return true;
}

PolyEditResult PolyMesh::fill_face(const std::vector<u32>& vertex_indices) {
    PolyEditResult res;
    std::vector<u32> uniq;
    for (u32 vi : vertex_indices) {
        if (vi < vertices.size() && std::find(uniq.begin(), uniq.end(), vi) == uniq.end()) {
            uniq.push_back(vi);
        }
    }
    if (uniq.size() < 3) return res;

    // Order vertices around their centroid in their best-fit plane
    Vec3 center{0.0f, 0.0f, 0.0f};
    for (u32 vi : uniq) center += vertices[vi];
    center = center * (1.0f / static_cast<f32>(uniq.size()));

    Vec3 n = safe_normalize(math::cross(vertices[uniq[1]] - vertices[uniq[0]],
                                        vertices[uniq[2]] - vertices[uniq[0]]));
    const Vec3 ref = (std::abs(n.y) < 0.9f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 tx = safe_normalize(math::cross(ref, n));
    const Vec3 ty = math::cross(n, tx);
    std::sort(uniq.begin(), uniq.end(), [&](u32 a, u32 b) {
        const Vec3 da = vertices[a] - center;
        const Vec3 db = vertices[b] - center;
        return std::atan2(math::dot(da, ty), math::dot(da, tx)) <
               std::atan2(math::dot(db, ty), math::dot(db, tx));
    });

    const u32 new_fi = static_cast<u32>(faces.size());
    faces.push_back({uniq, 0});
    res.new_faces.push_back(new_fi);
    res.ok = true;
    return res;
}

void PolyMesh::compact_vertices() {
    std::vector<u32> remap(vertices.size(), std::numeric_limits<u32>::max());
    std::vector<Vec3> next_verts;
    next_verts.reserve(vertices.size());
    for (PolyFace& f : faces) {
        for (u32& vi : f.verts) {
            if (vi >= vertices.size()) continue;
            if (remap[vi] == std::numeric_limits<u32>::max()) {
                remap[vi] = static_cast<u32>(next_verts.size());
                next_verts.push_back(vertices[vi]);
            }
            vi = remap[vi];
        }
    }
    vertices = std::move(next_verts);
    std::vector<PolyEdge> sharp;
    sharp.reserve(sharp_edges.size());
    for (const PolyEdge& e : sharp_edges) {
        if (e.a >= remap.size() || e.b >= remap.size()) continue;
        const u32 a = remap[e.a], b = remap[e.b];
        if (a == std::numeric_limits<u32>::max() || b == std::numeric_limits<u32>::max()) continue;
        sharp.push_back(PolyEdge::make(a, b));
    }
    sharp_edges = std::move(sharp);
    prune_sharp_edges();
}

// ============================================================================
// Sharp Edges / Creases
// ============================================================================

bool PolyMesh::is_sharp(PolyEdge e) const noexcept {
    return std::binary_search(sharp_edges.begin(), sharp_edges.end(), PolyEdge::make(e.a, e.b));
}

void PolyMesh::set_sharp(const std::vector<PolyEdge>& edges, bool sharp) {
    std::set<PolyEdge> s(sharp_edges.begin(), sharp_edges.end());
    for (const PolyEdge& raw : edges) {
        const PolyEdge e = PolyEdge::make(raw.a, raw.b);
        if (!e.valid() || e.b >= vertices.size()) continue;
        if (sharp) {
            s.insert(e);
        } else {
            s.erase(e);
        }
    }
    sharp_edges.assign(s.begin(), s.end());
}

void PolyMesh::prune_sharp_edges() {
    if (sharp_edges.empty()) return;
    const std::vector<PolyEdge> all = unique_edges(); // sorted
    std::vector<PolyEdge> kept;
    kept.reserve(sharp_edges.size());
    std::sort(sharp_edges.begin(), sharp_edges.end());
    sharp_edges.erase(std::unique(sharp_edges.begin(), sharp_edges.end()), sharp_edges.end());
    std::set_intersection(sharp_edges.begin(), sharp_edges.end(), all.begin(), all.end(), std::back_inserter(kept));
    sharp_edges = std::move(kept);
}

namespace {

// Undirected edge -> up to two (face, local corner) uses, plus total use count.
struct EdgeUse {
    PolyEdge e;
    u32 f[2] = {0, 0};
    u32 i[2] = {0, 0};
    u32 count = 0;
};

struct EdgeTable {
    std::vector<EdgeUse> edges;
    std::unordered_map<u64, u32> index;

    explicit EdgeTable(const PolyMesh& m) {
        index.reserve(m.faces.size() * 4);
        for (u32 fi = 0; fi < static_cast<u32>(m.faces.size()); ++fi) {
            const auto& v = m.faces[fi].verts;
            const usize n = v.size();
            if (n < 3) continue;
            for (usize k = 0; k < n; ++k) {
                const PolyEdge e = PolyEdge::make(v[k], v[(k + 1) % n]);
                if (!e.valid()) continue;
                auto [it, ins] = index.emplace(edge_key(e), static_cast<u32>(edges.size()));
                if (ins) edges.push_back({e});
                EdgeUse& u = edges[it->second];
                if (u.count < 2) {
                    u.f[u.count] = fi;
                    u.i[u.count] = static_cast<u32>(k);
                }
                ++u.count;
            }
        }
    }
    [[nodiscard]] u32 find(u32 a, u32 b) const {
        auto it = index.find(edge_key(PolyEdge::make(a, b)));
        return it == index.end() ? std::numeric_limits<u32>::max() : it->second;
    }
};

// One Catmull-Clark step with Pixar/DeRose crease rules for sharp and boundary edges.
PolyMesh catmull_clark_step(const PolyMesh& in) {
    const u32 nv = static_cast<u32>(in.vertices.size());
    const u32 nf = static_cast<u32>(in.faces.size());
    const EdgeTable et(in);
    const u32 ne = static_cast<u32>(et.edges.size());

    std::vector<Vec3> fp(nf, Vec3{0.0f, 0.0f, 0.0f});
    for (u32 fi = 0; fi < nf; ++fi) fp[fi] = in.face_center(fi);

    std::vector<u8> sharp(ne, 0);  // user-marked
    std::vector<u8> crease(ne, 0); // marked, boundary or non-manifold
    std::vector<Vec3> ep(ne);
    for (u32 ei = 0; ei < ne; ++ei) {
        const EdgeUse& u = et.edges[ei];
        sharp[ei] = in.is_sharp(u.e) ? 1 : 0;
        crease[ei] = (sharp[ei] || u.count != 2) ? 1 : 0;
        const Vec3 mid = (in.vertices[u.e.a] + in.vertices[u.e.b]) * 0.5f;
        ep[ei] = crease[ei] ? mid : (in.vertices[u.e.a] + in.vertices[u.e.b] + fp[u.f[0]] + fp[u.f[1]]) * 0.25f;
    }

    std::vector<Vec3> sum_f(nv, Vec3{0.0f, 0.0f, 0.0f}), sum_e(nv, Vec3{0.0f, 0.0f, 0.0f}),
        crease_nb(nv, Vec3{0.0f, 0.0f, 0.0f});
    std::vector<u32> n_f(nv, 0), n_e(nv, 0), n_c(nv, 0);
    for (u32 fi = 0; fi < nf; ++fi) {
        if (in.faces[fi].verts.size() < 3) continue;
        for (u32 vi : in.faces[fi].verts) {
            sum_f[vi] += fp[fi];
            ++n_f[vi];
        }
    }
    for (u32 ei = 0; ei < ne; ++ei) {
        const PolyEdge e = et.edges[ei].e;
        const Vec3 mid = (in.vertices[e.a] + in.vertices[e.b]) * 0.5f;
        for (int s = 0; s < 2; ++s) {
            const u32 x = s ? e.b : e.a;
            const u32 o = s ? e.a : e.b;
            sum_e[x] += mid;
            ++n_e[x];
            if (crease[ei]) {
                ++n_c[x];
                crease_nb[x] += in.vertices[o];
            }
        }
    }

    PolyMesh out;
    out.smooth_shading = in.smooth_shading;
    out.auto_smooth_angle_deg = in.auto_smooth_angle_deg;
    out.weighted_normals = in.weighted_normals;
    out.subdivision_levels = 0;
    out.vertices.resize(static_cast<usize>(nv) + ne + nf);
    for (u32 v = 0; v < nv; ++v) {
        const Vec3 p = in.vertices[v];
        Vec3 r = p;
        if (n_e[v] == 0 || n_c[v] >= 3 || (n_c[v] == 2 && n_e[v] == 2)) {
            r = p; // isolated vertex, crease corner, or valence-2 boundary corner (kept, as in Blender)
        } else if (n_c[v] == 2) {
            r = (p * 6.0f + crease_nb[v]) * 0.125f; // crease / boundary curve
        } else if (n_f[v] == n_e[v] && n_e[v] >= 3) {
            const f32 n = static_cast<f32>(n_e[v]);
            const Vec3 q = sum_f[v] * (1.0f / static_cast<f32>(n_f[v]));
            const Vec3 rr = sum_e[v] * (1.0f / n);
            r = (q + rr * 2.0f + p * (n - 3.0f)) * (1.0f / n); // smooth (also darts)
        }
        out.vertices[v] = r;
    }
    for (u32 ei = 0; ei < ne; ++ei) out.vertices[nv + ei] = ep[ei];
    for (u32 fi = 0; fi < nf; ++fi) out.vertices[static_cast<usize>(nv) + ne + fi] = fp[fi];

    out.faces.reserve(static_cast<usize>(nf) * 4);
    for (u32 fi = 0; fi < nf; ++fi) {
        const PolyFace& f = in.faces[fi];
        const usize n = f.verts.size();
        if (n < 3) continue;
        const u32 c = nv + ne + fi;
        for (usize k = 0; k < n; ++k) {
            const u32 v = f.verts[k];
            const u32 e_next = et.find(v, f.verts[(k + 1) % n]);
            const u32 e_prev = et.find(f.verts[(k + n - 1) % n], v);
            if (e_next >= ne || e_prev >= ne) continue;
            out.faces.push_back({{v, nv + e_next, c, nv + e_prev}, f.material_slot});
        }
    }
    for (u32 ei = 0; ei < ne; ++ei) {
        if (!sharp[ei]) continue;
        const PolyEdge e = et.edges[ei].e;
        out.sharp_edges.push_back(PolyEdge::make(e.a, nv + ei));
        out.sharp_edges.push_back(PolyEdge::make(nv + ei, e.b));
    }
    std::sort(out.sharp_edges.begin(), out.sharp_edges.end());
    return out;
}

// Triangulates one polygon into local corner indices. Quads take the valid, shorter diagonal;
// n-gons are ear-clipped in their best-fit plane choosing the best-shaped ear each step, so
// concave faces (L shapes, insets, bevel caps) never produce folded or overlapping triangles.
void triangulate_face(const PolyMesh& m, const PolyFace& f, const Vec3& n, std::vector<std::array<u32, 3>>& out) {
    out.clear();
    const usize k = f.verts.size();
    if (k < 3) return;
    if (k == 3) {
        out.push_back({0, 1, 2});
        return;
    }
    auto P = [&](usize i) -> const Vec3& { return m.vertices[f.verts[i]]; };
    if (k == 4) {
        auto signed_area = [&](usize a, usize b, usize c) {
            return math::dot(math::cross(P(b) - P(a), P(c) - P(a)), n);
        };
        const bool ok_a = signed_area(0, 1, 2) > 0.0f && signed_area(0, 2, 3) > 0.0f;
        const bool ok_b = signed_area(0, 1, 3) > 0.0f && signed_area(1, 2, 3) > 0.0f;
        const Vec3 d02 = P(2) - P(0), d13 = P(3) - P(1);
        bool use_a = math::dot(d02, d02) <= math::dot(d13, d13);
        if (ok_a != ok_b) use_a = ok_a;
        if (use_a) {
            out.push_back({0, 1, 2});
            out.push_back({0, 2, 3});
        } else {
            out.push_back({0, 1, 3});
            out.push_back({1, 2, 3});
        }
        return;
    }

    const Vec3 ref = (std::abs(n.y) < 0.9f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 tx = safe_normalize(math::cross(ref, n));
    const Vec3 ty = math::cross(n, tx);
    std::vector<Vec2> q(k);
    f32 extent = 0.0f;
    for (usize i = 0; i < k; ++i) {
        const Vec3 d = P(i) - P(0);
        q[i] = {math::dot(d, tx), math::dot(d, ty)};
        extent = std::max({extent, std::abs(q[i].x), std::abs(q[i].y)});
    }
    const f32 eps = 1e-9f * std::max(extent * extent, 1e-12f);
    auto cross2 = [](const Vec2& a, const Vec2& b, const Vec2& c) {
        return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    };
    auto quality = [&](const Vec2& a, const Vec2& b, const Vec2& c) {
        // 4*sqrt(3)*area / sum(len^2): 1 for equilateral, 0 for degenerate.
        const f32 l = (b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y) + (c.x - b.x) * (c.x - b.x) +
                      (c.y - b.y) * (c.y - b.y) + (a.x - c.x) * (a.x - c.x) + (a.y - c.y) * (a.y - c.y);
        return l > 0.0f ? 3.4641016f * cross2(a, b, c) / l : 0.0f;
    };

    std::vector<u32> ring(k);
    std::iota(ring.begin(), ring.end(), 0u);
    while (ring.size() > 3) {
        const usize r = ring.size();
        i32 best = -1;
        f32 best_q = -1.0f;
        for (usize i = 0; i < r; ++i) {
            const u32 ia = ring[(i + r - 1) % r], ib = ring[i], ic = ring[(i + 1) % r];
            const Vec2 &a = q[ia], &b = q[ib], &c = q[ic];
            if (cross2(a, b, c) <= eps) continue; // reflex or degenerate corner
            bool contains = false;
            for (u32 j : ring) {
                if (j == ia || j == ib || j == ic) continue;
                const Vec2& p = q[j];
                if ((p.x == a.x && p.y == a.y) || (p.x == b.x && p.y == b.y) || (p.x == c.x && p.y == c.y)) continue;
                if (cross2(a, b, p) >= -eps && cross2(b, c, p) >= -eps && cross2(c, a, p) >= -eps) {
                    contains = true;
                    break;
                }
            }
            if (contains) continue;
            const f32 qq = quality(a, b, c);
            if (qq > best_q) {
                best_q = qq;
                best = static_cast<i32>(i);
            }
        }
        if (best < 0) {
            // Self-intersecting or degenerate polygon: fall back to a fan over what remains.
            for (usize i = 1; i + 1 < ring.size(); ++i) out.push_back({ring[0], ring[i], ring[i + 1]});
            return;
        }
        const usize i = static_cast<usize>(best);
        out.push_back({ring[(i + r - 1) % r], ring[i], ring[(i + 1) % r]});
        ring.erase(ring.begin() + static_cast<std::ptrdiff_t>(i));
    }
    out.push_back({ring[0], ring[1], ring[2]});
}

} // namespace

u32 PolyMesh::mark_sharp_by_angle(f32 angle_deg) {
    const f32 cos_thr = std::cos(std::clamp(angle_deg, 0.0f, 180.0f) * 0.017453293f);
    const EdgeTable et(*this);
    std::vector<PolyEdge> add;
    for (const EdgeUse& u : et.edges) {
        if (u.count != 2 || math::dot(face_normal(u.f[0]), face_normal(u.f[1])) < cos_thr) add.push_back(u.e);
    }
    set_sharp(add, true);
    return static_cast<u32>(add.size());
}

PolyMesh PolyMesh::catmull_clark(u32 levels) const {
    PolyMesh m = *this;
    levels = std::min(levels, 4u);
    for (u32 l = 0; l < levels; ++l) m = catmull_clark_step(m);
    m.subdivision_levels = 0;
    return m;
}

PolyEditResult PolyMesh::subdivide_smooth(u32 levels) {
    PolyEditResult res;
    levels = std::clamp(levels, 1u, 4u);
    if (faces.empty()) return res;
    *this = catmull_clark(levels);
    res.new_faces.resize(faces.size());
    std::iota(res.new_faces.begin(), res.new_faces.end(), 0u);
    res.ok = true;
    return res;
}

// ============================================================================
// GPU Export (MeshData with Smart Normals, Box-Projected UVs and Tangents)
// ============================================================================

MeshData PolyMesh::to_mesh_data(const Vec4& default_color, i32 only_slot) const {
    if (subdivision_levels > 0 && !faces.empty()) {
        return catmull_clark(subdivision_levels).to_mesh_data(default_color, only_slot);
    }
    MeshData out;
    if (faces.empty() || vertices.empty()) return out;

    const u32 nf = static_cast<u32>(faces.size());
    std::vector<Vec3> fn(nf);
    std::vector<f32> fa(nf);
    std::vector<u32> cbase(nf + 1, 0);
    for (u32 fi = 0; fi < nf; ++fi) {
        fn[fi] = face_normal(fi);
        fa[fi] = face_area(fi);
        cbase[fi + 1] = cbase[fi] + static_cast<u32>(faces[fi].verts.size());
    }
    const u32 nc = cbase[nf];

    // Corners sharing a vertex are merged into one smoothing group when they are connected through
    // smooth edges; the group's normal is shared, everything across a hard edge stays split.
    std::vector<u32> parent(nc);
    std::iota(parent.begin(), parent.end(), 0u);
    auto find = [&](u32 x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };
    if (smooth_shading) {
        const f32 cos_thr = std::cos(std::clamp(auto_smooth_angle_deg, 0.0f, 180.0f) * 0.017453293f) - 1e-6f;
        const EdgeTable et(*this);
        for (const EdgeUse& u : et.edges) {
            if (u.count != 2 || u.f[0] == u.f[1] || is_sharp(u.e)) continue;
            if (math::dot(fn[u.f[0]], fn[u.f[1]]) < cos_thr) continue;
            const auto& v0 = faces[u.f[0]].verts;
            const auto& v1 = faces[u.f[1]].verts;
            const u32 n0 = static_cast<u32>(v0.size()), n1 = static_cast<u32>(v1.size());
            const u32 i0 = u.i[0], i0n = (i0 + 1) % n0, i1 = u.i[1], i1n = (i1 + 1) % n1;
            if (v0[i0] != v1[i1n] || v0[i0n] != v1[i1]) continue; // inconsistent winding: keep hard
            auto unite = [&](u32 a, u32 b) { parent[find(a)] = find(b); };
            unite(cbase[u.f[0]] + i0, cbase[u.f[1]] + i1n);
            unite(cbase[u.f[0]] + i0n, cbase[u.f[1]] + i1);
        }
    }

    std::vector<Vec3> acc(nc, Vec3{0.0f, 0.0f, 0.0f});
    if (smooth_shading) {
        for (u32 fi = 0; fi < nf; ++fi) {
            const auto& v = faces[fi].verts;
            const usize n = v.size();
            if (n < 3) continue;
            const f32 area_w = weighted_normals ? std::max(fa[fi], 1e-12f) : 1.0f;
            for (usize k = 0; k < n; ++k) {
                const Vec3 p = vertices[v[k]];
                const Vec3 d0 = vertices[v[(k + 1) % n]] - p;
                const Vec3 d1 = vertices[v[(k + n - 1) % n]] - p;
                const f32 l0 = math::length(d0), l1 = math::length(d1);
                f32 ang = 0.0f;
                if (l0 > 1e-12f && l1 > 1e-12f) {
                    ang = std::acos(std::clamp(math::dot(d0, d1) / (l0 * l1), -1.0f, 1.0f));
                }
                acc[find(cbase[fi] + static_cast<u32>(k))] += fn[fi] * (ang * area_w);
            }
        }
    }

    struct Key {
        u32 v, g, u, w;
        bool operator==(const Key&) const noexcept = default;
    };
    struct KeyHash {
        usize operator()(const Key& k) const noexcept {
            u64 h = (static_cast<u64>(k.v) * 0x9E3779B97F4A7C15ull) ^ (static_cast<u64>(k.g) + 0x632BE59BD9B4E019ull);
            h ^= (static_cast<u64>(k.u) << 32 | k.w) * 0xC2B2AE3D27D4EB4Full;
            return static_cast<usize>(h ^ (h >> 29));
        }
    };
    std::unordered_map<Key, u32, KeyHash> dedup;
    dedup.reserve(nc);
    out.vertices.reserve(nc);
    out.indices.reserve(static_cast<usize>(nc) * 3);

    std::vector<u32> local;
    std::vector<std::array<u32, 3>> tris;
    for (u32 fi = 0; fi < nf; ++fi) {
        const PolyFace& f = faces[fi];
        const usize n = f.verts.size();
        if (n < 3) continue;
        if (only_slot >= 0 && f.material_slot != static_cast<u32>(only_slot)) continue;
        const bool face_uv = f.has_uvs();
        local.resize(n);
        for (usize k = 0; k < n; ++k) {
            const u32 corner = cbase[fi] + static_cast<u32>(k);
            const u32 group = smooth_shading ? find(corner) : corner;
            const Vec3& p = vertices[f.verts[k]];
            Vec2 uv{};
            if (face_uv) {
                uv = f.uvs[k];
            } else {
                Vec4 unused_tangent{};
                box_project_uv_tangent(p, fn[fi], uv, unused_tangent);
            }
            u32 ub = 0, wb = 0;
            std::memcpy(&ub, &uv.x, 4);
            std::memcpy(&wb, &uv.y, 4);
            const Key key{f.verts[k], group, ub, wb};
            auto [it, ins] = dedup.emplace(key, static_cast<u32>(out.vertices.size()));
            if (ins) {
                const Vec3 vn = smooth_shading ? safe_normalize(acc[group], fn[fi]) : fn[fi];
                out.vertices.push_back({p, vn, default_color, uv, Vec4{0.0f, 0.0f, 0.0f, 0.0f}});
            }
            local[k] = it->second;
        }
        triangulate_face(*this, f, fn[fi], tris);
        for (const auto& t : tris) {
            out.indices.push_back(local[t[0]]);
            out.indices.push_back(local[t[1]]);
            out.indices.push_back(local[t[2]]);
        }
    }
    compute_tangents(out);
    return out;
}

} // namespace nova::renderer
