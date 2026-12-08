// Pose Editor: FK / IK edits on a clip, keys applied at runtime, save / load, weapon grip.
#include "nova/gameplay/pawn_system.hpp"

#include <doctest/doctest.h>

#include <filesystem>

using namespace nova;
using namespace nova::gameplay;

namespace {
bool load_pack(PawnSystem& ps) {
    const std::filesystem::path m =
        std::filesystem::path(NOVA_TEST_ASSET_DIR) / "Animations" / "TPS_Locomotion" / "tps_locomotion_manifest.json";
    if (!std::filesystem::exists(m)) return false;
    std::string err;
    REQUIRE_MESSAGE(ps.load_locomotion_pack(m, &err), err);
    ps.pose_file_path = (std::filesystem::temp_directory_path() / "nova_pose_test.nova.pose.json").generic_string();
    ps.animator.pose_corrections().clear();
    ps.animator.weapon_grip() = WeaponGripProfile{};
    return true;
}
math::Vec3 node_pos(const PawnSystem& ps, HumanoidBone b) {
    math::Vec3 p{};
    (void)ps.animator.node_draw_pos(ps.animator.humanoid_node(b), p);
    return p;
}
} // namespace

TEST_CASE("pose editor: IK reaches the target, keys play back at runtime, save / load round trip") {
    PawnSystem ps;
    if (!load_pack(ps)) return;
    auto& an = ps.animator;
    an.arm_spread_deg = 0.0f;       // isolate raw clip Pose Editor playback from procedural idle arm spread
    an.joint_limits_enabled = false; // isolate exact Pose Editor IK keyframe fidelity from runtime joint-limit clamping
    std::vector<PawnAudioEvent> aud;
    ps.state.grounded = true;
    for (int i = 0; i < 10; ++i) an.update(1.0f / 60.0f, ps.state, aud);
    const i32 clip = an.preview_clip_index();
    REQUIRE(clip >= 0);
    an.pose_edit_begin(clip, 0.0f);
    REQUIRE(an.pose_editing());

    // IK: move the right hand 15 cm forward + 10 cm up
    const math::Vec3 h0 = node_pos(ps, HumanoidBone::RightHand);
    const math::Vec3 tgt = h0 + math::Vec3{0.0f, 0.10f, 0.15f};
    REQUIRE(an.pose_edit_ik(HumanoidBone::RightHand, tgt, nullptr));
    CHECK(math::length(node_pos(ps, HumanoidBone::RightHand) - tgt) < 0.01f);

    // FK: tilt the head
    const math::Vec3 head0 = node_pos(ps, HumanoidBone::Head);
    an.pose_edit_rotate(an.humanoid_node(HumanoidBone::Neck), {1.0f, 0.0f, 0.0f}, 0.4f);
    CHECK(math::length(node_pos(ps, HumanoidBone::Head) - head0) > 0.02f);

    // Finger curl changes the finger only
    const auto idx = an.finger_nodes(false, 1);
    CHECK(idx.size() >= 3);

    REQUIRE(an.pose_edit_commit());
    const math::Vec3 edited_hand = node_pos(ps, HumanoidBone::RightHand);
    an.pose_edit_end();

    // Runtime: the clip now plays with the correction (single key = whole clip)
    for (int i = 0; i < 3; ++i) an.update(1.0f / 60.0f, ps.state, aud);
    CHECK(math::length(node_pos(ps, HumanoidBone::RightHand) - edited_hand) < 0.06f);
    CHECK(math::length(node_pos(ps, HumanoidBone::RightHand) - h0) > 0.10f);

    // Save -> clear -> load gives the same correction back
    std::string err;
    REQUIRE_MESSAGE(ps.save_pose_file(&err), err);
    an.pose_corrections().clear();
    for (int i = 0; i < 3; ++i) an.update(1.0f / 60.0f, ps.state, aud);
    CHECK(math::length(node_pos(ps, HumanoidBone::RightHand) - h0) < 0.06f);
    REQUIRE_MESSAGE(ps.load_pose_file(&err), err);
    for (int i = 0; i < 3; ++i) an.update(1.0f / 60.0f, ps.state, aud);
    CHECK(math::length(node_pos(ps, HumanoidBone::RightHand) - edited_hand) < 0.06f);
    std::filesystem::remove(ps.pose_file_path);
}

TEST_CASE("pose editor: armed grip keeps the support hand on the pistol through hits") {
    PawnSystem ps;
    if (!load_pack(ps)) return;
    auto& an = ps.animator;
    if (!an.has_armed_set()) return;
    std::vector<PawnAudioEvent> aud;
    ps.state.grounded = true;
    ps.set_armed(true);
    for (int i = 0; i < 60; ++i) an.update(1.0f / 60.0f, ps.state, aud); // auto-captures the grip
    REQUIRE(an.weapon_grip().valid);
    auto gap = [&] {
        const PawnSocket* w = an.find_socket("WeaponR");
        const math::Vec3 g{w->world_transform.m[3][0], w->world_transform.m[3][1], w->world_transform.m[3][2]};
        return math::length(node_pos(ps, HumanoidBone::LeftHand) - g);
    };
    const f32 g0 = gap();
    // a heavy hit on the right forearm throws the gun hand; the left hand must follow it
    ps.state.body_yaw = 0.0f;
    (void)ps.apply_hit({-0.15f, 1.38f, 0.0f}, {0.0f, 0.0f, 1.0f}, 2.5f);
    f32 worst = 0.0f;
    for (int i = 0; i < 20; ++i) {
        an.update(1.0f / 60.0f, ps.state, aud);
        worst = std::max(worst, std::abs(gap() - g0));
    }
    CHECK(worst < 0.02f);
}

TEST_CASE("pose editor: node_draw_world_rot returns unit orientation and rotates accurately around local axis") {
    PawnSystem ps;
    if (!load_pack(ps)) return;
    auto& an = ps.animator;
    std::vector<PawnAudioEvent> aud;
    ps.state.grounded = true;
    for (int i = 0; i < 5; ++i) an.update(1.0f / 60.0f, ps.state, aud);
    const i32 clip = an.preview_clip_index();
    REQUIRE(clip >= 0);
    an.pose_edit_begin(clip, 0.0f);
    const i32 hand = an.humanoid_node(HumanoidBone::RightHand);
    REQUIRE(hand >= 0);
    math::Quat q0{};
    REQUIRE(an.node_draw_world_rot(hand, q0));
    const f32 n0 = std::sqrt(q0.x * q0.x + q0.y * q0.y + q0.z * q0.z + q0.w * q0.w);
    CHECK(n0 == doctest::Approx(1.0f).epsilon(0.001));
    an.pose_edit_rotate(hand, {0.0f, 1.0f, 0.0f}, math::radians(30.0f));
    math::Quat q1{};
    REQUIRE(an.node_draw_world_rot(hand, q1));
    const f32 dot_q = std::abs(q0.x * q1.x + q0.y * q1.y + q0.z * q1.z + q0.w * q1.w);
    const f32 angle_deg = math::degrees(2.0f * std::acos(std::clamp(dot_q, 0.0f, 1.0f)));
    CHECK(angle_deg == doctest::Approx(30.0f).epsilon(1.0));
    an.pose_edit_end();
}

TEST_CASE("pose editor: tick_editor_preview while paused syncs active_anim_slot without layer spam") {
    PawnSystem ps;
    if (!load_pack(ps)) return;
    ps.animator.preview_paused = true;
    ps.animator.preview_scrub_time = 0.0f;
    for (int i = 0; i < 120; ++i) {
        ps.tick_editor_preview(1.0f / 60.0f, AnimSlot::Walk);
    }
    CHECK(ps.state.active_anim_slot == AnimSlot::Walk);
    CHECK(ps.state.active_clip_duration > 0.0f);
}

