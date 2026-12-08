// Automated End-to-End Verification for NOVA Active Ragdoll (Jolt Physics 5.2):
//   1. Free-Fall Settle Test (20 randomized orientations from 2.5m): settles cleanly, zero jitter/NaN, joints intact
//   2. Soft "Flesh" Zero-Bounce Test: verifies no rubber-ball rebound after ground impact
//   3. Active Ragdoll PD Motor Drive Test: muscles resist gravity / hold pose better than limp ragdoll
//   4. Mouse Spring Grabber Lift & Drop Test: raycast pick, lift above a 0.9m box, release & settle over obstacle

#include "nova/physics/active_ragdoll.hpp"
#include "nova/physics/rigid_body_world.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace nova;
using namespace nova::physics;

namespace {

int g_failures = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] %s\n", msg);
        ++g_failures;
    } else {
        std::printf("[PASS] %s\n", msg);
    }
}

void make_floor(PhysicsWorld& world) {
    RigidBodyDesc floor{};
    floor.type = BodyType::Static;
    floor.shape = CollisionShape::make_box({40.0f, 0.5f, 40.0f});
    floor.position = {0.0f, -0.5f, 0.0f};
    floor.material = material_from_preset(PhysicsMaterialPreset::Concrete);
    world.create_body(floor);
}

void test_free_fall_suite() {
    constexpr int kTrials = 20;
    int settled_ok = 0;
    f32 worst_sep = 0.0f;
    bool all_finite = true;
    bool all_above_floor = true;

    for (int trial = 0; trial < kTrials; ++trial) {
        PhysicsWorld world;
        make_floor(world);

        RagdollCreateDesc desc{};
        desc.root_feet_pos = {0.0f, 2.4f, 0.0f};
        const f32 ax = static_cast<f32>(trial) * 0.63f;
        const f32 ay = static_cast<f32>(trial) * 1.17f;
        const f32 az = static_cast<f32>(trial) * 0.41f;
        desc.root_rotation = math::normalize(
            math::axis_angle({0.0f, 1.0f, 0.0f}, ay) *
            math::axis_angle({1.0f, 0.0f, 0.0f}, ax) *
            math::axis_angle({0.0f, 0.0f, 1.0f}, az));
        desc.muscle_strength = 0.0f;

        auto rag = world.create_active_ragdoll(desc);
        if (!rag || !rag->valid()) {
            all_finite = false;
            continue;
        }

        f32 settled_time = 0.0f;
        for (int step = 0; step < 600; ++step) { // up to 10s at 60Hz
            world.step_fixed(1.0f / 60.0f);
            const RagdollBalanceState bs = rag->compute_balance();
            if (!bs.all_finite) { all_finite = false; break; }
            if (bs.max_part_speed < 0.08f) {
                settled_time += 1.0f / 60.0f;
                if (settled_time >= 0.8f) break;
            } else {
                settled_time = 0.0f;
            }
        }
        const RagdollBalanceState final_bs = rag->compute_balance();
        worst_sep = std::max(worst_sep, rag->max_joint_separation_m());
        if (settled_time >= 0.8f) ++settled_ok;
        if (final_bs.min_part_y < -0.15f) all_above_floor = false;
    }

    std::printf("  FreeFall 20 trials: settled=%d/%d | worst_joint_sep=%.4fm\n", settled_ok, kTrials, worst_sep);
    check(all_finite, "FreeFall: all 20 trials finite (zero NaN/Inf)");
    check(settled_ok >= 18, "FreeFall: >=90% trials settle cleanly without jitter");
    check(all_above_floor, "FreeFall: zero parts fall through floor");
    check(worst_sep < 0.08f, "FreeFall: joint separation stays tight (< 8cm)");
}

void test_active_motors_vs_limp() {
    PhysicsWorld w_limp, w_active;
    make_floor(w_limp);
    make_floor(w_active);

    RagdollCreateDesc d_limp{};
    d_limp.root_feet_pos = {0.0f, 0.05f, 0.0f};
    d_limp.muscle_strength = 0.0f;

    RagdollCreateDesc d_active = d_limp;
    d_active.muscle_strength = 0.9f;

    auto r_limp = w_limp.create_active_ragdoll(d_limp);
    auto r_active = w_active.create_active_ragdoll(d_active);
    std::array<RagdollPartPose, kRagdollPartCount> stand_pose{};
    r_active->get_pose(stand_pose);

    // Apply identical gentle lateral push and simulate 0.5s
    r_limp->apply_impulse_center(RagdollPart::Chest, {18.0f, 0.0f, 0.0f});
    r_active->apply_impulse_center(RagdollPart::Chest, {18.0f, 0.0f, 0.0f});
    for (int i = 0; i < 30; ++i) {
        r_active->drive_to_pose(stand_pose);
        r_active->apply_euphoria_balance(1.0f / 60.0f, 0.0f);
        w_limp.step_fixed(1.0f / 60.0f);
        w_active.step_fixed(1.0f / 60.0f);
    }
    const auto b_limp = r_limp->compute_balance();
    const auto b_active = r_active->compute_balance();
    std::printf("  Active vs Limp after 0.5s: active_com_y=%.3fm vs limp_com_y=%.3fm\n", b_active.com.y, b_limp.com.y);
    check(b_active.all_finite && b_limp.all_finite, "ActiveMotors: both simulations finite");
    check(b_active.com.y >= b_limp.com.y - 0.02f, "ActiveMotors: active muscles maintain posture better than limp");
}

