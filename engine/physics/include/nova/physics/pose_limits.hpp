#pragma once

// NOVA Kinematic Pose Limits: anatomical joint range-of-motion clamp for animated characters.
//
// After the animation graph has produced the final pose, every joint of the 16-part humanoid (the same parts and
// parent chain as the Active Ragdoll) is expressed as a Jolt constraint-space rotation and clamped with
// JPH::SwingTwistConstraintPart::ClampSwingTwist (pyramid swing limits + twist limits), i.e. the exact limit
// math Jolt's SwingTwistConstraint uses. No bodies, no simulation, no motors: angle limits only.
//
// Hinges (elbows, knees, ankles) are SwingTwist joints whose twist axis is the bone and whose single free swing
// axis is the hinge axis, so flexion is one swing angle and pronation / tibial rotation is the twist.
//
// Character space: +X = character left, +Y = up, +Z = forward (same as the ragdoll and the animator).

#include "nova/physics/active_ragdoll.hpp"

#include <array>

namespace nova::physics {

enum class PoseJointKind : u8 { None = 0, SwingTwist = 1, Hinge = 2 };

struct PoseJointLimit {
    PoseJointKind kind = PoseJointKind::None;
    i32 parent = -1;
    // Constraint frame (columns: X = twist axis, Y = normal axis, Z = plane axis) in character REST space,
    // attached to the parent part (frame_parent) and to the child part (frame_child).
    Quat frame_parent{0.0f, 0.0f, 0.0f, 1.0f};
    Quat frame_child{0.0f, 0.0f, 0.0f, 1.0f};
    // Radians, Jolt SwingTwistConstraintPart::SetLimits convention (swing Y = about frame Y, swing Z = about frame Z)
    f32 twist_min = 0.0f, twist_max = 0.0f;
    f32 swing_y_min = 0.0f, swing_y_max = 0.0f;
    f32 swing_z_min = 0.0f, swing_z_max = 0.0f;
};

struct PoseLimitRig {
    std::array<PoseJointLimit, kRagdollPartCount> joints{};
    bool valid = false;
};

// Builds the human range-of-motion table from the 16 part rest positions (character space, same as
// CharacterAnimator::extract_ragdoll_rest_positions). Works for T-pose and A-pose rigs: shoulders and hips
// use fixed anatomical cone centres, everything else is centred on the rest bone direction.
[[nodiscard]] PoseLimitRig build_pose_limit_rig(const std::array<Vec3, kRagdollPartCount>& rest_char_pos);

struct PoseLimitResult {
    u32 changed_mask = 0;          // bit i = part i rotation was changed by its own joint clamp
    u32 clamped_joints = 0;        // number of joints that were outside their limits
    f32 max_violation_rad = 0.0f;  // largest angle a joint had to be moved back by (before strength blend)
};

// part_delta[i] = rotation of part i from its rest orientation, character space (q_current * q_rest^-1).
// valid_mask bit i = part i exists in the skeleton. Joints are processed root -> leaves; a clamped parent carries
// its children along (their relative rotation is kept), exactly like forward kinematics.
// strength 0 = no effect, 1 = hard Jolt limits. enabled_mask selects which joints are limited.
PoseLimitResult clamp_pose_to_limits(const PoseLimitRig& rig, std::array<Quat, kRagdollPartCount>& part_delta,
                                     u32 valid_mask = 0xFFFFu, f32 strength = 1.0f, u32 enabled_mask = 0xFFFFu);

// Angle (radians) joint `part` would have to move to get back inside its limits (0 = inside). Measurement only.
[[nodiscard]] f32 pose_joint_violation(const PoseLimitRig& rig, const std::array<Quat, kRagdollPartCount>& part_delta,
                                       usize part);

// Constraint-space relative rotation of joint `part` (for debugging / tests).
[[nodiscard]] Quat pose_joint_relative(const PoseLimitRig& rig, const std::array<Quat, kRagdollPartCount>& part_delta,
                                       usize part);

} // namespace nova::physics
