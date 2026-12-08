// Smart AI pawn brain: perception, state machine, shooting, damage - driving the real pawn character.
#include "nova/gameplay/ai_pawn.hpp"
#include "nova/gameplay/pawn_system.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

using namespace nova;
using namespace nova::gameplay;

namespace {
// Box wall x 5.5..6.5, y 0..3, z -4..4
bool los_box(const math::Vec3& a, const math::Vec3& b) {
    const f32 mn[3] = {5.5f, 0.0f, -4.0f}, mx[3] = {6.5f, 3.0f, 4.0f};
    const f32 o[3] = {a.x, a.y, a.z}, d[3] = {b.x - a.x, b.y - a.y, b.z - a.z};
    f32 t0 = 0.0f, t1 = 1.0f;
    for (int k = 0; k < 3; ++k) {
        if (std::abs(d[k]) < 1e-6f) {
            if (o[k] < mn[k] || o[k] > mx[k]) return true;
            continue;
        }
        f32 ta = (mn[k] - o[k]) / d[k], tb = (mx[k] - o[k]) / d[k];
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
        if (t0 > t1) return true;
    }
    return false;
}
} // namespace

TEST_CASE("ai_pawn: damage kills, head shots count, dead stays dead") {
    AiPawnBrain b;
    b.reset({0, 0, 0}, 0.0f, 7u);
    CHECK(b.alive());
    CHECK_FALSE(b.apply_damage(34.0f, {5, 0, 0}));
    CHECK(b.state() == AiState::Combat); // shot from behind: turns to fight
    CHECK_FALSE(b.apply_damage(34.0f, {5, 0, 0}));
    CHECK(b.apply_damage(34.0f, {5, 0, 0}));
    CHECK_FALSE(b.alive());
    CHECK_FALSE(b.apply_damage(50.0f, {5, 0, 0}));
}

TEST_CASE("ai_pawn: patrols, hears a shot, fights the player in sight, respects walls") {
    const std::filesystem::path manifest =
        std::filesystem::path(NOVA_TEST_ASSET_DIR) / "Animations" / "TPS_Locomotion" / "tps_locomotion_manifest.json";
    if (!std::filesystem::exists(manifest)) return;
    PawnSystem tmpl;
    std::string err;
    REQUIRE_MESSAGE(tmpl.load_locomotion_pack(manifest, &err), err);
    PawnSystem ai = tmpl;
    ai.blueprint.clear();
    ai.animator.release_cpu_images();
    ai.camera.perspective = CameraPerspective::FirstPerson;
    AiPawnBrain br;
    br.reset({0, 0, 0}, 0.0f, 1234u);
    ai.begin_play({0, 0, 0}, 0.0f);

    PawnWorldQuery wq;
    wq.ground_height = [](f32, f32) { return 0.0f; };
    wq.gather_colliders = [](std::vector<WorldBoxCollider>& o) {
        o.push_back({{6.0f, 1.5f, 0.0f}, {0.5f, 1.5f, 4.0f}, 0.0f, SurfaceMaterialType::Concrete});
    };
    AiWorldQuery aw;
    aw.line_of_sight = los_box;

    AiTargetInfo tgt;
    tgt.feet = {9.0f, 0.0f, 0.0f}; // right behind the wall, out of sight
    bool saw_patrol_move = false, heard = false, fought = false, through_wall_shot = false;
    int shots = 0;
    for (int f = 0; f < 60 * 30; ++f) {
        const f32 t = static_cast<f32>(f) / 60.0f;
        tgt.fired_this_tick = (f == 60 * 6);
        if (t > 14.0f) tgt.feet = {2.0f, 0.0f, 12.0f}; // steps into the open
        PawnInputState in;
        std::vector<AiShot> sh;
        br.think(1.0f / 60.0f, ai, tgt, aw, in, sh);
        ai.tick(1.0f / 60.0f, in, wq);
        if (t < 6.0f && br.state() == AiState::Patrol && ai.state.horizontal_speed > 0.5f) saw_patrol_move = true;
        if (f > 60 * 6 && f < 60 * 7 && br.state() != AiState::Patrol) heard = true;
        if (br.state() == AiState::Combat && !sh.empty()) fought = true;
        for (const AiShot& s : sh) {
            ++shots;
            const math::Vec3 chest = tgt.feet + math::Vec3{0.0f, 1.3f, 0.0f};
            if (!los_box(s.origin, chest)) through_wall_shot = true;
        }
    }
    CHECK(saw_patrol_move);
    CHECK(heard);
    CHECK(fought);
    CHECK(shots > 3);
    CHECK_FALSE(through_wall_shot);
    CHECK(ai.is_armed()); // fighting with the pistol drawn
}

