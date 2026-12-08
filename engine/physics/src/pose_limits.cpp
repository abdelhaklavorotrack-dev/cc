#include "nova/physics/pose_limits.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Constraints/ConstraintPart/SwingTwistConstraintPart.h>

#include <algorithm>
#include <cmath>

namespace nova::physics {

namespace {

[[nodiscard]] inline JPH::Vec3 jv(const Vec3& v) noexcept { return JPH::Vec3(v.x, v.y, v.z); }
[[nodiscard]] inline JPH::Quat jq(const Quat& q) noexcept { return JPH::Quat(q.x, q.y, q.z, q.w).Normalized(); }
[[nodiscard]] inline Quat nq(JPH::QuatArg q) noexcept { return Quat{q.GetX(), q.GetY(), q.GetZ(), q.GetW()}; }
[[nodiscard]] inline f32 rad(f32 deg) noexcept { return deg * 0.017453292519943295f; }

[[nodiscard]] JPH::Vec3 safe_dir(JPH::Vec3Arg v, JPH::Vec3Arg fallback) noexcept {
    return v.LengthSq() > 1e-10f ? v.Normalized() : fallback;
}

// Right-handed constraint frame (Jolt layout: columns twist X, normal Y, plane Z = X x Y)
[[nodiscard]] JPH::Quat frame_from(JPH::Vec3Arg x_axis, JPH::Vec3Arg y_hint) noexcept {
    const JPH::Vec3 x = safe_dir(x_axis, JPH::Vec3::sAxisX());
    JPH::Vec3 y = y_hint - x * y_hint.Dot(x);
    if (y.LengthSq() < 1e-8f) y = x.GetNormalizedPerpendicular();
    y = y.Normalized();
    const JPH::Vec3 z = x.Cross(y).Normalized();
    const JPH::Mat44 m(JPH::Vec4(x, 0.0f), JPH::Vec4(y, 0.0f), JPH::Vec4(z, 0.0f), JPH::Vec4(0.0f, 0.0f, 0.0f, 1.0f));
    return m.GetQuaternion().Normalized();
}

// Swing-twist joint with an anatomical cone centre. Limits in degrees, given for the LEFT side:
//   toward_ref / away_ref   : swing of the bone toward / away from `ref` (frame +Y)
//   toward_side / away_side : swing toward / away from side = centre x ref (frame +Z)
// Right side (mirrored) passes mirror = true: the centre / ref are already mirrored by the caller.
struct ConeSpec {
    f32 toward_ref, away_ref, toward_side, away_side, twist_min, twist_max;
};

void set_cone(PoseJointLimit& j, i32 parent, JPH::Vec3Arg centre, JPH::Vec3Arg ref, JPH::Vec3Arg child_dir,
              const ConeSpec& s, bool mirror) {
    j.kind = PoseJointKind::SwingTwist;
    j.parent = parent;
    const JPH::Quat f1 = frame_from(centre, ref);
    // Child frame = parent frame carried along the shortest arc centre -> rest bone direction, so the rest pose
    // has zero twist and its swing is exactly the angle between the bone and the cone centre.
    const JPH::Vec3 c = safe_dir(centre, JPH::Vec3::sAxisX());
    const JPH::Vec3 d = safe_dir(child_dir, c);
    const JPH::Quat arc = c.Dot(d) < -0.9999f ? JPH::Quat::sRotation(c.GetNormalizedPerpendicular(), JPH::JPH_PI)
                                               : JPH::Quat::sFromTo(c, d);
    const JPH::Quat f2 = (arc * f1).Normalized();
    j.frame_parent = nq(f1);
    j.frame_child = nq(f2);
    // swing about frame Z (positive) moves the bone toward +Y (ref); swing about frame Y (positive) moves it toward -Z.
    j.swing_z_min = -rad(s.away_ref);
    j.swing_z_max = rad(s.toward_ref);
    f32 side_to = s.toward_side, side_away = s.away_side, tw_min = s.twist_min, tw_max = s.twist_max;
    if (mirror) {
        // Mirroring flips the side axis (Z' = -M Z) and the twist sense.
        std::swap(side_to, side_away);
        tw_min = -s.twist_max;
        tw_max = -s.twist_min;
    }
    j.swing_y_min = -rad(side_to);
    j.swing_y_max = rad(side_away);
    j.twist_min = rad(tw_min);
    j.twist_max = rad(tw_max);
}

// Hinge joint: twist axis = bone (pronation / tibial rotation), frame Y = hinge axis (flexion), frame Z = side play.
// Flexion is positive rotation about `hinge_axis` (same convention as the ragdoll's JPH::HingeConstraint).
void set_hinge(PoseJointLimit& j, i32 parent, JPH::Vec3Arg bone_dir, JPH::Vec3Arg hinge_axis, f32 flex_min_deg,
               f32 flex_max_deg, f32 side_deg, f32 twist_deg) {
    j.kind = PoseJointKind::Hinge;
    j.parent = parent;
    const JPH::Vec3 h = safe_dir(hinge_axis, JPH::Vec3::sAxisX());
    JPH::Vec3 b = bone_dir - h * bone_dir.Dot(h);
    b = safe_dir(b, h.GetNormalizedPerpendicular());
    const JPH::Quat f = frame_from(b, h);
    j.frame_parent = nq(f);
    j.frame_child = nq(f);
    j.swing_y_min = rad(flex_min_deg);
    j.swing_y_max = rad(flex_max_deg);
    j.swing_z_min = -rad(side_deg);
    j.swing_z_max = rad(side_deg);
    j.twist_min = -rad(twist_deg);
    j.twist_max = rad(twist_deg);
}

[[nodiscard]] JPH::SwingTwistConstraintPart make_part(const PoseJointLimit& j) {
    JPH::SwingTwistConstraintPart part;
    part.SetSwingType(JPH::ESwingType::Pyramid);
    const f32 pi = JPH::JPH_PI;
    part.SetLimits(std::clamp(j.twist_min, -pi, pi), std::clamp(std::max(j.twist_min, j.twist_max), -pi, pi),
                   std::clamp(j.swing_y_min, -pi, pi), std::clamp(std::max(j.swing_y_min, j.swing_y_max), -pi, pi),
                   std::clamp(j.swing_z_min, -pi, pi), std::clamp(std::max(j.swing_z_min, j.swing_z_max), -pi, pi));
    return part;
}

[[nodiscard]] f32 quat_angle_between(JPH::QuatArg a, JPH::QuatArg b) noexcept {
    const f32 d = std::min(1.0f, std::abs(a.Dot(b)));
    return 2.0f * std::acos(d);
}

// Constraint-space rotation of the child relative to the parent: q = (Dp F1)^-1 (Dc F2) = F1^-1 (Dp^-1 Dc) F2
[[nodiscard]] JPH::Quat constraint_rotation(const PoseJointLimit& j, JPH::QuatArg relative) noexcept {
    JPH::Quat q = (jq(j.frame_parent).Conjugated() * relative * jq(j.frame_child)).Normalized();
    if (q.GetW() < 0.0f) q = -q;
    return q;
}

// Returns clamped constraint-space rotation; sets `clamped` when any limit was hit.
[[nodiscard]] JPH::Quat clamp_constraint_rotation(const PoseJointLimit& j, JPH::QuatArg q, bool& clamped) {
    JPH::Quat swing, twist;
    q.GetSwingTwist(swing, twist);
    const JPH::SwingTwistConstraintPart part = make_part(j);
    JPH::uint flags = 0;
    part.ClampSwingTwist(swing, twist, flags);
    clamped = flags != 0;
    return (swing * twist).Normalized();
}

} // namespace

PoseLimitRig build_pose_limit_rig(const std::array<Vec3, kRagdollPartCount>& rest_char_pos) {
    PoseLimitRig rig{};
    auto P = [&](RagdollPart p) { return jv(rest_char_pos[static_cast<usize>(p)]); };
    auto dir = [&](RagdollPart from, RagdollPart to, JPH::Vec3Arg fallback) {
        return safe_dir(P(to) - P(from), fallback);
    };
    auto J = [&](RagdollPart p) -> PoseJointLimit& { return rig.joints[static_cast<usize>(p)]; };
    auto parent_of = [](RagdollPart p) { return ragdoll_part_parent(p); };

    const JPH::Vec3 up = JPH::Vec3::sAxisY();
    const JPH::Vec3 fwd = JPH::Vec3::sAxisZ();
    const JPH::Vec3 left = JPH::Vec3::sAxisX();
    const JPH::Vec3 mirror(-1.0f, 1.0f, 1.0f);

    // ---- Spine column (cone centred on the rest bone, ref = forward: toward_ref = flexion) ----
    set_cone(J(RagdollPart::Spine), parent_of(RagdollPart::Spine), dir(RagdollPart::Spine, RagdollPart::Chest, up), fwd,
             dir(RagdollPart::Spine, RagdollPart::Chest, up), ConeSpec{40.0f, 25.0f, 25.0f, 25.0f, -30.0f, 30.0f}, false);
    set_cone(J(RagdollPart::Chest), parent_of(RagdollPart::Chest), dir(RagdollPart::Chest, RagdollPart::Head, up), fwd,
             dir(RagdollPart::Chest, RagdollPart::Head, up), ConeSpec{35.0f, 25.0f, 25.0f, 25.0f, -30.0f, 30.0f}, false);
    // Neck + head (one joint): nod 60 fwd / 55 back, tilt 40, turn 75
    set_cone(J(RagdollPart::Head), parent_of(RagdollPart::Head), up, fwd, up,
             ConeSpec{60.0f, 55.0f, 40.0f, 40.0f, -75.0f, 75.0f}, false);

    for (int side = 0; side < 2; ++side) {
        const bool mir = side == 1;
        const JPH::Vec3 m = mir ? mirror : JPH::Vec3::sReplicate(1.0f);
        const RagdollPart ua = mir ? RagdollPart::RightUpperArm : RagdollPart::LeftUpperArm;
        const RagdollPart la = mir ? RagdollPart::RightLowerArm : RagdollPart::LeftLowerArm;
        const RagdollPart hd = mir ? RagdollPart::RightHand : RagdollPart::LeftHand;
        const RagdollPart ul = mir ? RagdollPart::RightUpperLeg : RagdollPart::LeftUpperLeg;
        const RagdollPart ll = mir ? RagdollPart::RightLowerLeg : RagdollPart::LeftLowerLeg;
        const RagdollPart ft = mir ? RagdollPart::RightFoot : RagdollPart::LeftFoot;
        const JPH::Vec3 out = left * m; // lateral (away from the body) for this side

        // Shoulder: anatomical centre = straight out to the side (rest-pose independent, T or A pose).
        // Raise 120, lower 100 (arm at the side is 90; more would push the upper arm into the ribs),
        // forward / across the chest 125, backward 60, humeral rotation +-95.
        const JPH::Vec3 upper_arm = dir(ua, la, out);
        set_cone(J(ua), parent_of(ua), out, up, upper_arm, ConeSpec{120.0f, 100.0f, 125.0f, 60.0f, -95.0f, 95.0f}, mir);

        // Elbow hinge: flexes the forearm forward, 0..150 (8 deg slack for slightly bent rest poses), forearm
        // pronation / supination as twist +-90, 15 deg side play for retargeting noise.
        const JPH::Vec3 forearm = dir(la, hd, out);
        const JPH::Vec3 elbow_axis = safe_dir(forearm.Cross(fwd), mir ? up : -up);
        set_hinge(J(la), parent_of(la), forearm, elbow_axis, -8.0f, 150.0f, 15.0f, 90.0f);

        // Wrist: continuation of the forearm; flexion / extension 80 / 75, radial / ulnar 40, twist 45
        set_cone(J(hd), parent_of(hd), forearm, up, forearm, ConeSpec{75.0f, 80.0f, 40.0f, 40.0f, -45.0f, 45.0f}, mir);

        // Hip: anatomical centre = straight down. Flexion 125 fwd, extension 35 back, adduction 35, abduction 55,
        // thigh rotation +-45. side axis = down x fwd = toward the body midline for the left leg.
        const JPH::Vec3 thigh = dir(ul, ll, -up);
        set_cone(J(ul), parent_of(ul), -up, fwd, thigh, ConeSpec{125.0f, 35.0f, 35.0f, 55.0f, -45.0f, 45.0f}, mir);

        // Knee hinge about character left: positive = heel toward the buttocks, 0..145, NEVER bends forward
        const JPH::Vec3 shin = dir(ll, ft, -up);
        set_hinge(J(ll), parent_of(ll), shin, left, -5.0f, 145.0f, 8.0f, 30.0f);

        // Ankle hinge about character left: positive = toes down. dorsiflexion 25 / plantarflexion 50,
        // inversion / eversion as twist 30, toe-in / toe-out play 25.
        set_hinge(J(ft), parent_of(ft), fwd, left, -25.0f, 50.0f, 25.0f, 30.0f);
    }
    rig.valid = true;
    return rig;
}

Quat pose_joint_relative(const PoseLimitRig& rig, const std::array<Quat, kRagdollPartCount>& part_delta, usize part) {
    if (part >= kRagdollPartCount) return Quat{0.0f, 0.0f, 0.0f, 1.0f};
    const PoseJointLimit& j = rig.joints[part];
    if (j.kind == PoseJointKind::None || j.parent < 0) return Quat{0.0f, 0.0f, 0.0f, 1.0f};
    const JPH::Quat rel = jq(part_delta[static_cast<usize>(j.parent)]).Conjugated() * jq(part_delta[part]);
    return nq(constraint_rotation(j, rel.Normalized()));
}

f32 pose_joint_violation(const PoseLimitRig& rig, const std::array<Quat, kRagdollPartCount>& part_delta, usize part) {
    if (!rig.valid || part >= kRagdollPartCount) return 0.0f;
    const PoseJointLimit& j = rig.joints[part];
    if (j.kind == PoseJointKind::None || j.parent < 0) return 0.0f;
    const JPH::Quat q = jq(pose_joint_relative(rig, part_delta, part));
    bool clamped = false;
    const JPH::Quat qc = clamp_constraint_rotation(j, q, clamped);
    return clamped ? quat_angle_between(q, qc) : 0.0f;
}

PoseLimitResult clamp_pose_to_limits(const PoseLimitRig& rig, std::array<Quat, kRagdollPartCount>& part_delta,
                                     u32 valid_mask, f32 strength, u32 enabled_mask) {
    PoseLimitResult res{};
    if (!rig.valid) return res;
    strength = std::clamp(strength, 0.0f, 1.0f);

    std::array<JPH::Quat, kRagdollPartCount> orig{};
    std::array<JPH::Quat, kRagdollPartCount> out{};
    for (usize i = 0; i < kRagdollPartCount; ++i) {
        orig[i] = jq(part_delta[i]);
        out[i] = orig[i];
    }
    // Part order 0..15 is topological (every parent index < child index)
    for (usize i = 0; i < kRagdollPartCount; ++i) {
        const PoseJointLimit& j = rig.joints[i];
        const bool has_self = (valid_mask >> i) & 1u;
        if (!has_self || j.parent < 0) continue;
        const usize p = static_cast<usize>(j.parent);
        if (!((valid_mask >> p) & 1u)) continue; // unknown parent: leave this part exactly as animated
        // Relative rotation as animated; a corrected parent carries it along (forward kinematics)
        JPH::Quat rel = (orig[p].Conjugated() * orig[i]).Normalized();
        if (j.kind != PoseJointKind::None && ((enabled_mask >> i) & 1u) && strength > 0.0f) {
            const JPH::Quat q = constraint_rotation(j, rel);
            bool clamped = false;
            const JPH::Quat qc = clamp_constraint_rotation(j, q, clamped);
            if (clamped) {
                const f32 viol = quat_angle_between(q, qc);
                if (viol > 1e-4f) {
                    ++res.clamped_joints;
                    res.max_violation_rad = std::max(res.max_violation_rad, viol);
                    const JPH::Quat rel_c =
                        (jq(j.frame_parent) * qc * jq(j.frame_child).Conjugated()).Normalized();
                    rel = strength >= 1.0f ? rel_c : rel.SLERP(rel_c, strength).Normalized();
                    res.changed_mask |= (1u << i);
                }
            }
        }
        out[i] = (out[p] * rel).Normalized();
    }
    for (usize i = 0; i < kRagdollPartCount; ++i) part_delta[i] = nq(out[i]);
    return res;
}

} // namespace nova::physics
