#include "nova/gameplay/pawn_system.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>

using namespace nova;
using namespace nova::gameplay;

namespace {

// Builds a minimal rigged humanoid ModelData with 8 bones + 1 skinned triangle mesh for deterministic testing.
renderer::ModelData make_test_humanoid(const std::string& prefix, bool with_walk_clip) {
    renderer::ModelData m;
    auto add_node = [&](const std::string& name, i32 parent, Vec3 t) {
        renderer::NodeData n;
        n.name = prefix + name;
        n.parent = parent;
        n.translation = t;
        m.nodes.push_back(std::move(n));
        return static_cast<i32>(m.nodes.size()) - 1;
    };

    const i32 hips  = add_node("Hips",         -1, {0.0f, 0.95f, 0.0f});
    const i32 spine = add_node("Spine",      hips, {0.0f, 0.25f, 0.0f});
    const i32 chest = add_node("Spine2",    spine, {0.0f, 0.25f, 0.0f});
    const i32 head  = add_node("Head",      chest, {0.0f, 0.30f, 0.0f});
    const i32 rhand = add_node("RightHand", chest, {0.40f, 0.0f, 0.0f});
    const i32 lhand = add_node("LeftHand",  chest, {-0.40f, 0.0f, 0.0f});
    const i32 lfoot = add_node("LeftFoot",   hips, {-0.15f, -0.95f, 0.0f});
    const i32 rfoot = add_node("RightFoot",  hips, { 0.15f, -0.95f, 0.0f});

    renderer::SkinData skin;
    skin.name = "HumanoidSkin";
    skin.joints = {hips, spine, chest, head, rhand, lhand, lfoot, rfoot};
    skin.inverse_bind.assign(skin.joints.size(), Mat4::identity());
    m.skins.push_back(std::move(skin));

    renderer::ModelPrimitive prim;
    prim.skin = 0;
    prim.mesh.vertices.resize(4);
    prim.mesh.vertices[0].position = {-0.25f, 0.0f, 0.0f};
    prim.mesh.vertices[1].position = { 0.25f, 0.0f, 0.0f};
    prim.mesh.vertices[2].position = { 0.0f,  1.8f, 0.0f};
    prim.mesh.vertices[3].position = { 0.0f,  0.9f, 0.2f};
    for (auto& v : prim.mesh.vertices) {
        v.normal = {0.0f, 0.0f, 1.0f};
        v.tangent = {1.0f, 0.0f, 0.0f, 1.0f};
    }
    prim.mesh.indices = {0, 1, 2, 1, 3, 2};
    prim.joints = {{6, 0, 0, 0}, {7, 0, 0, 0}, {3, 0, 0, 0}, {1, 0, 0, 0}};
    prim.weights = {{1, 0, 0, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}};
    m.primitives.push_back(std::move(prim));
    m.bounds_min = {-0.25f, 0.0f, -0.1f};
    m.bounds_max = { 0.25f, 1.8f,  0.2f};

    if (with_walk_clip) {
        renderer::AnimationData clip;
        clip.name = "Walk_Forward";
        clip.duration = 0.8f;
        renderer::AnimChannel ch;
        ch.node = spine;
        ch.path = renderer::AnimPath::Rotation;
        ch.times = {0.0f, 0.4f, 0.8f};
        const Quat q0 = math::axis_angle({1.0f, 0.0f, 0.0f}, 0.0f);
        const Quat q1 = math::axis_angle({1.0f, 0.0f, 0.0f}, 0.25f);
        ch.values = {{q0.x, q0.y, q0.z, q0.w}, {q1.x, q1.y, q1.z, q1.w}, {q0.x, q0.y, q0.z, q0.w}};
        clip.channels.push_back(std::move(ch));
        m.animations.push_back(std::move(clip));
    }
    return m;
}

} // namespace