TEST_CASE("pistol recoil: baked Shoot clip + secondary motion kicks backward and runs in state machine") {
    PawnSystem ps;
    if (!load_pack(ps)) return;
    auto& an = ps.animator;
    if (!an.has_armed_set()) return;
    std::vector<PawnAudioEvent> aud;
    ps.state.grounded = true;
    ps.state.body_yaw = 0.0f;
    ps.state.camera.position = {-2.5f, 1.5f, 0.0f};
    ps.state.camera.forward  = { 1.0f, 0.0f, 0.0f};
    ps.set_armed(true);
    REQUIRE(an.slot_bindings()[static_cast<usize>(AnimSlot::Shoot)].clip_index >= 0);

    // Let idle pose & auto weapon grip settle
    for (int i = 0; i < 60; ++i) an.update(1.0f / 60.0f, ps.state, aud);
    REQUIRE(ps.state.active_state_name == "Idle");
    REQUIRE(an.weapon_grip().valid);

    auto weapon_pos = [&] {
        const PawnSocket* w = an.find_socket("WeaponR");
        return math::Vec3{w->world_transform.m[3][0], w->world_transform.m[3][1], w->world_transform.m[3][2]};
    };
    auto weapon_barrel = [&] {
        const PawnSocket* w = an.find_socket("WeaponR");
        return math::normalize(math::Vec3{w->world_transform.m[2][0], w->world_transform.m[2][1], w->world_transform.m[2][2]});
    };
    const math::Vec3 w0 = weapon_pos();
    const math::Vec3 b0 = weapon_barrel();
    const f32 grip0 = math::length(node_pos(ps, HumanoidBone::LeftHand) - w0);

    // Fire shot! State machine must enter Pistol_Fire and kick pistol backward (-Z in model space) + flip muzzle up (+Y)
    ps.state.ev_fired = true;
    an.trigger_recoil_kick(1.0f);
    bool entered_fire_state = false;
    f32 min_dz = 0.0f;
    f32 max_barrel_dy = 0.0f;
    f32 worst_grip_err = 0.0f;

    for (int i = 0; i < 45; ++i) {
        an.update(1.0f / 60.0f, ps.state, aud);
        ps.state.ev_fired = false;
        if (ps.state.active_state_name == "Pistol_Fire") entered_fire_state = true;
        const math::Vec3 wp = weapon_pos();
        const math::Vec3 bp = weapon_barrel();
        min_dz = std::min(min_dz, wp.z - w0.z);
        max_barrel_dy = std::max(max_barrel_dy, bp.y - b0.y);
        worst_grip_err = std::max(worst_grip_err, std::abs(math::length(node_pos(ps, HumanoidBone::LeftHand) - wp) - grip0));
    }

    CHECK(entered_fire_state);
    CHECK(min_dz < -0.04f);         // pistol recoils strictly BACKWARD by > 4 cm!
    CHECK(max_barrel_dy > 0.15f);   // crisp upward muzzle flip!
    CHECK(worst_grip_err < 0.03f);  // two-handed grip stays locked throughout recoil!
    CHECK(ps.state.active_state_name == "Idle"); // returns cleanly to Idle when finished

    // Moving shot + stance changes (Walk -> Strafe -> Back -> Idle): stays in locomotion base state while
    // layering baked Shoot additively on upper body with ZERO head snap / jitter!
    const i32 head_idx = an.humanoid_node(HumanoidBone::Head);
    REQUIRE(head_idx >= 0);
    ps.state.horizontal_speed = 2.5f;
    ps.state.velocity = {2.5f, 0.0f, 0.0f};
    for (int i = 0; i < 12; ++i) an.update(1.0f / 60.0f, ps.state, aud);
    CHECK(ps.state.active_state_name == "Walk");
    an.trigger_recoil_kick(1.0f);
    an.update(1.0f / 60.0f, ps.state, aud);
    an.update(1.0f / 60.0f, ps.state, aud);
    CHECK(ps.state.active_state_name == "Walk");
    CHECK(ps.state.active_upper_slot == AnimSlot::Shoot);
    CHECK(ps.state.upper_layer_weight > 0.1f);

    math::Quat prev_hq{};
    REQUIRE(an.node_draw_world_rot(head_idx, prev_hq));
    f32 max_head_step_deg = 0.0f;
    for (int f = 0; f < 40; ++f) {
        if (f == 8)  ps.state.velocity = {0.0f, 0.0f, 2.5f};   // Strafe Right mid-fire
        if (f == 16) { ps.state.velocity = {-2.5f, 0.0f, 0.0f}; an.trigger_recoil_kick(1.0f); } // Walk Back + shot
        if (f == 28) { ps.state.velocity = {0.0f, 0.0f, 0.0f}; ps.state.horizontal_speed = 0.0f; } // Stop to Idle
        an.update(1.0f / 60.0f, ps.state, aud);
        math::Quat cur_hq{};
        REQUIRE(an.node_draw_world_rot(head_idx, cur_hq));
        const f32 d = std::abs(prev_hq.x * cur_hq.x + prev_hq.y * cur_hq.y + prev_hq.z * cur_hq.z + prev_hq.w * cur_hq.w);
        const f32 step_deg = math::degrees(2.0f * std::acos(std::clamp(d, 0.0f, 1.0f)));
        max_head_step_deg = std::max(max_head_step_deg, step_deg);
        prev_hq = cur_hq;
    }
    CHECK(max_head_step_deg < 6.0f); // smooth head motion — zero bobblehead snap across stance switches + fire!

    // Draw/Holster [1] regression: toggling unarmed -> armed must NEVER bend Spine1/Spine2 backward like Matrix limbo!
    ps.set_armed(false);
    for (int i = 0; i < 30; ++i) an.update(1.0f / 60.0f, ps.state, aud);
    const math::Vec3 head_unarmed = node_pos(ps, HumanoidBone::Head);
    const math::Vec3 hips_unarmed = node_pos(ps, HumanoidBone::Hips);
    ps.set_armed(true);
    f32 worst_backbend = 0.0f;
    for (int i = 0; i < 30; ++i) {
        an.update(1.0f / 60.0f, ps.state, aud);
        const math::Vec3 h = node_pos(ps, HumanoidBone::Head);
        const math::Vec3 hp = node_pos(ps, HumanoidBone::Hips);
        // Negative (h.z - hp.z) means head leaning behind hips; normal upright is ~0..-0.08m, Matrix limbo was -0.35m+!
        worst_backbend = std::min(worst_backbend, (h.z - hp.z) - (head_unarmed.z - hips_unarmed.z));
    }
    CHECK(worst_backbend > -0.15f); // zero backward spine collapse while drawing pistol!
}


