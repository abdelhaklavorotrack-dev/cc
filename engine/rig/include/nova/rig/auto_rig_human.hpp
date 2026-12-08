#pragma once

// =====================================================================================
//  NOVA-LuminaRT :: nova::rig::human :: AUTO-RIG HUMAN PRO v1
//  Full-Body 24-Joint AAA Humanoid Auto-Rigger:
//    - Automatic Mesh Slice & Landmark Fitting (T-Pose / A-Pose / Mech Armor / Detached Parts)
//    - Symmetry Enforcement + 5 Anthropometric Archetypes (Realistic, Heroic, Mech, Athletic, Compact)
//    - Strict Biomechanical Joint Limits (Hinge Elbows/Knees, Clavicle Elevation, Spine Curve)
//    - Analytic 2-Bone Law-of-Cosines IK + Pole Vectors (Left/Right Arms & Legs + Floor Lock)
//    - Region-Masked Heat-Falloff 4-Bone Skinning Weights (Zero Leg-Cross / Arm-Torso Bleeding!)
//    - 6 Live Procedural Stress-Test Scenarios (Bind, Walk, Run, Squat IK, Reach, Combat Aim)
// =====================================================================================

#include "nova/rig/rig_types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <optional>
#include <queue>
#include <atomic>
#include <thread>
#include <functional>
#include <string_view>
#include <vector>
#include <unordered_map>

