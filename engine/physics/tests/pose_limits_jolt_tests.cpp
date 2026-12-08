// Kinematic pose limits (Jolt SwingTwistConstraintPart::ClampSwingTwist on the 16-part humanoid):
// rest poses are untouched, natural poses stay inside the limits, and impossible poses (hyperextended elbows /
// knees, arms through the ribs, head spun around...) are pulled back to the anatomical limit.

#include "nova/physics/pose_limits.hpp"

#include <array>
#include <cmath>
#include <cstdio>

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

constexpr f32 kDeg = 0.017453292519943295f;
using Parts = std::array<Quat, kRagdollPartCount>;
constexpr usize idx(RagdollPart p) { return static_cast<usize>(p); }

Quat qaxis(Vec3 axis, f32 deg) { return math::axis_angle(math::normalize(axis), deg * kDeg); }
Quat qmul(const Quat& a, const Quat& b) { return math::normalize(a * b); }
Vec3 rot(const Quat& q, const Vec3& v) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = math::cross(u, v) * 2.0f;
    return v + t * q.w + math::cross(u, t);
}
f32 angle_deg(Vec3 a, Vec3 b) {
    a = math::normalize(a);
    b = math::normalize(b);
    return std::acos(std::clamp(math::dot(a, b), -1.0f, 1.0f)) / kDeg;
}

// Rotates `part` and everything below it by q (character space), like bending one joint of the skeleton.
void bend(Parts& d, RagdollPart part, const Quat& q) {
    for (usize i = 0; i < kRagdollPartCount; ++i) {
        int k = static_cast<int>(i);
        while (k >= 0 && k != static_cast<int>(part)) k = ragdoll_part_parent(static_cast<RagdollPart>(k));
        if (k == static_cast<int>(part)) d[i] = qmul(q, d[i]);
    }
}

Parts identity_parts() {
    Parts p{};
    for (auto& q : p) q = Quat{0.0f, 0.0f, 0.0f, 1.0f};
    return p;
}

// T-pose (arms straight out) or A-pose (arms 45 deg down), feet at Y=0, facing +Z, left = +X
std::array<Vec3, kRagdollPartCount> rest_positions(bool a_pose) {
    std::array<Vec3, kRagdollPartCount> r{};
    r[0] = {0.0f, 0.96f, 0.0f};
    r[1] = {0.0f, 1.12f, 0.0f};
    r[2] = {0.0f, 1.32f, 0.0f};
    r[3] = {0.0f, 1.56f, 0.01f};
    const f32 c = a_pose ? 0.7071f : 1.0f, s = a_pose ? -0.7071f : 0.0f;
    for (int side = 0; side < 2; ++side) {
        const f32 sx = side == 0 ? 1.0f : -1.0f;
        const usize b = side == 0 ? 4u : 7u;
        r[b] = {0.20f * sx, 1.42f, 0.0f};
        r[b + 1] = {r[b].x + 0.26f * c * sx, r[b].y + 0.26f * s, 0.0f};
        r[b + 2] = {r[b + 1].x + 0.24f * c * sx, r[b + 1].y + 0.24f * s, 0.0f};
        const usize l = side == 0 ? 10u : 13u;
        r[l] = {0.10f * sx, 0.90f, 0.0f};
        r[l + 1] = {0.10f * sx, 0.49f, 0.01f};
        r[l + 2] = {0.10f * sx, 0.09f, 0.0f};
    }
    return r;
}

void test_rest_pose_untouched() {
    for (int a = 0; a < 2; ++a) {
        const PoseLimitRig rig = build_pose_limit_rig(rest_positions(a == 1));
        Parts d = identity_parts();
        f32 worst = 0.0f;
        for (usize i = 0; i < kRagdollPartCount; ++i) worst = std::max(worst, pose_joint_violation(rig, d, i));
        const PoseLimitResult r = clamp_pose_to_limits(rig, d);
        check(rig.valid && worst < 1e-4f && r.changed_mask == 0u,
              a ? "A-pose rest: every joint inside its limits, nothing changed"
                : "T-pose rest: every joint inside its limits, nothing changed");
    }
}