TEST_CASE("gameplay: BoneNameNormalizer classifies Mixamo, Blender, Unreal & Unity bones") {
    CHECK(BoneNameNormalizer::classify("mixamorig:Hips") == HumanoidBone::Hips);
    CHECK(BoneNameNormalizer::classify("mixamorig:RightHand") == HumanoidBone::RightHand);
    CHECK(BoneNameNormalizer::classify("DEF-forearm.L") == HumanoidBone::LeftLowerArm);
    CHECK(BoneNameNormalizer::classify("SK_thigh_r") == HumanoidBone::RightUpperLeg);
    CHECK(BoneNameNormalizer::classify("pelvis") == HumanoidBone::Hips);
    CHECK(BoneNameNormalizer::classify("Head.001") == HumanoidBone::Head);
    CHECK(BoneNameNormalizer::classify("LeftFoot") == HumanoidBone::LeftFoot);

    CHECK(BoneNameNormalizer::guess_slot_from_clip_name("Rifle_Sprint_Forward") == AnimSlot::Sprint);
    CHECK(BoneNameNormalizer::guess_slot_from_clip_name("Crouch_Walk_Loop") == AnimSlot::CrouchWalk);
    CHECK(BoneNameNormalizer::guess_slot_from_clip_name("Jump_Start") == AnimSlot::JumpStart);
    CHECK(BoneNameNormalizer::guess_slot_from_clip_name("Pistol_Reload") == AnimSlot::Reload);
    CHECK(BoneNameNormalizer::guess_slot_from_clip_name("Standing_Idle") == AnimSlot::Idle);
}

TEST_CASE("gameplay: CharacterAnimator retargets external Mixamo animations & skins smoothly") {
    CharacterAnimator anim;
    auto target_char = make_test_humanoid("SK_", false);
    REQUIRE(anim.load_character_model(std::move(target_char), "Soldier", 1.80f));
    CHECK(anim.has_character());
    CHECK(anim.detected_humanoid_bone_count() >= 7u);
    CHECK(anim.find_socket("RightHand") != nullptr);
    CHECK(anim.find_socket("Head") != nullptr);

    // Import an external animation with a totally different Mixamo naming prefix!
    auto mixamo_anim = make_test_humanoid("mixamorig:", true);
    const i32 imported = anim.import_animations_from_model(mixamo_anim, "Mixamo_Walk.glb");
    CHECK(imported == 1);
    CHECK(anim.clips().size() == 1u);
    CHECK(anim.clips()[0].retargeted == true);
    CHECK(anim.clips()[0].mapped_channels == 1u);
    CHECK(anim.slot_bindings()[static_cast<usize>(AnimSlot::Walk)].clip_index == 0);

    PawnRuntimeState st{};
    st.grounded = true;
    st.horizontal_speed = 3.5f;
    std::vector<PawnAudioEvent> audio;
    for (int i = 0; i < 30; ++i) {
        anim.update(0.033f, st, audio);
    }
    CHECK(st.active_state_name == "Walk");
    CHECK(!audio.empty()); // synchronized footstep notify fired!

    std::vector<std::vector<renderer::Vertex>> skinned;
    REQUIRE(anim.evaluate_skinning(skinned, false));
    REQUIRE(skinned.size() == 1u);
    CHECK(skinned[0].size() == 4u);
}

