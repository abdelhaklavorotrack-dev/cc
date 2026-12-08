#include <doctest/doctest.h>

#include "nova/gameplay/pawn_animation.hpp"
#include "nova/gameplay/pawn_system.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

using namespace nova;
using namespace nova::gameplay;

namespace {

// Builds a clean, self-contained 1.80m humanoid skinned rig with Hips, Spine, Head,
// and full 3-bone Left/Right legs + a looping 1.0s "Idle" animation clip.
renderer::ModelData make_synthetic_humanoid_rig() {
    renderer::ModelData m;

    auto add_node = [&](std::string name, i32 parent, Vec3 t) -> i32 {
        decltype(m.nodes)::value_type n{};
        n.name = std::move(name);
        n.parent = parent;
        n.translation = t;
        n.rotation = {0.0f, 0.0f, 0.0f, 1.0f};
        n.scale = {1.0f, 1.0f, 1.0f};
        const i32 id = static_cast<i32>(m.nodes.size());
        m.nodes.push_back(std::move(n));
        return id;
    };

    // Nodes in meters (Y-up, facing +Z, feet at Y = 0.0, head at Y = 1.75)
    const i32 hips  = add_node("Hips",          -1,    { 0.00f, 0.90f, 0.0f});
    const i32 spine = add_node("Spine",         hips,  { 0.00f, 0.40f, 0.0f});
    const i32 head  = add_node("Head",          spine, { 0.00f, 0.45f, 0.0f});

    const i32 l_up  = add_node("LeftUpLeg",     hips,  { 0.14f,  0.00f, 0.0f});
    const i32 l_lo  = add_node("LeftLeg",       l_up,  { 0.00f, -0.45f, 0.02f});
    const i32 l_ft  = add_node("LeftFoot",      l_lo,  { 0.00f, -0.45f, -0.02f});

    const i32 r_up  = add_node("RightUpLeg",    hips,  {-0.14f,  0.00f, 0.0f});
    const i32 r_lo  = add_node("RightLeg",      r_up,  { 0.00f, -0.45f, 0.02f});
    const i32 r_ft  = add_node("RightFoot",     r_lo,  { 0.00f, -0.45f, -0.02f});

    // Build rest world matrices so inverse bind matrices are exact
    const auto rp = renderer::rest_pose(m);
    std::vector<Mat4> rest_w;
    renderer::node_world_matrices(m, rp, rest_w);

    renderer::SkinData skin{};
    for (i32 ni = 0; ni < static_cast<i32>(m.nodes.size()); ++ni) {
        skin.joints.push_back(ni);
        skin.inverse_bind.push_back(math::inverse_affine(rest_w[static_cast<usize>(ni)]));
    }
    m.skins.push_back(std::move(skin));

    // Create a simple skinned primitive spanning Y=0.0 (feet) to Y=1.80 (top of head)
    renderer::ModelPrimitive prim{};
    prim.skin = 0;
    prim.node = hips;
    auto push_vert = [&](Vec3 pos, u16 joint_idx) {
        renderer::Vertex v{};
        v.position = pos;
        v.normal = {0.0f, 0.0f, 1.0f};
        v.tangent = {1.0f, 0.0f, 0.0f, 1.0f};
        v.uv = {0.0f, 0.0f};
        prim.mesh.vertices.push_back(v);
        prim.joints.push_back({joint_idx, 0, 0, 0});
        prim.weights.push_back({1.0f, 0.0f, 0.0f, 0.0f});
    };
    push_vert({ 0.14f, 0.00f, 0.0f}, static_cast<u16>(l_ft));
    push_vert({-0.14f, 0.00f, 0.0f}, static_cast<u16>(r_ft));
    push_vert({ 0.00f, 0.90f, 0.0f}, static_cast<u16>(hips));
    push_vert({ 0.00f, 1.80f, 0.0f}, static_cast<u16>(head));
    prim.mesh.indices = {0, 1, 2, 0, 2, 3};
    m.primitives.push_back(std::move(prim));

    // Embedded 1.0s looping Idle clip (tiny subtle spine breathe)
    renderer::AnimationData idle{};
    idle.name = "Idle";
    idle.duration = 1.0f;
    renderer::AnimChannel ch{};
    ch.node = spine;
    ch.path = renderer::AnimPath::Translation;
    ch.interpolation = renderer::AnimInterpolation::Linear;
    ch.times = {0.0f, 0.5f, 1.0f};
    ch.values = {
        {0.0f, 0.40f, 0.0f, 0.0f},
        {0.0f, 0.41f, 0.0f, 0.0f},
        {0.0f, 0.40f, 0.0f, 0.0f},
    };
    idle.channels.push_back(std::move(ch));
    m.animations.push_back(std::move(idle));

    return m;
}

} // namespace