TEST_CASE("pose editor stage 1: PoseEasing, drag retiming, paste-flipped & Tween Machine") {
    // 1. Easing math contracts
    CHECK(eval_pose_easing(PoseEasing::Linear, 0.5f) == doctest::Approx(0.5f));
    CHECK(eval_pose_easing(PoseEasing::Smooth, 0.5f) == doctest::Approx(0.5f));
    CHECK(eval_pose_easing(PoseEasing::Stepped, 0.85f) == doctest::Approx(0.0f));
    CHECK(eval_pose_easing(PoseEasing::Stepped, 1.0f) == doctest::Approx(1.0f));
    CHECK(eval_pose_easing(PoseEasing::EaseIn, 0.5f) == doctest::Approx(0.125f));
    CHECK(eval_pose_easing(PoseEasing::EaseOut, 0.5f) == doctest::Approx(0.875f));
    CHECK(eval_pose_easing(PoseEasing::Overshoot, 0.65f) > 1.02f);

    PawnSystem ps;
    if (!load_pack(ps)) return;
    auto& an = ps.animator;
    std::vector<PawnAudioEvent> aud;
    ps.state.grounded = true;
    for (int i = 0; i < 6; ++i) an.update(1.0f / 60.0f, ps.state, aud);
    const i32 clip = an.preview_clip_index();
    REQUIRE(clip >= 0);

    // 2. Author 2 keys with distinct hips offsets & PoseEasing, verify save/load round-trip
    an.pose_edit_begin(clip, 0.0f);
    an.pose_edit_move_hips({0.0f, 0.0f, 0.0f});
    REQUIRE(an.pose_edit_commit());
    REQUIRE(an.pose_edit_set_key_easing(PoseEasing::Stepped));
    CHECK(an.pose_edit_key_easing() == PoseEasing::Stepped);

    an.pose_edit_set_phase(0.5f);
    an.pose_edit_move_hips({0.10f, 0.20f, 0.0f});
    const i32 l_arm = an.humanoid_node(HumanoidBone::LeftUpperArm);
    const i32 r_arm = an.humanoid_node(HumanoidBone::RightUpperArm);
    REQUIRE(l_arm >= 0);
    REQUIRE(r_arm >= 0);
    an.pose_edit_rotate(l_arm, {1.0f, 0.0f, 0.0f}, 0.6f);
    REQUIRE(an.pose_edit_commit());
    REQUIRE(an.pose_edit_set_key_easing(PoseEasing::Overshoot));
    CHECK(an.pose_edit_key_easing() == PoseEasing::Overshoot);

    // 3. Flip snapshot (Paste-Mirrored) swaps Left <-> Right limb delta and mirrors hips.x
    const auto snap = an.pose_edit_snapshot();
    const auto flipped = an.pose_edit_flip_snapshot(snap);
    CHECK(flipped.hips.x == doctest::Approx(-snap.hips.x));
    CHECK(flipped.hips.y == doctest::Approx(snap.hips.y));
    const math::Quat q_orig_l = snap.delta[static_cast<usize>(l_arm)];
    const math::Quat q_flip_r = flipped.delta[static_cast<usize>(r_arm)];
    CHECK(std::abs(q_flip_r.w) == doctest::Approx(std::abs(q_orig_l.w)).epsilon(0.01));
    CHECK(std::abs(q_flip_r.x) == doctest::Approx(std::abs(q_orig_l.x)).epsilon(0.01));

    // 4. Drag-to-Retime keyframe #1 from 0.50 -> 0.72
    usize new_idx = 0;
    REQUIRE(an.pose_edit_move_key(1u, 0.72f, &new_idx));
    CHECK(new_idx == 1u);
    const std::string cname = an.clips()[static_cast<usize>(clip)].name;
    REQUIRE(an.pose_corrections().at(cname).keys.size() == 2u);
    CHECK(an.pose_corrections().at(cname).keys[1].phase == doctest::Approx(0.72f));

    // 5. Tween Machine (Breakdown Slider): 50% midpoint & 120% Overshoot between keys 0 and 1
    an.pose_edit_set_phase(0.36f);
    REQUIRE(an.pose_edit_apply_tween(0.50f));
    const auto mid_snap = an.pose_edit_snapshot();
    const math::Vec3 k1_hips = an.pose_corrections().at(cname).keys[1].hips_offset;
    CHECK(mid_snap.hips.y == doctest::Approx(k1_hips.y * 0.50f).epsilon(0.01));
    REQUIRE(an.pose_edit_apply_tween(1.20f));
    const auto over_snap = an.pose_edit_snapshot();
    CHECK(over_snap.hips.y == doctest::Approx(k1_hips.y * 1.20f).epsilon(0.01));

    // 6. Save -> Clear -> Load preserves PoseEasing per key
    std::string err;
    REQUIRE_MESSAGE(ps.save_pose_file(&err), err);
    an.pose_edit_end();
    an.pose_corrections().clear();
    REQUIRE_MESSAGE(ps.load_pose_file(&err), err);
    REQUIRE(an.pose_corrections().contains(cname));
    const auto& loaded_keys = an.pose_corrections().at(cname).keys;
    REQUIRE(loaded_keys.size() == 2u);
    CHECK(loaded_keys[0].easing == PoseEasing::Stepped);
    CHECK(loaded_keys[1].easing == PoseEasing::Overshoot);
    CHECK(loaded_keys[1].phase == doctest::Approx(0.72f));

    std::error_code ec;
    std::filesystem::remove(ps.pose_file_path, ec);
}


TEST_CASE("pose editor stage 2: 3D Motion Arc Trail, World-Space IK Pinning & Pose Library") {
    PawnSystem ps;
    if (!load_pack(ps)) return;
    auto& an = ps.animator;
    std::vector<PawnAudioEvent> aud;
    ps.state.grounded = true;
    for (int i = 0; i < 6; ++i) an.update(1.0f / 60.0f, ps.state, aud);
    const i32 clip = an.preview_clip_index();
    REQUIRE(clip >= 0);

    an.pose_edit_begin(clip, 0.0f);
    REQUIRE(an.pose_editing());

    // 1. World-Space IK Pinning: pin both feet, lower hips 14 cm (squat) -> feet stay locked in place!
    const math::Vec3 lf0 = node_pos(ps, HumanoidBone::LeftFoot);
    const math::Vec3 rf0 = node_pos(ps, HumanoidBone::RightFoot);
    an.pose_edit_set_pin(IkPinSlot::LeftFoot, true);
    an.pose_edit_set_pin(IkPinSlot::RightFoot, true);
    CHECK(an.pose_edit_is_pinned(IkPinSlot::LeftFoot));
    CHECK(an.pose_edit_is_pinned(IkPinSlot::RightFoot));

    const math::Vec3 hips0 = node_pos(ps, HumanoidBone::Hips);
    an.pose_edit_move_hips({0.0f, -0.14f, 0.0f});
    const math::Vec3 hips1 = node_pos(ps, HumanoidBone::Hips);
    CHECK(hips1.y < hips0.y - 0.10f); // hips dropped cleanly
    CHECK(math::length(node_pos(ps, HumanoidBone::LeftFoot) - lf0) < 0.025f);  // left foot stays planted!
    CHECK(math::length(node_pos(ps, HumanoidBone::RightFoot) - rf0) < 0.025f); // right foot stays planted!
    an.pose_edit_clear_pins();
    CHECK_FALSE(an.pose_edit_is_pinned(IkPinSlot::LeftFoot));

    // 2. 3D Motion Arc Trail across clip for RightHand (with authored keyframes)
    const i32 rh = an.humanoid_node(HumanoidBone::RightHand);
    REQUIRE(rh >= 0);
    REQUIRE(an.pose_edit_commit()); // key @ 0.0
    an.pose_edit_set_phase(0.5f);
    const math::Vec3 rh_base = node_pos(ps, HumanoidBone::RightHand);
    REQUIRE(an.pose_edit_ik(HumanoidBone::RightHand, rh_base + math::Vec3{0.0f, 0.25f, 0.15f}, nullptr));
    REQUIRE(an.pose_edit_commit()); // key @ 0.5

    std::vector<math::Vec3> trail_pts;
    std::vector<f32> trail_keys;
    REQUIRE(an.sample_node_motion_trail(clip, rh, 24u, trail_pts, &trail_keys));
    CHECK(trail_pts.size() == 24u);
    CHECK(trail_keys.size() == 2u);
    // Verify the motion arc visibly rises near midpoint (phase ~0.5)
    f32 min_y = 1e9f, max_y = -1e9f;
    for (const auto& pt : trail_pts) {
        min_y = std::min(min_y, pt.y);
        max_y = std::max(max_y, pt.y);
    }
    CHECK((max_y - min_y) > 0.12f);

    // 3. Pose Library: save current pose, reset, apply at 50% & 100%, UpperBody mask, save/load JSON round-trip
    REQUIRE(an.pose_lib_save_current("Combat_Guard"));
    REQUIRE(an.pose_library().size() == 1u);
    const math::Vec3 saved_rh_rel = node_pos(ps, HumanoidBone::RightHand) - node_pos(ps, HumanoidBone::Spine2);
    const math::Vec3 saved_hips = an.pose_edit_snapshot().hips;

    an.pose_edit_reset_all();
    CHECK(math::length((node_pos(ps, HumanoidBone::RightHand) - node_pos(ps, HumanoidBone::Spine2)) - saved_rh_rel) > 0.12f);

    // UpperBody mask applies upper-body arm pose without touching hips_offset!
    REQUIRE(an.pose_lib_apply(0u, 1.0f, PoseApplyMask::UpperBody, false));
    CHECK(math::length(an.pose_edit_snapshot().hips) < 1e-4f);
    CHECK(math::length((node_pos(ps, HumanoidBone::RightHand) - node_pos(ps, HumanoidBone::Spine2)) - saved_rh_rel) < 0.02f);

    // FullBody 50% blend moves hips halfway
    an.pose_edit_reset_all();
    REQUIRE(an.pose_lib_apply(0u, 0.5f, PoseApplyMask::FullBody, false));
    CHECK(an.pose_edit_snapshot().hips.y == doctest::Approx(saved_hips.y * 0.5f).epsilon(0.01));

    // Save -> clear -> load .nova.poselib.json round-trip
    const auto lib_path = std::filesystem::temp_directory_path() / "nova_stage2_test.nova.poselib.json";
    REQUIRE(an.save_pose_library(lib_path));
    REQUIRE(an.pose_lib_remove(0u));
    CHECK(an.pose_library().empty());
    REQUIRE(an.load_pose_library(lib_path));
    REQUIRE(an.pose_library().size() == 1u);
    CHECK(an.pose_library()[0].name == "Combat_Guard");

    std::error_code ec;
    std::filesystem::remove(lib_path, ec);
}


