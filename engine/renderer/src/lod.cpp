#include "nova/renderer/lod.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <unordered_map>

namespace nova::renderer {
namespace {

using math::Vec2;
using math::Vec3;
using math::Vec4;

// Symmetric 4x4 Garland-Heckbert plane quadric Q = sum(w * p * p^T), p = (nx, ny, nz, d).
struct SymQuadric {
    f64 a00 = 0, a01 = 0, a02 = 0, a03 = 0;
    f64 a11 = 0, a12 = 0, a13 = 0;
    f64 a22 = 0, a23 = 0;
    f64 a33 = 0;

    void add_plane(f64 nx, f64 ny, f64 nz, f64 d, f64 w) noexcept {
        const f64 wnx = w * nx, wny = w * ny, wnz = w * nz, wd = w * d;
        a00 += wnx * nx;
        a01 += wnx * ny;
        a02 += wnx * nz;
        a03 += wnx * d;
        a11 += wny * ny;
        a12 += wny * nz;
        a13 += wny * d;
        a22 += wnz * nz;
        a23 += wnz * d;
        a33 += wd * d;
    }

    // Solves (A + reg*I) * x = -b + reg*fallback so flat/edge cells stay well-conditioned
    // and sharp 3-plane corners land exactly on the intersection of the walls/roof.
    [[nodiscard]] Vec3 solve_optimal(const Vec3& fallback, const Vec3& bmin, const Vec3& bmax) const noexcept {
        const f64 trace = a00 + a11 + a22;
        if (trace <= 1e-12) {
            return fallback;
        }
        const f64 reg = std::max(trace * 1e-3, 1e-9);
        const f64 m00 = a00 + reg, m01 = a01, m02 = a02;
        const f64 m11 = a11 + reg, m12 = a12;
        const f64 m22 = a22 + reg;
        const f64 r0 = -a03 + reg * fallback.x;
        const f64 r1 = -a13 + reg * fallback.y;
        const f64 r2 = -a23 + reg * fallback.z;

        const f64 c00 = m11 * m22 - m12 * m12;
        const f64 c01 = -(m01 * m22 - m12 * m02);
        const f64 c02 = m01 * m12 - m11 * m02;
        const f64 det = m00 * c00 + m01 * c01 + m02 * c02;
        if (std::fabs(det) <= 1e-18) {
            return fallback;
        }
        const f64 c11 = m00 * m22 - m02 * m02;
        const f64 c12 = -(m00 * m12 - m01 * m02);
        const f64 c22 = m00 * m11 - m01 * m01;
        const f64 inv = 1.0 / det;
        const f32 x = static_cast<f32>((c00 * r0 + c01 * r1 + c02 * r2) * inv);
        const f32 y = static_cast<f32>((c01 * r0 + c11 * r1 + c12 * r2) * inv);
        const f32 z = static_cast<f32>((c02 * r0 + c12 * r1 + c22 * r2) * inv);
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
            return fallback;
        }
        const Vec3 pad{(bmax.x - bmin.x) * 0.25f + 1e-4f,
                       (bmax.y - bmin.y) * 0.25f + 1e-4f,
                       (bmax.z - bmin.z) * 0.25f + 1e-4f};
        return {
            std::clamp(x, bmin.x - pad.x, bmax.x + pad.x),
            std::clamp(y, bmin.y - pad.y, bmax.y + pad.y),
            std::clamp(z, bmin.z - pad.z, bmax.z + pad.z),
        };
    }
};

u32 normal_bucket(const Vec3& n) noexcept {
    const f32 ax = std::fabs(n.x);
    const f32 ay = std::fabs(n.y);
    const f32 az = std::fabs(n.z);
    if (ax >= ay && ax >= az) return n.x >= 0.0f ? 0u : 1u;
    if (ay >= ax && ay >= az) return n.y >= 0.0f ? 2u : 3u;
    return n.z >= 0.0f ? 4u : 5u;
}

struct ClusterCell {
    SymQuadric q;
    Vec3 pos_sum{0.0f, 0.0f, 0.0f};
    Vec3 nrm_sum{0.0f, 0.0f, 0.0f};
    Vec4 col_sum{0.0f, 0.0f, 0.0f, 0.0f};
    Vec2 uv_sum{0.0f, 0.0f};
    Vec3 tan_sum{0.0f, 0.0f, 0.0f};
    f32 tan_w_sum = 0.0f;
    Vec3 bmin{1e30f, 1e30f, 1e30f};
    Vec3 bmax{-1e30f, -1e30f, -1e30f};
    u32 count = 0;
    u32 out_index = 0;
};

u64 pack_cell_key(u32 qx, u32 qy, u32 qz, u32 nbucket) noexcept {
    return (static_cast<u64>(qx & 0xFFFFFu)) |
           (static_cast<u64>(qy & 0xFFFFFu) << 20u) |
           (static_cast<u64>(qz & 0xFFFFFu) << 40u) |
           (static_cast<u64>(nbucket & 0x7u) << 60u);
}

MeshLod simplify_cluster(const MeshData& src, const Vec3& bmin, const Vec3& bsize, f32 cell_size,
                         bool preserve_normals) {
    MeshLod result;
    if (src.vertices.empty() || src.indices.size() < 3 || cell_size <= 1e-6f) {
        return result;
    }
    const f32 inv_cell = 1.0f / cell_size;
    const usize vcount = src.vertices.size();
    const usize tcount = src.indices.size() / 3;

    // Map each source vertex to its spatial (+ optional normal-axis) cell.
    std::unordered_map<u64, u32> key_to_cell;
    key_to_cell.reserve(std::min<usize>(vcount, 65536));
    std::vector<ClusterCell> cells;
    cells.reserve(std::min<usize>(vcount / 2 + 64, 65536));
    std::vector<u32> vert_to_cell(vcount);

    for (usize i = 0; i < vcount; ++i) {
        const Vertex& v = src.vertices[i];
        const u32 qx = static_cast<u32>(std::clamp((v.position.x - bmin.x) * inv_cell, 0.0f, 1048575.0f));
        const u32 qy = static_cast<u32>(std::clamp((v.position.y - bmin.y) * inv_cell, 0.0f, 1048575.0f));
        const u32 qz = static_cast<u32>(std::clamp((v.position.z - bmin.z) * inv_cell, 0.0f, 1048575.0f));
        const u32 nb = preserve_normals ? normal_bucket(v.normal) : 0u;
        const u64 key = pack_cell_key(qx, qy, qz, nb);

        auto [it, inserted] = key_to_cell.emplace(key, static_cast<u32>(cells.size()));
        if (inserted) {
            cells.emplace_back();
        }
        const u32 cid = it->second;
        vert_to_cell[i] = cid;

        ClusterCell& c = cells[cid];
        c.pos_sum = c.pos_sum + v.position;
        c.nrm_sum = c.nrm_sum + v.normal;
        c.col_sum = {c.col_sum.x + v.color.x, c.col_sum.y + v.color.y,
                     c.col_sum.z + v.color.z, c.col_sum.w + v.color.w};
        c.uv_sum = {c.uv_sum.x + v.uv.x, c.uv_sum.y + v.uv.y};
        c.tan_sum = c.tan_sum + Vec3{v.tangent.x, v.tangent.y, v.tangent.z};
        c.tan_w_sum += v.tangent.w;
        c.bmin = {std::min(c.bmin.x, v.position.x), std::min(c.bmin.y, v.position.y), std::min(c.bmin.z, v.position.z)};
        c.bmax = {std::max(c.bmax.x, v.position.x), std::max(c.bmax.y, v.position.y), std::max(c.bmax.z, v.position.z)};
        ++c.count;
    }

    // Accumulate area-weighted triangle plane quadrics into each surviving vertex's cell,
    // and collect surviving non-degenerate triangles.
    std::vector<u32> out_indices;
    out_indices.reserve(src.indices.size() / 2);
    std::vector<u8> cell_used(cells.size(), 0);

    for (usize t = 0; t < tcount; ++t) {
        const u32 i0 = src.indices[t * 3 + 0];
        const u32 i1 = src.indices[t * 3 + 1];
        const u32 i2 = src.indices[t * 3 + 2];
        if (i0 >= vcount || i1 >= vcount || i2 >= vcount) continue;

        const Vec3& p0 = src.vertices[i0].position;
        const Vec3& p1 = src.vertices[i1].position;
        const Vec3& p2 = src.vertices[i2].position;
        const Vec3 e1 = p1 - p0;
        const Vec3 e2 = p2 - p0;
        const Vec3 cr = math::cross(e1, e2);
        const f64 twice_area = std::sqrt(static_cast<f64>(math::dot(cr, cr)));

        const u32 c0 = vert_to_cell[i0];
        const u32 c1 = vert_to_cell[i1];
        const u32 c2 = vert_to_cell[i2];

        if (twice_area > 1e-12) {
            const f64 inv_len = 1.0 / twice_area;
            const f64 nx = cr.x * inv_len;
            const f64 ny = cr.y * inv_len;
            const f64 nz = cr.z * inv_len;
            const f64 d = -(nx * p0.x + ny * p0.y + nz * p0.z);
            const f64 weight = twice_area * 0.5;
            cells[c0].q.add_plane(nx, ny, nz, d, weight);
            if (c1 != c0) cells[c1].q.add_plane(nx, ny, nz, d, weight);
            if (c2 != c0 && c2 != c1) cells[c2].q.add_plane(nx, ny, nz, d, weight);
        }

        if (c0 != c1 && c1 != c2 && c2 != c0) {
            out_indices.push_back(c0);
            out_indices.push_back(c1);
            out_indices.push_back(c2);
            cell_used[c0] = 1;
            cell_used[c1] = 1;
            cell_used[c2] = 1;
        }
    }

    if (out_indices.size() < 12) {
        return result;
    }

    // Compact used cells into final vertex buffer and solve QEM optimal representative positions.
    std::vector<Vertex> out_verts;
    out_verts.reserve(cells.size());
    for (usize cid = 0; cid < cells.size(); ++cid) {
        if (!cell_used[cid]) continue;
        ClusterCell& c = cells[cid];
        c.out_index = static_cast<u32>(out_verts.size());
        const f32 inv_n = 1.0f / static_cast<f32>(std::max(1u, c.count));
        const Vec3 avg_pos = c.pos_sum * inv_n;

        Vertex v{};
        v.position = c.q.solve_optimal(avg_pos, c.bmin, c.bmax);
        const f32 nlen = math::length(c.nrm_sum);
        v.normal = nlen > 1e-8f ? (c.nrm_sum * (1.0f / nlen)) : Vec3{0.0f, 1.0f, 0.0f};
        v.color = {c.col_sum.x * inv_n, c.col_sum.y * inv_n, c.col_sum.z * inv_n, c.col_sum.w * inv_n};
        v.uv = {c.uv_sum.x * inv_n, c.uv_sum.y * inv_n};
        const f32 tlen = math::length(c.tan_sum);
        if (tlen > 1e-8f) {
            const Vec3 tn = c.tan_sum * (1.0f / tlen);
            v.tangent = {tn.x, tn.y, tn.z, c.tan_w_sum < 0.0f ? -1.0f : 1.0f};
        } else {
            v.tangent = {1.0f, 0.0f, 0.0f, 1.0f};
        }
        out_verts.push_back(v);
    }

    for (u32& idx : out_indices) {
        idx = cells[idx].out_index;
    }

    // Compute RMS vertex displacement as calibrated geometric error (floored by 0.45 * cell_size).
    f64 sq_err_sum = 0.0;
    usize used_verts = 0;
    for (usize i = 0; i < vcount; ++i) {
        const u32 cid = vert_to_cell[i];
        if (!cell_used[cid]) continue;
        const Vec3 d = src.vertices[i].position - out_verts[cells[cid].out_index].position;
        sq_err_sum += static_cast<f64>(math::dot(d, d));
        ++used_verts;
    }
    const f32 rms_err = used_verts > 0 ? static_cast<f32>(std::sqrt(sq_err_sum / static_cast<f64>(used_verts))) : 0.0f;
    const f32 max_extent = std::max({bsize.x, bsize.y, bsize.z, 1e-4f});
    result.geometric_error = std::clamp(std::max(rms_err * 1.4f, cell_size * 0.48f), 1e-4f, max_extent);
    result.mesh.vertices = std::move(out_verts);
    result.mesh.indices = std::move(out_indices);
    return result;
}

} // namespace