TEST_CASE("gameplay: PawnController handles FPS/TPS morph, spring-arm wall sweep, coyote jump & slide") {
    PawnController ctrl;
    PawnMovementConfig move_cfg{};
    PawnCameraConfig cam_cfg{};
    cam_cfg.perspective = CameraPerspective::ThirdPersonRight;
    cam_cfg.tps_distance = 4.0f;

    PawnRuntimeState st{};
    ctrl.spawn({0.0f, 0.0f, 0.0f}, -math::kPi * 0.5f, move_cfg, cam_cfg, st);
    CHECK(st.grounded);
    CHECK(st.tps_blend == doctest::Approx(1.0f));

    // Place a solid wall 1.6m BEHIND the player (+Z when facing -Z) to verify spring-arm collision pullback!
    PawnWorldQuery world{};
    world.ground_height = [](f32, f32) { return 0.0f; };
    world.gather_colliders = [](std::vector<WorldBoxCollider>& out) {
        out.push_back({{0.0f, 1.5f, 1.8f}, {5.0f, 3.0f, 0.2f}, 0.0f, SurfaceMaterialType::Concrete});
    };

    PawnInputState in{};
    std::vector<PawnAudioEvent> audio;
    ctrl.tick(0.016f, in, move_cfg, cam_cfg, world, st, audio);
    CHECK(st.camera.actual_arm_length < 2.0f); // pulled in cleanly in front of the wall!

    // Toggle to FPS via [V] and morph smoothly
    in.camera_toggle_pressed = true;
    ctrl.tick(0.016f, in, move_cfg, cam_cfg, world, st, audio);
    CHECK(cam_cfg.perspective == CameraPerspective::FirstPerson);
    CHECK(st.ev_camera_toggled);
    in.camera_toggle_pressed = false;
    for (int i = 0; i < 60; ++i) {
        ctrl.tick(0.016f, in, move_cfg, cam_cfg, world, st, audio);
    }
    CHECK(st.tps_blend < 0.05f);
    CHECK(st.camera.render_fps_viewmodel);

    // Sprint forward then trigger Tactical Slide with Crouch!
    in.move_axis = {0.0f, 1.0f};
    in.sprint_held = true;
    for (int i = 0; i < 30; ++i) {
        ctrl.tick(0.016f, in, move_cfg, cam_cfg, world, st, audio);
    }
    CHECK(st.is_sprinting);
    CHECK(st.horizontal_speed > 5.0f);

    in.crouch_pressed = true;
    ctrl.tick(0.016f, in, move_cfg, cam_cfg, world, st, audio);
    CHECK(st.is_sliding);
    CHECK(st.stance == LocomotionStance::Sliding);

    // Jump out of slide
    in.crouch_pressed = false;
    in.jump_pressed = true;
    ctrl.tick(0.016f, in, move_cfg, cam_cfg, world, st, audio);
    CHECK(st.ev_jumped);
    CHECK(!st.grounded);
    CHECK(st.velocity.y > 3.5f);
}

TEST_CASE("gameplay: PawnBlueprintGraph executes events, branches, variables, shakes & serializes JSON") {
    PawnSystem psys;
    psys.blueprint.clear();

    // Build custom graph: OnJump -> Branch(Speed > 2.0) -> True: AddCameraShake(0.6) -> SetBoolVar("BigJump", true)
    const u32 n_jmp = psys.blueprint.add_node(BpNodeKind::EventOnJump, {40, 40});
    const u32 n_spd = psys.blueprint.add_node(BpNodeKind::GetPawnSpeed, {40, 160});
    const u32 n_cmp = psys.blueprint.add_node(BpNodeKind::MathCompareFloat, {220, 160});
    psys.blueprint.find_node(n_cmp)->param_int = 0; // >
    psys.blueprint.find_node(n_cmp)->param_float = 2.0f;
    const u32 n_br  = psys.blueprint.add_node(BpNodeKind::FlowBranch, {420, 40});
    const u32 n_shk = psys.blueprint.add_node(BpNodeKind::CamAddShake, {640, 40});
    psys.blueprint.find_node(n_shk)->param_float = 0.6f;
    const u32 n_var = psys.blueprint.add_node(BpNodeKind::VarSetBool, {860, 40});
    psys.blueprint.find_node(n_var)->param_str = "BigJump";
    psys.blueprint.find_node(n_var)->param_bool = true;

    CHECK(psys.blueprint.connect(n_jmp, 0, n_br, 0) != 0u);
    CHECK(psys.blueprint.connect(n_spd, 0, n_cmp, 0) != 0u);
    CHECK(psys.blueprint.connect(n_cmp, 0, n_br, 1) != 0u);
    CHECK(psys.blueprint.connect(n_br, 0, n_shk, 0) != 0u);
    CHECK(psys.blueprint.connect(n_shk, 0, n_var, 0) != 0u);

    // Type safety check: cannot wire Exec output to Float input
    CHECK(!psys.blueprint.can_connect(n_jmp, 0, n_cmp, 0));

    psys.state.horizontal_speed = 4.5f;
    std::vector<PawnAudioEvent> aud;
    std::vector<PawnActionEvent> act;
    BpExecContext ctx{&psys.movement, &psys.camera, &psys.audio, &psys.state, &psys.animator, &aud, &act, 0.016f};
    psys.blueprint.trigger_event(BpNodeKind::EventOnJump, ctx);

    CHECK(psys.state.shake_trauma == doctest::Approx(0.6f));
    CHECK(psys.blueprint.get_bool_var("BigJump", false) == true);

    // Full .nova.pawn.json Save / Load round-trip!
    const auto tmp = std::filesystem::temp_directory_path() / "nova_test_pawn.nova.pawn.json";
    psys.pawn_name = "Test_Hero_Pawn";
    psys.movement.sprint_speed = 9.25f;
    psys.camera.tps_distance = 4.4f;
    REQUIRE(psys.save_pawn_asset(tmp));

    PawnSystem loaded;
    std::string err;
    REQUIRE(loaded.load_pawn_asset(tmp, {}, &err));
    CHECK(loaded.pawn_name == "Test_Hero_Pawn");
    CHECK(loaded.movement.sprint_speed == doctest::Approx(9.25f));
    CHECK(loaded.camera.tps_distance == doctest::Approx(4.4f));
    CHECK(loaded.blueprint.nodes().size() == 6u);
    CHECK(loaded.blueprint.wires().size() == 5u);

    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}