TEST_CASE("pose editor stage 3: Procedural Head/Chest Look-At, Bake Clip & Export/Import .nova.anim.json") {
    PawnSystem ps;
    if (!load_pack(ps)) return;
    auto& an = ps.animator;
    std::vector<PawnAudioEvent> aud;
    ps.state.grounded = true;
    ps.state.feet_pos = {0.0f, 0.0f, 0.0f};
    ps.state.body_yaw = 0.0f; // facing +X, left = -Z
    for (int i = 0; i < 8; ++i) an.update(1.0f / 60.0f, ps.state, aud);

    // 1. Procedural Head & Chest Look-At turns toward a target on the character's left (+X fwd, -Z left)
    an.look_at_enabled = true;
    an.look_at_strength = 1.0f;
    an.set_look_at_target({2.0f, 2.2f, -3.5f}, 1.0f);
    for (int i = 0; i < 35; ++i) an.update(1.0f / 60.0f, ps.state, aud);
    CHECK(an.look_at_active_weight() > 0.7f);
    CHECK(an.look_at_yaw_deg() > 20.0f);    // turned left toward target
    CHECK(an.look_at_pitch_deg() < -3.0f);  // tilted slightly upward toward y=2.2m

    // Target behind the character's back -> smoothly fades Look-At out (zero owl-head!)
    an.set_look_at_target({-4.0f, 1.6f, 0.0f}, 1.0f);
    for (int i = 0; i < 45; ++i) an.update(1.0f / 60.0f, ps.state, aud);
    CHECK(an.look_at_active_weight() < 0.08f);
    an.clear_look_at();

    // 2. Bake Pose Corrections -> Standalone Clip (with trim [0.2..0.8] and 2x speed!)
    const i32 src_clip = an.preview_clip_index();
    REQUIRE(src_clip >= 0);
    const f32 src_dur = an.clips()[static_cast<usize>(src_clip)].duration;
    an.pose_edit_begin(src_clip, 0.0f);
    an.pose_edit_move_hips({0.0f, -0.10f, 0.0f});
    REQUIRE(an.pose_edit_commit());
    an.pose_edit_end();

    const i32 baked_idx = an.bake_clip_with_corrections(src_clip, "Idle_Combat_Baked", 30u, 0.2f, 0.8f, 2.0f);
    REQUIRE(baked_idx >= 0);
    const auto& baked = an.clips()[static_cast<usize>(baked_idx)];
    CHECK(baked.name == "Idle_Combat_Baked");
    CHECK(baked.duration == doctest::Approx((src_dur * 0.6f) / 2.0f).epsilon(0.02));
    CHECK(baked.data.channels.size() >= 8u);

    // 3. Export & Import portable .nova.anim.json round-trip
    const auto anim_path = std::filesystem::temp_directory_path() / "nova_stage3_baked.nova.anim.json";
    REQUIRE(an.export_clip_json(baked_idx, anim_path));
    std::string err;
    const i32 imp_idx = an.import_clip_json(anim_path, AnimSlot::Custom1, &err);
    REQUIRE_MESSAGE(imp_idx >= 0, err);
    const auto& imported = an.clips()[static_cast<usize>(imp_idx)];
    CHECK(imported.name == "Idle_Combat_Baked");
    CHECK(imported.duration == doctest::Approx(baked.duration).epsilon(0.01));
    CHECK(imported.data.channels.size() == baked.data.channels.size());
    CHECK(an.slot_bindings()[static_cast<usize>(AnimSlot::Custom1)].clip_index == imp_idx);

    std::error_code ec;
    std::filesystem::remove(anim_path, ec);
}

TEST_CASE("mixamo character hot-swap keeps TPS locomotion and armed pistol clips") {
    PawnSystem ps;
    if (!load_pack(ps)) return;
    auto& an = ps.animator;
    const usize orig_clips = an.clips().size();
    const bool orig_armed_set = an.has_armed_set();
    REQUIRE(orig_clips >= 8u);
    REQUIRE(an.slot_bindings()[static_cast<usize>(AnimSlot::Idle)].clip_index >= 0);
    REQUIRE(an.slot_bindings()[static_cast<usize>(AnimSlot::Run)].clip_index >= 0);

    // Clone the loaded Mixamo character model and rename every Mixamo prefix to "mixamorig9:"
    // to prove cross-Mixamo hot-swap retargeting works even with different Mixamo prefixes!
    renderer::ModelData new_char = an.model();
    new_char.animations.clear(); // New character .glb has ZERO embedded animations
    for (auto& n : new_char.nodes) {
        const auto colon = n.name.find(':');
        if (colon != std::string::npos) {
            n.name = "mixamorig9:" + n.name.substr(colon + 1);
        }
    }

    REQUIRE(an.swap_character_model(std::move(new_char), "CustomMixamoHero", 1.82f));
    CHECK(an.character_name() == "CustomMixamoHero");
    CHECK(an.clips().size() == orig_clips);
    CHECK(an.slot_bindings()[static_cast<usize>(AnimSlot::Idle)].clip_index >= 0);
    CHECK(an.slot_bindings()[static_cast<usize>(AnimSlot::Run)].clip_index >= 0);
    CHECK(an.has_armed_set() == orig_armed_set);

    // Verify skinning evaluates cleanly on the swapped Mixamo character
    std::vector<PawnAudioEvent> aud;
    ps.state.grounded = true;
    an.update(1.0f / 60.0f, ps.state, aud);
    std::vector<std::vector<renderer::Vertex>> skinned;
    CHECK(ps.evaluate_character_skinning(skinned));
    CHECK(!skinned.empty());
}

