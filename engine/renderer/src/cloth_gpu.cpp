#include "nova/renderer/cloth_gpu.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace nova::renderer {

namespace {
u32 ceil_div(u32 a, u32 b) noexcept { return (a + b - 1) / b; }
u32 fbits(f32 v) noexcept { return std::bit_cast<u32>(v); }

struct RawCons {
    u32 a, b; // original (row-major) node indices
    f32 rest, compliance;
};
} // namespace

const char* cloth_kernel_entry(ClothKernel k) noexcept {
    switch (k) {
    case ClothKernel::Predict: return "clPredictCS";
    case ClothKernel::PatchSolve: return "clPatchSolveCS";
    case ClothKernel::BorderCorrect: return "clBorderCorrectCS";
    case ClothKernel::BorderApply: return "clBorderApplyCS";
    case ClothKernel::Collide: return "clCollideCS";
    case ClothKernel::Finalize: return "clFinalizeCS";
    case ClothKernel::Normals: return "clNormalsCS";
    case ClothKernel::Carry: return "clCarryCS";
    case ClothKernel::WriteVerts: return "clWriteVertsCS";
    }
    return "";
}

ClothGpuTopology build_cloth_gpu_topology(const ClothGpuGridDesc& d) {
    ClothGpuTopology t{};
    const u32 C = d.columns, R = d.rows;
    const u32 n = C * R;
    if (C < 2 || R < 2 || d.rest.size() != n) return t;
    const bool has_pins = d.pinned.size() == n;

    // ---- patches: kClothPatchSide x kClothPatchSide tiles, nodes renumbered contiguously per patch
    const u32 pcx = ceil_div(C, kClothPatchSide), pcy = ceil_div(R, kClothPatchSide);
    t.patches = pcx * pcy;
    t.nodes = n;
    t.order.resize(n);
    t.gpu_of.resize(n);
    std::vector<u32> patch_first(t.patches + 1, 0);
    std::vector<u32> patch_of(n);
    {
        u32 g = 0;
        for (u32 py = 0; py < pcy; ++py)
            for (u32 px = 0; px < pcx; ++px) {
                const u32 pid = py * pcx + px;
                patch_first[pid] = g;
                for (u32 r = py * kClothPatchSide; r < std::min(R, (py + 1) * kClothPatchSide); ++r)
                    for (u32 c = px * kClothPatchSide; c < std::min(C, (px + 1) * kClothPatchSide); ++c) {
                        const u32 o = r * C + c;
                        t.order[g] = o;
                        t.gpu_of[o] = g;
                        patch_of[o] = pid;
                        ++g;
                    }
            }
        patch_first[t.patches] = g;
    }

    // ---- constraints: structural, shear (both diagonals), skip-one bend
    std::vector<RawCons> raw;
    raw.reserve(static_cast<usize>(n) * 6);
    auto add = [&](u32 a, u32 b, f32 compliance) {
        const math::Vec3 dv = d.rest[a] - d.rest[b];
        raw.push_back({a, b, math::length(dv), compliance});
    };
    for (u32 r = 0; r < R; ++r)
        for (u32 c = 0; c < C; ++c) {
            const u32 i = r * C + c;
            if (c + 1 < C) add(i, i + 1, d.stretch_compliance);
            if (r + 1 < R) add(i, i + C, d.stretch_compliance);
            if (c + 1 < C && r + 1 < R) { add(i, i + C + 1, d.shear_compliance); add(i + 1, i + C, d.shear_compliance); }
            if (c + 2 < C) add(i, i + 2, d.bend_compliance);
            if (r + 2 < R) add(i, i + 2 * C, d.bend_compliance);
        }

    // ---- split into patch-internal (coloured) and border constraints; deterministic greedy colouring
    std::vector<std::vector<RawCons>> per_patch(t.patches);
    std::vector<RawCons> border;
    for (const RawCons& rc : raw) {
        const u32 pa = patch_of[rc.a], pb = patch_of[rc.b];
        if (pa == pb) per_patch[pa].push_back(rc);
        else border.push_back(rc);
    }
    t.patch.assign(static_cast<usize>(t.patches) * kPatchRecordU4, {0, 0, 0, 0});
    std::vector<u16> used(n, 0); // per node colour mask (kClothMaxColors <= 16)
    for (u32 pid = 0; pid < t.patches; ++pid) {
        auto& list = per_patch[pid];
        std::array<std::vector<RawCons>, kClothMaxColors> by_color;
        u32 kept = 0;
        for (const RawCons& rc : list) {
            const u16 m = static_cast<u16>(used[rc.a] | used[rc.b]);
            u32 col = 0;
            while (col < kClothMaxColors && (m & (1u << col))) ++col;
            if (col >= kClothMaxColors || kept >= kClothPatchMaxConstraints) { border.push_back(rc); continue; }
            used[rc.a] = static_cast<u16>(used[rc.a] | (1u << col));
            used[rc.b] = static_cast<u16>(used[rc.b] | (1u << col));
            by_color[col].push_back(rc);
            ++kept;
        }
        const u32 cfirst = static_cast<u32>(t.cons.size());
        u32 colors = 0, end = 0;
        std::array<u32, kClothMaxColors> ends{};
        for (u32 col = 0; col < kClothMaxColors; ++col) {
            if (by_color[col].empty()) continue;
            for (const RawCons& rc : by_color[col])
                t.cons.push_back({t.gpu_of[rc.a], t.gpu_of[rc.b], fbits(rc.rest), fbits(rc.compliance)});
            end += static_cast<u32>(by_color[col].size());
            ends[colors++] = end;
        }
        t.max_colors = std::max(t.max_colors, colors);
        auto& rec = t.patch;
        const usize base = static_cast<usize>(pid) * kPatchRecordU4;
        rec[base + 0] = {patch_first[pid], patch_first[pid + 1] - patch_first[pid], cfirst, end};
        rec[base + 1] = {colors, 0, 0, 0};
        for (u32 k = 0; k < kClothMaxColors; ++k) rec[base + 2 + k / 4][k % 4] = ends[k];
    }

    // ---- border constraints + CSR (node -> 2*constraint + side), fixed order = deterministic gather
    for (const RawCons& rc : border)
        t.border.push_back({t.gpu_of[rc.a], t.gpu_of[rc.b], fbits(rc.rest), fbits(rc.compliance)});
    {
        std::vector<u32> cnt(n + 1, 0);
        for (const auto& b : t.border) { ++cnt[b[0] + 1]; ++cnt[b[1] + 1]; }
        for (u32 i = 0; i < n; ++i) cnt[i + 1] += cnt[i];
        t.node_csr = cnt;
        t.node_refs.assign(t.border.size() * 2, 0);
        std::vector<u32> fill(cnt.begin(), cnt.end() - 1);
        for (u32 k = 0; k < t.border.size(); ++k) {
            t.node_refs[fill[t.border[k][0]]++] = 2 * k;
            t.node_refs[fill[t.border[k][1]]++] = 2 * k + 1;
        }
    }

    // ---- triangles + node -> triangle CSR for normals
    for (u32 r = 0; r + 1 < R; ++r)
        for (u32 c = 0; c + 1 < C; ++c) {
            const u32 i = r * C + c;
            t.tris.push_back({t.gpu_of[i], t.gpu_of[i + C], t.gpu_of[i + 1], 0});
            t.tris.push_back({t.gpu_of[i + 1], t.gpu_of[i + C], t.gpu_of[i + C + 1], 0});
        }
    t.triangles = static_cast<u32>(t.tris.size());
    {
        std::vector<u32> cnt(n + 1, 0);
        for (const auto& tr : t.tris) for (int k = 0; k < 3; ++k) ++cnt[tr[k] + 1];
        for (u32 i = 0; i < n; ++i) cnt[i + 1] += cnt[i];
        t.node_tri_csr = cnt;
        t.node_tris.assign(t.tris.size() * 3, 0);
        std::vector<u32> fill(cnt.begin(), cnt.end() - 1);
        for (u32 k = 0; k < t.tris.size(); ++k)
            for (int j = 0; j < 3; ++j) t.node_tris[fill[t.tris[k][j]]++] = k;
    }
    (void)has_pins; // pins are carried by Pos.w = inv_mass (host upload), not by the topology
    t.valid = true;
    return t;
}