TEST_CASE("AnimNotify fires accurately on phase crossing, loop wrap, and sound/socket dispatch") {
    CharacterAnimator anim;
    REQUIRE(anim.load_character_model(make_synthetic_humanoid_rig(), "TestHero", 1.80f));
    anim.secondary_motion = false;
    anim.foot_ik_enabled = false;

    AnimNotify n_sound{};
    n_sound.clip_name = "Idle";
    n_sound.phase = 0.25f;
    n_sound.kind = AnimNotifyKind::Sound;
    n_sound.event_name = "Reload";
    n_sound.param_float = 0.9f;
    anim.add_notify(n_sound);

    AnimNotify n_hit{};
    n_hit.clip_name = "idle"; // case-insensitive clip match
    n_hit.phase = 0.70f;
    n_hit.kind = AnimNotifyKind::Hitbox;
    n_hit.event_name = "MeleeHit";
    n_hit.param_str = "Head";
    n_hit.param_float = 35.0f;
    anim.add_notify(n_hit);

    AnimNotify n_bp{};
    n_bp.clip_name = "*"; // wildcard match
    n_bp.phase = 0.95f;
    n_bp.kind = AnimNotifyKind::BlueprintEvent;
    n_bp.event_name = "LoopDone";
    anim.add_notify(n_bp);

    PawnRuntimeState st{};
    st.feet_pos = {2.0f, 1.0f, -3.0f};
    st.body_yaw = 0.0f;
    st.grounded = true;
    st.horizontal_speed = 0.0f;

    int sound_hits = 0;
    int melee_hits = 0;
    int bp_hits = 0;
    int reload_audio_events = 0;
    Vec3 last_melee_pos{};

    std::vector<PawnAudioEvent> audio;
    // Step 2 full 1.0s loops at 20 Hz (40 steps * 0.05s = 2.0s)
    for (int i = 0; i < 40; ++i) {
        audio.clear();
        anim.update(0.05f, st, audio);
        for (const FiredAnimNotify& fn : anim.fired_notifies()) {
            if (fn.event_name == "Reload")   ++sound_hits;
            if (fn.event_name == "MeleeHit") { ++melee_hits; last_melee_pos = fn.world_pos; }
            if (fn.event_name == "LoopDone") ++bp_hits;
        }
        for (const PawnAudioEvent& ev : audio) {
            if (ev.cue == PawnAudioCue::Reload) ++reload_audio_events;
        }
    }

    CHECK(sound_hits == 2);
    CHECK(reload_audio_events == 2);
    CHECK(melee_hits == 2);
    CHECK(bp_hits == 2);
    // Head socket is ~1.75m above feet_pos.y = 1.0 -> world Y > 2.2m
    CHECK(last_melee_pos.y > st.feet_pos.y + 1.2f);
}

TEST_CASE("2-Bone Foot IK lowers pelvis and grounds feet independently on sloped/stepped terrain") {
    CharacterAnimator anim;
    REQUIRE(anim.load_character_model(make_synthetic_humanoid_rig(), "IkHero", 1.80f));
    anim.secondary_motion = false;
    anim.foot_ik_enabled = true;
    anim.foot_ik_blend_speed = 25.0f;

    PawnRuntimeState st{};
    st.feet_pos = {0.0f, 0.0f, 0.0f};
    st.body_yaw = math::kPi * 0.5f; // model_rot_y = 0 -> draw space aligns directly with world space (+X left, -X right)
    st.grounded = true;

    std::vector<PawnAudioEvent> audio;

    // 1. Flat ground at Y=0 -> offsets stay 0
    FootGroundQuery flat_q = [](f32, f32, f32, f32& out_y, Vec3& out_n) -> bool {
        out_y = 0.0f;
        out_n = {0.0f, 1.0f, 0.0f};
        return true;
    };
    for (int i = 0; i < 10; ++i) anim.update(1.0f / 60.0f, st, audio, flat_q);
    CHECK(std::abs(anim.foot_ik_pelvis_offset()) < 1e-3f);
    CHECK(std::abs(anim.foot_ik_left_offset()) < 1e-3f);
    CHECK(std::abs(anim.foot_ik_right_offset()) < 1e-3f);

    Vec3 base_l{}, base_r{};
    REQUIRE(anim.node_draw_pos(anim.humanoid_node(HumanoidBone::LeftFoot), base_l));
    REQUIRE(anim.node_draw_pos(anim.humanoid_node(HumanoidBone::RightFoot), base_r));

    // 2. Stepped terrain: +X side (LeftFoot) is on +0.16m stair, -X side (RightFoot) is on -0.20m lower step
    FootGroundQuery stair_q = [](f32 x, f32, f32, f32& out_y, Vec3& out_n) -> bool {
        out_y = (x >= 0.0f) ? 0.16f : -0.20f;
        out_n = {0.0f, 1.0f, 0.0f};
        return true;
    };
    for (int i = 0; i < 45; ++i) anim.update(1.0f / 60.0f, st, audio, stair_q);

    CHECK(anim.foot_ik_active());
    CHECK(anim.foot_ik_pelvis_offset() < -0.15f);
    CHECK(anim.foot_ik_left_offset() == doctest::Approx(0.16f).epsilon(0.02f));
    CHECK(anim.foot_ik_right_offset() == doctest::Approx(-0.20f).epsilon(0.02f));

    Vec3 ik_l{}, ik_r{};
    REQUIRE(anim.node_draw_pos(anim.humanoid_node(HumanoidBone::LeftFoot), ik_l));
    REQUIRE(anim.node_draw_pos(anim.humanoid_node(HumanoidBone::RightFoot), ik_r));
    CHECK(ik_l.y == doctest::Approx(base_l.y + 0.16f).epsilon(0.035f));
    CHECK(ik_r.y == doctest::Approx(base_r.y - 0.20f).epsilon(0.035f));

    // 3. Disabling Foot IK cleanly decays offsets back toward 0
    anim.foot_ik_enabled = false;
    for (int i = 0; i < 45; ++i) anim.update(1.0f / 60.0f, st, audio, stair_q);
    CHECK_FALSE(anim.foot_ik_active());
    CHECK(std::abs(anim.foot_ik_pelvis_offset()) < 0.02f);
}