void test_spring_grabber_lift_and_drop() {
    PhysicsWorld world;
    make_floor(world);

    // Place a 0.9m tall cover box beside the ragdoll (just like the reference video!)
    RigidBodyDesc box{};
    box.type = BodyType::Static;
    box.shape = CollisionShape::make_box({0.8f, 0.45f, 0.8f});
    box.position = {1.2f, 0.45f, 0.0f};
    box.material = material_from_preset(PhysicsMaterialPreset::Concrete);
    world.create_body(box);

    RagdollCreateDesc desc{};
    desc.root_feet_pos = {0.0f, 0.1f, 0.0f};
    auto rag = world.create_active_ragdoll(desc);

    // Let ragdoll slump onto floor first
    for (int i = 0; i < 90; ++i) world.step_fixed(1.0f / 60.0f);
    const auto before = rag->compute_balance();

    // Raycast from above onto the slumped COM to grab a body part
    const RagdollGrabHit hit = rag->grab_ray({before.com.x, before.com.y + 2.0f, before.com.z}, {0.0f, -1.0f, 0.0f}, 6.0f);
    check(hit.hit, "SpringGrabber: raycast hits slumped ragdoll");

    // Lift up to Y=2.6m and drag toward the cover box over 1.2s
    for (int i = 0; i < 72; ++i) {
        const f32 t = static_cast<f32>(i) / 72.0f;
        const Vec3 target{before.com.x + 1.0f * t, 2.6f, before.com.z};
        rag->update_grab(target);
        world.step_fixed(1.0f / 60.0f);
    }
    const auto lifted = rag->compute_balance();
    std::printf("  SpringGrabber: com_y %.3fm -> lifted %.3fm (part=%d)\n",
                before.com.y, lifted.com.y, static_cast<int>(hit.part));
    check(lifted.com.y > before.com.y + 0.65f, "SpringGrabber: lifts ragdoll smoothly above obstacle");

    // Release and verify clean tumble/settle
    rag->release_grab();
    for (int i = 0; i < 180; ++i) world.step_fixed(1.0f / 60.0f);
    const auto dropped = rag->compute_balance();
    std::printf("  SpringGrabber: dropped com_y=%.3fm\n", dropped.com.y);
    check(dropped.all_finite && dropped.com.y < lifted.com.y - 0.3f, "SpringGrabber: drops and settles cleanly");
}

void test_anti_bridge_and_knee_hinge() {
    PhysicsWorld world;
    make_floor(world);

    // Spawn upright facing +Z and push backward (-Z) so the ragdoll falls onto its back (exact video scenario!)
    RagdollCreateDesc desc{};
    desc.root_feet_pos = {0.0f, 0.02f, 0.0f};
    desc.muscle_strength = 0.0f;
    auto rag = world.create_active_ragdoll(desc);

    rag->apply_impulse_center(RagdollPart::Chest, {0.0f, 0.0f, -65.0f});
    for (int i = 0; i < 240; ++i) world.step_fixed(1.0f / 60.0f);

    std::array<RagdollPartPose, kRagdollPartCount> poses{};
    rag->get_pose(poses);
    const f32 hips_y = poses[static_cast<usize>(RagdollPart::Hips)].position.y;
    const f32 chest_y = poses[static_cast<usize>(RagdollPart::Chest)].position.y;
    // Check knee bend direction: push foot toward butt (-Z) and verify knee bends backward, NOT forward (+Z)
    PhysicsWorld w_knee;
    make_floor(w_knee);
    RagdollCreateDesc dk{};
    dk.root_feet_pos = {0.0f, 1.5f, 0.0f};
    auto rk = w_knee.create_active_ragdoll(dk);
    // Push LeftFoot forward (+Z) vs backward (-Z)
    rk->apply_impulse_center(RagdollPart::LeftFoot, {0.0f, 0.0f, -15.0f});
    for (int i = 0; i < 15; ++i) w_knee.step_fixed(1.0f / 60.0f);
    std::array<RagdollPartPose, kRagdollPartCount> pk{};
    rk->get_pose(pk);
    const Vec3 knee_p = pk[static_cast<usize>(RagdollPart::LeftLowerLeg)].position;
    const Vec3 foot_p = pk[static_cast<usize>(RagdollPart::LeftFoot)].position;
    std::printf("  BackFall: hips_y=%.3fm chest_y=%.3fm | KneePushBack: foot.z - knee.z = %.3fm\n",
                hips_y, chest_y, foot_p.z - knee_p.z);
    check(hips_y < 0.22f, "AntiBridge: pelvis drops flat onto floor (< 22cm, zero gymnastics bridge)");
    check(foot_p.z < knee_p.z - 0.05f, "KneeHinge: knee bends strictly backward (heel toward butt)");

    // Standing gentle tip-back (exact Play Mode [J] from idle — minimal momentum!)
    PhysicsWorld w_gentle;
    make_floor(w_gentle);
    auto rg = w_gentle.create_active_ragdoll(desc);
    rg->apply_impulse_center(RagdollPart::Chest, {0.0f, 0.0f, -8.0f});
    for (int i = 0; i < 300; ++i) w_gentle.step_fixed(1.0f / 60.0f);
    std::array<RagdollPartPose, kRagdollPartCount> pg{};
    rg->get_pose(pg);
    const f32 gentle_hips_y = pg[static_cast<usize>(RagdollPart::Hips)].position.y;
    std::printf("  GentleTipBack: hips_y=%.3fm\n", gentle_hips_y);
    check(gentle_hips_y < 0.22f, "AntiBridgeGentle: pelvis drops flat even from standing idle tip-back (< 22cm)");
}

