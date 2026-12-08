#include "nova/rig/auto_rig_human.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

TEST_CASE("rig: Auto-Rig Human PRO archetypes, pose detection & symmetry mirroring") {
    using namespace nova::rig::human;

    AutoRigHuman rig;
    // Wide T-Pose bounds -> detected as TPose
    rig.auto_fit_from_bounds({-0.88f, 0.0f, -0.15f}, {0.88f, 1.80f, 0.15f});
    CHECK(rig.report.detected_pose == DetectedPose::TPose);
    CHECK(rig.report.height_m == doctest::Approx(1.80f));

    // Narrow armored mech bounds -> detected as NarrowMech + CyborgMech archetype
    rig.auto_fit_from_bounds({-0.36f, 0.0f, -0.22f}, {0.36f, 2.05f, 0.22f});
    CHECK(rig.report.detected_pose == DetectedPose::NarrowMech);
    CHECK(rig.archetype == Archetype::CyborgMech);

    // Moving left shoulder landmark automatically mirrors right shoulder when symmetry_lock == true
    rig.symmetry_lock = true;
    rig.move_landmark(static_cast<u32>(BoneId::UpperArmL), {0.42f, 1.68f, -0.02f});
    CHECK(rig.joints[static_cast<u32>(BoneId::UpperArmR)].rest_pos.x == doctest::Approx(-0.42f));
    CHECK(rig.joints[static_cast<u32>(BoneId::UpperArmR)].rest_pos.y == doctest::Approx(1.68f));

    // Full 24-bone skeleton export
    nova::rig::Skeleton sk;
    rig.to_skeleton(sk);
    CHECK(sk.joints.size() == kBoneCount);
    CHECK(sk.inverse_bind.size() == kBoneCount);
}

TEST_CASE("rig: analytic 2-Bone IK Law of Cosines & floor lock") {
    using namespace nova::rig::human;

    // 2-bone arm with L1 = 0.30, L2 = 0.28 reaching a valid interior target
    const nova::math::Vec3 root{0.0f, 1.40f, 0.0f};
    const nova::math::Vec3 target{0.25f, 1.25f, 0.28f};
    const auto sol = solve_two_bone_ik(root, target, 0.30f, 0.28f, {0.0f, 0.0f, -1.0f});
    CHECK_FALSE(sol.clamped);
    CHECK(sol.error_m < 1e-4f);
    CHECK(nova::math::length(sol.mid_pos - root) == doctest::Approx(0.30f).epsilon(1e-3f));
    CHECK(nova::math::length(sol.end_pos - sol.mid_pos) == doctest::Approx(0.28f).epsilon(1e-3f));

    // Squat scenario locks both feet cleanly above floor while dropping pelvis
    AutoRigHuman rig;
    rig.floor_lock_ik = true;
    rig.evaluate_scenario(TestScenario::SquatFloorIK, 1.3f);
    CHECK(rig.joints[static_cast<u32>(BoneId::Pelvis)].pose_pos.y < rig.joints[static_cast<u32>(BoneId::Pelvis)].rest_pos.y);
    CHECK(rig.joints[static_cast<u32>(BoneId::FootL)].pose_pos.y >= rig.joints[static_cast<u32>(BoneId::FootL)].rest_pos.y - 1e-3f);
    CHECK(rig.joints[static_cast<u32>(BoneId::FootR)].pose_pos.y >= rig.joints[static_cast<u32>(BoneId::FootR)].rest_pos.y - 1e-3f);
}

TEST_CASE("rig: region-masked 4-bone skin weights prevent leg cross-bleeding") {
    using namespace nova::rig::human;

    AutoRigHuman rig;
    rig.build_archetype(Archetype::Realistic, DetectedPose::APose, 1.80f);

    // Vertex on inner Left Thigh (+X) must NEVER bind to Right Leg bones!
    const auto w = rig.compute_vertex_weights({0.09f, 0.55f, 0.0f});
    nova::f32 sum = 0.0f;
    for (int k = 0; k < 4; ++k) {
        sum += w.weights[k];
        if (w.weights[k] > 0.0f) {
            CHECK(kBones[w.joints[k]].region != BodyRegion::LegR);
        }
    }
    CHECK(sum == doctest::Approx(1.0f).epsilon(1e-4f));
}