ClothGpuPlan build_cloth_frame_plan(const ClothGpuTopology& topo, const ClothFrameParams& p) {
    ClothGpuPlan plan{};
    if (!topo.valid || !(p.dt > 0.0f)) return plan;
    const u32 subs = std::clamp(p.substeps, 1u, 40u);
    const f32 h = p.dt / static_cast<f32>(subs);
    auto& s = plan.sim;
    s.step[0] = h;
    s.step[1] = 1.0f / h;
    s.step[2] = h * h;
    s.step[3] = std::pow(std::clamp(1.0f - p.damping, 0.75f, 1.0f), h * 60.0f);
    s.gravity[0] = p.gravity.x; s.gravity[1] = p.gravity.y; s.gravity[2] = p.gravity.z; s.gravity[3] = p.ground_y;
    s.wind[0] = p.wind.x; s.wind[1] = p.wind.y; s.wind[2] = p.wind.z; s.wind[3] = p.aero_k;
    s.contact[0] = p.margin;
    s.contact[1] = p.margin + 0.5f * p.spacing;
    s.contact[2] = std::clamp(p.friction, 0.0f, 1.0f);
    s.contact[3] = std::max(0.06f, 0.48f * p.spacing);
    s.counts[0] = topo.nodes;
    s.counts[1] = topo.patches;
    s.counts[2] = static_cast<u32>(topo.border.size());
    s.counts[3] = std::min(p.colliders, kClothMaxColliders);
    s.counts2[0] = topo.triangles;
    s.counts2[1] = std::clamp(p.patch_iterations, 1u, 8u);
    s.counts2[2] = subs;
    s.counts2[3] = fbits(std::clamp(p.stretch_damping, 0.0f, 1.0f));
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c) s.carry[r][c] = p.carry_delta.m[c][r]; // column-major Mat4 -> row-major 3x4

    const u32 gn = ceil_div(topo.nodes, kClothGroupSize);
    const u32 gb = ceil_div(static_cast<u32>(topo.border.size()), kClothGroupSize);
    auto push = [&](ClothKernel k, u32 groups, u32 sub) {
        if (groups == 0) return;
        ClothDispatch dsp{k, {groups, 1, 1}, {}, true};
        dsp.push.substep = sub;
        plan.dispatches.push_back(dsp);
    };
    if (p.carry) push(ClothKernel::Carry, gn, 0);
    for (u32 i = 0; i < subs; ++i) {
        push(ClothKernel::Predict, gn, i);
        push(ClothKernel::PatchSolve, topo.patches, i);
        if (gb) { push(ClothKernel::BorderCorrect, gb, i); push(ClothKernel::BorderApply, gn, i); }
        push(ClothKernel::Collide, gn, i);
        push(ClothKernel::Finalize, gn, i);
    }
    push(ClothKernel::Normals, gn, subs);
    if (p.write_vertices) push(ClothKernel::WriteVerts, gn, subs);
    plan.valid = true;
    return plan;
}