TEST_CASE("gameplay: Blueprint type rules convert Bool<->Float and explain refused wires") {
    PawnBlueprintGraph g;
    g.clear();
    const u32 ev = g.add_node(BpNodeKind::EventOnJump, {0, 0});
    const u32 flag = g.add_node(BpNodeKind::GetPawnFlag, {0, 100});     // Bool out
    const u32 heal = g.add_node(BpNodeKind::PawnModifyHealth, {200, 0}); // Float "Delta" in
    REQUIRE(g.connect(ev, 0, heal, 0) != 0u);
    CHECK(g.can_connect(flag, 0, heal, 1));                    // Bool -> Float converts
    REQUIRE(g.connect(flag, 0, heal, 1) != 0u);
    CHECK_FALSE(g.can_connect(ev, 0, heal, 1));                // Exec -> Float refused...
    CHECK_FALSE(g.why_cannot_connect(ev, 0, heal, 1).empty()); // ...with a reason

    PawnRuntimeState st;
    st.health = 50.0f;
    st.max_health = 100.0f;
    BpExecContext ctx;
    ctx.state = &st;
    st.is_moving = false;
    g.trigger_event(BpNodeKind::EventOnJump, ctx);
    CHECK(st.health == doctest::Approx(50.0f));                // false -> 0
    st.is_moving = true;
    g.trigger_event(BpNodeKind::EventOnJump, ctx);
    CHECK(st.health == doctest::Approx(51.0f));                // true -> 1

    const auto accepts_bool = PawnBlueprintGraph::nodes_accepting(BpPinType::Bool);
    REQUIRE_FALSE(accepts_bool.empty());
    CHECK_FALSE(accepts_bool.front().converts);                // exact matches listed first
}