namespace nova::rig::human {

using namespace nova::rig;

inline constexpr f32 kDeg = kPi / 180.0f;
inline constexpr f32 kRadToDeg = 180.0f / kPi;

enum class BoneId : u32 {
    Root = 0,
    Pelvis,
    Spine1,
    Spine2,
    Chest,
    Neck,
    Head,
    ClavicleL,
    UpperArmL,
    ForearmL,
    HandL,
    ClavicleR,
    UpperArmR,
    ForearmR,
    HandR,
    ThighL,
    ShinL,
    FootL,
    ToeL,
    ThighR,
    ShinR,
    FootR,
    ToeR,
    HeadTop,
    Count
};

inline constexpr u32 kBoneCount = static_cast<u32>(BoneId::Count); // 24 body joints
inline constexpr u32 kFingerJointCount = 30; // 5 fingers x 3 phalanges x 2 hands = 30 finger joints (54 total!)

struct AccuRigGuidePin {
    BoneId bone;
    u8 color_role; // 0 = Orange Center, 1 = Blue Right, 2 = Lime-Green Left
    f32 ref_u;     // Normalized X on NOVA Mannequin reference image [0..1]
    f32 ref_v;     // Normalized Y on NOVA Mannequin reference image [0..1]
    const char* title;
    const char* instruction;
};

inline constexpr AccuRigGuidePin kAccuRigPins[12] = {
    {BoneId::Neck,      0, 0.515f, 0.155f, "Neck / Chin",    "Place the Orange pin at the base of the chin / upper neck pivot."},
    {BoneId::Pelvis,    0, 0.515f, 0.518f, "Pelvis / Groin", "Place the Orange pin at the center of the pelvis / hip pivot."},
    {BoneId::UpperArmR, 1, 0.420f, 0.198f, "Right Shoulder", "Align Blue shoulder pin with the outer deltoid rotation center."},
    {BoneId::UpperArmL, 2, 0.605f, 0.198f, "Left Shoulder",  "Align Green shoulder pin symmetrically with the left deltoid."},
    {BoneId::ForearmR,  1, 0.320f, 0.340f, "Right Elbow",    "Place Blue elbow pin cleanly on the arm hinge crease."},
    {BoneId::ForearmL,  2, 0.708f, 0.340f, "Left Elbow",     "Place Green elbow pin cleanly on the left arm hinge crease."},
    {BoneId::HandR,     1, 0.232f, 0.460f, "Right Wrist",    "Place Blue wrist pin right where the forearm meets the palm."},
    {BoneId::HandL,     2, 0.795f, 0.460f, "Left Wrist",     "Place Green wrist pin right where the forearm meets the palm."},
    {BoneId::ShinR,     1, 0.426f, 0.705f, "Right Knee",     "Center Blue knee pin on the kneecap (pole faces forward)."},
    {BoneId::ShinL,     2, 0.598f, 0.705f, "Left Knee",      "Center Green knee pin on the left kneecap (pole faces forward)."},
    {BoneId::FootR,     1, 0.396f, 0.945f, "Right Ankle",    "Place Blue ankle pin at the foot/ankle pivot above the sole."},
    {BoneId::FootL,     2, 0.628f, 0.945f, "Left Ankle",     "Place Green ankle pin at the left foot/ankle pivot."},
};

struct FingerJoint {
    u8 side = 0;       // 0 = Left (+X), 1 = Right (-X)
    u8 finger = 0;     // 0=Thumb, 1=Index, 2=Middle, 3=Ring, 4=Pinky
    u8 seg = 0;        // 0=Proximal, 1=Intermediate, 2=Distal
    Vec3 rest_pos{};
    Vec3 pose_pos{};
    Vec3 tip_pos{};
};

enum class BodyRegion : u8 {
    Torso = 0,
    HeadNeck,
    ArmL,
    ArmR,
    LegL,
    LegR,
};

enum class DetectedPose : u8 {
    TPose = 0,
    APose,
    NarrowMech,
};

enum class Archetype : u8 {
    Realistic = 0, // 1.78m classic human
    Heroic,        // 1.92m broad heroic
    CyborgMech,    // 2.05m armored mech / wide shoulders
    AthleticFem,   // 1.68m athletic
    Compact,       // 1.25m stylized
};

enum class TestScenario : u8 {
    BindPose = 0,
    WalkCycle,
    SprintRun,
    SquatFloorIK,
    ArmRaiseStretch,
    CombatAimIK,
    Count
};

struct JointLimits {
    f32 pitch_min = -45.0f, pitch_max = 45.0f; // X (flexion/extension)
    f32 yaw_min   = -30.0f, yaw_max   = 30.0f; // Y (twist/turn)
    f32 roll_min  = -30.0f, roll_max  = 30.0f; // Z (abduction/side bend)
};

struct BoneDef {
    const char* name;
    i32 parent;
    i32 mirror_bone; // Opposite L/R bone index or -1
    BodyRegion region;
    f32 radius_frac; // Capsule thickness fraction of height H
    JointLimits limits;
};

inline constexpr BoneDef kBones[kBoneCount] = {
    // name          par  mir  region               rad     pitch            yaw              roll
    {"Root",         -1,  -1,  BodyRegion::Torso,    0.040f, {-180,180,      -180,180,        -180,180}},
    {"Pelvis",        0,  -1,  BodyRegion::Torso,    0.072f, { -45, 45,       -45, 45,         -35, 35}},
    {"Spine1",        1,  -1,  BodyRegion::Torso,    0.068f, { -30, 45,       -35, 35,         -25, 25}},
    {"Spine2",        2,  -1,  BodyRegion::Torso,    0.072f, { -25, 40,       -35, 35,         -25, 25}},
    {"Chest",         3,  -1,  BodyRegion::Torso,    0.080f, { -20, 35,       -30, 30,         -20, 20}},
    {"Neck",          4,  -1,  BodyRegion::HeadNeck, 0.036f, { -40, 45,       -55, 55,         -35, 35}},
    {"Head",          5,  -1,  BodyRegion::HeadNeck, 0.058f, { -35, 40,       -45, 45,         -25, 25}},

    {"Clavicle_L",    4,  11,  BodyRegion::ArmL,     0.036f, { -15, 25,       -20, 25,         -15, 30}},
    {"UpperArm_L",    7,  12,  BodyRegion::ArmL,     0.038f, {-135,175,       -85, 90,         -95,120}},
    {"Forearm_L",     8,  13,  BodyRegion::ArmL,     0.030f, {   0,145,       -80, 80,          -5,  5}}, // Strict hinge!
    {"Hand_L",        9,  14,  BodyRegion::ArmL,     0.028f, { -75, 75,       -25, 25,         -35, 40}},

    {"Clavicle_R",    4,   7,  BodyRegion::ArmR,     0.036f, { -15, 25,       -25, 20,         -30, 15}},
    {"UpperArm_R",   11,   8,  BodyRegion::ArmR,     0.038f, {-135,175,       -90, 85,        -120, 95}},
    {"Forearm_R",    12,   9,  BodyRegion::ArmR,     0.030f, {   0,145,       -80, 80,          -5,  5}}, // Strict hinge!
    {"Hand_R",       13,  10,  BodyRegion::ArmR,     0.028f, { -75, 75,       -25, 25,         -40, 35}},

    {"Thigh_L",       1,  19,  BodyRegion::LegL,     0.052f, {-125, 35,       -45, 45,         -45, 55}},
    {"Shin_L",       15,  20,  BodyRegion::LegL,     0.036f, {   0,145,       -10, 10,          -4,  4}}, // Strict knee hinge!
    {"Foot_L",       16,  21,  BodyRegion::LegL,     0.032f, { -45, 55,       -20, 20,         -25, 25}},
    {"Toe_L",        17,  22,  BodyRegion::LegL,     0.022f, { -35, 65,       -10, 10,         -10, 10}},

    {"Thigh_R",       1,  15,  BodyRegion::LegR,     0.052f, {-125, 35,       -45, 45,         -55, 45}},
    {"Shin_R",       19,  16,  BodyRegion::LegR,     0.036f, {   0,145,       -10, 10,          -4,  4}}, // Strict knee hinge!
    {"Foot_R",       20,  17,  BodyRegion::LegR,     0.032f, { -45, 55,       -20, 20,         -25, 25}},
    {"Toe_R",        21,  18,  BodyRegion::LegR,     0.022f, { -35, 65,       -10, 10,         -10, 10}},

    {"HeadTop_End",   6,  -1,  BodyRegion::HeadNeck, 0.025f, {   0,  0,         0,  0,           0,  0}},
};

struct EulerDeg {
    f32 pitch = 0.0f; // X
    f32 yaw   = 0.0f; // Y
    f32 roll  = 0.0f; // Z
};

struct SkinWeight4 {
    u8  joints[4]{0, 0, 0, 0};
    f32 weights[4]{1.0f, 0.0f, 0.0f, 0.0f};
};

struct AutoFitReport {
    f32 height_m = 1.78f;
    f32 width_m  = 1.40f;
    f32 depth_m  = 0.35f;
    f32 arm_angle_deg = 40.0f;
    DetectedPose detected_pose = DetectedPose::APose;
    u32 analyzed_vertices = 0;
    f32 symmetry_score = 1.0f; // 0..1
    bool used_mesh_slices = false;
};

struct Dq {
    Vec3 rv{0.0f, 0.0f, 0.0f};
    f32  rw = 1.0f;
    Vec3 dv{0.0f, 0.0f, 0.0f};
    f32  dw = 0.0f;
};

struct HumanJoint {
    Vec3 rest_pos{0.0f, 0.0f, 0.0f};   // Bind-pose joint world position (local to rig root)
    Vec3 pose_pos{0.0f, 0.0f, 0.0f};   // Current posed joint position
    Vec3 rest_offset{0.0f, 0.0f, 0.0f};
    EulerDeg local_rot{};              // Local pose Euler rotation (deg)
    Mat4 rest_world = Mat4::identity();
    Mat4 rest_local = Mat4::identity();
    Mat4 inv_bind   = Mat4::identity();
    Mat4 world      = Mat4::identity();
    Mat4 skin_mat   = Mat4::identity(); // Precomputed world * inv_bind (full 3D rotation + twist!)
    Dq   skin_dq{};                     // Precomputed Dual-Quaternion for volume-preserving DQS!
    f32 length_m = 0.1f;
    f32 radius_m = 0.04f;
};

struct TwoBoneIkResult {
    Vec3 mid_pos{};
    Vec3 end_pos{};
    f32 error_m = 0.0f;
    bool clamped = false;
};

// Analytic Law-of-Cosines 2-Bone Soft IK Solver with Pole Vector (zero knee-pop at full extension!)
[[nodiscard]] inline TwoBoneIkResult solve_two_bone_ik(const Vec3& root, const Vec3& target,
                                                       f32 len_upper, f32 len_lower,
                                                       const Vec3& pole_dir) noexcept {
    TwoBoneIkResult r{};
    const f32 L1 = std::max(len_upper, 1e-4f);
    const f32 L2 = std::max(len_lower, 1e-4f);
    const Vec3 to_t = target - root;
    const f32 raw_d = nova::math::length(to_t);
    const f32 Ls = L1 + L2;
    const f32 min_d = std::abs(L1 - L2) + 1e-3f;
    const f32 soft = 0.05f * Ls;
    const f32 da = Ls - soft;
    f32 d = std::max(raw_d, min_d);
    if (d > da) {
        d = da + soft * (1.0f - std::exp(-(d - da) / std::max(soft, 1e-5f)));
    }
    d = std::min(d, Ls * 0.9999f);
    r.clamped = (raw_d < min_d || raw_d > da);

    const Vec3 dir = raw_d > 1e-6f ? (to_t * (1.0f / raw_d)) : Vec3{0.0f, -1.0f, 0.0f};
    // Build orthonormal bend plane using pole vector
    Vec3 bend = pole_dir - dir * nova::math::dot(pole_dir, dir);
    f32 bl = nova::math::length(bend);
    if (bl < 1e-5f) {
        const Vec3 alt = std::abs(dir.z) < 0.9f ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{1.0f, 0.0f, 0.0f};
        bend = nova::math::cross(dir, alt);
        bl = std::max(nova::math::length(bend), 1e-5f);
    }
    bend = bend * (1.0f / bl);

    // Law of cosines: distance along dir & perpendicular height of mid joint
    const f32 cos_a = clampf((L1 * L1 + d * d - L2 * L2) / (2.0f * L1 * d), -1.0f, 1.0f);
    const f32 sin_a = std::sqrt(std::max(0.0f, 1.0f - cos_a * cos_a));

    r.mid_pos = root + dir * (L1 * cos_a) + bend * (L1 * sin_a);
    r.end_pos = root + dir * d;
    r.error_m = nova::math::length(r.end_pos - target);
    return r;
}

class AutoRigHuman {
public:
    struct FingerFitData {
        Vec3 base_local{0.0f, 0.0f, 0.0f}; // (along, lateral, palm_in) offset from wrist
        Vec3 dir_local{1.0f, 0.0f, 0.0f};  // Unit finger direction in (along, lateral, palm_in)
        f32 length_m = 0.055f;             // Measured 3D knuckle-to-tip length
        f32 base_curl = 0.16f;             // Measured natural phalanx curl (0..1)
        bool has_chain = false;            // True when 4 topological centerline points were traced
        std::array<Vec3, 4> chain_local{}; // base, j1, j2, tip in (along, lateral, palm_in) relative to rest wrist
    };
    struct HandFitProfile {
        bool valid = false;
        bool from_mesh = false;
        Vec3 along_axis{0.0f, -1.0f, 0.0f};   // Bind-pose Elbow->Wrist unit vector
        Vec3 lateral_axis{0.0f, 0.0f, 1.0f};  // PCA major palm axis (Pinky -> Thumb)
        Vec3 palm_in_axis{-1.0f, 0.0f, 0.0f}; // PCA minor palm axis (Dorsal -> Palmar curl)
        f32 hand_len = 0.16f;
        std::array<FingerFitData, 5> fdata{};
    };
    std::array<HandFitProfile, 2> hand_fit{}; // [0] = Left (+X), [1] = Right (-X)