ClothGpuCollider make_cloth_gpu_sphere(const math::Vec3& c, f32 r) noexcept {
    ClothGpuCollider o{};
    o.a[0] = c.x; o.a[1] = c.y; o.a[2] = c.z; o.a[3] = std::bit_cast<f32>(static_cast<u32>(ClothGpuColliderType::Sphere));
    o.b[0] = r;
    return o;
}

ClothGpuCollider make_cloth_gpu_box(const math::Vec3& c, const math::Vec3& he, const math::Vec3& ax,
                                    const math::Vec3& ay) noexcept {
    ClothGpuCollider o{};
    o.a[0] = c.x; o.a[1] = c.y; o.a[2] = c.z; o.a[3] = std::bit_cast<f32>(static_cast<u32>(ClothGpuColliderType::Box));
    o.b[0] = std::abs(he.x); o.b[1] = std::abs(he.y); o.b[2] = std::abs(he.z);
    o.c[0] = ax.x; o.c[1] = ax.y; o.c[2] = ax.z;
    o.d[0] = ay.x; o.d[1] = ay.y; o.d[2] = ay.z;
    return o;
}

ClothGpuCollider make_cloth_gpu_cylinder(const math::Vec3& c, const math::Vec3& axis, f32 radius, f32 hh) noexcept {
    ClothGpuCollider o{};
    o.a[0] = c.x; o.a[1] = c.y; o.a[2] = c.z; o.a[3] = std::bit_cast<f32>(static_cast<u32>(ClothGpuColliderType::Cylinder));
    o.b[0] = radius; o.b[1] = hh;
    o.c[0] = axis.x; o.c[1] = axis.y; o.c[2] = axis.z;
    return o;
}

} // namespace nova::renderer