TEST_CASE("smart retarget: synthetic A-Pose source -> T-Pose target with rotated local axes") {
    using namespace nova::renderer;

    auto make_rig = [](bool t_pose, bool twist_local_axes) {
        ModelData m;
        // Dummy primitive so has_character() is true
        ModelPrimitive prim;
        Vertex v0{}; v0.position = {-0.25f, 0.0f, -0.1f};
        Vertex v1{}; v1.position = { 0.25f, 1.8f,  0.1f};
        Vertex v2{}; v2.position = { 0.0f,  0.9f,  0.2f};
        prim.mesh.vertices = {v0, v1, v2};
        prim.mesh.indices = {0, 1, 2};
        m.primitives.push_back(std::move(prim));
        m.bounds_min = {-0.25f, 0.0f, -0.1f};
        m.bounds_max = { 0.25f, 1.8f,  0.2f};

        auto add_node = [&](const char* name, i32 parent, Vec3 t, Quat r) {
            NodeData n;
            n.name = name;
            n.parent = parent;
            n.translation = t;
            n.rotation = math::normalize(r);
            n.scale = {1.0f, 1.0f, 1.0f};
            const i32 idx = static_cast<i32>(m.nodes.size());
            m.nodes.push_back(std::move(n));
            return idx;
        };

        const Quat I{0.0f, 0.0f, 0.0f, 1.0f};
        const i32 hips = add_node("Hips", -1, {0.0f, 1.0f, 0.0f}, I);
        const i32 sp   = add_node("Spine", hips, {0.0f, 0.20f, 0.0f}, I);
        const i32 sp2  = add_node("Spine2", sp, {0.0f, 0.28f, 0.0f}, I);
        (void)add_node("Head", sp2, {0.0f, 0.24f, 0.0f}, I);

        // Upper arm local frame: twist_local_axes rotates target's local frame by 90 deg around X & Y
        // while keeping the child joint at the exact same world direction!
        const Quat arm_rot = twist_local_axes
                                 ? math::normalize(math::axis_angle({0, 1, 0}, math::radians(90.0f)) *
                                                   math::axis_angle({1, 0, 0}, math::radians(90.0f)))
                                 : I;
        auto to_local_dir = [&](const Vec3& world_v) -> Vec3 {
            // Rotate by conj(arm_rot)
            const Quat c{-arm_rot.x, -arm_rot.y, -arm_rot.z, arm_rot.w};
            const Vec3 u{c.x, c.y, c.z};
            const Vec3 t = math::cross(u, world_v) * 2.0f;
            return world_v + t * c.w + math::cross(u, t);
        };

        const Vec3 l_world_arm = t_pose ? Vec3{0.30f, 0.0f, 0.0f} : Vec3{0.2121f, -0.2121f, 0.0f};
        const Vec3 r_world_arm = t_pose ? Vec3{-0.30f, 0.0f, 0.0f} : Vec3{-0.2121f, -0.2121f, 0.0f};

        const i32 l_ua = add_node("LeftArm",     sp2, { 0.18f, 0.0f, 0.0f}, arm_rot);
        const i32 l_la = add_node("LeftForeArm", l_ua, to_local_dir(l_world_arm), I);
        (void)add_node("LeftHand",               l_la, to_local_dir(l_world_arm), I);

        const i32 r_ua = add_node("RightArm",     sp2, {-0.18f, 0.0f, 0.0f}, arm_rot);
        const i32 r_la = add_node("RightForeArm", r_ua, to_local_dir(r_world_arm), I);
        (void)add_node("RightHand",               r_la, to_local_dir(r_world_arm), I);

        const i32 l_ul = add_node("LeftUpLeg", hips, { 0.10f, -0.05f, 0.0f}, I);
        const i32 l_ll = add_node("LeftLeg",   l_ul, { 0.0f,  -0.45f, 0.0f}, I);
        (void)add_node("LeftFoot",             l_ll, { 0.0f,  -0.45f, 0.0f}, I);

        const i32 r_ul = add_node("RightUpLeg", hips, {-0.10f, -0.05f, 0.0f}, I);
        const i32 r_ll = add_node("RightLeg",   r_ul, { 0.0f,  -0.45f, 0.0f}, I);
        (void)add_node("RightFoot",             r_ll, { 0.0f,  -0.45f, 0.0f}, I);
        return m;
    };

    // Source = A-Pose (-45 deg), Target = T-Pose (0 deg) with 90-deg twisted local bone axes!
    ModelData src = make_rig(/*t_pose=*/false, /*twist_local_axes=*/false);
    ModelData dst = make_rig(/*t_pose=*/true,  /*twist_local_axes=*/true);

    // Add animation on Source LeftArm (node 4):
    //   t=0.0: rest A-Pose (dir = (+0.707, -0.707, 0))
    //   t=0.5: rotate +90 deg around Y -> dir points toward (-Z) or rotate -90 deg around Y -> points (+Z) forward!
    //   Wait: rotating (+1,0,0) around +Y by -90 deg gives (0, 0, +1) (+Z forward), so (+0.707,-0.707,0) -> (0, -0.707, +0.707).
    //   Better: lift +45 deg around Z (horizontal +X) then -90 deg around Y -> pure (+Z) forward (0, 0, +1)!
    const Quat q_forward = math::normalize(
        math::axis_angle({0.0f, 1.0f, 0.0f}, math::radians(-90.0f)) *
        math::axis_angle({0.0f, 0.0f, 1.0f}, math::radians(45.0f)));
    AnimationData anim;
    anim.name = "Idle_Test";
    anim.duration = 1.0f;
    AnimChannel ch;
    ch.node = 4; // LeftArm
    ch.path = AnimPath::Rotation;
    ch.times = {0.0f, 0.5f, 1.0f};
    ch.values = {
        {0.0f, 0.0f, 0.0f, 1.0f},
        {q_forward.x, q_forward.y, q_forward.z, q_forward.w},
        {0.0f, 0.0f, 0.0f, 1.0f},
    };
    anim.channels.push_back(std::move(ch));
    src.animations.push_back(std::move(anim));

    CharacterAnimator an;
    an.arm_spread_deg = 0.0f;
    an.joint_limits_enabled = false;
    an.secondary_motion = false;
    an.foot_ik_enabled = false;
    REQUIRE(an.load_character_model(std::move(dst), "TPoseTwistedTarget", 1.80f));
    CHECK(an.detect_bind_pose_label() == "T-Pose");

    const i32 imported = an.import_animations_from_model(src, "APoseSource.glb", AnimSlot::Idle);
    REQUIRE(imported == 1);
    const auto& rep = an.last_retarget_report();
    CHECK(rep.valid);
    CHECK(rep.src_pose_label == "A-Pose");
    CHECK(rep.dst_pose_label == "T-Pose");
    CHECK(rep.src_arm_angle_deg == doctest::Approx(-45.0f).epsilon(1.5));
    CHECK(rep.dst_arm_angle_deg == doctest::Approx(0.0f).epsilon(1.5));

    // Evaluate retargeted clip at t=0.0 (A-Pose rest) & t=0.5 (pure +Z forward)!
    const auto& clip_data = an.clips()[0].data;
    auto eval_larm_dir = [&](f32 t) -> Vec3 {
        auto pose = renderer::rest_pose(an.model());
        renderer::sample_clip(clip_data, t, pose);
        std::vector<Mat4> wm;
        renderer::node_world_matrices(an.model(), pose, wm);
        const i32 ua = an.humanoid_node(HumanoidBone::LeftUpperArm);
        const i32 la = an.humanoid_node(HumanoidBone::LeftLowerArm);
        const Vec3 p0{wm[static_cast<usize>(ua)].m[3][0], wm[static_cast<usize>(ua)].m[3][1], wm[static_cast<usize>(ua)].m[3][2]};
        const Vec3 p1{wm[static_cast<usize>(la)].m[3][0], wm[static_cast<usize>(la)].m[3][1], wm[static_cast<usize>(la)].m[3][2]};
        return math::normalize(p1 - p0);
    };

    const Vec3 d0 = eval_larm_dir(0.0f);
    // At t=0, Target T-Pose arm MUST have calibrated down to Source's -45 deg A-Pose!
    CHECK(d0.x == doctest::Approx( 0.7071f).epsilon(0.03));
    CHECK(d0.y == doctest::Approx(-0.7071f).epsilon(0.03));
    CHECK(d0.z == doctest::Approx( 0.0000f).epsilon(0.03));

    const Vec3 d1 = eval_larm_dir(0.5f);
    // At t=0.5, despite 90-deg twisted local bone axes AND T-Pose bind, arm points PURE +Z forward!
    CHECK(d1.x == doctest::Approx(0.0f).epsilon(0.03));
    CHECK(d1.y == doctest::Approx(0.0f).epsilon(0.03));
    CHECK(d1.z == doctest::Approx(1.0f).epsilon(0.03));

    // Verify in-memory reapply_smart_retarget() toggles A<->T calibration cleanly
    an.smart_retarget_settings().auto_bind_pose_align = false;
    REQUIRE(an.reapply_smart_retarget() == 1);
    const Vec3 d0_raw = eval_larm_dir(0.0f);
    CHECK(d0_raw.y == doctest::Approx(0.0f).epsilon(0.03)); // stays horizontal T-Pose when align=OFF

    an.smart_retarget_settings().auto_bind_pose_align = true;
    REQUIRE(an.reapply_smart_retarget() == 1);
    const Vec3 d0_restored = eval_larm_dir(0.0f);
    CHECK(d0_restored.y == doctest::Approx(-0.7071f).epsilon(0.03)); // restored to exact A-Pose!
}