BoundingSphere compute_bounding_sphere(const MeshData& mesh) noexcept {
    BoundingSphere s;
    if (mesh.vertices.empty()) {
        return s;
    }
    Vec3 mn = mesh.vertices[0].position;
    Vec3 mx = mn;
    for (const Vertex& v : mesh.vertices) {
        mn = {std::min(mn.x, v.position.x), std::min(mn.y, v.position.y), std::min(mn.z, v.position.z)};
        mx = {std::max(mx.x, v.position.x), std::max(mx.y, v.position.y), std::max(mx.z, v.position.z)};
    }
    s.center = (mn + mx) * 0.5f;
    f32 r2 = 0.0f;
    for (const Vertex& v : mesh.vertices) {
        const Vec3 d = v.position - s.center;
        r2 = std::max(r2, math::dot(d, d));
    }
    s.radius = std::sqrt(r2);
    return s;
}

std::vector<MeshLod> generate_mesh_lods(const MeshData& src, u32 min_triangles) {
    std::vector<MeshLod> lods;
    const usize src_tris = src.indices.size() / 3;
    if (src.vertices.empty() || src_tris < min_triangles) {
        return lods;
    }

    Vec3 bmin = src.vertices[0].position;
    Vec3 bmax = bmin;
    for (const Vertex& v : src.vertices) {
        bmin = {std::min(bmin.x, v.position.x), std::min(bmin.y, v.position.y), std::min(bmin.z, v.position.z)};
        bmax = {std::max(bmax.x, v.position.x), std::max(bmax.y, v.position.y), std::max(bmax.z, v.position.z)};
    }
    const Vec3 bsize = bmax - bmin;
    const f32 max_dim = std::max({bsize.x, bsize.y, bsize.z});
    if (max_dim <= 1e-4f) {
        return lods;
    }

    // Scale base grid resolution smoothly with mesh triangle density so both 1k-tri props
    // and 100k-tri skyscraper clusters achieve strong, visually smooth LOD steps.
    const f32 base_res = std::clamp(std::sqrt(static_cast<f32>(src_tris)) * 0.45f, 18.0f, 96.0f);
    struct Spec {
        f32 grid_res;
        bool preserve_normals;
    };
    const std::array<Spec, 3> specs = {{
        {base_res, true},
        {std::max(8.0f, base_res * 0.40f), true},
        {std::max(4.0f, base_res * 0.16f), false},
    }};

    usize prev_tris = src_tris;
    f32 prev_err = 0.0f;
    for (const Spec& sp : specs) {
        const f32 cell_size = max_dim / sp.grid_res;
        MeshLod cand = simplify_cluster(src, bmin, bsize, cell_size, sp.preserve_normals);
        const usize cand_tris = cand.mesh.indices.size() / 3;
        // Only keep a level if it cuts triangles by at least 22% over the previous level.
        if (cand_tris >= 4 && cand_tris * 100 <= prev_tris * 78) {
            cand.geometric_error = std::max(cand.geometric_error, prev_err * 1.35f + cell_size * 0.1f);
            prev_tris = cand_tris;
            prev_err = cand.geometric_error;
            lods.push_back(std::move(cand));
        }
    }
    return lods;
}

} // namespace nova::renderer