TEST_CASE("Fast single-pass skinning outputs valid normalized vertices and PawnSystem saves/loads notifies") {
    CharacterAnimator anim;
    REQUIRE(anim.load_character_model(make_synthetic_humanoid_rig(), "SkinHero", 1.80f));
    PawnRuntimeState st{};
    st.grounded = true;
    std::vector<PawnAudioEvent> audio;
    anim.update(1.0f / 60.0f, st, audio);

    std::vector<std::vector<renderer::Vertex>> prims;
    for (int frame = 0; frame < 5; ++frame) {
        REQUIRE(anim.evaluate_skinning(prims, false));
        REQUIRE(prims.size() == 1);
        REQUIRE(prims[0].size() == 4);
        f32 min_y = 1e9f, max_y = -1e9f;
        for (const renderer::Vertex& v : prims[0]) {
            CHECK(std::isfinite(v.position.x));
            CHECK(std::isfinite(v.position.y));
            CHECK(std::isfinite(v.position.z));
            CHECK(math::length(v.normal) == doctest::Approx(1.0f).epsilon(0.01f));
            min_y = std::min(min_y, v.position.y);
            max_y = std::max(max_y, v.position.y);
        }
        CHECK(min_y == doctest::Approx(0.0f).epsilon(0.05f));
        CHECK(max_y == doctest::Approx(1.80f).epsilon(0.05f));
    }

    // Round-trip save & load of Foot IK parameters and AnimNotifies via .nova.pawn.json
    PawnSystem ps_save;
    ps_save.animator.foot_ik_enabled = false;
    ps_save.animator.foot_ik_max_reach = 0.62f;
    ps_save.animator.foot_ik_blend_speed = 22.0f;
    ps_save.animator.foot_ik_lift_fade = 0.31f;
    AnimNotify n{};
    n.clip_name = "Run";
    n.phase = 0.42f;
    n.kind = AnimNotifyKind::Hitbox;
    n.event_name = "SlashWindow";
    n.param_str = "RightHand";
    n.param_float = 40.0f;
    ps_save.animator.add_notify(n);

    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "nova_anim_notify_test.nova.pawn.json";
    REQUIRE(ps_save.save_pawn_asset(tmp));

    PawnSystem ps_load;
    std::string err;
    REQUIRE(ps_load.load_pawn_asset(tmp, {}, &err));
    CHECK_FALSE(ps_load.animator.foot_ik_enabled);
    CHECK(ps_load.animator.foot_ik_max_reach == doctest::Approx(0.62f));
    CHECK(ps_load.animator.foot_ik_blend_speed == doctest::Approx(22.0f));
    CHECK(ps_load.animator.foot_ik_lift_fade == doctest::Approx(0.31f));
    REQUIRE(ps_load.animator.notifies().size() == 1);
    CHECK(ps_load.animator.notifies()[0].clip_name == "Run");
    CHECK(ps_load.animator.notifies()[0].phase == doctest::Approx(0.42f));
    CHECK(ps_load.animator.notifies()[0].kind == AnimNotifyKind::Hitbox);
    CHECK(ps_load.animator.notifies()[0].event_name == "SlashWindow");
    CHECK(ps_load.animator.notifies()[0].param_str == "RightHand");
    CHECK(ps_load.animator.notifies()[0].param_float == doctest::Approx(40.0f));

    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}