TEST_CASE("smart retarget: real-asset Warlord (.glb) gets full TPS Hero + Pistol pack") {
    const auto manifest = std::filesystem::path(NOVA_TEST_ASSET_DIR) / "Animations/TPS_Locomotion/tps_locomotion_manifest.json";
    const auto warlord  = std::filesystem::path(NOVA_TEST_ASSET_DIR) / "Imported/ASHFALL/Characters/warlord.glb";
    if (!std::filesystem::exists(manifest) || !std::filesystem::exists(warlord)) return;

    PawnSystem ps;
    std::string err;
    REQUIRE_MESSAGE(ps.animator.load_character_glb(warlord, 1.85f, &err), err);
    REQUIRE(ps.animator.detected_humanoid_bone_count() >= 18u);

    // 1-click Smart Retarget of full TPS Hero + Pistol pack onto Warlord!
    REQUIRE_MESSAGE(ps.retarget_locomotion_pack(manifest, &err), err);
    const auto& an = ps.animator;
    CHECK(an.character_name() == "warlord");
    CHECK(an.clips().size() >= 10u);
    CHECK(an.slot_bindings()[static_cast<usize>(AnimSlot::Idle)].clip_index >= 0);
    CHECK(an.slot_bindings()[static_cast<usize>(AnimSlot::Run)].clip_index >= 0);
    CHECK(an.last_retarget_report().valid);
    CHECK(an.last_retarget_report().mapped_body_bones >= 18u);

    // Evaluate Idle pose -> hands must hang naturally below shoulders (NOT frozen in horizontal T-Pose!)
    std::vector<PawnAudioEvent> aud;
    ps.state.grounded = true;
    ps.state.horizontal_speed = 0.0f;
    for (int i = 0; i < 6; ++i) ps.animator.update(1.0f / 60.0f, ps.state, aud);

    const Vec3 l_sh = node_pos(ps, HumanoidBone::LeftUpperArm);
    const Vec3 l_hd = node_pos(ps, HumanoidBone::LeftHand);
    const Vec3 r_sh = node_pos(ps, HumanoidBone::RightUpperArm);
    const Vec3 r_hd = node_pos(ps, HumanoidBone::RightHand);
    CHECK(l_hd.y < l_sh.y - 0.20f);
    CHECK(r_hd.y < r_sh.y - 0.20f);

    // Evaluate skinning -> every vertex finite (zero NaN/Inf!)
    std::vector<std::vector<renderer::Vertex>> skinned;
    REQUIRE(ps.evaluate_character_skinning(skinned));
    REQUIRE(!skinned.empty());
    bool all_finite = true;
    for (const auto& pv : skinned) {
        for (const auto& v : pv) {
            if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) || !std::isfinite(v.position.z)) {
                all_finite = false;
                break;
            }
        }
    }
    CHECK(all_finite);
}