TEST_CASE("gameplay: Blueprint validate() finds dead nodes, unused values, endless loops & dropped wires") {
    PawnBlueprintGraph g;
    g.clear();
    const u32 ev = g.add_node(BpNodeKind::EventOnJump, {0, 0});
    const u32 br = g.add_node(BpNodeKind::FlowBranch, {200, 0});
    const u32 seq = g.add_node(BpNodeKind::FlowSequence, {400, 0});
    const u32 orphan = g.add_node(BpNodeKind::CamAddShake, {600, 0});
    const u32 unused = g.add_node(BpNodeKind::GetPawnSpeed, {600, 200});
    const u32 idle_ev = g.add_node(BpNodeKind::EventOnFire, {0, 300});
    REQUIRE(g.connect(ev, 0, br, 0) != 0u);
    REQUIRE(g.connect(br, 0, seq, 0) != 0u);
    const u32 back = g.connect(seq, 0, br, 0); // loop with no Delay
    REQUIRE(back != 0u);

    auto issues = g.validate();
    auto has = [&](u32 node, BpIssueLevel lv) {
        for (const auto& i : issues) if (i.node_id == node && i.level == lv) return true;
        return false;
    };
    CHECK(issues.front().level == BpIssueLevel::Error);
    CHECK(has(orphan, BpIssueLevel::Warning));
    CHECK(has(unused, BpIssueLevel::Warning));
    CHECK(has(idle_ev, BpIssueLevel::Info));
    for (const auto& i : issues) if (i.wire_id == back) CHECK(g.apply_fix(i));
    for (const auto& i : g.validate()) CHECK(i.level != BpIssueLevel::Error);

    // A loop through a Delay is legal.
    const u32 dl = g.add_node(BpNodeKind::FlowDelay, {600, 100});
    REQUIRE(g.connect(seq, 1, dl, 0) != 0u);
    REQUIRE(g.connect(dl, 0, br, 0) != 0u);
    for (const auto& i : g.validate()) CHECK(i.level != BpIssueLevel::Error);

    // Wires that can't be restored from a file are reported, not silently lost.
    std::string js = g.to_json();
    const auto p = js.find("\"wires\": [\n");
    REQUIRE(p != std::string::npos);
    js.insert(p + 11, "    {\"fn\":999,\"fp\":0,\"tn\":1,\"tp\":0},\n");
    PawnBlueprintGraph h;
    CHECK(h.from_json(js));
    CHECK(h.load_issues().size() == 1u);
}

TEST_CASE("gameplay: Blueprint UI nodes drive HUD panels and expose variables to the HUD") {
    PawnSystem psys;
    psys.blueprint.clear();
    auto& g = psys.blueprint;
    const u32 cmd = g.add_node(BpNodeKind::EventOnUiCommand, {0, 0});
    g.find_node(cmd)->param_str = "OpenGate";
    const u32 show = g.add_node(BpNodeKind::UiShowPanel, {200, 0});
    g.find_node(show)->param_str = "mission_complete";
    const u32 setv = g.add_node(BpNodeKind::VarSetFloat, {400, 0});
    g.find_node(setv)->param_str = "Targets";
    g.find_node(setv)->param_float = 3.0f;
    REQUIRE(g.connect(cmd, 0, show, 0) != 0u);
    REQUIRE(g.connect(show, 0, setv, 0) != 0u);
    CHECK(blueprint_node_category(BpNodeKind::EventOnUiCommand) == BpNodeCategory::Event);
    CHECK(blueprint_node_category(BpNodeKind::UiShowPanel) == BpNodeCategory::Ui);

    std::vector<PawnActionEvent> acts;
    BpExecContext ctx;
    ctx.state = &psys.state;
    ctx.action_events = &acts;
    g.trigger_named_event(BpNodeKind::EventOnUiCommand, "SomethingElse", ctx);
    CHECK(acts.empty());                                      // only the node with the matching name fires
    g.trigger_named_event(BpNodeKind::EventOnUiCommand, "OpenGate", ctx);
    REQUIRE(acts.size() == 1u);
    CHECK(acts[0].kind == PawnActionEvent::Kind::UiShowPanel);
    CHECK(acts[0].message == "mission_complete");

    std::string txt;
    REQUIRE(psys.ui_text("bp.Targets", txt));
    CHECK(txt == "3");                                        // whole numbers print without decimals
    f32 v = 0.0f;
    REQUIRE(psys.ui_value("bp.Targets", v));
    CHECK(v == doctest::Approx(3.0f));
    psys.state.health = 25.0f;
    psys.state.max_health = 100.0f;
    REQUIRE(psys.ui_value("pawn.health01", v));
    CHECK(v == doctest::Approx(0.25f));
    CHECK_FALSE(psys.ui_text("not.a.binding", txt));

    // A panel / command node without a name is reported.
    g.find_node(show)->param_str.clear();
    bool flagged = false;
    for (const auto& i : g.validate()) if (i.node_id == show && i.level == BpIssueLevel::Error) flagged = true;
    CHECK(flagged);
}