TEST_CASE("Visual Anim State Machine CRUD, 2D BlendSpace live pad & JSON round-trip") {
    PawnSystem ps;
    REQUIRE(ps.animator.load_character_model(make_synthetic_humanoid_rig(), "AnimGraphHero", 1.80f));
    const usize base_states = ps.animator.states().size();
    REQUIRE(base_states >= 4);

    // 1. Add custom state + transition, then verify removal safely re-indexes transitions
    AnimStateNode dodge{};
    dodge.name = "Combat_Dodge";
    dodge.slot = AnimSlot::Slide;
    dodge.graph_pos = {420.0f, 360.0f};
    dodge.loop = false;
    const i32 dodge_idx = ps.animator.add_state(dodge);
    REQUIRE(dodge_idx == static_cast<i32>(base_states));

    AnimTransitionRule tr{};
    tr.from_state = -1; // Any State -> Combat_Dodge
    tr.to_state = dodge_idx;
    tr.condition = AnimConditionKind::IsAiming;
    tr.blend_duration = 0.12f;
    tr.priority = 12;
    const i32 tr_idx = ps.animator.add_transition(tr);
    REQUIRE(tr_idx >= 0);

    // 2. Drive live 2D BlendSpace Pad: Idle -> Walk -> Sprint -> Aim (Combat_Dodge)
    ps.tick_anim_graph_pad(1.0f / 60.0f, 0.0f, 0.0f, true, false, false, false, false);
    CHECK(ps.state.active_state_name == "Idle");

    ps.tick_anim_graph_pad(1.0f / 60.0f, 0.0f, 0.45f, true, false, false, false, false);
    CHECK(ps.state.active_state_name == "Walk");
    CHECK(ps.animator.last_transition_pulse() > 0.5f);

    ps.tick_anim_graph_pad(1.0f / 60.0f, 0.0f, 0.95f, true, true, false, false, false);
    CHECK(ps.state.active_state_name == "Sprint");

    ps.tick_anim_graph_pad(1.0f / 60.0f, 0.0f, 0.0f, true, false, false, false, true);
    CHECK(ps.state.active_state_name == "Combat_Dodge");

    // 3. Round-trip save/load custom states & transitions via .nova.pawn.json
    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "nova_anim_graph_test.nova.pawn.json";
    REQUIRE(ps.save_pawn_asset(tmp));

    PawnSystem ps2;
    std::string err;
    REQUIRE(ps2.load_pawn_asset(tmp, {}, &err));
    CHECK(ps2.animator.states().size() == ps.animator.states().size());
    CHECK(ps2.animator.states().back().name == "Combat_Dodge");
    CHECK(ps2.animator.states().back().graph_pos.x == doctest::Approx(420.0f));
    CHECK(ps2.animator.transitions().size() == ps.animator.transitions().size());

    // 4. Removing the custom state removes its transition cleanly without corrupting indices
    const usize tr_before = ps2.animator.transitions().size();
    CHECK(ps2.animator.remove_state(dodge_idx));
    CHECK(ps2.animator.states().size() == base_states);
    CHECK(ps2.animator.transitions().size() < tr_before);

    // 5. Phase scrubbing clamps cleanly in [0, 1] and updates active_clip_phase()
    ps.animator.scrub_active_phase(0.65f);
    CHECK(ps.animator.active_clip_phase() == doctest::Approx(0.65f));
    ps.animator.scrub_active_phase(2.5f);
    CHECK(ps.animator.active_clip_phase() == doctest::Approx(1.0f));
    ps.animator.scrub_active_phase(-1.0f);
    CHECK(ps.animator.active_clip_phase() == doctest::Approx(0.0f));

    // 6. Phase 3: create_blank_clip + side-effect-free 3D Onion Skinning sampler
    const i32 blank_ci = ps.animator.create_blank_clip("Hero_Custom_Slash", 1.5f, AnimSlot::Custom1);
    REQUIRE(blank_ci >= 0);
    CHECK(ps.animator.clips()[static_cast<usize>(blank_ci)].name == "Hero_Custom_Slash");
    CHECK(ps.animator.clips()[static_cast<usize>(blank_ci)].duration == doctest::Approx(1.5f));
    CHECK(ps.animator.slot_bindings()[static_cast<usize>(AnimSlot::Custom1)].clip_index == blank_ci);

    std::vector<std::pair<Vec3, Vec3>> onion_segs;
    REQUIRE(ps.animator.sample_humanoid_bones_at_phase(blank_ci, 0.35f, onion_segs));
    CHECK(onion_segs.size() >= 6);
    for (const auto& [a, b] : onion_segs) {
        CHECK(std::isfinite(a.x));
        CHECK(std::isfinite(b.y));
    }

    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}