void test_elbow() {
    const PoseLimitRig rig = build_pose_limit_rig(rest_positions(false));
    const usize la = idx(RagdollPart::LeftLowerArm);
    // Left forearm rest = +X, hinge axis = +X x +Z = -Y; positive flexion swings the hand forward (+Z)
    {
        Parts d = identity_parts();
        bend(d, RagdollPart::LeftLowerArm, qaxis({0.0f, -1.0f, 0.0f}, 90.0f));
        const PoseLimitResult r = clamp_pose_to_limits(rig, d);
        const Vec3 f = rot(d[la], {1.0f, 0.0f, 0.0f});
        check(r.changed_mask == 0u && f.z > 0.99f, "elbow 90 deg forward flexion is untouched");
    }
    {
        Parts d = identity_parts();
        d[la] = qaxis({0.0f, -1.0f, 0.0f}, -50.0f); // hyperextension (forearm bent backward)
        const f32 v = pose_joint_violation(rig, d, la);
        const PoseLimitResult r = clamp_pose_to_limits(rig, d);
        const Vec3 f = rot(d[la], {1.0f, 0.0f, 0.0f});
        const f32 back = std::atan2(-f.z, f.x) / kDeg;
        check(v > 40.0f * kDeg && (r.changed_mask & (1u << la)) && back > 6.0f && back < 10.0f,
              "elbow hyperextension -50 is clamped back to the -8 deg limit");
    }
    {
        Parts d = identity_parts();
        d[la] = qaxis({0.0f, -1.0f, 0.0f}, 175.0f); // forearm folded through the upper arm
        (void)clamp_pose_to_limits(rig, d);
        const Vec3 f = rot(d[la], {1.0f, 0.0f, 0.0f});
        check(angle_deg(f, {1.0f, 0.0f, 0.0f}) < 151.0f, "elbow over-flexion 175 is clamped to 150");
    }
    {
        Parts d = identity_parts();
        bend(d, RagdollPart::LeftLowerArm, qmul(qaxis({0.0f, -1.0f, 0.0f}, 110.0f), qaxis({1.0f, 0.0f, 0.0f}, 70.0f)));
        const PoseLimitResult r = clamp_pose_to_limits(rig, d);
        check(r.changed_mask == 0u, "elbow flexion 110 + forearm pronation 70 is a legal pose");
    }
    {
        Parts d = identity_parts();
        d[la] = qaxis({0.0f, 0.0f, 1.0f}, 45.0f); // forearm bent sideways (varus) 45
        (void)clamp_pose_to_limits(rig, d);
        const Vec3 f = rot(d[la], {1.0f, 0.0f, 0.0f});
        check(std::abs(std::asin(std::clamp(f.y, -1.0f, 1.0f)) / kDeg) < 16.0f,
              "elbow sideways bend 45 is clamped to the 15 deg side play");
    }
}