TEST_CASE("rig: all 6 procedural QA scenarios run finitely within biomechanical limits") {
    using namespace nova::rig::human;

    AutoRigHuman rig;
    for (nova::u8 s = 0; s < static_cast<nova::u8>(TestScenario::Count); ++s) {
        rig.evaluate_scenario(static_cast<TestScenario>(s), 0.75f);
        for (nova::u32 i = 0; i < kBoneCount; ++i) {
            CHECK(std::isfinite(rig.joints[i].pose_pos.x));
            CHECK(std::isfinite(rig.joints[i].pose_pos.y));
            CHECK(std::isfinite(rig.joints[i].pose_pos.z));
        }
    }

    // Verify 30 finger joints + real-time LBS skinning deformation
    rig.finger_count = 5u;
    rig.finger_curl = 0.85f;
    rig.rebuild_fingers();
    for (nova::u32 i = 0; i < kFingerJointCount; ++i) {
        CHECK(std::isfinite(rig.fingers[i].tip_pos.x));
        CHECK(std::isfinite(rig.fingers[i].tip_pos.y));
    }
    const nova::math::Vec3 bind_p{0.10f, 0.55f, 0.02f};
    const auto sw = rig.compute_vertex_weights(bind_p);
    rig.evaluate_scenario(TestScenario::SquatFloorIK, 1.3f);
    const nova::math::Vec3 skinned = rig.skin_point(bind_p, sw);
    CHECK(std::isfinite(skinned.y));
    CHECK(skinned.y < bind_p.y); // Pelvis drops during squat -> thigh vertex moves downward!
}

TEST_CASE("rig: gap-aware limb-cluster auto-fit aligns relaxed arms-down robot anatomy") {
    using namespace nova::rig::human;

    // Synthesize a 1.90m armored robot with relaxed hanging arms (|x| ~ 0.20*H) separated from waist (|x| <= 0.11*H)
    constexpr nova::f32 H = 1.90f;
    std::vector<nova::math::Vec3> verts;
    for (int iy = 0; iy <= 40; ++iy) {
        const nova::f32 ly = static_cast<nova::f32>(iy) / 40.0f;
        const nova::f32 y = ly * H;
        // Central torso & head (ly >= 0.48) or legs (ly < 0.48)
        if (ly >= 0.48f) {
            const nova::f32 tw = (ly > 0.85f) ? 0.06f * H : 0.105f * H;
            for (int k = -4; k <= 4; ++k) verts.push_back({tw * (static_cast<float>(k) / 4.0f), y, 0.0f});
        } else {
            for (nova::f32 sx : {-1.0f, 1.0f}) {
                for (int k = -2; k <= 2; ++k) verts.push_back({sx * (0.095f * H + static_cast<float>(k) * 0.01f * H), y, 0.0f});
            }
        }
        // Hanging relaxed left & right arms from fingertips (0.42*H) up to deltoid (0.83*H) at |x| ~ 0.205*H!
        if (ly >= 0.42f && ly <= 0.83f) {
            for (nova::f32 sx : {-1.0f, 1.0f}) {
                for (int k = -2; k <= 2; ++k) verts.push_back({sx * (0.205f * H + static_cast<float>(k) * 0.008f * H), y, 0.0f});
            }
        }
    }

    AutoRigHuman rig;
    rig.auto_fit_from_vertices(verts);
    CHECK(rig.report.detected_pose == DetectedPose::NarrowMech);
    // Elbow and Wrist must land right inside the hanging arm (~0.205*H = 0.39m), NOT wide out in A-pose (>0.55m)!
    const auto el = rig.joints[static_cast<nova::u32>(BoneId::ForearmL)].rest_pos;
    const auto wr = rig.joints[static_cast<nova::u32>(BoneId::HandL)].rest_pos;
    CHECK(el.x == doctest::Approx(0.205f * H).epsilon(0.08f));
    CHECK(wr.x == doctest::Approx(0.205f * H).epsilon(0.08f));
    CHECK(rig.report.arm_angle_deg > 70.0f);

    // Hanging hand vertex must bind strictly to ArmL (never ThighL / LegL)!
    const auto hw = rig.compute_vertex_weights({0.21f * H, 0.45f * H, 0.0f});
    for (int k = 0; k < 4; ++k) {
        if (hw.weights[k] > 0.0f) {
            CHECK(kBones[hw.joints[k]].region == BodyRegion::ArmL);
        }
    }
}