namespace {

// Mixamo-style T-pose humanoid (Spine/Spine1/Spine2/Neck/Head, shoulders, arms, legs) whose looping "Idle" clip
// breaks three joints: left elbow hyperextended 50, right knee bent FORWARD 40, left upper arm driven down
// through the ribs (120 below horizontal).
renderer::ModelData make_broken_pose_rig() {
    renderer::ModelData m;
    auto add_node = [&](std::string name, i32 parent, Vec3 t) -> i32 {
        decltype(m.nodes)::value_type n{};
        n.name = std::move(name);
        n.parent = parent;
        n.translation = t;
        n.rotation = {0.0f, 0.0f, 0.0f, 1.0f};
        n.scale = {1.0f, 1.0f, 1.0f};
        m.nodes.push_back(std::move(n));
        return static_cast<i32>(m.nodes.size()) - 1;
    };
    const i32 hips = add_node("Hips", -1, {0.0f, 0.95f, 0.0f});
    const i32 sp0 = add_node("Spine", hips, {0.0f, 0.10f, 0.0f});
    const i32 sp1 = add_node("Spine1", sp0, {0.0f, 0.12f, 0.0f});
    const i32 sp2 = add_node("Spine2", sp1, {0.0f, 0.14f, 0.0f});
    const i32 neck = add_node("Neck", sp2, {0.0f, 0.16f, 0.0f});
    const i32 head = add_node("Head", neck, {0.0f, 0.10f, 0.0f});
    i32 l_arm = -1, l_fore = -1, r_knee = -1;
    for (int side = 0; side < 2; ++side) {
        const f32 sx = side == 0 ? 1.0f : -1.0f;
        const std::string s = side == 0 ? "Left" : "Right";
        const i32 sh = add_node(s + "Shoulder", sp2, {0.06f * sx, 0.12f, 0.0f});
        const i32 arm = add_node(s + "Arm", sh, {0.12f * sx, 0.0f, 0.0f});
        const i32 fore = add_node(s + "ForeArm", arm, {0.27f * sx, 0.0f, 0.0f});
        (void)add_node(s + "Hand", fore, {0.25f * sx, 0.0f, 0.0f});
        const i32 up = add_node(s + "UpLeg", hips, {0.10f * sx, -0.05f, 0.0f});
        const i32 lo = add_node(s + "Leg", up, {0.0f, -0.42f, 0.01f});
        (void)add_node(s + "Foot", lo, {0.0f, -0.40f, -0.01f});
        if (side == 0) {
            l_arm = arm;
            l_fore = fore;
        } else {
            r_knee = lo;
        }
    }

    const auto rp = renderer::rest_pose(m);
    std::vector<Mat4> rest_w;
    renderer::node_world_matrices(m, rp, rest_w);
    renderer::SkinData skin{};
    for (i32 ni = 0; ni < static_cast<i32>(m.nodes.size()); ++ni) {
        skin.joints.push_back(ni);
        skin.inverse_bind.push_back(math::inverse_affine(rest_w[static_cast<usize>(ni)]));
    }
    m.skins.push_back(std::move(skin));
    renderer::ModelPrimitive prim{};
    prim.skin = 0;
    prim.node = hips;
    auto push_vert = [&](Vec3 pos, i32 joint) {
        renderer::Vertex v{};
        v.position = pos;
        v.normal = {0.0f, 0.0f, 1.0f};
        v.tangent = {1.0f, 0.0f, 0.0f, 1.0f};
        prim.mesh.vertices.push_back(v);
        prim.joints.push_back({static_cast<u16>(joint), 0, 0, 0});
        prim.weights.push_back({1.0f, 0.0f, 0.0f, 0.0f});
    };
    push_vert({0.10f, 0.0f, 0.0f}, hips);
    push_vert({-0.10f, 0.0f, 0.0f}, hips);
    push_vert({0.0f, 0.95f, 0.0f}, hips);
    push_vert({0.0f, 1.80f, 0.0f}, head);
    prim.mesh.indices = {0, 1, 2, 0, 2, 3};
    m.primitives.push_back(std::move(prim));

    renderer::AnimationData idle{};
    idle.name = "Idle";
    idle.duration = 1.0f;
    auto rot_channel = [&](i32 node, Vec3 axis, f32 deg) {
        const f32 h = deg * 0.5f * math::kPi / 180.0f;
        const f32 s = std::sin(h);
        renderer::AnimChannel ch{};
        ch.node = node;
        ch.path = renderer::AnimPath::Rotation;
        ch.interpolation = renderer::AnimInterpolation::Linear;
        ch.times = {0.0f, 1.0f};
        const math::Vec4 q{axis.x * s, axis.y * s, axis.z * s, std::cos(h)};
        ch.values = {q, q};
        idle.channels.push_back(std::move(ch));
    };
    rot_channel(l_fore, {0.0f, 1.0f, 0.0f}, 50.0f);    // forearm swung BACKWARD (elbow hyperextension)
    rot_channel(r_knee, {1.0f, 0.0f, 0.0f}, -40.0f);   // shin swung FORWARD (knee hyperextension)
    rot_channel(l_arm, {0.0f, 0.0f, 1.0f}, -120.0f);   // upper arm down past the side, into the chest
    m.animations.push_back(std::move(idle));
    return m;
}

f32 bone_angle_deg(const CharacterAnimator& a, HumanoidBone b0, HumanoidBone b1, HumanoidBone b2) {
    Vec3 p0{}, p1{}, p2{};
    REQUIRE(a.node_draw_pos(a.humanoid_node(b0), p0));
    REQUIRE(a.node_draw_pos(a.humanoid_node(b1), p1));
    REQUIRE(a.node_draw_pos(a.humanoid_node(b2), p2));
    const Vec3 u = math::normalize(p1 - p0), v = math::normalize(p2 - p1);
    return std::acos(std::clamp(math::dot(u, v), -1.0f, 1.0f)) * 180.0f / math::kPi;
}

} // namespace

TEST_CASE("Joint Limits clamp hyperextended elbows / knees and arms through the chest with Jolt swing-twist limits") {
    PawnRuntimeState st{};
    st.feet_pos = {0.0f, 0.0f, 0.0f};
    st.body_yaw = math::kPi * 0.5f;
    st.grounded = true;
    std::vector<PawnAudioEvent> audio;

    auto run = [&](CharacterAnimator& anim, bool limits) {
        REQUIRE(anim.load_character_model(make_broken_pose_rig(), "LimitHero", 1.80f));
        anim.secondary_motion = false;
        anim.foot_ik_enabled = false;
        anim.arm_spread_deg = 0.0f;
        anim.joint_limits_enabled = limits;
        for (int i = 0; i < 12; ++i) anim.update(1.0f / 60.0f, st, audio, {});
    };

    CharacterAnimator raw;
    run(raw, false);
    const f32 raw_elbow = bone_angle_deg(raw, HumanoidBone::LeftUpperArm, HumanoidBone::LeftLowerArm, HumanoidBone::LeftHand);
    const f32 raw_knee = bone_angle_deg(raw, HumanoidBone::RightUpperLeg, HumanoidBone::RightLowerLeg, HumanoidBone::RightFoot);
    Vec3 raw_sh{}, raw_el{};
    REQUIRE(raw.node_draw_pos(raw.humanoid_node(HumanoidBone::LeftUpperArm), raw_sh));
    REQUIRE(raw.node_draw_pos(raw.humanoid_node(HumanoidBone::LeftLowerArm), raw_el));
    CHECK(raw_elbow == doctest::Approx(50.0f).epsilon(0.05f));
    CHECK(raw_knee > 30.0f);
    CHECK(raw.joint_limits_clamped() == 0u);

    CharacterAnimator lim;
    run(lim, true);
    const f32 elbow = bone_angle_deg(lim, HumanoidBone::LeftUpperArm, HumanoidBone::LeftLowerArm, HumanoidBone::LeftHand);
    const f32 knee = bone_angle_deg(lim, HumanoidBone::RightUpperLeg, HumanoidBone::RightLowerLeg, HumanoidBone::RightFoot);
    Vec3 sh{}, el{};
    REQUIRE(lim.node_draw_pos(lim.humanoid_node(HumanoidBone::LeftUpperArm), sh));
    REQUIRE(lim.node_draw_pos(lim.humanoid_node(HumanoidBone::LeftLowerArm), el));
    const f32 chest_axis = math::normalize(el - sh).x;       // body yaw pi/2 -> draw +X is character left
    const f32 raw_chest_axis = math::normalize(raw_el - raw_sh).x;
    MESSAGE("elbow " << raw_elbow << " -> " << elbow << ", knee " << raw_knee << " -> " << knee
                     << ", upper arm lateral " << raw_chest_axis << " -> " << chest_axis
                     << ", clamped joints " << lim.joint_limits_clamped());
    CHECK(elbow < 9.0f);                 // elbow hinge limit -8 deg
    CHECK(knee < 6.0f);                  // knee hinge limit -5 deg
    CHECK(raw_chest_axis < -0.4f);       // animated arm points into the torso
    CHECK(chest_axis > -0.2f);           // limited arm stops at the side (100 deg below horizontal)
    CHECK(lim.joint_limits_clamped() >= 3u);
    CHECK(lim.joint_limits_max_violation_deg() > 15.0f);
}