    std::array<HumanJoint, kBoneCount> joints{};
    std::array<FingerJoint, kFingerJointCount> fingers{};
    u32 finger_count = 5u; // AccuRIG finger count per hand: 0, 2, 3, 4, or 5
    f32 finger_curl = 0.15f;
    f32 finger_spread = 0.15f;
    AutoFitReport report{};
    Vec3 fit_origin{0.0f, 0.0f, 0.0f}; // {cx, bmin.y, cz} origin subtracted from raw mesh verts for consistent framing
    // Smart Refine data: the mesh in the fit frame (x folded to |x|: the rig is symmetric) + joints the user placed
    // by hand (never overwritten by the automatic refinement).
    std::vector<Vec3> refine_pts_;
    std::array<bool, kBoneCount> user_locked_{};
    Archetype archetype = Archetype::Realistic;
    bool strict_limits = true;
    bool symmetry_lock = true;
    bool floor_lock_ik = true;

    // Live IK Effector Targets (local to rig root)
    bool ik_hand_l = false, ik_hand_r = false;
    bool ik_foot_l = false, ik_foot_r = false;
    Vec3 target_hand_l{}, target_hand_r{};
    Vec3 target_foot_l{}, target_foot_r{};
    Vec3 pelvis_offset{0.0f, 0.0f, 0.0f};

    AutoRigHuman() {
        build_archetype(Archetype::Realistic, DetectedPose::APose);
    }


    #include "human/auto_rig_autofit.inl"
    #include "human/auto_rig_hands.inl"
    #include "human/auto_rig_pose_ik.inl"
    #include "human/auto_rig_skinning.inl"
};

} // namespace nova::rig::human
