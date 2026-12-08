#include "nova/renderer/vgeo.hpp"

#include <meshoptimizer.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <format>
#include <fstream>
#include <limits>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace nova::renderer {
namespace {

using math::Mat4;
using math::Vec3;

constexpr usize kMaxVerts = 64;
constexpr usize kMaxTris = 124;
constexpr usize kGroupSize = 4;
constexpr u32 kVGeoMagic = 0x4F454756u; // 'VGEO'
constexpr u32 kVGeoVersion = 7u;        // v7: open-border corner lock + silhouette AABB-shrinkage error floor (zero flat-wall LOD pop-out!)
constexpr u32 kVGeoPageTargetBytes = 64u * 1024u;

// ---- Float32 <-> IEEE-754 Binary16 (Half Float) & Octahedral SNORM8 helpers --------------------

u16 float_to_half(f32 val) noexcept {
    if (!std::isfinite(val)) {
        return 0u;
    }
    const u32 bits = std::bit_cast<u32>(val);
    const u32 sign = (bits >> 16u) & 0x8000u;
    i32 exp = static_cast<i32>((bits >> 23u) & 0xFFu) - 127 + 15;
    u32 mant = bits & 0x007FFFFFu;
    if (exp <= 0) {
        if (exp < -10) {
            return static_cast<u16>(sign);
        }
        mant = (mant | 0x00800000u) >> static_cast<u32>(1 - exp);
        return static_cast<u16>(sign | ((mant + 0x00001000u) >> 13u));
    }
    if (exp >= 31) {
        return static_cast<u16>(sign | 0x7BFFu); // clamp to max finite half (~65504)
    }
    // Round to nearest even
    const u32 rounded = mant + 0x00001000u;
    if (rounded >= 0x00800000u) {
        ++exp;
        if (exp >= 31) {
            return static_cast<u16>(sign | 0x7BFFu);
        }
        return static_cast<u16>(sign | (static_cast<u32>(exp) << 10u));
    }
    return static_cast<u16>(sign | (static_cast<u32>(exp) << 10u) | (rounded >> 13u));
}

f32 half_to_float(u16 h) noexcept {
    const u32 sign = (static_cast<u32>(h) & 0x8000u) << 16u;
    const u32 exp = (static_cast<u32>(h) >> 10u) & 0x1Fu;
    const u32 mant = static_cast<u32>(h) & 0x03FFu;
    if (exp == 0u) {
        if (mant == 0u) {
            return std::bit_cast<f32>(sign);
        }
        // Subnormal half
        f32 v = std::ldexp(static_cast<f32>(mant), -24);
        return (sign != 0u) ? -v : v;
    }
    if (exp == 31u) {
        return 0.0f;
    }
    const u32 fbits = sign | ((exp + 112u) << 23u) | (mant << 13u);
    return std::bit_cast<f32>(fbits);
}

void oct_encode_snorm8(const Vec3& n_in, i8 out[2]) noexcept {
    const f32 len = math::length(n_in);
    const Vec3 n = (len > 1e-8f) ? (n_in * (1.0f / len)) : Vec3{0.0f, 1.0f, 0.0f};
    const f32 l1 = std::fabs(n.x) + std::fabs(n.y) + std::fabs(n.z);
    f32 ox = n.x / std::max(l1, 1e-8f);
    f32 oy = n.y / std::max(l1, 1e-8f);
    if (n.z < 0.0f) {
        const f32 nx = (1.0f - std::fabs(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
        const f32 ny = (1.0f - std::fabs(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
        ox = nx;
        oy = ny;
    }
    out[0] = static_cast<i8>(std::clamp(std::round(ox * 127.0f), -127.0f, 127.0f));
    out[1] = static_cast<i8>(std::clamp(std::round(oy * 127.0f), -127.0f, 127.0f));
}

Vec3 oct_decode_snorm8(const i8 in[2]) noexcept {
    f32 ox = std::clamp(static_cast<f32>(in[0]) / 127.0f, -1.0f, 1.0f);
    f32 oy = std::clamp(static_cast<f32>(in[1]) / 127.0f, -1.0f, 1.0f);
    const f32 oz = 1.0f - std::fabs(ox) - std::fabs(oy);
    if (oz < 0.0f) {
        const f32 nx = (1.0f - std::fabs(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
        const f32 ny = (1.0f - std::fabs(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
        ox = nx;
        oy = ny;
    }
    const Vec3 v{ox, oy, oz};
    const f32 len = math::length(v);
    return (len > 1e-8f) ? (v * (1.0f / len)) : Vec3{0.0f, 1.0f, 0.0f};
}

u16 quantize_u16(f32 val, f32 mn, f32 ext) noexcept {
    if (ext <= 1e-12f) {
        return 0u;
    }
    const f32 t = std::clamp((val - mn) / ext, 0.0f, 1.0f);
    return static_cast<u16>(std::round(t * 65535.0f));
}

u32 pack_cone_s8(const signed char axis[3], signed char cutoff) noexcept {
    return (static_cast<u32>(static_cast<u8>(axis[0]))) |
           (static_cast<u32>(static_cast<u8>(axis[1])) << 8u) |
           (static_cast<u32>(static_cast<u8>(axis[2])) << 16u) |
           (static_cast<u32>(static_cast<u8>(cutoff)) << 24u);
}

struct TempCluster {
    std::vector<u32> idx;               // slice-local vertex indices (3 per triangle)
    std::vector<u32> unique_verts;      // <= 64 unique vertex indices into slice `verts`
    std::vector<u8> local_tris;         // <= 124 * 3 local indices into `unique_verts`
    VGeoSphere cull{};
    VGeoSphere lod_self{};
    VGeoSphere lod_parent{};
    Vec3 cone_apex{0.0f, 0.0f, 0.0f};
    f32 cone_cutoff = 1.0f;
    Vec3 cone_axis{0.0f, 0.0f, 0.0f};
    u32 cone_packed = 0x7F000000u;
    Vec3 quant_min{0.0f, 0.0f, 0.0f};
    Vec3 quant_extent{0.0f, 0.0f, 0.0f};
    f32 self_error = 0.0f;
    f32 parent_error = 1.0e30f;
    u32 level = 0;
};

struct CookedSlice {
    i32 source_material = -1;
    u32 two_sided = 0;
    std::vector<Vertex> vertices;
    std::vector<u32> indices;
    std::vector<VGeoCluster> clusters;
    std::vector<u32> rt_indices;
    std::vector<VGeoCompactVertex> compact_vertices;
    std::vector<u8> compact_triangles;
    u32 leaf_tris = 0;
    u32 max_level = 0;
};

u32 expand_bits(u32 v) noexcept {
    v = (v * 0x00010001u) & 0xFF0000FFu;
    v = (v * 0x00000101u) & 0x0F00F00Fu;
    v = (v * 0x00000011u) & 0xC30C30C3u;
    v = (v * 0x00000005u) & 0x49249249u;
    return v;
}

std::vector<TempCluster> split_into_meshlets(const std::vector<u32>& indices, const std::vector<Vertex>& verts,
                                             u32 level) {
    if (indices.size() < 3 || verts.empty()) {
        return {};
    }
    const usize vc = verts.size();
    const usize max_m = meshopt_buildMeshletsBound(indices.size(), kMaxVerts, kMaxTris);
    std::vector<meshopt_Meshlet> ml(max_m);
    std::vector<u32> mv(max_m * kMaxVerts);
    std::vector<unsigned char> mt(max_m * kMaxTris * 3);
    // cone_weight = 0.25 improves backface normal cone tightness for Cone Culling with minimal spatial impact.
    const usize n = meshopt_buildMeshlets(ml.data(), mv.data(), mt.data(), indices.data(), indices.size(),
                                          &verts[0].position.x, vc, sizeof(Vertex), kMaxVerts, kMaxTris, 0.25f);
    std::vector<TempCluster> out(n);
    for (usize i = 0; i < n; ++i) {
        const meshopt_Meshlet& m = ml[i];
        // Optimize local vertex & triangle locality inside each meshlet for GPU Mesh Shaders.
        meshopt_optimizeMeshlet(&mv[m.vertex_offset], &mt[m.triangle_offset], m.triangle_count, m.vertex_count);

        TempCluster& c = out[i];
        c.level = level;
        const usize tri_idx_cnt = static_cast<usize>(m.triangle_count) * 3u;
        c.idx.resize(tri_idx_cnt);
        c.unique_verts.assign(&mv[m.vertex_offset], &mv[m.vertex_offset] + m.vertex_count);
        c.local_tris.assign(&mt[m.triangle_offset], &mt[m.triangle_offset] + tri_idx_cnt);

        Vec3 qmin{FLT_MAX, FLT_MAX, FLT_MAX};
        Vec3 qmax{-FLT_MAX, -FLT_MAX, -FLT_MAX};
        for (u32 vi : c.unique_verts) {
            const Vec3& p = verts[vi].position;
            qmin = {std::min(qmin.x, p.x), std::min(qmin.y, p.y), std::min(qmin.z, p.z)};
            qmax = {std::max(qmax.x, p.x), std::max(qmax.y, p.y), std::max(qmax.z, p.z)};
        }
        c.quant_min = qmin;
        c.quant_extent = {std::max(qmax.x - qmin.x, 0.0f), std::max(qmax.y - qmin.y, 0.0f),
                          std::max(qmax.z - qmin.z, 0.0f)};

        for (usize t = 0; t < tri_idx_cnt; ++t) {
            c.idx[t] = mv[m.vertex_offset + mt[m.triangle_offset + t]];
        }
        const meshopt_Bounds b = meshopt_computeMeshletBounds(&mv[m.vertex_offset], &mt[m.triangle_offset],
                                                              m.triangle_count, &verts[0].position.x, vc, sizeof(Vertex));
        c.cull = {{b.center[0], b.center[1], b.center[2]}, b.radius};
        c.lod_self = c.cull;
        c.cone_apex = {b.cone_apex[0], b.cone_apex[1], b.cone_apex[2]};
        c.cone_axis = {b.cone_axis[0], b.cone_axis[1], b.cone_axis[2]};
        c.cone_cutoff = b.cone_cutoff;
        c.cone_packed = pack_cone_s8(b.cone_axis_s8, b.cone_cutoff_s8);
    }
    return out;
}

VGeoSphere merge_group_spheres(const std::vector<TempCluster>& all, const std::vector<u32>& group) {
    std::vector<f32> centers(group.size() * 3u);
    std::vector<f32> radii(group.size());
    for (usize i = 0; i < group.size(); ++i) {
        const VGeoSphere& s = all[group[i]].lod_self;
        centers[i * 3 + 0] = s.center.x;
        centers[i * 3 + 1] = s.center.y;
        centers[i * 3 + 2] = s.center.z;
        radii[i] = s.radius;
    }
    const meshopt_Bounds b =
        meshopt_computeSphereBounds(centers.data(), group.size(), sizeof(f32) * 3u, radii.data(), sizeof(f32));
    VGeoSphere res{{b.center[0], b.center[1], b.center[2]}, b.radius};
    // Guarantee strict enclosure of every child sphere for monotonic cut invariance.
    for (u32 id : group) {
        const VGeoSphere& o = all[id].lod_self;
        const f32 d = math::length(o.center - res.center);
        res.radius = std::max(res.radius, d + o.radius);
    }
    return res;
}

CookedSlice cook_material_slice(i32 source_material, u32 two_sided, std::vector<Vertex>&& raw_verts,
                                std::vector<u32>&& raw_indices, const std::atomic<bool>* cancel,
                                u32 inner_workers = 1, const VGeoProgressFn& slice_progress = {}) {
    CookedSlice slice;
    slice.source_material = source_material;
    slice.two_sided = two_sided;
    if (raw_verts.empty() || raw_indices.size() < 3) {
        return slice;
    }

    if (slice_progress) slice_progress(0.05f, "Welding & optimizing VGEO vertices...");

    // 1) Exact-vertex deduplication (preserves hard 90-degree normals & UV seams!) + vertex-cache optimization.
    const usize raw_vc = raw_verts.size();
    std::vector<u32> remap(raw_vc);
    const usize uniq_vc =
        meshopt_generateVertexRemap(remap.data(), raw_indices.data(), raw_indices.size(), raw_verts.data(), raw_vc,
                                    sizeof(Vertex));
    std::vector<u32> indices(raw_indices.size());
    meshopt_remapIndexBuffer(indices.data(), raw_indices.data(), raw_indices.size(), remap.data());
    std::vector<Vertex> verts(uniq_vc);
    meshopt_remapVertexBuffer(verts.data(), raw_verts.data(), raw_vc, sizeof(Vertex), remap.data());
    std::vector<Vertex>().swap(raw_verts);
    std::vector<u32>().swap(raw_indices);

    meshopt_optimizeVertexCache(indices.data(), indices.data(), indices.size(), uniq_vc);
    const usize opt_vc = meshopt_optimizeVertexFetch(verts.data(), indices.data(), indices.size(), verts.data(),
                                                     uniq_vc, sizeof(Vertex));
    verts.resize(opt_vc);

    // Static leaf index stream for RT BLAS (built once, independent of dynamic DAG cut).
    slice.rt_indices = indices;
    slice.leaf_tris = static_cast<u32>(indices.size() / 3);

    // Position-only equivalence IDs so meshopt_partitionClusters & seam locking see meshlets
    // across hard 90-degree edges / UV seams as topological neighbors!
    std::vector<u32> pos_remap(verts.size());
    // NOTE: must compare the 12-byte POSITION only. The previous call passed vertex_size = sizeof(Vertex),
    // which compared whole vertices, so split vertices (UV seams, hard normals) never matched: groups across
    // seams were not neighbours and their shared positions were never locked -> cracks along every seam.
    const meshopt_Stream pos_stream{&verts[0].position.x, sizeof(f32) * 3u, sizeof(Vertex)};
    std::vector<u32> pos_ident((verts.size() + 2u) / 3u * 3u); // identity list padded to a multiple of 3 (meshopt asserts it)
    for (usize i = 0; i < pos_ident.size(); ++i) pos_ident[i] = static_cast<u32>(std::min(i, verts.size() - 1u));
    const usize uniq_pos = meshopt_generateVertexRemapMulti(pos_remap.data(), pos_ident.data(), pos_ident.size(),
                                                            verts.size(), &pos_stream, 1);
    // How many distinct vertices share each position (> 1 = attribute seam: UV island edge or hard normal).
    std::vector<u32> pos_split(uniq_pos, 0u);
    for (usize vi = 0; vi < verts.size(); ++vi) ++pos_split[pos_remap[vi]];

    // Pack contiguous 5-float vertex attributes (nx, ny, nz, u, v) for UV+Normal-preserving simplification!
    std::vector<f32> attrs(verts.size() * 5u);
    f32 u_min = FLT_MAX, u_max = -FLT_MAX, v_min = FLT_MAX, v_max = -FLT_MAX;
    for (usize vi = 0; vi < verts.size(); ++vi) {
        const Vertex& v = verts[vi];
        attrs[vi * 5u + 0u] = v.normal.x;
        attrs[vi * 5u + 1u] = v.normal.y;
        attrs[vi * 5u + 2u] = v.normal.z;
        const f32 uvx = std::isfinite(v.uv.x) ? v.uv.x : 0.0f;
        const f32 uvy = std::isfinite(v.uv.y) ? v.uv.y : 0.0f;
        attrs[vi * 5u + 3u] = uvx;
        attrs[vi * 5u + 4u] = uvy;
        u_min = std::min(u_min, uvx);
        u_max = std::max(u_max, uvx);
        v_min = std::min(v_min, uvy);
        v_max = std::max(v_max, uvy);
    }
    const f32 uv_span = std::clamp(std::max(u_max - u_min, v_max - v_min), 1.0f, 64.0f);
    const f32 uv_w = 0.50f / uv_span;
    const f32 attr_weights[5] = {0.45f, 0.45f, 0.45f, uv_w, uv_w};

    if (slice_progress) slice_progress(0.18f, "Building leaf VGEO meshlets (<=124 tris)...");

    // 2) Split leaf geometry into meshlets (<= 64 verts, <= 124 tris).
    std::vector<TempCluster> all = split_into_meshlets(indices, verts, 0);
    std::vector<u32>().swap(indices);
    if (all.empty()) {
        return slice;
    }

    std::vector<u32> current(all.size());
    for (usize i = 0; i < all.size(); ++i) current[i] = static_cast<u32>(i);

    // 3) Iteratively partition -> crack-free simplify (vertex_lock on inter-group + attribute seams, Normal/UV attributes, whole-piece pruning) -> re-split.
    // No artificial 8-level ceiling: converges naturally down to 1 root cluster (safety cap 32 = >4 billion clusters).
    constexpr u32 kSafetyMaxLevels = 32;
    const usize leaf_clusters = std::max<usize>(current.size(), 1);
    const f32 est_levels = std::max(1.0f, std::log2(static_cast<f32>(leaf_clusters)));

    for (u32 level = 1; current.size() > 1 && level <= kSafetyMaxLevels; ++level) {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            return {};
        }
        if (slice_progress) {
            const f32 frac = std::clamp(static_cast<f32>(level - 1) / est_levels, 0.0f, 1.0f);
            slice_progress(0.22f + 0.72f * frac,
                           std::format("Cooking VGEO DAG level {} ({} clusters)...", level, current.size()));
        }

        // Partition clusters by shared topological boundary (meshopt_partitionClusters on position-only IDs).
        std::vector<std::vector<u32>> ready_groups;
        if (current.size() <= kGroupSize) {
            // Final convergence step: merge remaining 2..4 clusters into one unified group.
            ready_groups.push_back(current);
        } else {
            std::vector<u32> part_cluster_indices;
            std::vector<u32> part_cluster_counts(current.size());
            usize total_ci = 0;
            for (u32 cid : current) total_ci += all[cid].idx.size();
            part_cluster_indices.reserve(total_ci);
            for (usize i = 0; i < current.size(); ++i) {
                const auto& idx = all[current[i]].idx;
                part_cluster_counts[i] = static_cast<u32>(idx.size());
                for (u32 v : idx) {
                    part_cluster_indices.push_back(pos_remap[v]);
                }
            }
            std::vector<u32> part_ids(current.size());
            const usize num_parts =
                meshopt_partitionClusters(part_ids.data(), part_cluster_indices.data(), part_cluster_indices.size(),
                                          part_cluster_counts.data(), current.size(), uniq_pos, kGroupSize);

            std::vector<std::vector<u32>> groups(num_parts);
            for (usize i = 0; i < current.size(); ++i) {
                groups[part_ids[i]].push_back(current[i]);
            }

            // Collect singleton/disconnected island clusters and spatially pair them by Morton code
            // so separate disconnected buildings/props merge cleanly into coarse skyline clusters.
            std::vector<u32> singletons;
            ready_groups.reserve(groups.size());
            for (auto& g : groups) {
                if (g.size() == 1) {
                    singletons.push_back(g[0]);
                } else if (!g.empty()) {
                    ready_groups.push_back(std::move(g));
                }
            }
            if (singletons.size() > 1) {
                Vec3 mn{FLT_MAX, FLT_MAX, FLT_MAX}, mx{-FLT_MAX, -FLT_MAX, -FLT_MAX};
                for (u32 id : singletons) {
                    const Vec3& c = all[id].cull.center;
                    mn = {std::min(mn.x, c.x), std::min(mn.y, c.y), std::min(mn.z, c.z)};
                    mx = {std::max(mx.x, c.x), std::max(mx.y, c.y), std::max(mx.z, c.z)};
                }
                auto morton = [&](u32 id) {
                    const Vec3& c = all[id].cull.center;
                    const u32 qx = static_cast<u32>((mx.x > mn.x ? (c.x - mn.x) / (mx.x - mn.x) : 0.0f) * 1023.0f);
                    const u32 qy = static_cast<u32>((mx.y > mn.y ? (c.y - mn.y) / (mx.y - mn.y) : 0.0f) * 1023.0f);
                    const u32 qz = static_cast<u32>((mx.z > mn.z ? (c.z - mn.z) / (mx.z - mn.z) : 0.0f) * 1023.0f);
                    return expand_bits(qx) | (expand_bits(qy) << 1u) | (expand_bits(qz) << 2u);
                };
                std::sort(singletons.begin(), singletons.end(),
                          [&](u32 a, u32 b) { return morton(a) < morton(b); });
                for (usize i = 0; i < singletons.size(); i += kGroupSize) {
                    const usize end = std::min(i + kGroupSize, singletons.size());
                    ready_groups.emplace_back(singletons.begin() + static_cast<std::ptrdiff_t>(i),
                                              singletons.begin() + static_cast<std::ptrdiff_t>(end));
                }
            } else if (singletons.size() == 1) {
                ready_groups.push_back({singletons[0]});
            }
        }

        // Exact inter-group seam detection:
        // Any position referenced by >= 2 distinct groups at this level is LOCKED (vertex_lock = 1)
        // so neighboring groups NEVER separate or crack at ANY LOD distance!
        const usize ng = ready_groups.size();
        std::vector<i32> pid_owner(uniq_pos, -1); // -1 unseen, >=0 single owner group, -2 shared across >=2 groups
        for (usize gi = 0; gi < ng; ++gi) {
            const i32 gid = static_cast<i32>(gi);
            for (u32 cid : ready_groups[gi]) {
                for (u32 v : all[cid].idx) {
                    const u32 pid = pos_remap[v];
                    const i32 prev = pid_owner[pid];
                    if (prev == -1) {
                        pid_owner[pid] = gid;
                    } else if (prev != gid) {
                        pid_owner[pid] = -2;
                    }
                }
            }
        }
        // Detect open-border corners (90-degree architectural wall corners, doorway cutouts, roof edges):
        // straight border chains (dot <= -0.96) remain free to simplify, while corners stay pinned so
        // flat open-border walls/panels NEVER shrink or collapse to 0 triangles with near-zero plane error!
        // Uses flat sorted edge array + fixed 2-slot adjacency (zero hash-node heap bloat & ~8x lower RAM).
        std::vector<u8> border_corner(uniq_pos, 0u);
        {
            std::vector<Vec3> pos_of_pid(uniq_pos, Vec3{0.0f, 0.0f, 0.0f});
            for (usize vi = 0; vi < verts.size(); ++vi) {
                pos_of_pid[pos_remap[vi]] = verts[vi].position;
            }
            usize total_tris = 0;
            for (u32 cid : current) total_tris += all[cid].idx.size() / 3u;
            std::vector<u64> edges;
            edges.reserve(total_tris * 3u);
            for (u32 cid : current) {
                const auto& idx = all[cid].idx;
                for (usize t = 0; t + 2 < idx.size(); t += 3u) {
                    const u32 p[3] = {pos_remap[idx[t]], pos_remap[idx[t + 1u]], pos_remap[idx[t + 2u]]};
                    for (u32 k = 0; k < 3u; ++k) {
                        u32 a = p[k], b = p[(k + 1u) % 3u];
                        if (a == b) continue;
                        if (a > b) std::swap(a, b);
                        edges.push_back((static_cast<u64>(a) << 32u) | static_cast<u64>(b));
                    }
                }
            }
            std::sort(edges.begin(), edges.end());
            std::vector<u8> bdeg(uniq_pos, 0u);
            std::vector<u32> bnbr0(uniq_pos, 0u);
            std::vector<u32> bnbr1(uniq_pos, 0u);
            auto add_bnbr = [&](u32 u, u32 v) {
                const u8 d = bdeg[u];
                if (d == 0u) {
                    bnbr0[u] = v;
                    bdeg[u] = 1u;
                } else if (d == 1u) {
                    bnbr1[u] = v;
                    bdeg[u] = 2u;
                } else if (d < 3u) {
                    bdeg[u] = 3u;
                }
            };
            for (usize ei = 0; ei < edges.size();) {
                usize ej = ei + 1u;
                while (ej < edges.size() && edges[ej] == edges[ei]) ++ej;
                if (ej - ei == 1u) {
                    const u32 a = static_cast<u32>(edges[ei] >> 32u);
                    const u32 b = static_cast<u32>(edges[ei] & 0xFFFFFFFFu);
                    add_bnbr(a, b);
                    add_bnbr(b, a);
                }
                ei = ej;
            }
            std::vector<u64>().swap(edges);
            for (u32 pid = 0; pid < uniq_pos; ++pid) {
                if (bdeg[pid] == 0u) continue;
                if (bdeg[pid] != 2u) {
                    border_corner[pid] = 1u;
                } else {
                    const Vec3 e0 = pos_of_pid[bnbr0[pid]] - pos_of_pid[pid];
                    const Vec3 e1 = pos_of_pid[bnbr1[pid]] - pos_of_pid[pid];
                    const f32 l0 = math::length(e0);
                    const f32 l1 = math::length(e1);
                    if (l0 <= 1e-6f || l1 <= 1e-6f || (math::dot(e0, e1) / (l0 * l1)) > -0.96f) {
                        border_corner[pid] = 1u;
                    }
                }
            }
        }

        std::vector<u8> vertex_lock(verts.size(), 0u);
        for (usize vi = 0; vi < verts.size(); ++vi) {
            // Lock inter-group seams, attribute seams (UV / hard-normal splits), AND open-border corners
            // (flat wall corners & doorway frames). Straight open borders stay free to simplify.
            const u32 pid = pos_remap[vi];
            if (pid_owner[pid] == -2 || pos_split[pid] > 1u || border_corner[pid] != 0u) {
                vertex_lock[vi] = 1u;
            }
        }
        std::vector<u8> group_has_shared_seam(ng, 0u);
        for (usize gi = 0; gi < ng; ++gi) {
            bool shared = false;
            for (u32 cid : ready_groups[gi]) {
                for (u32 v : all[cid].idx) {
                    if (vertex_lock[v] != 0u) {
                        shared = true;
                        break;
                    }
                }
                if (shared) break;
            }
            group_has_shared_seam[gi] = shared ? 1u : 0u;
        }

        // Simplify each group in parallel (sparse mode -> O(group_size), all read-only on `verts`, `attrs`, `vertex_lock`).
        struct GroupOut {
            bool simplified = false;
            VGeoSphere gs{};
            f32 group_err = 0.0f;
            std::vector<TempCluster> made;
        };
        std::vector<GroupOut> results(ng);

        auto process_group = [&](usize gi) {
            const auto& group = ready_groups[gi];
            if (group.size() <= 1) return;

            std::vector<u32> merged;
            usize m_size = 0;
            f32 child_err = 0.0f;
            for (u32 id : group) {
                m_size += all[id].idx.size();
                child_err = std::max(child_err, all[id].self_error);
            }
            merged.reserve(m_size);
            for (u32 id : group) {
                merged.insert(merged.end(), all[id].idx.begin(), all[id].idx.end());
            }

            const usize target = std::max<usize>(12, (merged.size() / 6) * 3); // ~50% triangles
            std::vector<u32> simp(merged.size());
            f32 err = 0.0f;

            // Whole-piece pruning by welded POSITION (replaces meshopt_SimplifyPrune). SimplifyPrune finds
            // components by INDEX connectivity, so on flat-shaded / UV-split meshes every face is its own
            // component and it deleted single faces -> holes in kitbash boxes (measured: 509 open edges on
            // 400 boxes). Here a piece is everything connected through shared positions; only pieces with no
            // locked (inter-group) vertex may go, smallest first, until the target is met. The radius of the
            // largest removed piece bounds the geometric error, so it vanishes only when sub-error on screen.
            auto prune_pieces = [&](std::vector<u32>& tri_idx, f32& io_err) -> bool {
                const usize nt = tri_idx.size() / 3u;
                if (nt == 0) return false;
                std::unordered_map<u32, u32> local;
                std::vector<u32> parent;
                auto lid = [&](u32 pid) {
                    auto [it, ins] = local.try_emplace(pid, static_cast<u32>(parent.size()));
                    if (ins) parent.push_back(it->second);
                    return it->second;
                };
                auto find = [&](u32 x) {
                    while (parent[x] != x) {
                        parent[x] = parent[parent[x]];
                        x = parent[x];
                    }
                    return x;
                };
                for (usize t = 0; t < nt; ++t) {
                    const u32 a = find(lid(pos_remap[tri_idx[t * 3 + 0]]));
                    const u32 b = find(lid(pos_remap[tri_idx[t * 3 + 1]]));
                    const u32 c = find(lid(pos_remap[tri_idx[t * 3 + 2]]));
                    parent[b] = a;
                    parent[find(c)] = a;
                }
                struct Piece {
                    Vec3 mn{FLT_MAX, FLT_MAX, FLT_MAX};
                    Vec3 mx{-FLT_MAX, -FLT_MAX, -FLT_MAX};
                    usize tris = 0;
                    bool locked = false;
                };
                std::unordered_map<u32, Piece> pieces;
                std::vector<u32> tri_root(nt);
                for (usize t = 0; t < nt; ++t) {
                    const u32 r = find(lid(pos_remap[tri_idx[t * 3]]));
                    tri_root[t] = r;
                    Piece& pc = pieces[r];
                    ++pc.tris;
                    for (u32 k = 0; k < 3; ++k) {
                        const u32 vi = tri_idx[t * 3 + k];
                        const Vec3& p = verts[vi].position;
                        pc.mn = {std::min(pc.mn.x, p.x), std::min(pc.mn.y, p.y), std::min(pc.mn.z, p.z)};
                        pc.mx = {std::max(pc.mx.x, p.x), std::max(pc.mx.y, p.y), std::max(pc.mx.z, p.z)};
                        // Only INTER-GROUP seams pin a piece (removing it would open a hole in a neighbour);
                        // its own UV / hard-normal seams do not, the whole piece goes at once.
                        pc.locked = pc.locked || (pid_owner[pos_remap[vi]] == -2);
                    }
                }
                std::vector<std::pair<f32, u32>> order;
                for (const auto& [r, pc] : pieces) {
                    // Use full piece diagonal (not half-radius) so a pruned piece never vanishes while still >1-2px on screen!
                    if (!pc.locked) order.push_back({math::length(pc.mx - pc.mn), r});
                }
                std::sort(order.begin(), order.end());
                usize cur = tri_idx.size();
                usize kept_pieces = pieces.size();
                f32 max_r = 0.0f;
                std::unordered_map<u32, u8> drop;
                for (const auto& [rad, r] : order) {
                    if (cur <= target || kept_pieces <= 1) break;
                    drop[r] = 1u;
                    cur -= pieces[r].tris * 3u;
                    --kept_pieces;
                    max_r = std::max(max_r, rad);
                }
                if (drop.empty()) return false;
                std::vector<u32> kept;
                kept.reserve(cur);
                for (usize t = 0; t < nt; ++t) {
                    if (drop.count(tri_root[t]) != 0u) continue;
                    kept.insert(kept.end(), {tri_idx[t * 3], tri_idx[t * 3 + 1], tri_idx[t * 3 + 2]});
                }
                tri_idx.swap(kept);
                io_err = std::max(io_err, max_r);
                return true;
            };

            // No meshopt_SimplifyLockBorder: `vertex_lock` already pins every position shared with another
            // group (that is what keeps the DAG crack-free). LockBorder additionally froze the mesh's own OPEN
            // borders, so open meshes kept their full-resolution outline at every LOD (measured: 512 border
            // edges still present in a 716-triangle root of a 128x128 grid).
            const u32 opts = meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute;
            (void)group_has_shared_seam;

            Vec3 old_mn{FLT_MAX, FLT_MAX, FLT_MAX}, old_mx{-FLT_MAX, -FLT_MAX, -FLT_MAX};
            for (u32 vi : merged) {
                const Vec3& p = verts[vi].position;
                old_mn = {std::min(old_mn.x, p.x), std::min(old_mn.y, p.y), std::min(old_mn.z, p.z)};
                old_mx = {std::max(old_mx.x, p.x), std::max(old_mx.y, p.y), std::max(old_mx.z, p.z)};
            }

            const usize got = meshopt_simplifyWithAttributes(
                simp.data(), merged.data(), merged.size(), &verts[0].position.x, verts.size(), sizeof(Vertex),
                attrs.data(), sizeof(f32) * 5u, attr_weights, 5, vertex_lock.data(), target, FLT_MAX, opts, &err);

            simp.resize(got);
            if (simp.size() >= 3) {
                // Silhouette AABB-shrinkage error floor: if simplification shrunk or collapsed an open-border
                // flat wall/panel, bump geometric error by the exact inward shrinkage so it can never pop out early!
                Vec3 new_mn{FLT_MAX, FLT_MAX, FLT_MAX}, new_mx{-FLT_MAX, -FLT_MAX, -FLT_MAX};
                for (u32 vi : simp) {
                    const Vec3& p = verts[vi].position;
                    new_mn = {std::min(new_mn.x, p.x), std::min(new_mn.y, p.y), std::min(new_mn.z, p.z)};
                    new_mx = {std::max(new_mx.x, p.x), std::max(new_mx.y, p.y), std::max(new_mx.z, p.z)};
                }
                const f32 sx = std::max(new_mn.x - old_mn.x, old_mx.x - new_mx.x);
                const f32 sy = std::max(new_mn.y - old_mn.y, old_mx.y - new_mx.y);
                const f32 sz = std::max(new_mn.z - old_mn.z, old_mx.z - new_mx.z);
                err = std::max(err, std::max({0.0f, sx, sy, sz}));
            }
            if (simp.size() > target + target / 10u) {
                // Not enough reduction (e.g. kitbash of closed boxes): drop the smallest whole pieces.
                if (simp.size() < 3) simp = merged;
                prune_pieces(simp, err);
            }
            if (simp.size() < 3 || simp.size() > merged.size() * 92 / 100) {
                return;
            }

            std::vector<TempCluster> made = split_into_meshlets(simp, verts, level);
            if (made.empty()) {
                return;
            }
            const VGeoSphere gs = merge_group_spheres(all, group);
            const f32 min_step = gs.radius * 0.002f + 1e-5f;
            const f32 group_err = child_err + std::max(err, min_step);

            GroupOut& out = results[gi];
            out.simplified = true;
            out.gs = gs;
            out.group_err = group_err;
            out.made = std::move(made);
        };

        const u32 gw = (ng >= 32 && inner_workers > 1) ? std::min<u32>(inner_workers, static_cast<u32>(ng / 16)) : 1u;
        if (gw > 1) {
            std::atomic<usize> next_g{0};
            std::vector<std::thread> gpool;
            gpool.reserve(gw);
            for (u32 t = 0; t < gw; ++t) {
                gpool.emplace_back([&] {
                    while (!cancel || !cancel->load(std::memory_order_relaxed)) {
                        const usize gi = next_g.fetch_add(1, std::memory_order_relaxed);
                        if (gi >= ng) break;
                        process_group(gi);
                    }
                });
            }
            for (auto& th : gpool) th.join();
        } else {
            for (usize gi = 0; gi < ng; ++gi) {
                if (cancel && cancel->load(std::memory_order_relaxed)) return {};
                process_group(gi);
            }
        }
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            return {};
        }

        std::vector<u32> next;
        next.reserve(current.size() / 2 + 16);
        u32 simplified_groups = 0;
        for (usize gi = 0; gi < ng; ++gi) {
            const auto& group = ready_groups[gi];
            GroupOut& res = results[gi];
            if (!res.simplified) {
                for (u32 id : group) next.push_back(id);
                continue;
            }
            for (u32 id : group) {
                all[id].lod_parent = res.gs;
                all[id].parent_error = res.group_err;
            }
            for (TempCluster& c : res.made) {
                c.lod_self = res.gs;
                c.self_error = res.group_err;
                next.push_back(static_cast<u32>(all.size()));
                all.push_back(std::move(c));
            }
            ++simplified_groups;
            slice.max_level = std::max(slice.max_level, level);
        }

        if (simplified_groups == 0 || next.size() >= current.size()) {
            break;
        }
        current.swap(next);
    }

    // 4) Nanite-style Global Crack-Free Quantization Grid:
    //    Shared border vertices between adjacent clusters MUST reconstruct to BIT-IDENTICAL float3 positions
    //    in vgeoMeshMS / vgeoSwRasterCS, otherwise per-cluster quant_min/extent opens 1-pixel sky pinholes
    //    along every cluster seam on very high-poly meshes!
    Vec3 slice_min{FLT_MAX, FLT_MAX, FLT_MAX};
    Vec3 slice_max{-FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (const Vertex& v : verts) {
        slice_min = {std::min(slice_min.x, v.position.x), std::min(slice_min.y, v.position.y), std::min(slice_min.z, v.position.z)};
        slice_max = {std::max(slice_max.x, v.position.x), std::max(slice_max.y, v.position.y), std::max(slice_max.z, v.position.z)};
    }
    const Vec3 slice_ext{std::max(slice_max.x - slice_min.x, 0.0f),
                         std::max(slice_max.y - slice_min.y, 0.0f),
                         std::max(slice_max.z - slice_min.z, 0.0f)};
    const f32 slice_max_dim = std::max({slice_ext.x, slice_ext.y, slice_ext.z});
    const bool use_shared_slice_box = (slice_max_dim <= 128.0f);
    // For giant >128m worlds, snap every cluster origin to a shared power-of-two lattice step S!
    f32 max_cl_dim = 1e-4f;
    if (!use_shared_slice_box) {
        for (const TempCluster& c : all) {
            max_cl_dim = std::max({max_cl_dim, c.quant_extent.x, c.quant_extent.y, c.quant_extent.z});
        }
    }
    const f32 grid_step = use_shared_slice_box
        ? 0.0f
        : std::exp2(std::ceil(std::log2(std::max(max_cl_dim / 65535.0f, 1.0f / 65536.0f))));
    const f32 snapped_ext = grid_step * 65535.0f;

    // Pack indices, 16-byte compact quantized vertices, 8-bit local triangles, and cluster records.
    usize total_idx = 0;
    usize total_cv = 0;
    usize total_ct = 0;
    for (const TempCluster& c : all) {
        total_idx += c.idx.size();
        total_cv += c.unique_verts.size();
        total_ct += c.local_tris.size();
    }
    slice.indices.reserve(total_idx);
    slice.compact_vertices.reserve(total_cv);
    slice.compact_triangles.reserve(total_ct);
    slice.clusters.reserve(all.size());

    for (TempCluster& c : all) {
        if (use_shared_slice_box) {
            // Bit-identical quant_min & quant_extent across ALL clusters (< 0.03mm error on a 2m hero character!)
            c.quant_min = slice_min;
            c.quant_extent = slice_ext;
        } else {
            // Power-of-two global lattice snap for huge >128m world meshes (watertight across cluster seams!)
            c.quant_min = {
                std::floor(c.quant_min.x / grid_step) * grid_step,
                std::floor(c.quant_min.y / grid_step) * grid_step,
                std::floor(c.quant_min.z / grid_step) * grid_step,
            };
            c.quant_extent = {snapped_ext, snapped_ext, snapped_ext};
        }
        VGeoCluster rec{};
        rec.cull = c.cull;
        rec.lod_self = c.lod_self;
        rec.lod_parent = c.lod_parent;
        rec.cone_apex = c.cone_apex;
        rec.cone_cutoff = c.cone_cutoff;
        rec.cone_axis = c.cone_axis;
        rec.cone_packed = c.cone_packed;
        rec.quant_min = c.quant_min;
        rec.self_error = c.self_error;
        rec.quant_extent = c.quant_extent;
        rec.parent_error = c.parent_error;
        rec.index_offset = static_cast<u32>(slice.indices.size());
        rec.index_count = static_cast<u32>(c.idx.size());
        rec.compact_vertex_offset = static_cast<u32>(slice.compact_vertices.size());
        rec.compact_vertex_count = static_cast<u32>(c.unique_verts.size());
        rec.compact_tri_offset = static_cast<u32>(slice.compact_triangles.size());
        rec.level = c.level;
        rec.two_sided = two_sided;

        slice.indices.insert(slice.indices.end(), c.idx.begin(), c.idx.end());
        for (u32 vi : c.unique_verts) {
            slice.compact_vertices.push_back(pack_vgeo_compact_vertex(verts[vi], c.quant_min, c.quant_extent));
        }
        slice.compact_triangles.insert(slice.compact_triangles.end(), c.local_tris.begin(), c.local_tris.end());
        slice.clusters.push_back(rec);
    }
    slice.vertices = std::move(verts);
    return slice;
}

#pragma pack(push, 1)
struct VGeoFileHeader {
    u32 magic;
    u32 version;
    u64 source_size;
    i64 source_mtime;
    f32 scale_fingerprint;
    u32 vertex_count;
    u32 index_count;
    u32 cluster_count;
    u32 rt_index_count;
    u32 slice_count;
    u32 compact_vertex_count;
    u32 compact_triangle_count;
    u32 page_count;
    u32 leaf_triangles;
    u32 total_triangles;
    u32 max_level;
    f32 bounds_min[3];
    f32 bounds_max[3];
};
#pragma pack(pop)

} // namespace

VGeoCompactVertex pack_vgeo_compact_vertex(const Vertex& v, const math::Vec3& quant_min,
                                           const math::Vec3& quant_extent) noexcept {
    VGeoCompactVertex cv{};
    cv.pos[0] = quantize_u16(v.position.x, quant_min.x, quant_extent.x);
    cv.pos[1] = quantize_u16(v.position.y, quant_min.y, quant_extent.y);
    cv.pos[2] = quantize_u16(v.position.z, quant_min.z, quant_extent.z);
    cv.uv[0] = float_to_half(v.uv.x);
    cv.uv[1] = float_to_half(v.uv.y);
    oct_encode_snorm8(v.normal, cv.oct_normal);
    const Vec3 tvec{v.tangent.x, v.tangent.y, v.tangent.z};
    const bool has_tan = math::dot(tvec, tvec) > 1e-10f;
    if (has_tan) {
        oct_encode_snorm8(tvec, cv.oct_tangent);
        cv.tangent_sign = (v.tangent.w < 0.0f) ? 0u : 255u;
        cv.flags = 1u;
    } else {
        cv.oct_tangent[0] = 0;
        cv.oct_tangent[1] = 0;
        cv.tangent_sign = 255u;
        cv.flags = 0u;
    }
    return cv;
}

Vertex unpack_vgeo_compact_vertex(const VGeoCompactVertex& cv, const math::Vec3& quant_min,
                                  const math::Vec3& quant_extent) noexcept {
    Vertex v{};
    constexpr f32 kInv65535 = 1.0f / 65535.0f;
    v.position = {
        quant_min.x + static_cast<f32>(cv.pos[0]) * kInv65535 * quant_extent.x,
        quant_min.y + static_cast<f32>(cv.pos[1]) * kInv65535 * quant_extent.y,
        quant_min.z + static_cast<f32>(cv.pos[2]) * kInv65535 * quant_extent.z,
    };
    v.normal = oct_decode_snorm8(cv.oct_normal);
    v.color = {1.0f, 1.0f, 1.0f, 0.0f};
    v.uv = {half_to_float(cv.uv[0]), half_to_float(cv.uv[1])};
    if ((cv.flags & 1u) != 0u) {
        const Vec3 t = oct_decode_snorm8(cv.oct_tangent);
        v.tangent = {t.x, t.y, t.z, (cv.tangent_sign < 128u) ? -1.0f : 1.0f};
    } else {
        v.tangent = {0.0f, 0.0f, 0.0f, 0.0f};
    }
    return v;
}

VGeoAsset cook_vgeo(ModelData& model, const Mat4& norm_xf, const VGeoProgressFn& on_progress,
                    const std::atomic<bool>* cancel) {
    auto report = [&](f32 p, std::string_view st) {
        if (on_progress) on_progress(p, st);
    };

    report(0.02f, "Grouping geometry by material...");
    struct RawBucket {
        i32 material = -1;
        u32 two_sided = 0;
        std::vector<Vertex> vertices;
        std::vector<u32> indices;
    };
    std::vector<RawBucket> buckets;
    std::unordered_map<u64, usize> bucket_map;

    const u32 hw = std::max(1u, std::thread::hardware_concurrency());
    const u32 max_threads = std::min<u32>(hw, 16u);

    // Parallel vertex transform + exact bucket pre-sizing.
    const usize n_prims = model.primitives.size();
    std::vector<Vec3> p_min(n_prims, Vec3{1e30f, 1e30f, 1e30f});
    std::vector<Vec3> p_max(n_prims, Vec3{-1e30f, -1e30f, -1e30f});
    std::vector<u8> p_valid(n_prims, 0u);
    usize total_raw_verts = 0;
    for (const auto& pr : model.primitives) {
        if (!pr.mesh.vertices.empty() && pr.mesh.indices.size() >= 3) {
            total_raw_verts += pr.mesh.vertices.size();
        }
    }

    auto transform_prim = [&](usize pi) {
        auto& prim = model.primitives[pi];
        if (prim.mesh.vertices.empty() || prim.mesh.indices.size() < 3) {
            std::vector<Vertex>().swap(prim.mesh.vertices);
            std::vector<u32>().swap(prim.mesh.indices);
            return;
        }
        const Mat4 full_xf = norm_xf * prim.transform;
        const Vec3 cx{full_xf.m[0][0], full_xf.m[0][1], full_xf.m[0][2]};
        const Vec3 cy{full_xf.m[1][0], full_xf.m[1][1], full_xf.m[1][2]};
        const Vec3 cz{full_xf.m[2][0], full_xf.m[2][1], full_xf.m[2][2]};
        const f32 det3 = math::dot(cx, math::cross(cy, cz));

        Vec3 lmin{1e30f, 1e30f, 1e30f}, lmax{-1e30f, -1e30f, -1e30f};
        for (Vertex& v : prim.mesh.vertices) {
            v.position = math::transform_point(full_xf, v.position);
            const Vec3 nrm = math::transform_normal(full_xf, v.normal);
            const f32 nlen = math::length(nrm);
            v.normal = nlen > 1e-8f ? (nrm * (1.0f / nlen)) : Vec3{0.0f, 1.0f, 0.0f};
            const Vec3 tv{v.tangent.x, v.tangent.y, v.tangent.z};
            if (math::dot(tv, tv) > 1e-10f) {
                Vec3 tt{cx.x * tv.x + cy.x * tv.y + cz.x * tv.z,
                        cx.y * tv.x + cy.y * tv.y + cz.y * tv.z,
                        cx.z * tv.x + cy.z * tv.y + cz.z * tv.z};
                tt = tt - v.normal * math::dot(v.normal, tt);
                const f32 tlen = math::length(tt);
                if (tlen > 1e-8f) {
                    tt = tt * (1.0f / tlen);
                    v.tangent = {tt.x, tt.y, tt.z, det3 < 0.0f ? -v.tangent.w : v.tangent.w};
                }
            }
            lmin = {std::min(lmin.x, v.position.x), std::min(lmin.y, v.position.y), std::min(lmin.z, v.position.z)};
            lmax = {std::max(lmax.x, v.position.x), std::max(lmax.y, v.position.y), std::max(lmax.z, v.position.z)};
        }
        if (det3 < 0.0f) {
            for (usize k = 0; k + 2 < prim.mesh.indices.size(); k += 3) {
                std::swap(prim.mesh.indices[k + 1], prim.mesh.indices[k + 2]);
            }
        }
        p_min[pi] = lmin;
        p_max[pi] = lmax;
        p_valid[pi] = 1u;
    };

    const u32 xf_workers =
        (n_prims > 1 && total_raw_verts >= 16384) ? std::min<u32>(max_threads, static_cast<u32>(n_prims)) : 1u;
    if (xf_workers > 1) {
        std::atomic<usize> next_p{0};
        std::atomic<bool> xf_failed{false};
        std::mutex exc_mtx;
        std::exception_ptr xf_exc;
        std::vector<std::thread> xpool;
        xpool.reserve(xf_workers);
        for (u32 w = 0; w < xf_workers; ++w) {
            xpool.emplace_back([&] {
                try {
                    while (!xf_failed.load(std::memory_order_relaxed) &&
                           (!cancel || !cancel->load(std::memory_order_relaxed))) {
                        const usize pi = next_p.fetch_add(1, std::memory_order_relaxed);
                        if (pi >= n_prims) break;
                        transform_prim(pi);
                    }
                } catch (...) {
                    xf_failed.store(true, std::memory_order_relaxed);
                    std::lock_guard<std::mutex> lk(exc_mtx);
                    if (!xf_exc) xf_exc = std::current_exception();
                }
            });
        }
        for (auto& th : xpool) th.join();
        if (xf_exc) std::rethrow_exception(xf_exc);
    } else {
        for (usize pi = 0; pi < n_prims; ++pi) {
            if (cancel && cancel->load(std::memory_order_relaxed)) return {};
            transform_prim(pi);
        }
    }
    if (cancel && cancel->load(std::memory_order_relaxed)) return {};

    // Group primitives per material bucket and assemble ONE bucket at a time:
    // - Single-primitive buckets move vertices/indices in O(1) with ZERO extra RAM!
    // - Multi-primitive buckets reserve only the active bucket and immediately free each primitive
    //   as it is merged, eliminating the 2x peak RAM spike on massive models.
    struct BucketSizes {
        usize verts = 0;
        usize indices = 0;
    };
    std::vector<BucketSizes> b_sizes;
    std::vector<std::vector<usize>> bucket_prims;
    Vec3 bmin{1e30f, 1e30f, 1e30f}, bmax{-1e30f, -1e30f, -1e30f};
    bool have_bounds = false;
    for (usize pi = 0; pi < n_prims; ++pi) {
        if (!p_valid[pi]) continue;
        const auto& prim = model.primitives[pi];
        const u32 two_sided = (prim.material >= 0 && static_cast<usize>(prim.material) < model.materials.size() &&
                               model.materials[static_cast<usize>(prim.material)].double_sided)
                                  ? 1u
                                  : 0u;
        const u64 key = (static_cast<u64>(static_cast<u32>(prim.material + 1)) << 1u) | two_sided;
        auto [it, inserted] = bucket_map.emplace(key, buckets.size());
        if (inserted) {
            buckets.push_back({prim.material, two_sided, {}, {}});
            b_sizes.push_back({});
            bucket_prims.emplace_back();
        }
        const usize bi = it->second;
        bucket_prims[bi].push_back(pi);
        b_sizes[bi].verts += prim.mesh.vertices.size();
        b_sizes[bi].indices += prim.mesh.indices.size();
        if (!have_bounds) {
            bmin = p_min[pi];
            bmax = p_max[pi];
            have_bounds = true;
        } else {
            bmin = {std::min(bmin.x, p_min[pi].x), std::min(bmin.y, p_min[pi].y), std::min(bmin.z, p_min[pi].z)};
            bmax = {std::max(bmax.x, p_max[pi].x), std::max(bmax.y, p_max[pi].y), std::max(bmax.z, p_max[pi].z)};
        }
    }
    for (usize bi = 0; bi < buckets.size(); ++bi) {
        if (cancel && cancel->load(std::memory_order_relaxed)) return {};
        auto& b = buckets[bi];
        const auto& plist = bucket_prims[bi];
        if (plist.size() == 1u) {
            auto& prim = model.primitives[plist[0]];
            b.vertices = std::move(prim.mesh.vertices);
            b.indices = std::move(prim.mesh.indices);
            continue;
        }
        b.vertices.reserve(b_sizes[bi].verts);
        b.indices.reserve(b_sizes[bi].indices);
        for (usize pi : plist) {
            auto& prim = model.primitives[pi];
            const u32 base_v = static_cast<u32>(b.vertices.size());
            b.vertices.insert(b.vertices.end(), prim.mesh.vertices.begin(), prim.mesh.vertices.end());
            for (u32 idx : prim.mesh.indices) {
                b.indices.push_back(base_v + idx);
            }
            std::vector<Vertex>().swap(prim.mesh.vertices);
            std::vector<u32>().swap(prim.mesh.indices);
        }
    }
    std::vector<ModelPrimitive>().swap(model.primitives);

    if (buckets.empty()) {
        return {};
    }

    std::sort(buckets.begin(), buckets.end(),
              [](const RawBucket& a, const RawBucket& b) { return a.indices.size() > b.indices.size(); });

    const usize n_buckets = buckets.size();
    usize total_all_tris = 0;
    for (const auto& b : buckets) total_all_tris += b.indices.size() / 3;
    std::vector<CookedSlice> cooked(n_buckets);
    report(0.12f, std::format("Cooking VGEO Cluster DAG ({} material groups)...", n_buckets));

    usize giant_count = 0;
    if (n_buckets <= 2) {
        giant_count = n_buckets;
    } else {
        for (usize i = 0; i < n_buckets; ++i) {
            const usize tris = buckets[i].indices.size() / 3;
            if (tris >= 120000 && tris * 6 >= total_all_tris) {
                ++giant_count;
            } else {
                break;
            }
        }
    }

    usize done_tris = 0;
    const f64 inv_total_tris = 1.0 / static_cast<f64>(std::max<usize>(total_all_tris, 1));
    for (usize i = 0; i < giant_count; ++i) {
        if (cancel && cancel->load(std::memory_order_relaxed)) return {};
        const usize slice_tris = buckets[i].indices.size() / 3;
        const f32 base_p = 0.12f + 0.80f * static_cast<f32>(static_cast<f64>(done_tris) * inv_total_tris);
        const f32 span_p = 0.80f * static_cast<f32>(static_cast<f64>(slice_tris) * inv_total_tris);
        auto sub_prog = [&](f32 p, std::string_view st) { report(base_p + span_p * p, st); };
        cooked[i] = cook_material_slice(buckets[i].material, buckets[i].two_sided,
                                        std::move(buckets[i].vertices), std::move(buckets[i].indices),
                                        cancel, max_threads, sub_prog);
        done_tris += slice_tris;
    }

    const usize rem_buckets = n_buckets - giant_count;
    if (rem_buckets > 0 && (!cancel || !cancel->load(std::memory_order_relaxed))) {
        const u32 workers = std::min<u32>(max_threads, static_cast<u32>(rem_buckets));
        const u32 inner_workers = std::max(1u, max_threads / std::max(1u, workers));
        const f32 rem_base = 0.12f + 0.80f * static_cast<f32>(static_cast<f64>(done_tris) * inv_total_tris);
        const f32 rem_span = std::max(0.01f, 0.92f - rem_base);
        std::atomic<usize> next_b{giant_count};
        std::atomic<usize> done_b{0};
        if (workers > 1) {
            std::atomic<bool> cook_failed{false};
            std::mutex exc_mtx;
            std::exception_ptr cook_exc;
            std::vector<std::thread> pool;
            pool.reserve(workers);
            for (u32 w = 0; w < workers; ++w) {
                pool.emplace_back([&, w] {
                    try {
                        while (!cook_failed.load(std::memory_order_relaxed) &&
                               (!cancel || !cancel->load(std::memory_order_relaxed))) {
                            const usize i = next_b.fetch_add(1, std::memory_order_relaxed);
                            if (i >= n_buckets) break;
                            cooked[i] = cook_material_slice(buckets[i].material, buckets[i].two_sided,
                                                            std::move(buckets[i].vertices), std::move(buckets[i].indices),
                                                            cancel, inner_workers);
                            const usize d = done_b.fetch_add(1, std::memory_order_relaxed) + 1;
                            if (w == 0 || d == rem_buckets) {
                                report(rem_base + rem_span * (static_cast<f32>(d) / static_cast<f32>(rem_buckets)),
                                       std::format("Cooking VGEO DAG ({} / {} materials)...", giant_count + d, n_buckets));
                            }
                        }
                    } catch (...) {
                        cook_failed.store(true, std::memory_order_relaxed);
                        std::lock_guard<std::mutex> lk(exc_mtx);
                        if (!cook_exc) cook_exc = std::current_exception();
                    }
                });
            }
            for (auto& th : pool) th.join();
            if (cook_exc) std::rethrow_exception(cook_exc);
        } else {
            for (usize i = giant_count; i < n_buckets; ++i) {
                if (cancel && cancel->load(std::memory_order_relaxed)) return {};
                cooked[i] = cook_material_slice(buckets[i].material, buckets[i].two_sided,
                                                std::move(buckets[i].vertices), std::move(buckets[i].indices),
                                                cancel, max_threads);
            }
        }
    }
    if (cancel && cancel->load(std::memory_order_relaxed)) {
        return {};
    }

    // Pack all cooked slices into unified Mega-Buffers + Compact Quantized Streams.
    report(0.94f, "Packing VGEO Mega-Buffers & Compact Clusters...");
    VGeoAsset asset;
    asset.bounds_min = have_bounds ? bmin : Vec3{0, 0, 0};
    asset.bounds_max = have_bounds ? bmax : Vec3{0, 0, 0};

    usize total_v = 0, total_i = 0, total_c = 0, total_rti = 0, total_cv = 0, total_ct = 0;
    for (const CookedSlice& s : cooked) {
        total_v += s.vertices.size();
        total_i += s.indices.size();
        total_c += s.clusters.size();
        total_rti += s.rt_indices.size();
        total_cv += s.compact_vertices.size();
        total_ct += s.compact_triangles.size();
    }
    asset.vertices.reserve(total_v);
    asset.indices.reserve(total_i);
    asset.clusters.reserve(total_c);
    asset.rt_indices.reserve(total_rti);
    asset.compact_vertices.reserve(total_cv);
    asset.compact_triangles.reserve(total_ct);
    asset.slices.reserve(n_buckets);

    for (CookedSlice& s : cooked) {
        if (s.clusters.empty() || s.vertices.empty()) continue;
        const u32 slot = static_cast<u32>(asset.slices.size());
        const u32 v_base = static_cast<u32>(asset.vertices.size());
        const u32 i_base = static_cast<u32>(asset.indices.size());
        const u32 c_base = static_cast<u32>(asset.clusters.size());
        const u32 rti_base = static_cast<u32>(asset.rt_indices.size());
        const u32 cv_base = static_cast<u32>(asset.compact_vertices.size());
        const u32 ct_base = static_cast<u32>(asset.compact_triangles.size());

        asset.vertices.insert(asset.vertices.end(), s.vertices.begin(), s.vertices.end());
        for (u32 idx : s.indices) {
            asset.indices.push_back(v_base + idx);
        }
        for (u32 idx : s.rt_indices) {
            asset.rt_indices.push_back(v_base + idx);
        }
        asset.compact_vertices.insert(asset.compact_vertices.end(), s.compact_vertices.begin(), s.compact_vertices.end());
        asset.compact_triangles.insert(asset.compact_triangles.end(), s.compact_triangles.begin(), s.compact_triangles.end());
        for (VGeoCluster& cl : s.clusters) {
            cl.index_offset += i_base;
            cl.compact_vertex_offset += cv_base;
            cl.compact_tri_offset += ct_base;
            cl.material_slot = slot;
            asset.clusters.push_back(cl);
        }

        VGeoMaterialSlice ms{};
        ms.source_material = s.source_material;
        ms.two_sided = s.two_sided;
        ms.cluster_offset = c_base;
        ms.cluster_count = static_cast<u32>(s.clusters.size());
        ms.rt_index_offset = rti_base;
        ms.rt_index_count = static_cast<u32>(s.rt_indices.size());
        ms.rt_min_vertex = v_base;
        ms.rt_vertex_count = static_cast<u32>(s.vertices.size());
        asset.slices.push_back(ms);

        asset.leaf_triangles += s.leaf_tris;
        asset.max_level = std::max(asset.max_level, s.max_level);

        std::vector<Vertex>().swap(s.vertices);
        std::vector<u32>().swap(s.indices);
        std::vector<u32>().swap(s.rt_indices);
        std::vector<VGeoCluster>().swap(s.clusters);
        std::vector<VGeoCompactVertex>().swap(s.compact_vertices);
        std::vector<u8>().swap(s.compact_triangles);
    }
    asset.total_triangles = static_cast<u32>(asset.indices.size() / 3);

    // Phase 6: Partition clusters into 64 KB Virtual Cluster Streaming Pages (root pages pinned, detail pages streamable).
    asset.pages.clear();
    for (const VGeoMaterialSlice& sl : asset.slices) {
        const u32 c_end = sl.cluster_offset + sl.cluster_count;
        u32 ci = sl.cluster_offset;
        while (ci < c_end) {
            VGeoPageInfo pg{};
            pg.cluster_offset = ci;
            pg.compact_vert_offset = asset.clusters[ci].compact_vertex_offset;
            pg.compact_tri_offset = asset.clusters[ci].compact_tri_offset;
            pg.min_level = asset.clusters[ci].level;
            pg.max_level = asset.clusters[ci].level;
            u32 page_bytes = 0;
            while (ci < c_end) {
                const VGeoCluster& cl = asset.clusters[ci];
                const u32 cl_bytes = cl.compact_vertex_count * static_cast<u32>(sizeof(VGeoCompactVertex)) + cl.index_count;
                if (pg.cluster_count > 0 && page_bytes + cl_bytes > kVGeoPageTargetBytes) {
                    break;
                }
                pg.cluster_count += 1u;
                pg.compact_vert_count += cl.compact_vertex_count;
                pg.compact_tri_bytes += cl.index_count;
                pg.min_level = std::min(pg.min_level, cl.level);
                pg.max_level = std::max(pg.max_level, cl.level);
                if (cl.parent_error >= 1.0e28f) {
                    pg.is_root = 1u;
                }
                page_bytes += cl_bytes;
                ++ci;
            }
            pg.disk_bytes = page_bytes;
            asset.pages.push_back(pg);
        }
    }
    report(1.0f, "VGEO DAG cooked");
    return asset;
}

bool peek_vgeo_cache_info(const std::filesystem::path& cache_path, u64 source_size, i64 source_mtime,
                          VGeoCacheInfo& out) {
    std::ifstream f(cache_path, std::ios::binary);
    if (!f) return false;
    VGeoFileHeader h{};
    f.read(reinterpret_cast<char*>(&h), sizeof(h));
    if (!f || h.magic != kVGeoMagic || h.version != kVGeoVersion ||
        h.source_size != source_size || h.source_mtime != source_mtime ||
        h.vertex_count == 0 || h.cluster_count == 0 || h.slice_count == 0 ||
        h.scale_fingerprint <= 1e-6f) {
        return false;
    }
    out.scale_fingerprint = h.scale_fingerprint;
    out.bounds_min = {h.bounds_min[0], h.bounds_min[1], h.bounds_min[2]};
    out.bounds_max = {h.bounds_max[0], h.bounds_max[1], h.bounds_max[2]};
    return true;
}

bool save_vgeo_cache(const std::filesystem::path& cache_path, u64 source_size, i64 source_mtime,
                     f32 scale_fingerprint, const VGeoAsset& asset) {
    if (asset.vertices.empty() || asset.clusters.empty()) return false;
    std::vector<char> io_buf(4ull << 20); // 4 MB sequential NVMe write buffer
    std::ofstream f;
    f.rdbuf()->pubsetbuf(io_buf.data(), static_cast<std::streamsize>(io_buf.size()));
    f.open(cache_path, std::ios::binary | std::ios::trunc);
    if (!f) return false;

    VGeoFileHeader h{};
    h.magic = kVGeoMagic;
    h.version = kVGeoVersion;
    h.source_size = source_size;
    h.source_mtime = source_mtime;
    h.scale_fingerprint = scale_fingerprint;
    h.vertex_count = static_cast<u32>(asset.vertices.size());
    h.index_count = static_cast<u32>(asset.indices.size());
    h.cluster_count = static_cast<u32>(asset.clusters.size());
    h.rt_index_count = static_cast<u32>(asset.rt_indices.size());
    h.slice_count = static_cast<u32>(asset.slices.size());
    h.compact_vertex_count = static_cast<u32>(asset.compact_vertices.size());
    h.compact_triangle_count = static_cast<u32>(asset.compact_triangles.size());
    h.page_count = static_cast<u32>(asset.pages.size());
    h.leaf_triangles = asset.leaf_triangles;
    h.total_triangles = asset.total_triangles;
    h.max_level = asset.max_level;
    h.bounds_min[0] = asset.bounds_min.x; h.bounds_min[1] = asset.bounds_min.y; h.bounds_min[2] = asset.bounds_min.z;
    h.bounds_max[0] = asset.bounds_max.x; h.bounds_max[1] = asset.bounds_max.y; h.bounds_max[2] = asset.bounds_max.z;

    auto write_span = [&](const void* ptr, usize bytes) {
        if (bytes > 0) f.write(static_cast<const char*>(ptr), static_cast<std::streamsize>(bytes));
    };
    // Compute exact O(1) disk_offset for each 64 KB streaming page in the trailing page-blob section!
    std::vector<VGeoPageInfo> pages_disk = asset.pages;
    u64 blob_cursor = static_cast<u64>(sizeof(h)) +
                      static_cast<u64>(asset.vertices.size() * sizeof(Vertex)) +
                      static_cast<u64>(asset.indices.size() * sizeof(u32)) +
                      static_cast<u64>(asset.clusters.size() * sizeof(VGeoCluster)) +
                      static_cast<u64>(asset.rt_indices.size() * sizeof(u32)) +
                      static_cast<u64>(asset.slices.size() * sizeof(VGeoMaterialSlice)) +
                      static_cast<u64>(asset.compact_vertices.size() * sizeof(VGeoCompactVertex)) +
                      static_cast<u64>(asset.compact_triangles.size() * sizeof(u8)) +
                      static_cast<u64>(pages_disk.size() * sizeof(VGeoPageInfo));
    for (VGeoPageInfo& pg : pages_disk) {
        pg.disk_offset = blob_cursor;
        pg.disk_bytes = pg.compact_vert_count * static_cast<u32>(sizeof(VGeoCompactVertex)) + pg.compact_tri_bytes;
        blob_cursor += pg.disk_bytes;
    }

    write_span(&h, sizeof(h));
    write_span(asset.vertices.data(), asset.vertices.size() * sizeof(Vertex));
    write_span(asset.indices.data(), asset.indices.size() * sizeof(u32));
    write_span(asset.clusters.data(), asset.clusters.size() * sizeof(VGeoCluster));
    write_span(asset.rt_indices.data(), asset.rt_indices.size() * sizeof(u32));
    write_span(asset.slices.data(), asset.slices.size() * sizeof(VGeoMaterialSlice));
    write_span(asset.compact_vertices.data(), asset.compact_vertices.size() * sizeof(VGeoCompactVertex));
    write_span(asset.compact_triangles.data(), asset.compact_triangles.size() * sizeof(u8));
    write_span(pages_disk.data(), pages_disk.size() * sizeof(VGeoPageInfo));
    // Trailing page-interleaved streaming blobs for single-seek O(1) read_vgeo_page()!
    for (const VGeoPageInfo& pg : pages_disk) {
        if (pg.compact_vert_count > 0) {
            write_span(&asset.compact_vertices[pg.compact_vert_offset],
                       static_cast<usize>(pg.compact_vert_count) * sizeof(VGeoCompactVertex));
        }
        if (pg.compact_tri_bytes > 0) {
            write_span(&asset.compact_triangles[pg.compact_tri_offset], pg.compact_tri_bytes);
        }
    }
    const bool ok = f.good();
    f.close();
    if (!ok) {
        std::error_code ec;
        std::filesystem::remove(cache_path, ec);
    }
    return ok;
}

bool load_vgeo_cache(const std::filesystem::path& cache_path, u64 source_size, i64 source_mtime,
                     f32 scale_fingerprint, VGeoAsset& out) {
    std::vector<char> io_buf(4ull << 20); // 4 MB sequential NVMe read buffer
    std::ifstream f;
    f.rdbuf()->pubsetbuf(io_buf.data(), static_cast<std::streamsize>(io_buf.size()));
    f.open(cache_path, std::ios::binary);
    if (!f) return false;
    VGeoFileHeader h{};
    f.read(reinterpret_cast<char*>(&h), sizeof(h));
    if (!f || h.magic != kVGeoMagic || h.version != kVGeoVersion ||
        h.source_size != source_size || h.source_mtime != source_mtime ||
        std::fabs(h.scale_fingerprint - scale_fingerprint) > 1e-5f ||
        h.vertex_count == 0 || h.cluster_count == 0 || h.slice_count == 0) {
        return false;
    }
    out = {};
    out.vertices.resize(h.vertex_count);
    out.indices.resize(h.index_count);
    out.clusters.resize(h.cluster_count);
    out.rt_indices.resize(h.rt_index_count);
    out.slices.resize(h.slice_count);
    out.compact_vertices.resize(h.compact_vertex_count);
    out.compact_triangles.resize(h.compact_triangle_count);
    out.pages.resize(h.page_count);
    auto read_span = [&](void* ptr, usize bytes) {
        if (bytes > 0) f.read(static_cast<char*>(ptr), static_cast<std::streamsize>(bytes));
    };
    read_span(out.vertices.data(), out.vertices.size() * sizeof(Vertex));
    read_span(out.indices.data(), out.indices.size() * sizeof(u32));
    read_span(out.clusters.data(), out.clusters.size() * sizeof(VGeoCluster));
    read_span(out.rt_indices.data(), out.rt_indices.size() * sizeof(u32));
    read_span(out.slices.data(), out.slices.size() * sizeof(VGeoMaterialSlice));
    read_span(out.compact_vertices.data(), out.compact_vertices.size() * sizeof(VGeoCompactVertex));
    read_span(out.compact_triangles.data(), out.compact_triangles.size() * sizeof(u8));
    read_span(out.pages.data(), out.pages.size() * sizeof(VGeoPageInfo));
    if (!f) {
        out = {};
        return false;
    }
    out.bounds_min = {h.bounds_min[0], h.bounds_min[1], h.bounds_min[2]};
    out.bounds_max = {h.bounds_max[0], h.bounds_max[1], h.bounds_max[2]};
    out.leaf_triangles = h.leaf_triangles;
    out.total_triangles = h.total_triangles;
    out.max_level = h.max_level;
    return true;
}

bool read_vgeo_page(const std::filesystem::path& cache_path, const VGeoPageInfo& page,
                    std::vector<VGeoCompactVertex>& out_verts, std::vector<u8>& out_tris) {
    if (page.disk_offset == 0 || page.disk_bytes == 0) {
        return false;
    }
    std::ifstream f(cache_path, std::ios::binary);
    if (!f) {
        return false;
    }
    f.seekg(static_cast<std::streamoff>(page.disk_offset), std::ios::beg);
    if (!f) {
        return false;
    }
    out_verts.resize(page.compact_vert_count);
    out_tris.resize(page.compact_tri_bytes);
    if (page.compact_vert_count > 0) {
        f.read(reinterpret_cast<char*>(out_verts.data()),
               static_cast<std::streamsize>(static_cast<usize>(page.compact_vert_count) * sizeof(VGeoCompactVertex)));
    }
    if (page.compact_tri_bytes > 0) {
        f.read(reinterpret_cast<char*>(out_tris.data()), static_cast<std::streamsize>(page.compact_tri_bytes));
    }
    return f.good();
}

VGeoStreamPool::VGeoStreamPool(usize vram_budget_bytes) noexcept : budget_bytes_(vram_budget_bytes) {}

void VGeoStreamPool::register_asset(u32 asset_id, std::span<const VGeoPageInfo> pages,
                                    std::filesystem::path /*cache_path*/) {
    entries_.reserve(entries_.size() + pages.size());
    for (u32 pi = 0; pi < static_cast<u32>(pages.size()); ++pi) {
        const VGeoPageInfo& pg = pages[pi];
        PageEntry e{};
        e.asset_id = asset_id;
        e.page_idx = pi;
        e.bytes = pg.disk_bytes > 0
                      ? pg.disk_bytes
                      : (pg.compact_vert_count * static_cast<u32>(sizeof(VGeoCompactVertex)) + pg.compact_tri_bytes);
        e.is_root = (pg.is_root != 0u);
        // Root pages stay permanently resident from frame 0 -> ZERO pop-in!
        e.resident = e.is_root;
        if (e.resident) {
            resident_bytes_ += e.bytes;
        }
        entries_.push_back(e);
    }
}

bool VGeoStreamPool::request_page(u32 asset_id, u32 page_idx, u64 frame_idx) {
    for (PageEntry& e : entries_) {
        if (e.asset_id == asset_id && e.page_idx == page_idx) {
            e.last_used_frame = frame_idx;
            if (e.resident) {
                return true;
            }
            ++page_faults_;
            e.resident = true;
            resident_bytes_ += e.bytes;
            evict_to_budget(frame_idx);
            return e.resident;
        }
    }
    return false;
}

bool VGeoStreamPool::is_page_resident(u32 asset_id, u32 page_idx) const noexcept {
    for (const PageEntry& e : entries_) {
        if (e.asset_id == asset_id && e.page_idx == page_idx) {
            return e.resident;
        }
    }
    return false;
}

u32 VGeoStreamPool::evict_to_budget(u64 current_frame) noexcept {
    u32 evicted = 0;
    while (resident_bytes_ > budget_bytes_) {
        usize victim = ~usize{0};
        u64 oldest_frame = UINT64_MAX;
        for (usize i = 0; i < entries_.size(); ++i) {
            const PageEntry& e = entries_[i];
            if (!e.resident || e.is_root || e.last_used_frame == current_frame) {
                continue;
            }
            if (e.last_used_frame < oldest_frame) {
                oldest_frame = e.last_used_frame;
                victim = i;
            }
        }
        // If every resident non-root page was touched this exact frame, allow evicting any non-root page to respect hard cap.
        if (victim == ~usize{0}) {
            for (usize i = 0; i < entries_.size(); ++i) {
                const PageEntry& e = entries_[i];
                if (e.resident && !e.is_root) {
                    victim = i;
                    break;
                }
            }
        }
        if (victim == ~usize{0}) {
            break; // Only pinned root pages remain
        }
        entries_[victim].resident = false;
        resident_bytes_ = (resident_bytes_ > entries_[victim].bytes) ? (resident_bytes_ - entries_[victim].bytes) : 0;
        ++evictions_;
        ++evicted;
    }
    return evicted;
}

VGeoStreamStats VGeoStreamPool::stats() const noexcept {
    VGeoStreamStats st{};
    st.total_pages = static_cast<u32>(entries_.size());
    for (const PageEntry& e : entries_) {
        if (e.resident) {
            ++st.resident_pages;
        }
    }
    st.resident_bytes = resident_bytes_;
    st.vram_budget_bytes = budget_bytes_;
    st.page_faults = page_faults_;
    st.evictions = evictions_;
    return st;
}

} // namespace nova::renderer