TEST_CASE("Arm Spread opens the shoulders while standing and fades while aiming") {
    PawnRuntimeState st{};
    st.feet_pos = {0.0f, 0.0f, 0.0f};
    st.body_yaw = math::kPi * 0.5f;
    st.grounded = true;
    std::vector<PawnAudioEvent> audio;
    auto run = [&](CharacterAnimator& anim, f32 spread, f32 ads) {
        REQUIRE(anim.load_character_model(make_broken_pose_rig(), "SpreadHero", 1.80f));
        anim.secondary_motion = false;
        anim.foot_ik_enabled = false;
        anim.joint_limits_enabled = false;
        anim.arm_spread_deg = spread;
        st.ads_alpha = ads;
        for (int i = 0; i < 90; ++i) anim.update(1.0f / 60.0f, st, audio, {});
    };
    auto lateral = [](const CharacterAnimator& a) {
        Vec3 sh{}, el{};
        REQUIRE(a.node_draw_pos(a.humanoid_node(HumanoidBone::LeftUpperArm), sh));
        REQUIRE(a.node_draw_pos(a.humanoid_node(HumanoidBone::LeftLowerArm), el));
        return std::atan2(math::normalize(el - sh).x, -math::normalize(el - sh).y) * 180.0f / math::kPi;
    };
    CharacterAnimator off, on, aiming;
    run(off, 0.0f, 0.0f);
    run(on, 20.0f, 0.0f);
    run(aiming, 20.0f, 1.0f);
    const f32 a_off = lateral(off), a_on = lateral(on), a_aim = lateral(aiming);
    MESSAGE("left upper arm away from the body: " << a_off << " -> " << a_on << " (aiming " << a_aim << ")");
    CHECK(a_on - a_off == doctest::Approx(20.0f).epsilon(0.08f)); // outward (character left = +X here)
    CHECK(std::abs(a_aim - a_off) < 1.0f);
    CHECK(on.arm_spread_applied_deg() == doctest::Approx(20.0f).epsilon(0.02f));
}