TEST_CASE("rig: 3D PCA palm-plane & 5-finger auto-detector aligns palm-inward robot hands along Z") {
    using namespace nova::rig::human;

    // Build a realistic hanging-arm robot hand whose palm faces INWARD (-X) and whose 5 fingers spread along Z (-0.045..+0.045m)!
    AutoRigHuman rig;
    rig.build_archetype(Archetype::CyborgMech, DetectedPose::NarrowMech, 1.90f);
    const auto wrist = rig.joints[static_cast<nova::u32>(BoneId::HandL)].rest_pos;

    std::vector<nova::math::Vec3> hand_verts;
    // Wide along Z (9cm across 5 fingers), thin along X (2cm palm thickness), hanging down along -Y (16cm)!
    for (int iz = -4; iz <= 4; ++iz) {
        const nova::f32 dz = static_cast<nova::f32>(iz) * 0.011f; // -4.4cm .. +4.4cm
        for (int iy = 0; iy <= 12; ++iy) {
            const nova::f32 dy = -static_cast<nova::f32>(iy) * 0.013f; // 0 .. -15.6cm
            for (int ix = -1; ix <= 1; ++ix) {
                const nova::f32 dx = static_cast<nova::f32>(ix) * 0.009f; // thin along X!
                hand_verts.push_back({wrist.x + dx, wrist.y + dy, wrist.z + dz});
            }
        }
    }

    rig.auto_fit_fingers_from_vertices(hand_verts);
    CHECK(rig.hand_fit[0].valid);
    // PCA MUST detect lateral axis along +Z (Thumb front -> Pinky back), NOT along X!
    CHECK(rig.hand_fit[0].lateral_axis.z > 0.85f);
    // Thumb (finger 0) must sit in FRONT (+Z) of Pinky (finger 4)!
    CHECK(rig.fingers[0].rest_pos.z > rig.fingers[12].rest_pos.z + 0.03f);
    // All 5 fingers must stay near the hand's X plane (NOT splayed out sideways along +X)!
    for (nova::u32 f = 0; f < 5u; ++f) {
        CHECK(std::abs(rig.fingers[f * 3u].rest_pos.x - wrist.x) < 0.035f);
    }
}

TEST_CASE("rig: topological persistence finger detector traces 5 fingers & thumb from mesh") {
    using namespace nova::rig::human;

    AutoRigHuman rig;
    rig.build_archetype(Archetype::CyborgMech, DetectedPose::NarrowMech, 1.90f);

    auto add_box = [](std::vector<nova::math::Vec3>& vs,
                      std::vector<std::array<nova::u32, 3>>& ts,
                      nova::math::Vec3 center, nova::math::Vec3 half) {
        const nova::u32 b = static_cast<nova::u32>(vs.size());
        for (int iz = 0; iz < 2; ++iz) {
            for (int iy = 0; iy < 2; ++iy) {
                for (int ix = 0; ix < 2; ++ix) {
                    vs.push_back({center.x + (ix ? half.x : -half.x),
                                  center.y + (iy ? half.y : -half.y),
                                  center.z + (iz ? half.z : -half.z)});
                }
            }
        }
        static constexpr std::array<std::array<nova::u32, 3>, 12> kCubeTris = {{
            {0, 2, 3}, {0, 3, 1}, // -Z
            {4, 5, 7}, {4, 7, 6}, // +Z
            {0, 4, 6}, {0, 6, 2}, // -X
            {1, 3, 7}, {1, 7, 5}, // +X
            {0, 1, 5}, {0, 5, 4}, // -Y
            {2, 6, 7}, {2, 7, 3}, // +Y
        }};
        for (const auto& f : kCubeTris) {
            ts.push_back({b + f[0], b + f[1], b + f[2]});
        }
    };

    std::vector<nova::math::Vec3> verts;
    std::vector<std::array<nova::u32, 3>> tris;

    auto build_hand_mesh = [&](const nova::math::Vec3& w, nova::f32 sgn_x) {
        // Palm box
        add_box(verts, tris, {w.x, w.y - 0.055f, w.z}, {0.015f, 0.045f, 0.045f});
        // 4 fingers touching palm at y = w.y - 0.10
        const nova::f32 fz[4]   = {0.033f, 0.011f, -0.011f, -0.033f};
        const nova::f32 flen[4] = {0.075f, 0.085f,  0.078f,  0.062f};
        for (int i = 0; i < 4; ++i) {
            const nova::f32 hy = flen[i] * 0.5f;
            add_box(verts, tris, {w.x, w.y - 0.10f - hy, w.z + fz[i]}, {0.007f, hy, 0.008f});
        }
        // Floating thumb box (7 mm gap from palm, displaced inward along sgn_x)
        add_box(verts, tris, {w.x - sgn_x * 0.012f, w.y - 0.060f, w.z + 0.060f}, {0.007f, 0.028f, 0.008f});
    };

    const auto wl = rig.joints[static_cast<nova::u32>(BoneId::HandL)].rest_pos;
    const auto wr = rig.joints[static_cast<nova::u32>(BoneId::HandR)].rest_pos;
    build_hand_mesh(wl,  1.0f);
    build_hand_mesh(wr, -1.0f);

    CHECK(rig.auto_fit_fingers_from_mesh(verts, tris));
    CHECK(rig.hand_fit[0].from_mesh);
    CHECK(rig.hand_fit[0].lateral_axis.z > 0.8f);
    CHECK(rig.hand_fit[0].fdata[0].has_chain);

    // Middle finger (slot 2 -> segment 2 tip_pos) matches y = wl.y - 0.185 within 0.02m
    CHECK(rig.fingers[2u * 3u + 2u].tip_pos.y == doctest::Approx(wl.y - 0.185f).epsilon(0.02f));
    // Thumb (slot 0) extends forward in +Z and ends higher than Index tip
    CHECK(rig.fingers[0u * 3u + 2u].tip_pos.z > 0.045f);
    CHECK(rig.fingers[0u * 3u + 2u].tip_pos.y > rig.fingers[1u * 3u + 2u].tip_pos.y);
    // Strict Z ordering: Index > Middle > Ring > Pinky
    CHECK(rig.fingers[1u * 3u].rest_pos.z > rig.fingers[2u * 3u].rest_pos.z);
    CHECK(rig.fingers[2u * 3u].rest_pos.z > rig.fingers[3u * 3u].rest_pos.z);
    CHECK(rig.fingers[3u * 3u].rest_pos.z > rig.fingers[4u * 3u].rest_pos.z);
}