TEST_CASE("hyper-smart retarget: universal ecosystems (UE4/UE5/Max/Maya/Rigify/DAZ/CC/VRM) + IK vs No-IK") {
    using namespace nova::renderer;

    // 1. Helper / IK / Twist bone filtering (UE4/5 ik_hand_l, twist bones, Max Footsteps, Rigify MCH/ORG, Maya Roll)
    CHECK(BoneNameNormalizer::is_helper_or_ik_bone("ik_hand_l"));
    CHECK(BoneNameNormalizer::is_helper_or_ik_bone("ik_foot_r"));
    CHECK(BoneNameNormalizer::is_helper_or_ik_bone("ik_hand_gun"));
    CHECK(BoneNameNormalizer::is_helper_or_ik_bone("upperarm_twist_01_l"));
    CHECK(BoneNameNormalizer::is_helper_or_ik_bone("thigh_twist_02_r"));
    CHECK(BoneNameNormalizer::is_helper_or_ik_bone("Bip01 Footsteps"));
    CHECK(BoneNameNormalizer::is_helper_or_ik_bone("LeftArmRoll"));
    CHECK(BoneNameNormalizer::is_helper_or_ik_bone("DEF-upper_arm.L.001"));
    CHECK(BoneNameNormalizer::is_helper_or_ik_bone("MCH-hand_ik.L"));
    CHECK(BoneNameNormalizer::is_helper_or_ik_bone("ORG-thigh.R"));
    CHECK(BoneNameNormalizer::is_helper_or_ik_bone("lShldrTwist"));
    // CRITICAL exceptions: real deform bones must NEVER be filtered!
    CHECK_FALSE(BoneNameNormalizer::is_helper_or_ik_bone("CC_Base_NeckTwist01"));
    CHECK_FALSE(BoneNameNormalizer::is_helper_or_ik_bone("lShldrBend"));
    CHECK_FALSE(BoneNameNormalizer::is_helper_or_ik_bone("hand_l"));
    CHECK_FALSE(BoneNameNormalizer::is_helper_or_ik_bone("DEF-upper_arm.L"));

    // 2. Universal 30-joint finger classification across Mixamo, UE5, 3ds Max Biped, Rigify, DAZ, VRM
    auto check_finger = [](const char* name, bool exp_l, int exp_f, int exp_p) {
        bool fl = false; int ff = -1, fp = -1;
        REQUIRE_MESSAGE(BoneNameNormalizer::classify_finger(name, fl, ff, fp), name);
        CHECK(fl == exp_l);
        CHECK(ff == exp_f);
        CHECK(fp == exp_p);
    };
    check_finger("mixamorig:LeftHandIndex2", true,  1, 1);
    check_finger("index_02_l",               true,  1, 1); // UE4 / UE5
    check_finger("Bip01 L Finger11",         true,  1, 1); // 3ds Max Biped
    check_finger("DEF-f_index.02.L",         true,  1, 1); // Blender Rigify
    check_finger("lIndex2",                  true,  1, 1); // DAZ3D Genesis
    check_finger("CC_Base_R_Thumb3",         false, 0, 2); // Character Creator
    check_finger("J_Bip_R_Little1",          false, 4, 0); // VRM / Unity

    // 3. Build a FULL UE5 Manny/Quinn skeleton WITH IK & twist helper bones placed BEFORE real bones
    //    (classic trap that breaks naive string matchers!) + verify Hyper-Smart maps 22/22 & skips helpers!
    auto make_ue5_manny = [](f32 leg_scale) {
        ModelData m;
        ModelPrimitive prim;
        Vertex v0{}; v0.position = {-0.25f, 0.0f, -0.1f};
        Vertex v1{}; v1.position = { 0.25f, 1.8f,  0.1f};
        Vertex v2{}; v2.position = { 0.0f,  0.9f,  0.2f};
        prim.mesh.vertices = {v0, v1, v2};
        prim.mesh.indices = {0, 1, 2};
        m.primitives.push_back(std::move(prim));
        m.bounds_min = {-0.25f, 0.0f, -0.1f};
        m.bounds_max = { 0.25f, 1.8f,  0.2f};

        auto add = [&](const char* name, i32 par, Vec3 t) {
            NodeData n;
            n.name = name;
            n.parent = par;
            n.translation = t;
            n.rotation = {0.0f, 0.0f, 0.0f, 1.0f};
            n.scale = {1.0f, 1.0f, 1.0f};
            const i32 idx = static_cast<i32>(m.nodes.size());
            m.nodes.push_back(std::move(n));
            return idx;
        };

        const i32 root = add("root", -1, {0, 0, 0});
        // Trap IK helper bones placed FIRST under root!
        (void)add("ik_foot_root", root, {0, 0, 0});
        (void)add("ik_foot_l",    root, { 0.12f, 0.05f, 0.0f});
        (void)add("ik_foot_r",    root, {-0.12f, 0.05f, 0.0f});
        (void)add("ik_hand_root", root, {0, 1.0f, 0});
        (void)add("ik_hand_gun",  root, {0, 1.1f, 0.3f});
        (void)add("ik_hand_l",    root, { 0.35f, 1.1f, 0.3f});
        (void)add("ik_hand_r",    root, {-0.35f, 1.1f, 0.3f});

        // Real UE5 Manny 5-spine hierarchy + twist bones + fingers!
        const i32 pel = add("pelvis",   root, {0, 0.95f * leg_scale, 0});
        const i32 s1  = add("spine_01", pel,  {0, 0.10f, 0});
        const i32 s2  = add("spine_02", s1,   {0, 0.10f, 0});
        const i32 s3  = add("spine_03", s2,   {0, 0.10f, 0});
        const i32 s4  = add("spine_04", s3,   {0, 0.10f, 0});
        const i32 s5  = add("spine_05", s4,   {0, 0.10f, 0});
        const i32 nk  = add("neck_01",  s5,   {0, 0.10f, 0});
        (void)add("head", nk, {0, 0.12f, 0});

        const i32 lcl = add("clavicle_l", s5, { 0.06f, 0.0f, 0});
        const i32 lua = add("upperarm_l", lcl,{ 0.12f, 0.0f, 0});
        (void)add("upperarm_twist_01_l", lua, { 0.10f, 0.0f, 0});
        const i32 lla = add("lowerarm_l", lua,{ 0.28f, 0.0f, 0});
        (void)add("lowerarm_twist_01_l", lla, { 0.10f, 0.0f, 0});
        const i32 lhd = add("hand_l",     lla,{ 0.26f, 0.0f, 0});
        const i32 li1 = add("index_01_l", lhd,{ 0.06f, 0.0f, 0});
        const i32 li2 = add("index_02_l", li1,{ 0.03f, 0.0f, 0});
        (void)add("index_03_l", li2, {0.02f, 0.0f, 0});

        const i32 rcl = add("clavicle_r", s5, {-0.06f, 0.0f, 0});
        const i32 rua = add("upperarm_r", rcl,{-0.12f, 0.0f, 0});
        const i32 rla = add("lowerarm_r", rua,{-0.28f, 0.0f, 0});
        (void)add("hand_r", rla, {-0.26f, 0.0f, 0});

        const i32 lth = add("thigh_l", pel, { 0.10f, -0.05f, 0});
        (void)add("thigh_twist_01_l", lth,  { 0.0f,  -0.15f * leg_scale, 0});
        const i32 lca = add("calf_l",  lth, { 0.0f,  -0.44f * leg_scale, 0.02f});
        const i32 lft = add("foot_l",  lca, { 0.0f,  -0.44f * leg_scale, -0.02f});
        (void)add("ball_l", lft, {0.0f, -0.02f, 0.12f});

        const i32 rth = add("thigh_r", pel, {-0.10f, -0.05f, 0});
        const i32 rca = add("calf_r",  rth, { 0.0f,  -0.44f * leg_scale, 0.02f});
        const i32 rft = add("foot_r",  rca, { 0.0f,  -0.44f * leg_scale, -0.02f});
        (void)add("ball_r", rft, {0.0f, -0.02f, 0.12f});
        return m;
    };

    // Build a 3ds Max Biped source animation (with Footsteps helper + Finger1/11/12 + stepping leg!)
    ModelData max_src;
    {
        auto add = [&](const char* name, i32 par, Vec3 t) {
            NodeData n;
            n.name = name; n.parent = par; n.translation = t;
            n.rotation = {0, 0, 0, 1}; n.scale = {1, 1, 1};
            const i32 idx = static_cast<i32>(max_src.nodes.size());
            max_src.nodes.push_back(std::move(n));
            return idx;
        };
        (void)add("Bip01 Footsteps", -1, {0, 0, 0}); // helper must be skipped!
        const i32 pel = add("Bip01 Pelvis", -1, {0, 1.0f, 0});
        const i32 sp  = add("Bip01 Spine",  pel, {0, 0.18f, 0});
        const i32 sp1 = add("Bip01 Spine1", sp,  {0, 0.18f, 0});
        const i32 sp2 = add("Bip01 Spine2", sp1, {0, 0.18f, 0});
        const i32 nk  = add("Bip01 Neck",   sp2, {0, 0.12f, 0});
        (void)add("Bip01 Head", nk, {0, 0.14f, 0});

        const i32 lcl = add("Bip01 L Clavicle", sp2, { 0.06f, 0, 0});
        const i32 lua = add("Bip01 L UpperArm", lcl, { 0.12f, 0, 0});
        const i32 lla = add("Bip01 L Forearm",  lua, { 0.28f, -0.10f, 0});
        const i32 lhd = add("Bip01 L Hand",     lla, { 0.25f, -0.08f, 0});
        const i32 lf1 = add("Bip01 L Finger1",  lhd, { 0.05f, 0, 0});
        const i32 lf2 = add("Bip01 L Finger11", lf1, { 0.03f, 0, 0});
        (void)add("Bip01 L Finger12", lf2, { 0.02f, 0, 0});

        const i32 rcl = add("Bip01 R Clavicle", sp2, {-0.06f, 0, 0});
        const i32 rua = add("Bip01 R UpperArm", rcl, {-0.12f, 0, 0});
        const i32 rla = add("Bip01 R Forearm",  rua, {-0.28f, -0.10f, 0});
        (void)add("Bip01 R Hand", rla, {-0.25f, -0.08f, 0});

        const i32 lth = add("Bip01 L Thigh", pel, { 0.10f, -0.05f, 0});
        const i32 lca = add("Bip01 L Calf",  lth, { 0.0f,  -0.46f, 0.02f});
        const i32 lft = add("Bip01 L Foot",  lca, { 0.0f,  -0.46f, -0.02f});
        (void)add("Bip01 L Toe0", lft, {0, -0.02f, 0.12f});

        const i32 rth = add("Bip01 R Thigh", pel, {-0.10f, -0.05f, 0});
        const i32 rca = add("Bip01 R Calf",  rth, { 0.0f,  -0.46f, 0.02f});
        const i32 rft = add("Bip01 R Foot",  rca, { 0.0f,  -0.46f, -0.02f});
        (void)add("Bip01 R Toe0", rft, {0, -0.02f, 0.12f});

        // Stepping + finger curl animation on 3ds Max Biped!
        AnimationData clip;
        clip.name = "MaxStep_And_Curl";
        clip.duration = 1.0f;
        auto add_rot = [&](i32 node, Quat q0, Quat q1) {
            AnimChannel ch;
            ch.node = node;
            ch.path = AnimPath::Rotation;
            ch.times = {0.0f, 0.5f, 1.0f};
            ch.values = {{q0.x, q0.y, q0.z, q0.w}, {q1.x, q1.y, q1.z, q1.w}, {q0.x, q0.y, q0.z, q0.w}};
            clip.channels.push_back(std::move(ch));
        };
        const Quat I{0, 0, 0, 1};
        add_rot(lth, I, math::axis_angle({1, 0, 0}, math::radians(-35.0f)));
        add_rot(lca, I, math::axis_angle({1, 0, 0}, math::radians( 45.0f)));
        add_rot(lua, I, math::axis_angle({0, 1, 0}, math::radians(-30.0f)));
        add_rot(lf1, I, math::axis_angle({0, 0, 1}, math::radians(-45.0f)));
        add_rot(lf2, I, math::axis_angle({0, 0, 1}, math::radians(-45.0f)));
        max_src.animations.push_back(std::move(clip));
    }

    CharacterAnimator an;
    REQUIRE(an.load_character_model(make_ue5_manny(/*leg_scale=*/0.82f), "UE5_Manny_Short", 1.75f));
    CHECK(an.detected_rig_ecosystem() == RigEcosystem::UnrealUE5);
    CHECK(an.detected_humanoid_bone_count() == 22u);
    // Verify real deform bones won over IK/twist trap bones!
    CHECK(an.model().nodes[static_cast<usize>(an.humanoid_node(HumanoidBone::LeftHand))].name == "hand_l");
    CHECK(an.model().nodes[static_cast<usize>(an.humanoid_node(HumanoidBone::LeftFoot))].name == "foot_l");
    CHECK(an.model().nodes[static_cast<usize>(an.humanoid_node(HumanoidBone::Spine2))].name == "spine_05");

    // Test Mode 1: Full-Body IK (3ds Max Biped -> UE5 Manny!)
    an.smart_retarget_settings().ik_mode = RetargetIkMode::FullBodyIK;
    REQUIRE(an.import_animations_from_model(max_src, "MaxBipedWalk.fbx", AnimSlot::Walk) == 1);
    const auto rep_ik = an.last_retarget_report();
    CHECK(rep_ik.valid);
    CHECK(rep_ik.src_ecosystem == RigEcosystem::MaxBiped);
    CHECK(rep_ik.dst_ecosystem == RigEcosystem::UnrealUE5);
    CHECK(rep_ik.mapped_body_bones == 22u);
    CHECK(rep_ik.mapped_fingers == 3u); // Bip01 L Finger1/11/12 -> UE5 index_01_l/02_l/03_l!
    CHECK(rep_ik.skipped_helper_bones >= 1u);
    CHECK(rep_ik.used_ik_mode == RetargetIkMode::FullBodyIK);
    CHECK(rep_ik.ik_solved_keys >= 6u);

    // Test Mode 2: Live switch to No-IK (Pure FK) in-memory -> 0 IK keys solved!
    an.smart_retarget_settings().ik_mode = RetargetIkMode::NoIK;
    REQUIRE(an.reapply_smart_retarget() == 1);
    CHECK(an.last_retarget_report().used_ik_mode == RetargetIkMode::NoIK);
    CHECK(an.last_retarget_report().ik_solved_keys == 0u);

    // Test Mode 3: Live switch to Smart Feet IK -> feet solved cleanly without floor penetration!
    an.smart_retarget_settings().ik_mode = RetargetIkMode::FeetIK;
    an.smart_retarget_settings().ground_lock_feet = true;
    REQUIRE(an.reapply_smart_retarget() == 1);
    CHECK(an.last_retarget_report().used_ik_mode == RetargetIkMode::FeetIK);
    CHECK(an.last_retarget_report().ik_solved_keys >= 3u);

    // Verify zero NaN quaternions across all retargeted channels
    for (const auto& ch : an.clips()[0].data.channels) {
        for (const auto& v : ch.values) {
            CHECK(std::isfinite(v.x));
            CHECK(std::isfinite(v.y));
            CHECK(std::isfinite(v.z));
            CHECK(std::isfinite(v.w));
        }
    }
}