TEST_CASE("muscle layer: hits pick the right bone, move the body and settle back") {
    const std::filesystem::path manifest =
        std::filesystem::path(NOVA_TEST_ASSET_DIR) / "Animations" / "TPS_Locomotion" / "tps_locomotion_manifest.json";
    if (!std::filesystem::exists(manifest)) return;
    PawnSystem ps;
    std::string err;
    REQUIRE_MESSAGE(ps.load_locomotion_pack(manifest, &err), err);
    std::vector<PawnAudioEvent> aud;
    ps.state.grounded = true;
    ps.state.body_yaw = 0.0f;
    ps.state.feet_pos = {0.0f, 0.0f, 0.0f};
    for (int i = 0; i < 30; ++i) ps.animator.update(1.0f / 60.0f, ps.state, aud);
    auto head = [&] {
        const PawnSocket* s = ps.animator.find_socket("Head");
        return math::Vec3{s->world_transform.m[3][0], s->world_transform.m[3][1], s->world_transform.m[3][2]};
    };
    const math::Vec3 h0 = head();
    // body_yaw 0: draw +Z = world +X. A shot into the face from the front travels along world -X.
    const HumanoidBone b = ps.apply_hit({0.05f, 1.68f, -0.05f}, {-1.0f, 0.0f, 0.0f}, 2.0f);
    CHECK((b == HumanoidBone::Head || b == HumanoidBone::Neck));
    CHECK(ps.animator.muscle_tone() < 1.0f);
    f32 peak = 0.0f;
    for (int i = 0; i < 12; ++i) {
        ps.animator.update(1.0f / 60.0f, ps.state, aud);
        peak = std::max(peak, math::length(head() - h0));
    }
    CHECK(peak > 0.08f); // the head visibly snaps
    for (int i = 0; i < 150; ++i) ps.animator.update(1.0f / 60.0f, ps.state, aud);
    CHECK(math::length(head() - h0) < 0.03f); // muscles pulled it back to the clip
    CHECK_FALSE(ps.animator.hit_reaction_active());
}

// ---- Phase G: flee, path patrol, standing guard (no character needed: the pawn is moved by hand)
TEST_CASE("ai_pawn G: flees below its health threshold, runs away and never shoots") {
    AiPawnBrain b;
    b.config.flee_enabled = true;
    b.config.flee_health = 0.5f;
    b.reset({0, 0, 0}, 0.0f, 3u);
    CHECK_FALSE(b.apply_damage(30.0f, {10, 0, 0}));
    CHECK(b.state() == AiState::Combat);          // 70 hp: still fights
    CHECK_FALSE(b.apply_damage(30.0f, {10, 0, 0}));
    CHECK(b.state() == AiState::Flee);            // 40 hp <= 50%: runs
    CHECK(std::string(to_string(AiState::Flee)) == "Flee");

    PawnSystem pawn;
    pawn.state.feet_pos = {0, 0, 0};
    AiTargetInfo tgt;
    tgt.feet = {10.0f, 0.0f, 0.0f};
    AiWorldQuery world; // open field
    int shots = 0;
    for (int f = 0; f < 120; ++f) {
        PawnInputState in;
        std::vector<AiShot> sh;
        b.think(1.0f / 60.0f, pawn, tgt, world, in, sh);
        shots += static_cast<int>(sh.size());
        CHECK(b.state() == AiState::Flee);        // the player is in sight: keeps running
        CHECK_FALSE(in.fire_held);
        CHECK(in.sprint_held);
        // move axis is relative to look yaw: forward = (cos yaw, sin yaw), right = (-sin yaw, cos yaw)
        const f32 y = pawn.state.look_yaw;
        const math::Vec3 dir{std::cos(y) * in.move_axis.y - std::sin(y) * in.move_axis.x, 0.0f,
                             std::sin(y) * in.move_axis.y + std::cos(y) * in.move_axis.x};
        pawn.state.feet_pos = pawn.state.feet_pos + dir * 0.08f;
    }
    CHECK(shots == 0);
    CHECK(pawn.state.feet_pos.x < -3.0f);         // got away from the shooter (at +x)

    // Out of sight and far away: gives up running and searches
    tgt.alive = false;
    pawn.state.feet_pos = {-30.0f, 0.0f, 0.0f};
    for (int f = 0; f < 60 * 5; ++f) {
        PawnInputState in;
        std::vector<AiShot> sh;
        b.think(1.0f / 60.0f, pawn, tgt, world, in, sh);
    }
    CHECK(b.state() != AiState::Flee);
}

