#include "nova/renderer/mesh.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace nova::renderer {

using math::Vec3;

MeshData make_cube(f32 size) {
    const f32 h = size * 0.5f;
    struct Face {
        Vec3 normal, u, v; // u x v == normal, so (0,1,2),(0,2,3) is CCW from outside
    };
    const Face faces[6] = {
        {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}},  {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
        {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}},  {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},
        {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},   {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}},
    };
    MeshData mesh;
    mesh.vertices.reserve(24);
    mesh.indices.reserve(36);
    for (const Face& f : faces) {
        const u32 base = static_cast<u32>(mesh.vertices.size());
        const Vec3 c = f.normal * h;
        // v = 0 at the top of the image, so +f.v maps to decreasing v (bitangent = cross(N, u) = +f.v).
        const math::Vec4 t{f.u.x, f.u.y, f.u.z, 1.0f};
        const math::Vec4 white{1.0f, 1.0f, 1.0f, 0.0f};
        mesh.vertices.push_back({c - f.u * h - f.v * h, f.normal, white, {0.0f, 1.0f}, t});
        mesh.vertices.push_back({c + f.u * h - f.v * h, f.normal, white, {1.0f, 1.0f}, t});
        mesh.vertices.push_back({c + f.u * h + f.v * h, f.normal, white, {1.0f, 0.0f}, t});
        mesh.vertices.push_back({c - f.u * h + f.v * h, f.normal, white, {0.0f, 0.0f}, t});
        for (u32 i : {0u, 1u, 2u, 0u, 2u, 3u}) {
            mesh.indices.push_back(base + i);
        }
    }
    return mesh;
}

MeshData make_plane(f32 size) {
    const f32 h = size * 0.5f;
    const Vec3 n{0, 1, 0};
    MeshData mesh;
    const math::Vec4 w{1.0f, 1.0f, 1.0f, 0.0f};
    const math::Vec4 t{1.0f, 0.0f, 0.0f, 1.0f};
    mesh.vertices = {{{-h, 0, h}, n, w, {0, 1}, t}, {{h, 0, h}, n, w, {1, 1}, t},
                     {{h, 0, -h}, n, w, {1, 0}, t}, {{-h, 0, -h}, n, w, {0, 0}, t}};
    mesh.indices = {0, 1, 2, 0, 2, 3};
    return mesh;
}