void test_knee_and_ankle() {
    const PoseLimitRig rig = build_pose_limit_rig(rest_positions(false));
    const usize ll = idx(RagdollPart::LeftLowerLeg), rl = idx(RagdollPart::RightLowerLeg);
    const usize lf = idx(RagdollPart::LeftFoot);
    {
        Parts d = identity_parts();
        d[ll] = qaxis({1.0f, 0.0f, 0.0f}, 100.0f);
        d[lf] = d[ll];
        const PoseLimitResult r = clamp_pose_to_limits(rig, d);
        const Vec3 shin = rot(d[ll], {0.0f, -1.0f, 0.0f});
        check(r.changed_mask == 0u && shin.z < -0.9f, "knee flexion 100 (heel back) is untouched");
    }
    {
        Parts d = identity_parts();
        d[rl] = qaxis({1.0f, 0.0f, 0.0f}, -40.0f); // knee bent forward
        (void)clamp_pose_to_limits(rig, d);
        const Vec3 shin = rot(d[rl], {0.0f, -1.0f, 0.0f});
        check(shin.z < 0.1f, "right knee bending FORWARD 40 is clamped to -5");
    }
    {
        Parts d = identity_parts();
        d[ll] = qaxis({0.0f, 0.0f, 1.0f}, 35.0f); // knee bent sideways
        (void)clamp_pose_to_limits(rig, d);
        const Vec3 shin = rot(d[ll], {0.0f, -1.0f, 0.0f});
        check(std::abs(shin.x) < std::sin(9.0f * kDeg), "knee sideways bend 35 is clamped to 8");
    }
    {
        Parts d = identity_parts();
        d[lf] = qaxis({1.0f, 0.0f, 0.0f}, -45.0f); // toes up 45
        (void)clamp_pose_to_limits(rig, d);
        const Vec3 toe = rot(d[lf], {0.0f, 0.0f, 1.0f});
        const f32 up_deg = std::atan2(toe.y, toe.z) / kDeg;
        check(up_deg > 23.0f && up_deg < 27.0f, "ankle dorsiflexion 45 is clamped to 25");
    }
}

void test_shoulder() {
    for (int a = 0; a < 2; ++a) {
        const PoseLimitRig rig = build_pose_limit_rig(rest_positions(a == 1));
        const usize ua = idx(RagdollPart::LeftUpperArm), la = idx(RagdollPart::LeftLowerArm);
        const usize hd = idx(RagdollPart::LeftHand);
        const Vec3 rest_dir = a ? math::normalize(Vec3{1.0f, -1.0f, 0.0f}) : Vec3{1.0f, 0.0f, 0.0f};
        auto aim_arm = [&](Parts& d, Vec3 target) {
            const Vec3 t = math::normalize(target);
            const Vec3 ax = math::cross(rest_dir, t);
            const f32 ang = angle_deg(rest_dir, t);
            const Quat q = math::length(ax) > 1e-5f ? qaxis(ax, ang) : Quat{0.0f, 0.0f, 0.0f, 1.0f};
            d[ua] = q;
            d[la] = q;
            d[hd] = q;
        };
        {
            Parts d = identity_parts();
            aim_arm(d, {0.0f, -1.0f, 0.0f});
            const PoseLimitResult r = clamp_pose_to_limits(rig, d);
            check(r.changed_mask == 0u, a ? "A-pose: arm hanging at the side is legal" : "T-pose: arm hanging at the side is legal");
        }
        {
            Parts d = identity_parts();
            aim_arm(d, {-0.3f, -0.6f, 0.75f}); // rifle support arm: forward, down, across
            const PoseLimitResult r = clamp_pose_to_limits(rig, d);
            check(r.changed_mask == 0u, "arm forward-down across the chest (rifle hold) is legal");
        }
        {
            Parts d = identity_parts();
            aim_arm(d, {-0.45f, -0.89f, 0.0f}); // upper arm driven medially INTO the ribs
            const Quat la_rel_before = qmul(Quat{-d[ua].x, -d[ua].y, -d[ua].z, d[ua].w}, d[la]);
            const PoseLimitResult r = clamp_pose_to_limits(rig, d);
            const Vec3 arm = rot(d[ua], rest_dir);
            const Quat la_rel_after = qmul(Quat{-d[ua].x, -d[ua].y, -d[ua].z, d[ua].w}, d[la]);
            const f32 rel_diff = std::abs(la_rel_before.x * la_rel_after.x + la_rel_before.y * la_rel_after.y +
                                          la_rel_before.z * la_rel_after.z + la_rel_before.w * la_rel_after.w);
            check((r.changed_mask & (1u << ua)) && arm.x > -0.2f,
                  a ? "A-pose: upper arm through the ribs is pushed back out" : "T-pose: upper arm through the ribs is pushed back out");
            check(rel_diff > 0.9999f, "forearm follows the corrected upper arm (relative elbow pose preserved)");
        }
        {
            Parts d = identity_parts();
            aim_arm(d, {0.0f, -0.2f, -1.0f}); // arm swung far behind the back
            (void)clamp_pose_to_limits(rig, d);
            const Vec3 arm = rot(d[ua], rest_dir);
            check(arm.z > -0.9f, "upper arm swung straight behind the back is limited");
        }
    }
}