TEST_CASE("gameplay: TPS locomotion clip names map to directional and turn-in-place slots") {
    using N = BoneNameNormalizer;
    CHECK(N::guess_slot_from_clip_name("TPS_Walk_Fwd") == AnimSlot::Walk);
    CHECK(N::guess_slot_from_clip_name("TPS_Run_Fwd") == AnimSlot::Run);
    CHECK(N::guess_slot_from_clip_name("TPS_Walk_Left") == AnimSlot::StrafeLeft);
    CHECK(N::guess_slot_from_clip_name("TPS_Walk_Right") == AnimSlot::StrafeRight);
    CHECK(N::guess_slot_from_clip_name("TPS_Run_Left") == AnimSlot::RunLeft);
    CHECK(N::guess_slot_from_clip_name("TPS_Run_Right") == AnimSlot::RunRight);
    CHECK(N::guess_slot_from_clip_name("TPS_Turn_Left_90") == AnimSlot::TurnLeft90);
    CHECK(N::guess_slot_from_clip_name("TPS_Turn_Right_90") == AnimSlot::TurnRight90);
    CHECK(N::guess_slot_from_clip_name("TPS_Turn_Left") == AnimSlot::TurnLeft180);
    CHECK(N::guess_slot_from_clip_name("TPS_Idle") == AnimSlot::Idle);
    CHECK(N::guess_slot_from_clip_name("TPS_Jump") == AnimSlot::JumpStart);
    CHECK(N::guess_slot_from_clip_name("Left Strafe Walking") == AnimSlot::StrafeLeft);
}

#ifdef NOVA_TEST_ASSET_DIR
TEST_CASE("gameplay: ROBOOT TPS locomotion pack - strafe clips follow direction, turn-in-place turns the body") {
    const std::filesystem::path manifest =
        std::filesystem::path(NOVA_TEST_ASSET_DIR) / "Animations/TPS_Locomotion/tps_locomotion_manifest.json";
    if (!std::filesystem::exists(manifest)) return; // pack not installed
    PawnSystem psys;
    std::string err;
    REQUIRE_MESSAGE(psys.load_locomotion_pack(manifest, &err), err);
    auto& an = psys.animator;
    const auto& slots = an.slot_bindings();
    for (AnimSlot s : {AnimSlot::Idle, AnimSlot::Walk, AnimSlot::Run, AnimSlot::StrafeLeft, AnimSlot::StrafeRight,
                       AnimSlot::RunLeft, AnimSlot::RunRight, AnimSlot::TurnLeft90, AnimSlot::TurnRight90,
                       AnimSlot::TurnLeft180, AnimSlot::TurnRight180, AnimSlot::JumpStart}) {
        CHECK_MESSAGE(slots[static_cast<usize>(s)].clip_index >= 0, to_string(s));
    }
    CHECK(psys.camera.tps_distance == doctest::Approx(2.85f));
    CHECK(psys.camera.tps_shoulder_x == doctest::Approx(0.58f));
    CHECK(psys.movement.tps_rotation == RotationPolicy::StrafeToCamera);
    CHECK(psys.movement.tps_turn_in_place);
    CHECK(psys.movement.run_speed == doctest::Approx(5.2f));

    // The pack's armature carries a 0.01 scale (raw model bounds ~1 cm): the drawn character must still be
    // normalized to the target height with its feet on the ground.
    {
        std::vector<std::vector<renderer::Vertex>> verts;
        REQUIRE(an.evaluate_skinning(verts, false));
        f32 lo = 1e9f, hi = -1e9f;
        for (const auto& prim : verts) for (const auto& v : prim) { lo = std::min(lo, v.position.y); hi = std::max(hi, v.position.y); }
        CHECK(hi - lo == doctest::Approx(an.target_height()).epsilon(0.03));
        CHECK(lo == doctest::Approx(0.0f).epsilon(0.05));
    }

    std::vector<PawnAudioEvent> aud;
    PawnRuntimeState& st = psys.state;
    st.grounded = true;
    st.body_yaw = 0.0f;
    st.look_yaw = 0.0f;
    // Running to the body's right: forward = +X at yaw 0, right = +Z
    st.velocity = {0.0f, 0.0f, 5.2f};
    st.horizontal_speed = 5.2f;
    for (int i = 0; i < 90; ++i) an.update(1.0f / 60.0f, st, aud);
    CHECK(st.active_anim_slot == AnimSlot::RunRight);
    // Running straight forward
    st.velocity = {5.2f, 0.0f, 0.0f};
    for (int i = 0; i < 90; ++i) an.update(1.0f / 60.0f, st, aud);
    CHECK(st.active_anim_slot == AnimSlot::Run);

    // Standing; camera swings 100 deg to the right -> Turn Right 90 plays, then the body yaw takes +90
    st.velocity = {0.0f, 0.0f, 0.0f};
    st.horizontal_speed = 0.0f;
    for (int i = 0; i < 90; ++i) an.update(1.0f / 60.0f, st, aud);
    CHECK(st.anim_has_turn_clips);
    st.turn_in_place_allowed = true;
    st.turn_in_place_threshold_deg = 70.0f;
    st.look_yaw = math::radians(100.0f);
    an.update(1.0f / 60.0f, st, aud);
    CHECK(st.anim_turning);
    CHECK(st.body_yaw == doctest::Approx(0.0f));               // the clip turns the hips, not the body yet
    for (int i = 0; i < 180 && st.anim_turning; ++i) an.update(1.0f / 60.0f, st, aud);
    CHECK_FALSE(st.anim_turning);
    CHECK(st.body_yaw == doctest::Approx(math::radians(90.0f)).epsilon(0.01));
}
#endif