MeshData make_icosphere(u32 subdivisions) {
    const f32 t = (1.0f + std::sqrt(5.0f)) * 0.5f;
    std::vector<Vec3> pos = {{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t},
                             {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
    std::vector<u32> idx = {0, 11, 5, 0, 5,  1,  0,  1,  7,  0,  7, 10, 0, 10, 11, 1, 5, 9, 5, 11,
                            4, 11, 10, 2, 10, 7,  6,  7,  1,  8,  3, 9,  4,  3,  4, 2, 3, 2, 6,  3,
                            6, 8,  3,  8, 9,  4,  9,  5,  2,  4, 11, 6,  2,  10, 8, 6, 7, 9, 8, 1};
    for (Vec3& p : pos) {
        p = normalize(p);
    }
    for (u32 s = 0; s < std::min(subdivisions, 4u); ++s) {
        std::map<std::pair<u32, u32>, u32> midpoints;
        auto midpoint = [&](u32 a, u32 b) {
            const auto key = std::minmax(a, b);
            if (const auto it = midpoints.find(key); it != midpoints.end()) {
                return it->second;
            }
            pos.push_back(normalize((pos[a] + pos[b]) * 0.5f));
            const u32 id = static_cast<u32>(pos.size() - 1);
            midpoints.emplace(key, id);
            return id;
        };
        std::vector<u32> next;
        next.reserve(idx.size() * 4);
        for (usize i = 0; i < idx.size(); i += 3) {
            const u32 a = idx[i], b = idx[i + 1], c = idx[i + 2];
            const u32 ab = midpoint(a, b), bc = midpoint(b, c), ca = midpoint(c, a);
            next.insert(next.end(), {a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca});
        }
        idx = std::move(next);
    }
    MeshData mesh;
    mesh.vertices.reserve(pos.size());
    for (const Vec3& p : pos) {
        mesh.vertices.push_back({p, p, {1.0f, 1.0f, 1.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}});
    }
    mesh.indices = std::move(idx);
    return mesh;
}

MeshData make_cylinder(u32 segments, f32 radius_bottom, f32 radius_top, f32 height) {
    segments = std::max(segments, 3u);
    MeshData mesh;
    // Side normal tilts with the cone slope.
    const f32 slope = (radius_bottom - radius_top) / height;
    for (u32 i = 0; i <= segments; ++i) {
        const f32 a = 2.0f * math::kPi * static_cast<f32>(i) / static_cast<f32>(segments);
        const f32 c = std::cos(a), s = std::sin(a);
        const Vec3 n = normalize(Vec3{c, slope, -s});
        const f32 u = static_cast<f32>(i) / static_cast<f32>(segments);
        const math::Vec4 w{1.0f, 1.0f, 1.0f, 0.0f};
        const math::Vec4 t{-s, 0.0f, -c, 1.0f}; // dP/du; recomputed below
        mesh.vertices.push_back({{c * radius_bottom, 0, -s * radius_bottom}, n, w, {u, 1.0f}, t});
        mesh.vertices.push_back({{c * radius_top, height, -s * radius_top}, n, w, {u, 0.0f}, t});
    }
    for (u32 i = 0; i < segments; ++i) {
        const u32 b0 = i * 2, t0 = b0 + 1, b1 = b0 + 2, t1 = b0 + 3;
        mesh.indices.insert(mesh.indices.end(), {b0, b1, t1, b0, t1, t0});
    }
    for (int cap = 0; cap < 2; ++cap) {
        const f32 y = cap ? height : 0.0f;
        const f32 r = cap ? radius_top : radius_bottom;
        const Vec3 n{0, cap ? 1.0f : -1.0f, 0};
        const u32 centre = static_cast<u32>(mesh.vertices.size());
        const math::Vec4 w{1.0f, 1.0f, 1.0f, 0.0f};
        const math::Vec4 t{0.0f, 0.0f, 0.0f, 0.0f};
        mesh.vertices.push_back({{0, y, 0}, n, w, {0.5f, 0.5f}, t});
        for (u32 i = 0; i <= segments; ++i) {
            const f32 a = 2.0f * math::kPi * static_cast<f32>(i) / static_cast<f32>(segments);
            // Planar cap UVs (top seen from above: +x right, -z up in the image).
            mesh.vertices.push_back({{std::cos(a) * r, y, -std::sin(a) * r}, n, w,
                                     {0.5f + 0.5f * std::cos(a), 0.5f + (cap ? 0.5f : -0.5f) * std::sin(a)}, t});
        }
        for (u32 i = 0; i < segments; ++i) {
            const u32 a = centre + 1 + i, b = a + 1;
            if (cap) {
                mesh.indices.insert(mesh.indices.end(), {centre, a, b});
            } else {
                mesh.indices.insert(mesh.indices.end(), {centre, b, a});
            }
        }
    }
    compute_tangents(mesh);
    return mesh;
}

void compute_tangents(MeshData& mesh) {
    const usize n = mesh.vertices.size();
    std::vector<Vec3> tan(n, Vec3{0.0f, 0.0f, 0.0f});
    std::vector<Vec3> bit(n, Vec3{0.0f, 0.0f, 0.0f});
    for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const u32 id[3] = {mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2]};
        if (id[0] >= n || id[1] >= n || id[2] >= n) continue;
        const Vertex& a = mesh.vertices[id[0]];
        const Vertex& b = mesh.vertices[id[1]];
        const Vertex& c = mesh.vertices[id[2]];
        const Vec3 e1 = b.position - a.position;
        const Vec3 e2 = c.position - a.position;
        const f32 du1 = b.uv.x - a.uv.x, dv1 = b.uv.y - a.uv.y;
        const f32 du2 = c.uv.x - a.uv.x, dv2 = c.uv.y - a.uv.y;
        const f32 det = du1 * dv2 - du2 * dv1;
        if (std::abs(det) < 1e-12f) continue;
        const f32 r = 1.0f / det;
        Vec3 t = (e1 * dv2 - e2 * dv1) * r; // dP/du
        Vec3 s = (e2 * du1 - e1 * du2) * r; // dP/dv
        // Unit directions weighted by corner angle: independent of UV scale and tessellation.
        const f32 tl = math::length(t), sl = math::length(s);
        if (tl < 1e-20f || sl < 1e-20f) continue;
        t = t * (1.0f / tl);
        s = s * (1.0f / sl);
        const Vec3 p[3] = {a.position, b.position, c.position};
        for (int k = 0; k < 3; ++k) {
            const Vec3 d0 = p[(k + 1) % 3] - p[k];
            const Vec3 d1 = p[(k + 2) % 3] - p[k];
            const f32 l0 = math::length(d0), l1 = math::length(d1);
            if (l0 < 1e-12f || l1 < 1e-12f) continue;
            const f32 ang = std::acos(std::clamp(math::dot(d0, d1) / (l0 * l1), -1.0f, 1.0f));
            tan[id[k]] += t * ang;
            bit[id[k]] += s * ang;
        }
    }
    for (usize i = 0; i < n; ++i) {
        Vertex& v = mesh.vertices[i];
        const f32 nl = math::length(v.normal);
        const Vec3 nm = nl > 1e-12f ? v.normal * (1.0f / nl) : Vec3{0.0f, 1.0f, 0.0f};
        Vec3 t = tan[i] - nm * math::dot(nm, tan[i]);
        f32 tl = math::length(t);
        f32 w = 1.0f;
        if (tl > 1e-8f) {
            t = t * (1.0f / tl);
            // Shader bitangent cross(N, T) * w must point along -dP/dv (v = 0 at the image top).
            w = math::dot(math::cross(nm, t), bit[i]) > 0.0f ? -1.0f : 1.0f;
        } else {
            const Vec3 axis = std::abs(nm.x) < 0.9f ? Vec3{1.0f, 0.0f, 0.0f} : Vec3{0.0f, 1.0f, 0.0f};
            t = math::normalize(axis - nm * math::dot(nm, axis));
        }
        v.tangent = {t.x, t.y, t.z, w};
    }
}

