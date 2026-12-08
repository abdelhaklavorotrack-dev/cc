#include "nova/gameplay/ai_pawn.hpp"
#include "nova/gameplay/navmesh.hpp"
#include "nova/gameplay/pawn_system.hpp"

#include <doctest/doctest.h>

#include <cmath>

using nova::f32;
using nova::math::Vec3;

namespace {

void add_quad(nova::gameplay::NavMeshBuildInput& in, const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d) {
    const nova::u32 base = static_cast<nova::u32>(in.vertices.size());
    in.vertices.push_back(a);
    in.vertices.push_back(b);
    in.vertices.push_back(c);
    in.vertices.push_back(d);
    in.indices.push_back(base + 0);
    in.indices.push_back(base + 1);
    in.indices.push_back(base + 2);
    in.indices.push_back(base + 0);
    in.indices.push_back(base + 2);
    in.indices.push_back(base + 3);
}

} // namespace

TEST_CASE("navmesh: open floor produces smooth straight path") {
    nova::gameplay::NavMeshBuildInput in{};
    in.ground_height_fn = [](f32, f32) { return 0.0f; };
    nova::gameplay::NavMeshConfig cfg{};
    cfg.bounds_min = {-12.0f, -2.0f, -12.0f};
    cfg.bounds_max = { 12.0f,  6.0f,  12.0f};
    cfg.cell_size = 0.5f;

    nova::gameplay::NavMesh nav;
    REQUIRE(nav.build(in, cfg));
    CHECK(nav.stats().node_count > 100u);
    CHECK(nav.stats().max_floor_layers == 1u);

    const auto path = nav.find_path({-8.0f, 0.0f, -8.0f}, {8.0f, 0.0f, 8.0f});
    REQUIRE(path.size() >= 2u);
    CHECK(path.size() <= 4u); // string pulling collapses straight segments
    CHECK(nova::math::length(path.back() - Vec3{8.0f, 0.0f, 8.0f}) < 0.75f);
}

TEST_CASE("navmesh: routes cleanly through a doorway around an interior building wall") {
    nova::gameplay::NavMeshBuildInput in{};
    in.ground_height_fn = [](f32, f32) { return 0.0f; };
    // Dividing wall along X=0 from Z=-10 to Z=+10 with a 2.0m doorway gap at Z in [4.0, 6.0]!
    // Left wall segment: Z in [-10, 4.0]
    in.boxes.push_back({{0.0f, 1.5f, -3.0f}, {0.35f, 1.5f, 7.0f}, false});
    // Right wall segment: Z in [6.0, 10.0]
    in.boxes.push_back({{0.0f, 1.5f,  8.0f}, {0.35f, 1.5f, 2.0f}, false});

    nova::gameplay::NavMeshConfig cfg{};
    cfg.bounds_min = {-10.0f, -2.0f, -10.0f};
    cfg.bounds_max = { 10.0f,  6.0f,  10.0f};
    cfg.cell_size = 0.4f;

    nova::gameplay::NavMesh nav;
    REQUIRE(nav.build(in, cfg));

    // Start on left side (-5, 0, -4), Goal on right side (+5, 0, -4) -> MUST detour up to Z ~ 5.0 doorway!
    const auto path = nav.find_path({-5.0f, 0.0f, -4.0f}, {5.0f, 0.0f, -4.0f});
    REQUIRE(path.size() >= 3u);
    CHECK(nova::math::length(path.back() - Vec3{5.0f, 0.0f, -4.0f}) < 0.75f);

    bool passed_through_door = false;
    for (const Vec3& wp : path) {
        if (wp.z > 3.5f && wp.z < 6.5f) {
            passed_through_door = true;
        }
    }
    CHECK(passed_through_door);
}