TEST_CASE("gameplay: TPS Side Locomotion Blueprint template drives strafe / turn-in-place / sprint facing") {
    PawnSystem psys;
    psys.movement.walk_speed = 1.8f; // pack speeds must survive the template
    psys.movement.run_speed = 5.2f;
    psys.apply_preset(PawnPresetTemplate::TpsSideLocomotion);
    CHECK(psys.movement.walk_speed == doctest::Approx(1.8f));
    CHECK(psys.movement.run_speed == doctest::Approx(5.2f));
    CHECK(psys.camera.tps_distance == doctest::Approx(2.85f));
    for (const auto& i : psys.blueprint.validate()) {
        CHECK_MESSAGE(i.level != BpIssueLevel::Error, i.message);
        CHECK_MESSAGE(i.level != BpIssueLevel::Warning, i.message);
    }
    CHECK(blueprint_node_category(BpNodeKind::LocoSetStrafeMode) == BpNodeCategory::Movement);

    BpExecContext ctx;
    ctx.move_cfg = &psys.movement;
    ctx.cam_cfg = &psys.camera;
    ctx.state = &psys.state;
    psys.movement.tps_rotation = RotationPolicy::OrientToMovement;
    psys.movement.tps_turn_in_place = false;
    psys.blueprint.trigger_event(BpNodeKind::EventOnPlayStart, ctx);
    CHECK(psys.movement.tps_rotation == RotationPolicy::StrafeToCamera);
    CHECK(psys.movement.tps_turn_in_place);
    CHECK(psys.camera.perspective == CameraPerspective::ThirdPersonRight);
    psys.blueprint.trigger_event(BpNodeKind::EventOnSprintStart, ctx);
    CHECK(psys.movement.tps_rotation == RotationPolicy::OrientToMovement);
    psys.blueprint.trigger_event(BpNodeKind::EventOnSprintStop, ctx);
    CHECK(psys.movement.tps_rotation == RotationPolicy::StrafeToCamera);

    // Get Move Direction: moving to the body's right reads +90
    PawnBlueprintGraph g;
    g.clear();
    const u32 dir = g.add_node(BpNodeKind::GetLocoDirection, {0, 0});
    const u32 setv = g.add_node(BpNodeKind::VarSetFloat, {200, 0});
    g.find_node(setv)->param_str = "Dir";
    const u32 ev = g.add_node(BpNodeKind::EventOnTick, {0, 100});
    REQUIRE(g.connect(ev, 0, setv, 0) != 0u);
    REQUIRE(g.connect(dir, 0, setv, 1) != 0u);
    PawnRuntimeState st;
    st.body_yaw = 0.0f;
    st.velocity = {0.0f, 0.0f, 3.0f};
    st.horizontal_speed = 3.0f;
    BpExecContext c2;
    c2.state = &st;
    g.trigger_event(BpNodeKind::EventOnTick, c2);
    CHECK(g.get_float_var("Dir") == doctest::Approx(90.0f));
}