void test_spine_head_hip() {
    const PoseLimitRig rig = build_pose_limit_rig(rest_positions(false));
    {
        Parts d = identity_parts();
        d[idx(RagdollPart::Head)] = qaxis({0.0f, 1.0f, 0.0f}, 130.0f); // owl head turn
        (void)clamp_pose_to_limits(rig, d);
        const Vec3 face = rot(d[idx(RagdollPart::Head)], {0.0f, 0.0f, 1.0f});
        const f32 turn = std::atan2(face.x, face.z) / kDeg;
        check(turn > 73.0f && turn < 77.0f, "head turned 130 is clamped to 75");
    }
    {
        Parts d = identity_parts();
        bend(d, RagdollPart::Spine, qaxis({1.0f, 0.0f, 0.0f}, 30.0f)); // forward bend (+Y -> +Z)
        bend(d, RagdollPart::Chest, qaxis({1.0f, 0.0f, 0.0f}, 30.0f));
        const PoseLimitResult r = clamp_pose_to_limits(rig, d);
        check(r.changed_mask == 0u, "spine 30 + chest 30 forward bend is legal");
    }
    {
        Parts d = identity_parts();
        d[idx(RagdollPart::Spine)] = qaxis({1.0f, 0.0f, 0.0f}, -60.0f); // backbend 60 on one joint
        (void)clamp_pose_to_limits(rig, d);
        const Vec3 s = rot(d[idx(RagdollPart::Spine)], {0.0f, 1.0f, 0.0f});
        const f32 back = std::atan2(-s.z, s.y) / kDeg;
        check(back > 23.0f && back < 27.0f, "spine backbend 60 is clamped to 25");
    }
    {
        Parts d = identity_parts();
        const usize ul = idx(RagdollPart::LeftUpperLeg);
        d[ul] = qaxis({1.0f, 0.0f, 0.0f}, 70.0f); // leg kicked back (-Y -> -Z) 70
        d[idx(RagdollPart::LeftLowerLeg)] = d[ul];
        d[idx(RagdollPart::LeftFoot)] = d[ul];
        (void)clamp_pose_to_limits(rig, d);
        const Vec3 th = rot(d[ul], {0.0f, -1.0f, 0.0f});
        const f32 back = std::atan2(-th.z, -th.y) / kDeg;
        check(back > 33.0f && back < 37.0f, "hip hyperextension 70 is clamped to 35");
    }
    {
        Parts d = identity_parts();
        const usize ul = idx(RagdollPart::RightUpperLeg);
        d[ul] = qaxis({1.0f, 0.0f, 0.0f}, -90.0f); // knee raised to the chest (-Y -> +Z)
        const PoseLimitResult r = clamp_pose_to_limits(rig, d);
        check(r.changed_mask == 0u, "hip flexion 90 (high knee) is legal");
    }
}