TEST_CASE("rig: interactive move_finger_point repositions any finger joint and mirrors symmetrically") {
    using namespace nova::rig::human;

    AutoRigHuman rig;
    rig.build_archetype(Archetype::CyborgMech, DetectedPose::NarrowMech, 1.90f);
    rig.symmetry_lock = true;

    const nova::math::Vec3 target_tip{0.52f, 0.78f, 0.06f};
    // Reposition Left Hand (side 0) Index finger (f=1) Tip (pt_idx=3)
    rig.move_finger_point(0u, 1u, 3u, target_tip);

    const auto& l_tip = rig.fingers[0u * 15u + 1u * 3u + 2u].tip_pos;
    const auto& r_tip = rig.fingers[1u * 15u + 1u * 3u + 2u].tip_pos;
    CHECK(l_tip.x == doctest::Approx(target_tip.x).epsilon(1e-3f));
    CHECK(l_tip.y == doctest::Approx(target_tip.y).epsilon(1e-3f));
    CHECK(l_tip.z == doctest::Approx(target_tip.z).epsilon(1e-3f));
    // Mirrored on Right Hand (-X, Y, Z)
    CHECK(r_tip.x == doctest::Approx(-target_tip.x).epsilon(1e-3f));
    CHECK(r_tip.y == doctest::Approx(target_tip.y).epsilon(1e-3f));
    CHECK(r_tip.z == doctest::Approx(target_tip.z).epsilon(1e-3f));
}

TEST_CASE("rig: axial twist skinning, short Pelvis segment, and Soft IK cushioning") {
    using namespace nova::rig::human;

    AutoRigHuman rig;
    rig.build_archetype(Archetype::Realistic, DetectedPose::APose, 1.80f);

    // 1. Axial twist on Chest (22 deg yaw) MUST actually rotate chest vertices around the spine!
    const nova::math::Vec3 chest_pt{0.15f, rig.joints[static_cast<nova::u32>(BoneId::Chest)].rest_pos.y, 0.10f};
    const auto cw = rig.compute_vertex_weights(chest_pt);
    rig.set_local_rot(static_cast<nova::u32>(BoneId::Chest), {0.0f, 22.0f, 0.0f});
    rig.evaluate_pose();
    const auto twisted = rig.skin_point(chest_pt, cw);
    CHECK(nova::math::length(twisted - chest_pt) > 0.03f);

    // 2. Short Pelvis->Spine1 segment must NOT leak Pelvis weight down to inner knee!
    const nova::math::Vec3 inner_knee{0.05f, rig.joints[static_cast<nova::u32>(BoneId::ShinL)].rest_pos.y, 0.0f};
    const auto kw = rig.compute_vertex_weights(inner_knee);
    for (int k = 0; k < 4; ++k) {
        if (kw.joints[k] == static_cast<nova::u8>(BoneId::Pelvis)) {
            CHECK(kw.weights[k] < 0.02f);
        }
    }

    // 3. Soft IK smoothly cushions near full extension without snapping to L1 + L2
    const auto soft_sol = solve_two_bone_ik({0.0f, 1.0f, 0.0f}, {0.0f, 0.42f, 0.0f}, 0.30f, 0.28f, {0.0f, 0.0f, 1.0f});
    CHECK(soft_sol.clamped);
    CHECK(nova::math::length(soft_sol.end_pos - nova::math::Vec3{0.0f, 1.0f, 0.0f}) < 0.579f);
}