TEST_CASE("Adaptive Foot IK: Smart Stairs anti-clipping, Slope Ankle Alignment & Any-Floor Normal Probe") {
    CharacterAnimator anim;
    REQUIRE(anim.load_character_model(make_synthetic_humanoid_rig(), "StairHero", 1.80f));
    anim.secondary_motion = false;
    anim.joint_limits_enabled = false;
    anim.foot_ik_enabled = true;
    anim.foot_ik_stair_adapt = true;
    anim.foot_ik_ankle_align = true;
    anim.foot_ik_blend_speed = 30.0f;

    PawnRuntimeState st{};
    st.feet_pos = {0.0f, 0.0f, 0.0f};
    st.body_yaw = math::kPi * 0.5f; // character faces +Z, left = +X, right = -X
    st.grounded = true;
    st.horizontal_speed = 1.5f;
    std::vector<PawnAudioEvent> audio;

    // 1. SMART STAIRS TEST: Left foot on upper flat stair tread (+0.22m), Right foot on lower flat tread (0.0m)!
    FootGroundQuery stairs_q = [](f32 x, f32 z, f32, f32& out_y, Vec3& out_n) -> bool {
        (void)z;
        out_n = {0.0f, 1.0f, 0.0f}; // flat stair treads
        out_y = (x > 0.0f) ? 0.22f : 0.0f;
        return true;
    };
    for (int i = 0; i < 30; ++i) anim.update(1.0f / 60.0f, st, audio, stairs_q);
    CHECK(anim.foot_ik_active());
    CHECK(anim.foot_ik_on_stairs());
    CHECK(anim.foot_ik_left_offset() > 0.18f);           // left foot lifted cleanly onto +0.22m step!
    CHECK(std::abs(anim.foot_ik_right_offset()) < 0.03f); // right foot stays planted on 0.0m tread!
    CHECK(anim.foot_ik_left_normal().y > 0.99f);          // ankles stay LEVEL on flat stair treads!
    CHECK(anim.foot_ik_right_normal().y > 0.99f);

    // 2. STEEP RAMP / SLOPE (25 deg uphill along +Z): ankles MUST tilt to align with the 25-deg slope normal!
    const f32 slope_rad = math::radians(25.0f);
    const Vec3 slope_n = math::normalize(Vec3{0.0f, std::cos(slope_rad), -std::sin(slope_rad)});
    FootGroundQuery slope_q = [&](f32, f32 z, f32, f32& out_y, Vec3& out_n) -> bool {
        out_y = z * std::tan(slope_rad);
        out_n = slope_n;
        return true;
    };
    for (int i = 0; i < 45; ++i) anim.update(1.0f / 60.0f, st, audio, slope_q);
    CHECK(anim.foot_ik_active());
    CHECK_FALSE(anim.foot_ik_on_stairs());
    // Smoothed foot normal converges cleanly onto the 25-deg slope normal
    CHECK(math::dot(anim.foot_ik_left_normal(), slope_n) > 0.98f);
    CHECK(math::dot(anim.foot_ik_right_normal(), slope_n) > 0.98f);
    // Verify LeftFoot bone rotation actually tilted off horizontal to hug the ramp!
    Quat q_lfoot{};
    REQUIRE(anim.node_draw_world_rot(anim.humanoid_node(HumanoidBone::LeftFoot), q_lfoot));
    const Vec3 u{q_lfoot.x, q_lfoot.y, q_lfoot.z};
    const Vec3 up_v{0.0f, 1.0f, 0.0f};
    const Vec3 t = math::cross(u, up_v) * 2.0f;
    const Vec3 foot_up = up_v + t * q_lfoot.w + math::cross(u, t);
    CHECK(math::dot(foot_up, slope_n) > 0.96f);

    // 3. ANY-FLOOR NORMAL PROBE via PawnSystem::tick (Jolt sloped raycast + terrain hill finite-diff normal!)
    PawnSystem ps;
    REQUIRE(ps.animator.load_character_model(make_synthetic_humanoid_rig(), "HillHero", 1.80f));
    ps.animator.secondary_motion = false;
    ps.animator.joint_limits_enabled = false;
    ps.animator.foot_ik_enabled = true;
    ps.animator.foot_ik_ankle_align = true;
    ps.animator.foot_ik_blend_speed = 30.0f;
    ps.begin_play({0.0f, 0.0f, 0.0f}, math::kPi * 0.5f);

    PawnWorldQuery pwq{};
    // Pure sloped terrain heightfield (NO Jolt mesh!) -> PawnSystem computes finite-diff normal automatically!
    pwq.ground_height = [&](f32, f32 z) { return z * std::tan(slope_rad); };
    // Plus a Jolt raycast returning exact sloped mesh normal at the SAME height -> must NEVER be clobbered!
    pwq.raycast = [&](const Vec3& o, const Vec3& d, f32 max_d) -> RaycastHit {
        RaycastHit h{};
        if (d.y < -0.5f) {
            const f32 hy = o.z * std::tan(slope_rad);
            const f32 dist = o.y - hy;
            if (dist >= 0.0f && dist <= max_d) {
                h.hit = true;
                h.distance = dist;
                h.point = {o.x, hy, o.z};
                h.normal = slope_n;
            }
        }
        return h;
    };
    PawnInputState pin{};
    for (int i = 0; i < 40; ++i) ps.tick(1.0f / 60.0f, pin, pwq);
    CHECK(ps.animator.foot_ik_active());
    CHECK(math::dot(ps.animator.foot_ik_left_normal(), slope_n) > 0.96f);
}

TEST_CASE("Adaptive Foot IK Stability: Uphill Walk Smooth Pelvis & Flip-Proof Knee Pole") {
    CharacterAnimator anim;
    REQUIRE(anim.load_character_model(make_synthetic_humanoid_rig(), "SlopeWalker", 1.80f));
    anim.secondary_motion = false;
    anim.joint_limits_enabled = false;
    anim.foot_ik_enabled = true;
    anim.foot_ik_stair_adapt = true;
    anim.foot_ik_ankle_align = true;

    const f32 slope_rad = math::radians(20.0f);
    const Vec3 slope_n = math::normalize(Vec3{0.0f, std::cos(slope_rad), -std::sin(slope_rad)});
    FootGroundQuery hill_q = [&](f32, f32 z, f32, f32& out_y, Vec3& out_n) -> bool {
        out_y = z * std::tan(slope_rad);
        out_n = slope_n;
        return true;
    };

    PawnRuntimeState st{};
    st.body_yaw = math::kPi * 0.5f; // facing +Z
    st.grounded = true;
    st.horizontal_speed = 2.0f;
    std::vector<PawnAudioEvent> audio;

    const i32 l_up = anim.humanoid_node(HumanoidBone::LeftUpperLeg);
    const i32 l_lo = anim.humanoid_node(HumanoidBone::LeftLowerLeg);
    const i32 l_ft = anim.humanoid_node(HumanoidBone::LeftFoot);
    const i32 r_up = anim.humanoid_node(HumanoidBone::RightUpperLeg);
    const i32 r_lo = anim.humanoid_node(HumanoidBone::RightLowerLeg);
    const i32 r_ft = anim.humanoid_node(HumanoidBone::RightFoot);

    f32 prev_pelvis = 0.0f, prev_l = 0.0f, prev_r = 0.0f;
    f32 max_dp = 0.0f, max_dl = 0.0f, max_dr = 0.0f;
    const f32 dt = 1.0f / 60.0f;
    for (int i = 0; i < 90; ++i) {
        st.feet_pos.z += 2.0f * dt;
        st.feet_pos.y = st.feet_pos.z * std::tan(slope_rad);
        anim.update(dt, st, audio, hill_q);

        const f32 p = anim.foot_ik_pelvis_offset();
        const f32 ly = anim.foot_ik_left_offset();
        const f32 ry = anim.foot_ik_right_offset();
        REQUIRE(std::isfinite(p));
        REQUIRE(std::isfinite(ly));
        REQUIRE(std::isfinite(ry));

        if (i >= 15) {
            max_dp = std::max(max_dp, std::abs(p - prev_pelvis));
            max_dl = std::max(max_dl, std::abs(ly - prev_l));
            max_dr = std::max(max_dr, std::abs(ry - prev_r));
        }
        prev_pelvis = p;
        prev_l = ly;
        prev_r = ry;

        // Knees MUST NEVER flip backward behind the hip-ankle line!
        auto draw_pos = [&](i32 n) -> Vec3 {
            const Mat4& m = anim.node_worlds()[static_cast<usize>(n)];
            return {m.m[3][0], m.m[3][1], m.m[3][2]};
        };
        const Vec3 hl = draw_pos(l_up), kl = draw_pos(l_lo), fl = draw_pos(l_ft);
        const Vec3 hr = draw_pos(r_up), kr = draw_pos(r_lo), fr = draw_pos(r_ft);
        CHECK(kl.z >= std::min(hl.z, fl.z) - 0.05f);
        CHECK(kr.z >= std::min(hr.z, fr.z) - 0.05f);
    }
    CHECK(max_dp < 0.025f);
    CHECK(max_dl < 0.04f);
    CHECK(max_dr < 0.04f);
}