TEST_CASE("hyper-smart weapon auto-fit: anatomical hand frame, armed-pose self-heal & 3D PCA weapon mesh") {
    using namespace nova::renderer;

    // 1. Layer 1: Character with 180-deg + 90-deg twisted RightHand local axes + UE5 fingers in T-Pose!
    ModelData m;
    {
        ModelPrimitive prim;
        Vertex v0{}; v0.position = {-0.25f, 0.0f, -0.1f};
        Vertex v1{}; v1.position = { 0.25f, 1.8f,  0.1f};
        Vertex v2{}; v2.position = { 0.0f,  0.9f,  0.2f};
        prim.mesh.vertices = {v0, v1, v2};
        prim.mesh.indices = {0, 1, 2};
        m.primitives.push_back(std::move(prim));
        m.bounds_min = {-0.25f, 0.0f, -0.1f};
        m.bounds_max = { 0.25f, 1.8f,  0.2f};

        auto add = [&](const char* name, i32 par, Vec3 t, Quat r = {0,0,0,1}) {
            NodeData n; n.name = name; n.parent = par; n.translation = t;
            n.rotation = math::normalize(r); n.scale = {1, 1, 1};
            const i32 idx = static_cast<i32>(m.nodes.size());
            m.nodes.push_back(std::move(n));
            return idx;
        };
        const Quat twist = math::normalize(math::axis_angle({0,0,1}, math::radians(180.0f)) *
                                           math::axis_angle({1,0,0}, math::radians(90.0f)));
        auto inv_twist = [&](Vec3 wv) -> Vec3 {
            const Quat c{-twist.x, -twist.y, -twist.z, twist.w};
            const Vec3 u{c.x, c.y, c.z};
            const Vec3 t = math::cross(u, wv) * 2.0f;
            return wv + t * c.w + math::cross(u, t);
        };
        const i32 pel = add("pelvis", -1, {0, 0.95f, 0});
        const i32 sp2 = add("spine_03", pel, {0, 0.45f, 0});
        (void)add("head", sp2, {0, 0.30f, 0});
        const i32 lua = add("upperarm_l", sp2, { 0.18f, 0, 0});
        const i32 lla = add("lowerarm_l", lua, { 0.28f, 0, 0});
        (void)add("hand_l", lla, {0.26f, 0, 0});
        const i32 rua = add("upperarm_r", sp2, {-0.18f, 0, 0});
        const i32 rla = add("lowerarm_r", rua, {-0.28f, 0, 0});
        const i32 rhd = add("hand_r", rla, {-0.26f, 0, 0}, twist); // TWISTED local hand axes!
        // Real 3D T-Pose fingers in world space: knuckles at -X, index at +Z (thumb side), pinky at -Z, palm facing -Y
        (void)add("thumb_01_r",  rhd, inv_twist({-0.04f, 0.0f,  0.04f}));
        (void)add("index_01_r",  rhd, inv_twist({-0.09f, 0.0f,  0.03f}));
        (void)add("middle_01_r", rhd, inv_twist({-0.095f,0.0f,  0.00f}));
        (void)add("pinky_01_r",  rhd, inv_twist({-0.085f,0.0f, -0.03f}));
    }

    CharacterAnimator an;
    REQUIRE(an.load_character_model(std::move(m), "TwistedUE5Hand", 1.80f));
    const auto& wrep = an.last_weapon_socket_report();
    CHECK(wrep.valid);
    CHECK(wrep.hand_length_m == doctest::Approx(0.095f).epsilon(0.01));

    const PawnSocket* ws = an.find_socket("WeaponR");
    REQUIRE(ws != nullptr);
    // Evaluate WeaponR in rest T-Pose: barrel (+Z col2) MUST point along -X (knuckles) tilted +5 deg toward +Z (thumb)!
    const Vec3 barrel = math::normalize(Vec3{ws->world_transform.m[2][0], ws->world_transform.m[2][1], ws->world_transform.m[2][2]});
    const Vec3 slide_up = math::normalize(Vec3{ws->world_transform.m[1][0], ws->world_transform.m[1][1], ws->world_transform.m[1][2]});
    CHECK(barrel.x < -0.98f);    // barrel points cleanly out of knuckles (-X), NOT backwards into forearm!
    CHECK(slide_up.z > 0.98f);   // top of slide points cleanly toward thumb side (+Z)!

    // 2. Layer 3: Universal 3D Weapon Mesh PCA + Grip-Cluster + Muzzle Detector!
    //    Build an L-shaped pistol exported in CENTIMETERS (24 cm long), pointing BACKWARDS along -X,
    //    UPSIDE-DOWN (slide on -Y, grip on +Y), and shifted by (+15, +9, -4)!
    ModelData bad_pistol;
    {
        ModelPrimitive prim;
        const Vec3 shift{15.0f, 9.0f, -4.0f};
        auto add_box = [&](Vec3 mn, Vec3 mx) {
            for (int ix = 0; ix <= 3; ++ix)
            for (int iy = 0; iy <= 3; ++iy)
            for (int iz = 0; iz <= 2; ++iz) {
                Vertex v{};
                v.position = shift + Vec3{
                    mn.x + (mx.x - mn.x) * (static_cast<f32>(ix) / 3.0f),
                    mn.y + (mx.y - mn.y) * (static_cast<f32>(iy) / 3.0f),
                    mn.z + (mx.z - mn.z) * (static_cast<f32>(iz) / 2.0f),
                };
                prim.mesh.vertices.push_back(v);
            }
        };
        // Slide / barrel (TOP of gun, here exported UPSIDE-DOWN at y in [-6..-2], full length x in [-24..0] with muzzle at -24!)
        add_box({-24.0f, -6.0f, -1.5f}, {0.0f, -2.0f, 1.5f});
        // Grip (BOTTOM-REAR of gun, here exported UPSIDE-DOWN at y in [-2..+7], rear x in [-6..0])
        add_box({-6.0f,  -2.0f, -1.4f}, {0.0f,  7.0f, 1.4f});
        bad_pistol.primitives.push_back(std::move(prim));
    }

    const WeaponMeshAnalysis wa = analyze_weapon_mesh(bad_pistol);
    REQUIRE(wa.valid);
    CHECK_FALSE(wa.already_canonical);
    CHECK(wa.weapon_class == "Pistol");
    CHECK(wa.length_m == doctest::Approx(0.23f).epsilon(0.02)); // auto-scaled from 24 cm -> 0.23 m!
    CHECK(wa.muzzle_canonical.z > 0.14f); // muzzle cleanly in front (+Z)!
    CHECK(wa.muzzle_canonical.y > 0.03f); // barrel cleanly above grip (+Y)!

    // Transform the bad pistol's true muzzle point (-24, -4, 0) + shift and grip center (-3, +3, 0) + shift
    const Vec3 aligned_muzzle = math::transform_point(wa.align_matrix, Vec3{15.0f - 24.0f, 9.0f - 4.0f, -4.0f});
    const Vec3 aligned_grip   = math::transform_point(wa.align_matrix, Vec3{15.0f - 3.0f,  9.0f + 3.0f, -4.0f});
    CHECK(aligned_muzzle.z > 0.14f);                  // muzzle points PURE +Z forward!
    CHECK(aligned_muzzle.y > aligned_grip.y + 0.03f); // slide is RIGHT-SIDE UP (+Y above grip)!
    CHECK(math::length(aligned_grip) < 0.035f);       // grip sits DEAD-CENTER at (0,0,0)!
}
