#include "nova/renderer/smart_building.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>

#define CHECK(cond, ...)                                                                                   \
    do {                                                                                                   \
        if (!(cond)) {                                                                                     \
            std::fprintf(stderr, "FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond);                          \
            std::fprintf(stderr, __VA_ARGS__);                                                             \
            std::fprintf(stderr, "\n");                                                                    \
            std::exit(1);                                                                                  \
        }                                                                                                  \
    } while (0)

using namespace nova;
using namespace nova::renderer;

namespace {

bool is_watertight_2manifold(const PolyMesh& pm, const char* label) {
    CHECK(!pm.vertices.empty() && !pm.faces.empty(), "%s: empty mesh", label);
    for (const auto& v : pm.vertices) {
        CHECK(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z), "%s: non-finite vertex", label);
    }

    auto dir_key = [](u32 a, u32 b) -> u64 {
        return (static_cast<u64>(a) << 32u) | static_cast<u64>(b);
    };

    // Each oriented half-edge (u -> v) must appear once, and its twin (v -> u) must exist.
    // Note: separate closed boxes appended into one PolyMesh are each watertight 2-manifolds.
    std::unordered_map<u64, u32> half_edges;
    half_edges.reserve(pm.faces.size() * 4u);
    for (const auto& f : pm.faces) {
        const usize k = f.verts.size();
        CHECK(k >= 3u, "%s: degenerate face with <3 verts", label);
        for (usize i = 0; i < k; ++i) {
            const u32 a = f.verts[i];
            const u32 b = f.verts[(i + 1u) % k];
            CHECK(a < pm.vertices.size() && b < pm.vertices.size(), "%s: out-of-range vert", label);
            CHECK(a != b, "%s: zero-length edge", label);
            ++half_edges[dir_key(a, b)];
        }
    }
    for (const auto& [k, cnt] : half_edges) {
        const u32 a = static_cast<u32>(k >> 32u);
        const u32 b = static_cast<u32>(k & 0xffffffffull);
        CHECK(cnt == 1u, "%s: non-manifold half-edge %u->%u count=%u", label, a, b, cnt);
        auto twin = half_edges.find(dir_key(b, a));
        CHECK(twin != half_edges.end() && twin->second == 1u,
              "%s: boundary/open hole on half-edge %u->%u", label, a, b);
    }
    return true;
}

} // namespace

int main() {
    BuildingBlueprint bp;
    bp.nodes = {{-3.0f, -2.5f}, {3.0f, -2.5f}, {3.0f, 2.5f}, {-3.0f, 2.5f}};
    bp.closed = true;
    bp.base_y = 0.0f;
    bp.openings = {
        {0u, OpeningKind::Door,       0.30f, 0.00f, 1.10f, 2.20f},
        {0u, OpeningKind::LargeGlass, 0.72f, 0.75f, 2.00f, 1.50f},
        {1u, OpeningKind::Window,     0.50f, 0.90f, 1.40f, 1.30f},
        {2u, OpeningKind::Window,     0.50f, 0.90f, 1.40f, 1.30f},
    };
    bp.props = {
        {0u, BuildingPropKind::WallSconce,  0.15f, 2.15f, {-2.1f, 2.15f, -2.64f}, {0, 0, -1}, 1.0f},
        {0u, BuildingPropKind::Railing,     0.72f, 0.00f, { 1.3f, 0.26f, -3.10f}, {0, 0, -1}, 2.0f},
        {0u, BuildingPropKind::PottedPlant, 0.45f, 0.00f, {-0.3f, 0.26f, -3.00f}, {0, 0, -1}, 0.5f},
    };

    const PolyMesh found = build_building_foundations(bp);
    const PolyMesh walls = build_building_walls(bp);
    const PolyMesh roof  = build_building_roof(bp);
    const PolyMesh ins   = build_building_inserts(bp);
    std::vector<math::Vec3> sconce_lights;
    const PolyMesh props = build_building_props(bp, &sconce_lights);

    CHECK(is_watertight_2manifold(found, "foundations"), "foundations failed");
    CHECK(is_watertight_2manifold(walls, "walls_with_openings"), "walls failed");
    CHECK(is_watertight_2manifold(roof,  "roof"), "roof failed");
    CHECK(is_watertight_2manifold(ins,   "inserts"), "inserts failed");
    CHECK(is_watertight_2manifold(props, "props"), "props failed");
    CHECK(sconce_lights.size() == 1u, "expected 1 sconce light anchor");

    // Verify raycast hits wall 0 cleanly
    const WallHitResult hit = raycast_building_walls(bp, {0.0f, 1.5f, -6.0f}, {0.0f, 0.0f, 1.0f});
    CHECK(hit.hit && hit.wall_index == 0u, "raycast failed to hit wall 0");

    // Verify PolyMesh GPU export produces valid MeshData for all slots
    const MeshData md_walls = walls.to_mesh_data();
    const MeshData md_glass = ins.to_mesh_data({1, 1, 1, 0}, 1);
    CHECK(!md_walls.vertices.empty() && !md_walls.indices.empty(), "empty wall MeshData");
    CHECK(!md_glass.vertices.empty() && !md_glass.indices.empty(), "empty glass MeshData");

    // Verify non-convex L-shaped footprint ear-clipping (floor + offset overhanging roof + mitered walls!)
    {
        BuildingBlueprint lbp;
        lbp.nodes = {{0, 0}, {6, 0}, {6, 2.5f}, {3, 2.5f}, {3, 5.5f}, {0, 5.5f}};
        lbp.closed = true;
        lbp.openings = {{0u, OpeningKind::Door, 0.5f, 0.0f, 1.2f, 2.2f}};
        CHECK(is_watertight_2manifold(build_building_foundations(lbp), "L_foundations"), "L foundations failed");
        CHECK(is_watertight_2manifold(build_building_walls(lbp),       "L_walls"),       "L walls failed");
        CHECK(is_watertight_2manifold(build_building_roof(lbp),        "L_roof"),        "L roof failed");
    }

    std::printf("smart_building_tests: all passed (walls=%zu faces, inserts=%zu faces, props=%zu faces)\n",
                walls.faces.size(), ins.faces.size(), props.faces.size());
    return 0;
}