void append(MeshData& dst, const MeshData& src, const math::Mat4& transform) {
    const u32 base = static_cast<u32>(dst.vertices.size());
    const Vec3 c0{transform.m[0][0], transform.m[0][1], transform.m[0][2]};
    const Vec3 c1{transform.m[1][0], transform.m[1][1], transform.m[1][2]};
    const Vec3 c2{transform.m[2][0], transform.m[2][1], transform.m[2][2]};
    const bool mirrored = math::dot(math::cross(c0, c1), c2) < 0.0f;
    // transform_normal uses the cofactor matrix (det * inverse-transpose): negate when det < 0.
    const f32 nsign = mirrored ? -1.0f : 1.0f;
    dst.vertices.reserve(dst.vertices.size() + src.vertices.size());
    for (const Vertex& v : src.vertices) {
        Vertex o = v;
        o.position = math::transform_point(transform, v.position);
        o.normal = math::transform_normal(transform, v.normal) * nsign;
        const Vec3 t{v.tangent.x, v.tangent.y, v.tangent.z};
        if (math::dot(t, t) > 1e-12f) {
            const Vec3 tt = math::normalize(c0 * t.x + c1 * t.y + c2 * t.z);
            o.tangent = {tt.x, tt.y, tt.z, mirrored ? -v.tangent.w : v.tangent.w};
        }
        dst.vertices.push_back(o);
    }
    dst.indices.reserve(dst.indices.size() + src.indices.size());
    for (usize i = 0; i + 2 < src.indices.size(); i += 3) {
        // A mirroring transform flips orientation; swap to stay CCW from outside.
        dst.indices.push_back(base + src.indices[i]);
        dst.indices.push_back(base + src.indices[mirrored ? i + 2 : i + 1]);
        dst.indices.push_back(base + src.indices[mirrored ? i + 1 : i + 2]);
    }
}

void append(MeshData& dst, const MeshData& src, const math::Mat4& transform, const math::Vec4& color) {
    const usize first = dst.vertices.size();
    append(dst, src, transform);
    for (usize i = first; i < dst.vertices.size(); ++i) {
        dst.vertices[i].color = color;
    }
}

} // namespace nova::renderer
