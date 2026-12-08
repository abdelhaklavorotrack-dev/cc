// CPU-side checks of the GPU cloth contract (topology + plan). No GPU needed.
#include "nova/renderer/cloth_gpu.hpp"

#include <bit>
#include <cmath>
#include <cstdio>
#include <set>

using namespace nova;
using namespace nova::renderer;

static int g_fail = 0;
#define CHECK(cond, ...)                                                    \
    do {                                                                    \
        if (!(cond)) {                                                      \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__);                \
            std::printf(__VA_ARGS__);                                       \
            std::printf("\n");                                              \
            ++g_fail;                                                       \
        }                                                                   \
    } while (0)

static ClothGpuGridDesc grid(u32 c, u32 r, f32 s) {
    ClothGpuGridDesc d;
    d.columns = c; d.rows = r; d.spacing = s;
    for (u32 y = 0; y < r; ++y)
        for (u32 x = 0; x < c; ++x) d.rest.push_back({static_cast<f32>(x) * s, 0.0f, static_cast<f32>(y) * s});
    d.pinned.assign(static_cast<usize>(c) * r, 0);
    return d;
}

int main() {
    const auto d = grid(100, 70, 0.05f);
    const auto t = build_cloth_gpu_topology(d);
    CHECK(t.valid, "topology invalid");
    CHECK(t.nodes == 7000 && t.patches == 4 * 3, "nodes %u patches %u", t.nodes, t.patches);

    // 1) renumbering is a permutation and each patch's nodes are contiguous
    std::set<u32> seen(t.order.begin(), t.order.end());
    CHECK(seen.size() == t.nodes, "order is not a permutation");
    for (u32 i = 0; i < t.nodes; ++i) CHECK(t.gpu_of[t.order[i]] == i, "gpu_of/order mismatch at %u", i);

    // 2) every patch constraint references only that patch's nodes; colours never share a node
    usize internal = 0;
    for (u32 p = 0; p < t.patches; ++p) {
        const auto& rec = t.patch[static_cast<usize>(p) * kPatchRecordU4];
        const u32 first = rec[0], count = rec[1], cfirst = rec[2], ccount = rec[3];
        const u32 colors = t.patch[static_cast<usize>(p) * kPatchRecordU4 + 1][0];
        CHECK(count <= kClothPatchNodes && ccount <= kClothPatchMaxConstraints, "patch %u too big", p);
        u32 begin = 0;
        for (u32 c = 0; c < colors; ++c) {
            const u32 end = t.patch[static_cast<usize>(p) * kPatchRecordU4 + 2 + c / 4][c % 4];
            std::set<u32> nodes;
            for (u32 k = begin; k < end; ++k) {
                const auto& cs = t.cons[cfirst + k];
                CHECK(cs[0] >= first && cs[0] < first + count && cs[1] >= first && cs[1] < first + count,
                      "constraint leaves patch %u", p);
                CHECK(nodes.insert(cs[0]).second && nodes.insert(cs[1]).second, "colour %u of patch %u shares a node", c, p);
            }
            begin = end;
        }
        CHECK(begin == ccount, "colour ends do not cover patch %u", p);
        internal += ccount;
    }
    // 3) nothing lost: structural + shear + bend count
    const usize C = 100, R = 70;
    const usize expected = (C - 1) * R + C * (R - 1) + 2 * (C - 1) * (R - 1) + (C - 2) * R + C * (R - 2);
    CHECK(internal + t.border.size() == expected, "constraints lost: %zu + %zu != %zu", internal, t.border.size(), expected);
    // 4) rest lengths are correct (structural 0.05, diagonal 0.0707, bend 0.1)
    for (const auto& cs : t.cons) {
        const f32 rest = std::bit_cast<f32>(cs[2]);
        CHECK(std::abs(rest - 0.05f) < 1e-5f || std::abs(rest - 0.0707107f) < 1e-5f || std::abs(rest - 0.1f) < 1e-5f,
              "bad rest %f", rest);
    }
    // 5) CSR covers every border endpoint exactly once
    CHECK(t.node_csr.back() == t.border.size() * 2, "border CSR size");
    CHECK(t.node_tri_csr.back() == t.triangles * 3, "tri CSR size");
    // 6) plan: 6 dispatches per substep (+ normals) when there are border constraints
    ClothFrameParams fp;
    fp.substeps = 10;
    fp.spacing = 0.05f;
    const auto plan = build_cloth_frame_plan(t, fp);
    CHECK(plan.valid && plan.dispatches.size() == 10 * 6 + 2, "dispatches %zu", plan.dispatches.size());
    {
        ClothFrameParams fc = fp;
        fc.carry = true;
        fc.carry_delta = math::Mat4::identity();
        fc.carry_delta.m[3][1] = 2.0f; // translate +2 in y
        const auto pc = build_cloth_frame_plan(t, fc);
        CHECK(pc.dispatches.front().kernel == ClothKernel::Carry && pc.sim.carry[1][3] == 2.0f && pc.sim.carry[0][0] == 1.0f,
              "carry row layout");
    }
    std::printf("[cloth_gpu] nodes %u patches %u internal %zu border %zu max colours %u dispatches %zu\n", t.nodes,
                t.patches, internal, t.border.size(), t.max_colors, plan.dispatches.size());
    // 7) determinism
    const auto t2 = build_cloth_gpu_topology(d);
    CHECK(t2.cons == t.cons && t2.border == t.border && t2.patch == t.patch, "topology not deterministic");

    std::printf(g_fail ? "cloth_gpu_tests: %d FAILED\n" : "cloth_gpu_tests: all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