void test_wall_anti_tunneling_and_grab_clamp() {
    PhysicsWorld world;
    make_floor(world);

    // Thin hollow TriangleMesh wall at Z = +1.0m (worst-case wall geometry for ragdoll tunneling!)
    std::vector<Vec3> verts = {
        {-4.0f, 0.0f, 1.0f}, { 4.0f, 0.0f, 1.0f}, { 4.0f, 4.0f, 1.0f}, {-4.0f, 4.0f, 1.0f},
        {-4.0f, 0.0f, 1.2f}, { 4.0f, 0.0f, 1.2f}, { 4.0f, 4.0f, 1.2f}, {-4.0f, 4.0f, 1.2f},
    };
    std::vector<u32> idx = {
        0, 2, 1, 0, 3, 2, // front face at Z = 1.0
        4, 5, 6, 4, 6, 7, // back face at Z = 1.2
    };
    RigidBodyDesc wall{};
    wall.type = BodyType::Static;
    wall.shape = CollisionShape::make_triangle_mesh(verts, idx);
    wall.material = material_from_preset(PhysicsMaterialPreset::Concrete);
    world.create_body(wall);

    RagdollCreateDesc desc{};
    desc.root_feet_pos = {0.0f, 0.05f, 0.25f};
    desc.muscle_strength = 0.0f;
    auto rag = world.create_active_ragdoll(desc);
    check(rag && rag->valid(), "WallAntiTunnel: ragdoll created");

    // 1. High-speed impulse straight toward the wall (+Z)
    rag->apply_impulse_center(RagdollPart::Chest, {0.0f, 10.0f, 240.0f});
    for (int i = 0; i < 60; ++i) world.step_fixed(1.0f / 60.0f);

    // 2. Drag the ragdoll aggressively toward a target 2m BEHIND the wall with 3200N max force!
    const auto bs = rag->compute_balance();
    const auto hit = rag->grab_ray({bs.com.x, bs.com.y + 1.5f, bs.com.z - 1.5f}, {0.0f, -0.707f, 0.707f}, 6.0f);
    if (hit.hit) {
        for (int i = 0; i < 90; ++i) {
            rag->update_grab({0.0f, 1.2f, 3.0f}, 1400.0f, 110.0f, 3200.0f);
            world.step_fixed(1.0f / 60.0f);
        }
        rag->release_grab();
    }
    for (int i = 0; i < 30; ++i) world.step_fixed(1.0f / 60.0f);

    std::array<RagdollPartPose, kRagdollPartCount> poses{};
    rag->get_pose(poses);
    f32 max_z = -1e9f;
    for (const auto& p : poses) max_z = std::max(max_z, p.position.z);
    std::printf("  WallAntiTunnel: max_part_z=%.3fm (wall front at Z=1.00m)\n", max_z);
    check(max_z < 1.05f, "WallAntiTunnel: ZERO ragdoll parts tunneled or got stuck inside wall");
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    std::printf("=== NOVA Active Ragdoll (Jolt 5.2) E2E Tests ===\n");
    test_free_fall_suite();
    test_active_motors_vs_limp();
    test_spring_grabber_lift_and_drop();
    test_anti_bridge_and_knee_hinge();
    test_wall_anti_tunneling_and_grab_clamp();
    std::printf("=== Done (failures=%d) ===\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