TEST_CASE("Turn-in-Place Stability: Continuous S-Curve Yaw, Zero Overshoot & Smooth Mid-Turn Cancel") {
    CharacterAnimator anim;
    renderer::ModelData rig = make_synthetic_humanoid_rig();
    REQUIRE(anim.load_character_model(rig, "TurnHero", 1.80f));
    anim.secondary_motion = false;
    anim.joint_limits_enabled = false;
    anim.foot_ik_enabled = false;

    auto add_turn_clip = [&](const char* name, f32 dur, AnimSlot slot, f32 yaw_delta_rad) {
        renderer::ModelData m = make_synthetic_humanoid_rig();
        m.animations.clear();
        renderer::AnimationData clip{};
        clip.name = name;
        clip.duration = dur;
        renderer::AnimChannel ch{};
        ch.node = anim.humanoid_node(HumanoidBone::Hips);
        ch.path = renderer::AnimPath::Rotation;
        ch.interpolation = renderer::AnimInterpolation::Linear;
        const Quat q0{0.0f, 0.0f, 0.0f, 1.0f};
        const Quat q1 = math::axis_angle({0.0f, 1.0f, 0.0f}, yaw_delta_rad);
        ch.times = {0.0f, dur};
        ch.values = {
            {q0.x, q0.y, q0.z, q0.w},
            {q1.x, q1.y, q1.z, q1.w},
        };
        clip.channels.push_back(std::move(ch));
        m.animations.push_back(std::move(clip));
        REQUIRE(anim.import_animations_from_model(m, name, slot) == 1);
    };
    add_turn_clip("Idle", 1.0f, AnimSlot::Idle, 0.0f);
    add_turn_clip("TurnLeft90", 0.60f, AnimSlot::TurnLeft90, math::radians(90.0f));
    add_turn_clip("TurnRight90", 0.60f, AnimSlot::TurnRight90, -math::radians(90.0f));

    PawnRuntimeState st{};
    st.grounded = true;
    st.turn_in_place_allowed = true;
    st.turn_in_place_threshold_deg = 45.0f;
    st.body_yaw = 0.0f;
    st.look_yaw = math::radians(55.0f); // Partial turn (>45 deg trigger, <90 deg): MUST NOT overshoot to 90 deg!
    std::vector<PawnAudioEvent> audio;

    const f32 dt = 1.0f / 60.0f;
    anim.update(dt, st, audio);
    REQUIRE(anim.is_turning_in_place());

    f32 prev_yaw = st.body_yaw;
    f32 max_step = 0.0f;
    bool turned_twice = false;
    bool finished_once = false;
    for (int i = 0; i < 60; ++i) {
        anim.update(dt, st, audio);
        max_step = std::max(max_step, std::abs(st.body_yaw - prev_yaw));
        prev_yaw = st.body_yaw;
        if (!anim.is_turning_in_place()) finished_once = true;
        if (finished_once && anim.is_turning_in_place()) turned_twice = true;
    }
    CHECK(finished_once);
    CHECK_FALSE(turned_twice);                                            // Zero ping-pong re-trigger!
    CHECK(st.body_yaw == doctest::Approx(math::radians(55.0f)).epsilon(0.03f)); // Exact target, zero 90-deg overshoot!
    CHECK(max_step < math::radians(8.0f));                                // Smooth continuous motion, no teleport snap!

    // Mid-turn cancel: trigger a -75 deg turn, cancel halfway -> ZERO snap!
    for (int i = 0; i < 15; ++i) anim.update(dt, st, audio); // clear post-turn cooldown
    st.look_yaw = st.body_yaw - math::radians(75.0f);
    anim.update(dt, st, audio);
    REQUIRE(anim.is_turning_in_place());
    for (int i = 0; i < 15; ++i) anim.update(dt, st, audio);
    const f32 yaw_before_cancel = st.body_yaw;
    st.turn_in_place_allowed = false;
    anim.update(dt, st, audio);
    CHECK_FALSE(anim.is_turning_in_place());
    CHECK(std::abs(st.body_yaw - yaw_before_cancel) < math::radians(5.0f));
}