TEST_CASE("gameplay: Blueprint Send Signal emits a world signal; On Signal fires from queue_signal") {
    PawnSystem psys;
    psys.blueprint.clear();
    const u32 n_jmp = psys.blueprint.add_node(BpNodeKind::EventOnJump, {40, 40});
    const u32 n_snd = psys.blueprint.add_node(BpNodeKind::SendSignal, {240, 40});
    psys.blueprint.find_node(n_snd)->param_str = "player.alarm";
    psys.blueprint.find_node(n_snd)->param_float = 3.0f;
    REQUIRE(psys.blueprint.connect(n_jmp, 0, n_snd, 0) != 0u);
    const u32 n_sig = psys.blueprint.add_node(BpNodeKind::EventOnSignal, {40, 160});
    psys.blueprint.find_node(n_sig)->param_str = "reward";
    const u32 n_var = psys.blueprint.add_node(BpNodeKind::VarSetBool, {240, 160});
    psys.blueprint.find_node(n_var)->param_str = "GotReward";
    psys.blueprint.find_node(n_var)->param_bool = true;
    REQUIRE(psys.blueprint.connect(n_sig, 0, n_var, 0) != 0u);
    CHECK(blueprint_node_category(BpNodeKind::EventOnSignal) == BpNodeCategory::Event);

    std::vector<PawnAudioEvent> aud;
    std::vector<PawnActionEvent> act;
    BpExecContext ctx{&psys.movement, &psys.camera, &psys.audio, &psys.state, &psys.animator, &aud, &act, 0.016f};
    psys.blueprint.trigger_event(BpNodeKind::EventOnJump, ctx);
    REQUIRE(act.size() == 1u);
    CHECK(act[0].kind == PawnActionEvent::Kind::SendSignal);
    CHECK(act[0].message == "player.alarm");
    CHECK(act[0].scalar == doctest::Approx(3.0f));

    psys.blueprint.trigger_named_event(BpNodeKind::EventOnSignal, "other", ctx);
    CHECK(psys.blueprint.get_bool_var("GotReward", false) == false);
    psys.blueprint.trigger_named_event(BpNodeKind::EventOnSignal, "reward", ctx);
    CHECK(psys.blueprint.get_bool_var("GotReward", false) == true);
}

TEST_CASE("gameplay: anim_slot_from_name ignores case, spaces and underscores") {
    AnimSlot s = AnimSlot::Idle;
    CHECK(anim_slot_from_name("Melee", s));
    CHECK(s == AnimSlot::Melee);
    CHECK(anim_slot_from_name("custom_1", s));
    CHECK(s == AnimSlot::Custom1);
    CHECK(anim_slot_from_name("jumpstart", s));
    CHECK(s == AnimSlot::JumpStart);
    CHECK(anim_slot_from_name("Turn-Left-180", s));
    CHECK(s == AnimSlot::TurnLeft180);
    CHECK_FALSE(anim_slot_from_name("", s));
    CHECK_FALSE(anim_slot_from_name("Dance", s));
    CHECK_FALSE(anim_slot_from_name("Custom", s));
}