void test_mirror_and_strength() {
    const PoseLimitRig rig = build_pose_limit_rig(rest_positions(false));
    Parts l = identity_parts(), r = identity_parts();
    const Quat ql = qaxis({0.0f, 0.0f, 1.0f}, -115.0f);  // left arm (+X) rotated down past the side into the body
    const Quat qr = qaxis({0.0f, 0.0f, 1.0f}, 115.0f);   // mirrored for the right arm (-X)
    l[idx(RagdollPart::LeftUpperArm)] = ql;
    r[idx(RagdollPart::RightUpperArm)] = qr;
    const f32 vl = pose_joint_violation(rig, l, idx(RagdollPart::LeftUpperArm));
    const f32 vr = pose_joint_violation(rig, r, idx(RagdollPart::RightUpperArm));
    check(vl > 10.0f * kDeg && std::abs(vl - vr) < 0.5f * kDeg, "left / right shoulder limits are mirror images");

    Parts half = identity_parts();
    const usize la = idx(RagdollPart::LeftLowerArm);
    half[la] = qaxis({0.0f, -1.0f, 0.0f}, -48.0f); // 40 deg past the -8 limit
    const PoseLimitResult res = clamp_pose_to_limits(rig, half, 0xFFFFu, 0.5f);
    const Vec3 f = rot(half[la], {1.0f, 0.0f, 0.0f});
    const f32 back = std::atan2(-f.z, f.x) / kDeg;
    check(back > 26.0f && back < 30.0f && std::abs(res.max_violation_rad / kDeg - 40.0f) < 1.0f,
          "strength 0.5 moves the joint half way back to its limit");

    Parts masked = identity_parts();
    bend(masked, RagdollPart::LeftLowerArm, qaxis({0.0f, -1.0f, 0.0f}, -48.0f));
    const PoseLimitResult rm = clamp_pose_to_limits(rig, masked, 0xFFFFu, 1.0f, 0xFFFFu & ~(1u << la));
    check(rm.changed_mask == 0u, "a joint removed from enabled_mask is left as animated");

    Parts missing = identity_parts();
    bend(missing, RagdollPart::LeftLowerArm, qaxis({0.0f, -1.0f, 0.0f}, -48.0f));
    const PoseLimitResult rv = clamp_pose_to_limits(rig, missing, 0xFFFFu & ~(1u << idx(RagdollPart::LeftUpperArm)));
    check(rv.changed_mask == 0u, "a joint whose parent bone is missing from the skeleton is skipped");
}

void test_random_poses_end_inside_limits() {
    const PoseLimitRig rig = build_pose_limit_rig(rest_positions(false));
    u32 seed = 12345u;
    auto rnd = [&]() {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<f32>(seed >> 8) / 16777216.0f;
    };
    f32 worst = 0.0f;
    bool finite = true;
    int clamped_poses = 0;
    for (int n = 0; n < 2000; ++n) {
        Parts d = identity_parts();
        for (usize i = 0; i < kRagdollPartCount; ++i) {
            const Vec3 ax{rnd() * 2.0f - 1.0f, rnd() * 2.0f - 1.0f, rnd() * 2.0f - 1.0f};
            if (math::length(ax) < 1e-3f) continue;
            bend(d, static_cast<RagdollPart>(i), qaxis(ax, (rnd() * 2.0f - 1.0f) * 170.0f));
        }
        const PoseLimitResult r = clamp_pose_to_limits(rig, d);
        if (r.clamped_joints) ++clamped_poses;
        for (usize i = 0; i < kRagdollPartCount; ++i) {
            finite = finite && std::isfinite(d[i].x) && std::isfinite(d[i].y) && std::isfinite(d[i].z) && std::isfinite(d[i].w);
            worst = std::max(worst, pose_joint_violation(rig, d, i));
        }
    }
    std::printf("  random poses: %d / 2000 needed clamping, worst residual violation %.4f deg\n", clamped_poses,
                static_cast<double>(worst / kDeg));
    check(finite && worst < 0.5f * kDeg && clamped_poses > 1000,
          "2000 random poses: every joint ends inside its Jolt limits, no NaN");
}

} // namespace

int main() {
    test_rest_pose_untouched();
    test_elbow();
    test_knee_and_ankle();
    test_shoulder();
    test_spine_head_hip();
    test_mirror_and_strength();
    test_random_poses_end_inside_limits();
    if (g_failures) {
        std::fprintf(stderr, "%d pose limit test(s) FAILED\n", g_failures);
        return 1;
    }
    std::printf("All pose limit tests passed\n");
    return 0;
}