TEST_CASE("navmesh: multi-floor building climbs stairs from Floor 1 to Floor 2") {
    nova::gameplay::NavMeshBuildInput in{};
    // Floor 1 at y = 0.0 (X in [-6, 6], Z in [-6, 6])
    add_quad(in, {-6.0f, 0.0f, -6.0f}, {6.0f, 0.0f, -6.0f}, {6.0f, 0.0f, 6.0f}, {-6.0f, 0.0f, 6.0f});
    // Floor 2 at y = 3.0 (X in [-6, 6], Z in [-6, 2]) -> directly above Floor 1 with 3.0m headroom (> 1.75m)!
    add_quad(in, {-6.0f, 3.0f, -6.0f}, {6.0f, 3.0f, -6.0f}, {6.0f, 3.0f, 2.0f}, {-6.0f, 3.0f, 2.0f});
    // Walkable ramp/stairs connecting Floor 1 (Z=5.5, y=0) up to Floor 2 (Z=1.5, y=3.0) along X in [-1.5, 1.5]
    // Slope = atan(3.0 / 4.0) = 36.87 deg (< 46 deg max_slope)
    add_quad(in, {-1.5f, 0.0f, 5.5f}, {1.5f, 0.0f, 5.5f}, {1.5f, 3.0f, 1.5f}, {-1.5f, 3.0f, 1.5f});

    nova::gameplay::NavMeshConfig cfg{};
    cfg.bounds_min = {-8.0f, -1.0f, -8.0f};
    cfg.bounds_max = { 8.0f,  6.0f,  8.0f};
    cfg.cell_size = 0.4f;
    cfg.cell_height = 0.15f;
    cfg.max_climb = 0.55f;

    nova::gameplay::NavMesh nav;
    REQUIRE(nav.build(in, cfg));
    CHECK(nav.stats().max_floor_layers >= 2u);

    // Path from Floor 1 (-4, 0, -4) directly underneath Floor 2 -> up the ramp -> to Floor 2 (-4, 3, -4)!
    const auto path = nav.find_path({-4.0f, 0.0f, -4.0f}, {-4.0f, 3.0f, -4.0f});
    REQUIRE(path.size() >= 3u);
    CHECK(std::abs(path.front().y - 0.0f) < 0.35f);
    CHECK(std::abs(path.back().y - 3.0f) < 0.35f);
    CHECK(nova::math::length(path.back() - Vec3{-4.0f, 3.0f, -4.0f}) < 0.85f);
}

TEST_CASE("navmesh: AiPawnBrain follows NavMesh waypoints around an opaque wall") {
    nova::gameplay::NavMeshBuildInput in{};
    in.ground_height_fn = [](f32, f32) { return 0.0f; };
    in.boxes.push_back({{0.0f, 1.5f, -3.0f}, {0.35f, 1.5f, 7.0f}, false});
    in.boxes.push_back({{0.0f, 1.5f,  8.0f}, {0.35f, 1.5f, 2.0f}, false});

    nova::gameplay::NavMeshConfig cfg{};
    cfg.bounds_min = {-10.0f, -2.0f, -10.0f};
    cfg.bounds_max = { 10.0f,  6.0f,  10.0f};
    cfg.cell_size = 0.4f;

    nova::gameplay::NavMesh nav;
    REQUIRE(nav.build(in, cfg));

    nova::gameplay::PawnSystem pawn;
    pawn.begin_play({-4.0f, 0.0f, -3.0f}, 0.0f);
    nova::gameplay::AiPawnBrain brain;
    brain.reset({-4.0f, 0.0f, -3.0f}, 0.0f, 123u);
    brain.alert_to({4.0f, 0.0f, -3.0f}); // Threat is behind the wall -> must route through Z=5 doorway!

    nova::gameplay::AiWorldQuery awq{};
    awq.line_of_sight = [](const Vec3&, const Vec3&) { return false; }; // opaque wall
    awq.find_path = [&](const Vec3& a, const Vec3& b) { return nav.find_path(a, b); };

    nova::gameplay::AiTargetInfo tgt{};
    tgt.feet = {4.0f, 0.0f, -3.0f};
    tgt.alive = true;

    nova::gameplay::PawnInputState in_state{};
    std::vector<nova::gameplay::AiShot> shots;
    brain.think(0.016f, pawn, tgt, awq, in_state, shots);

    CHECK(brain.state() == nova::gameplay::AiState::Investigate);
    REQUIRE(brain.current_path().size() >= 3u);
    // AI should be actively steering toward the doorway (non-zero movement input)
    const f32 move_mag = std::hypot(in_state.move_axis.x, in_state.move_axis.y);
    CHECK(move_mag > 0.5f);
}