TEST_CASE("ai_pawn G: no flee without the option, even nearly dead") {
    AiPawnBrain b;
    b.reset({0, 0, 0}, 0.0f, 5u);
    CHECK_FALSE(b.apply_damage(95.0f, {4, 0, 0}));
    CHECK(b.state() == AiState::Combat);
}

namespace {
// Walks the brain's patrol: teleports the pawn along its steering until `frames` pass; records point visits.
std::vector<usize> walk_patrol(AiPawnBrain& b, PawnSystem& pawn, int frames) {
    std::vector<usize> visits;
    AiTargetInfo tgt;
    tgt.alive = false;
    AiWorldQuery world;
    usize last = b.patrol_index();
    for (int f = 0; f < frames; ++f) {
        PawnInputState in;
        std::vector<AiShot> sh;
        b.think(1.0f / 30.0f, pawn, tgt, world, in, sh);
        const f32 y = pawn.state.look_yaw;
        const math::Vec3 dir{std::cos(y) * in.move_axis.y - std::sin(y) * in.move_axis.x, 0.0f,
                             std::sin(y) * in.move_axis.y + std::cos(y) * in.move_axis.x};
        pawn.state.feet_pos = pawn.state.feet_pos + dir * 0.25f;
        if (b.patrol_index() != last) {
            visits.push_back(last);
            last = b.patrol_index();
        }
    }
    return visits;
}
} // namespace

TEST_CASE("ai_pawn G: path patrol visits its points in order (loop and back-and-forth)") {
    const std::vector<math::Vec3> pts = {{10, 0, 0}, {10, 0, 10}, {0, 0, 10}};
    for (const bool loop : {true, false}) {
        AiPawnBrain b;
        b.config.patrol_style = AiPatrolStyle::Path;
        b.config.patrol_points = pts;
        b.config.patrol_loop = loop;
        b.config.patrol_wait = 0.2f;
        b.reset({9.0f, 0, 1.0f}, 0.0f, 11u);
        CHECK(b.patrol_index() == 0u); // starts at the closest point
        PawnSystem pawn;
        pawn.state.feet_pos = {9.0f, 0, 1.0f};
        const auto v = walk_patrol(b, pawn, 30 * 40);
        REQUIRE(v.size() >= 5u);
        if (loop) {
            CHECK(v[0] == 0u); CHECK(v[1] == 1u); CHECK(v[2] == 2u); CHECK(v[3] == 0u); CHECK(v[4] == 1u);
        } else {
            CHECK(v[0] == 0u); CHECK(v[1] == 1u); CHECK(v[2] == 2u); CHECK(v[3] == 1u); CHECK(v[4] == 0u);
        }
        CHECK(b.state() == AiState::Patrol);
    }
}

TEST_CASE("ai_pawn G: a standing guard returns to its post and stays there") {
    AiPawnBrain b;
    b.config.patrol_style = AiPatrolStyle::Stand;
    b.reset({5.0f, 0, 5.0f}, 1.0f, 2u);
    PawnSystem pawn;
    pawn.state.feet_pos = {0.0f, 0, 0.0f}; // pushed away from its post
    (void)walk_patrol(b, pawn, 30 * 20);
    const math::Vec3 d = pawn.state.feet_pos - math::Vec3{5.0f, 0, 5.0f};
    CHECK(std::sqrt(d.x * d.x + d.z * d.z) < 1.2f);
    CHECK(b.state() == AiState::Patrol);
}
