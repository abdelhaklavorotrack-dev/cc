// NOVA Active Ragdoll & Physical Animation (Jolt Physics 5.2 JPH::Ragdoll Backend).

#include "nova/physics/active_ragdoll.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/GroupFilterTable.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Ragdoll/Ragdoll.h>
#include <Jolt/Skeleton/Skeleton.h>
#include <Jolt/Skeleton/SkeletonPose.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>

namespace nova::physics {

namespace {

[[nodiscard]] inline JPH::Vec3 to_jph(const Vec3& v) noexcept { return JPH::Vec3(v.x, v.y, v.z); }
[[nodiscard]] inline JPH::RVec3 to_jph_r(const Vec3& v) noexcept { return JPH::RVec3(v.x, v.y, v.z); }
[[nodiscard]] inline JPH::Quat to_jph(const Quat& q) noexcept {
    const JPH::Quat jq(q.x, q.y, q.z, q.w);
    return jq.LengthSq() > 1e-8f ? jq.Normalized() : JPH::Quat::sIdentity();
}
[[nodiscard]] inline Vec3 from_jph(JPH::Vec3Arg v) noexcept { return {v.GetX(), v.GetY(), v.GetZ()}; }
[[nodiscard]] inline Vec3 from_jph_r(const JPH::RVec3& v) noexcept {
    return {static_cast<f32>(v.GetX()), static_cast<f32>(v.GetY()), static_cast<f32>(v.GetZ())};
}
[[nodiscard]] inline Quat from_jph(JPH::QuatArg q) noexcept { return {q.GetX(), q.GetY(), q.GetZ(), q.GetW()}; }

// Grounded Pelvis-Heavy Anthropometric Mass Fractions (sum == 1.000)
// Heavy pelvis + torso (~56%) anchors the center of mass naturally so hips drop solidly onto the floor
// instead of floating in a bridge while limbs follow without whipping!
constexpr f32 kMassFrac[kRagdollPartCount] = {
    0.220f, // Hips / Pelvis (heavy core anchor!)
    0.160f, // Spine
    0.180f, // Chest
    0.070f, // Head
    0.022f, // LeftUpperArm
    0.013f, // LeftLowerArm
    0.005f, // LeftHand
    0.022f, // RightUpperArm
    0.013f, // RightLowerArm
    0.005f, // RightHand
    0.095f, // LeftUpperLeg
    0.035f, // LeftLowerLeg
    0.015f, // LeftFoot
    0.095f, // RightUpperLeg
    0.035f, // RightLowerLeg
    0.015f  // RightFoot
};

constexpr const char* kPartNames[kRagdollPartCount] = {
    "Hips", "Spine", "Chest", "Head",
    "LeftUpperArm", "LeftLowerArm", "LeftHand",
    "RightUpperArm", "RightLowerArm", "RightHand",
    "LeftUpperLeg", "LeftLowerLeg", "LeftFoot",
    "RightUpperLeg", "RightLowerLeg", "RightFoot"
};

// Default 1.78m human rest positions (feet at Y=0, facing +Z, Left = +X, Right = -X)
void fill_default_rest_positions(f32 height_m, std::array<Vec3, kRagdollPartCount>& pos) {
    const f32 s = std::clamp(height_m / 1.78f, 0.5f, 2.0f);
    pos[0]  = { 0.00f * s, 0.96f * s,  0.00f * s}; // Hips
    pos[1]  = { 0.00f * s, 1.12f * s,  0.00f * s}; // Spine
    pos[2]  = { 0.00f * s, 1.32f * s,  0.00f * s}; // Chest
    pos[3]  = { 0.00f * s, 1.56f * s,  0.01f * s}; // Head
    pos[4]  = { 0.20f * s, 1.42f * s,  0.00f * s}; // LeftUpperArm
    pos[5]  = { 0.44f * s, 1.36f * s,  0.00f * s}; // LeftLowerArm
    pos[6]  = { 0.66f * s, 1.32f * s,  0.00f * s}; // LeftHand
    pos[7]  = {-0.20f * s, 1.42f * s,  0.00f * s}; // RightUpperArm
    pos[8]  = {-0.44f * s, 1.36f * s,  0.00f * s}; // RightLowerArm
    pos[9]  = {-0.66f * s, 1.32f * s,  0.00f * s}; // RightHand
    pos[10] = { 0.10f * s, 0.90f * s,  0.00f * s}; // LeftUpperLeg
    pos[11] = { 0.10f * s, 0.49f * s,  0.01f * s}; // LeftLowerLeg
    pos[12] = { 0.10f * s, 0.09f * s,  0.00f * s}; // LeftFoot
    pos[13] = {-0.10f * s, 0.90f * s,  0.00f * s}; // RightUpperLeg
    pos[14] = {-0.10f * s, 0.49f * s,  0.01f * s}; // RightLowerLeg
    pos[15] = {-0.10f * s, 0.09f * s,  0.00f * s}; // RightFoot
}

// Capsule segment end offset in rest space (local to part joint) & non-overlapping capsule radius
void part_segment_and_radius(RagdollPart p, const std::array<Vec3, kRagdollPartCount>& rest,
                             f32 height_m, Vec3& out_end, f32& out_radius) {
    const f32 s = std::clamp(height_m / 1.78f, 0.5f, 2.0f);
    const usize idx = static_cast<usize>(p);
    auto to_child = [&](RagdollPart child) { return rest[static_cast<usize>(child)] - rest[idx]; };
    switch (p) {
        case RagdollPart::Hips:          out_end = {0.0f,  0.13f * s, 0.0f};            out_radius = 0.115f * s; break;
        case RagdollPart::Spine:         out_end = to_child(RagdollPart::Chest);        out_radius = 0.108f * s; break;
        case RagdollPart::Chest:         out_end = to_child(RagdollPart::Head) * 0.82f; out_radius = 0.122f * s; break;
        case RagdollPart::Head:          out_end = {0.0f,  0.18f * s, 0.0f};            out_radius = 0.092f * s; break;
        case RagdollPart::LeftUpperArm:  out_end = to_child(RagdollPart::LeftLowerArm); out_radius = 0.044f * s; break;
        case RagdollPart::LeftLowerArm:  out_end = to_child(RagdollPart::LeftHand);     out_radius = 0.038f * s; break;
        case RagdollPart::LeftHand:      out_end = { 0.09f * s, 0.0f, 0.0f};            out_radius = 0.032f * s; break;
        case RagdollPart::RightUpperArm: out_end = to_child(RagdollPart::RightLowerArm);out_radius = 0.044f * s; break;
        case RagdollPart::RightLowerArm: out_end = to_child(RagdollPart::RightHand);    out_radius = 0.038f * s; break;
        case RagdollPart::RightHand:     out_end = {-0.09f * s, 0.0f, 0.0f};            out_radius = 0.032f * s; break;
        // Legs keep clean clearance between left & right (2 * 0.058 = 0.116m < ~0.19m hip width -> solid leg-vs-leg collision!)
        case RagdollPart::LeftUpperLeg:  out_end = to_child(RagdollPart::LeftLowerLeg); out_radius = 0.058f * s; break;
        case RagdollPart::LeftLowerLeg:  out_end = to_child(RagdollPart::LeftFoot);     out_radius = 0.044f * s; break;
        // Horizontal foot capsule above sole so spawn never penetrates floor & ejects ankles sideways!
        case RagdollPart::LeftFoot:      out_end = {0.0f,  0.00f * s, 0.12f * s};       out_radius = 0.035f * s; break;
        case RagdollPart::RightUpperLeg: out_end = to_child(RagdollPart::RightLowerLeg);out_radius = 0.058f * s; break;
        case RagdollPart::RightLowerLeg: out_end = to_child(RagdollPart::RightFoot);    out_radius = 0.044f * s; break;
        case RagdollPart::RightFoot:     out_end = {0.0f,  0.00f * s, 0.12f * s};       out_radius = 0.035f * s; break;
        default:                         out_end = {0.0f,  0.10f * s, 0.0f};            out_radius = 0.045f * s; break;
    }
}

[[nodiscard]] bool is_hinge_part(RagdollPart p) noexcept {
    return p == RagdollPart::LeftLowerLeg || p == RagdollPart::RightLowerLeg ||
           p == RagdollPart::LeftLowerArm || p == RagdollPart::RightLowerArm ||
           p == RagdollPart::LeftFoot     || p == RagdollPart::RightFoot;
}

[[nodiscard]] f32 max_motor_torque(RagdollPart p) noexcept {
    switch (p) {
        case RagdollPart::Spine:         return 300.0f;
        case RagdollPart::Chest:         return 260.0f;
        case RagdollPart::Head:          return  85.0f;
        case RagdollPart::LeftUpperArm:
        case RagdollPart::RightUpperArm: return 120.0f;
        case RagdollPart::LeftLowerArm:
        case RagdollPart::RightLowerArm: return  75.0f;
        case RagdollPart::LeftHand:
        case RagdollPart::RightHand:     return  30.0f;
        case RagdollPart::LeftUpperLeg:
        case RagdollPart::RightUpperLeg: return 280.0f;
        case RagdollPart::LeftLowerLeg:
        case RagdollPart::RightLowerLeg: return 190.0f;
        case RagdollPart::LeftFoot:
        case RagdollPart::RightFoot:     return  90.0f;
        default:                         return 100.0f;
    }
}

class RagdollOnlyBodyFilter final : public JPH::BodyFilter {
public:
    explicit RagdollOnlyBodyFilter(const JPH::Array<JPH::BodyID>& ids) : ids_(ids) {}
    bool ShouldCollide(const JPH::BodyID& id) const override {
        for (const JPH::BodyID& b : ids_) {
            if (b == id) return true;
        }
        return false;
    }
private:
    const JPH::Array<JPH::BodyID>& ids_;
};

class IgnoreRagdollBodyFilter final : public JPH::BodyFilter {
public:
    explicit IgnoreRagdollBodyFilter(const JPH::Array<JPH::BodyID>& ids) : ids_(ids) {}
    bool ShouldCollide(const JPH::BodyID& id) const override {
        for (const JPH::BodyID& b : ids_) {
            if (b == id) return false;
        }
        return true;
    }
private:
    const JPH::Array<JPH::BodyID>& ids_;
};

} // namespace

struct ActiveRagdoll::Impl {
    JPH::PhysicsSystem* system = nullptr;
    JPH::Ref<JPH::RagdollSettings> settings;
    JPH::Ref<JPH::Ragdoll> ragdoll;
    JPH::Quat creation_root_q = JPH::Quat::sIdentity();
    std::array<f32, kRagdollPartCount> part_masses{};
    std::array<Vec3, kRagdollPartCount> part_mid_offset{};
    std::array<Vec3, kRagdollPartCount> rest_local_joint{};
};

ActiveRagdoll::ActiveRagdoll() = default;

ActiveRagdoll::~ActiveRagdoll() {
    if (impl_ && impl_->ragdoll) {
        impl_->ragdoll->RemoveFromPhysicsSystem();
        impl_->ragdoll = nullptr;
    }
}

bool ActiveRagdoll::valid() const noexcept {
    return impl_ && impl_->ragdoll != nullptr;
}

std::unique_ptr<ActiveRagdoll> ActiveRagdoll::create_internal(void* jolt_physics_system, u16 moving_layer,
                                                              const RagdollCreateDesc& desc) {
    if (!jolt_physics_system) return nullptr;
    auto* phys = static_cast<JPH::PhysicsSystem*>(jolt_physics_system);

    auto out = std::make_unique<ActiveRagdoll>();
    out->impl_ = std::make_unique<Impl>();
    Impl& im = *out->impl_;
    im.system = phys;

    std::array<Vec3, kRagdollPartCount> rest_pos{};
    if (desc.has_custom_rest) {
        rest_pos = desc.rest_part_pos;
    } else {
        fill_default_rest_positions(desc.height_m, rest_pos);
    }

    // 1. Build Jolt Skeleton hierarchy
    JPH::Ref<JPH::Skeleton> skel = new JPH::Skeleton();
    for (usize i = 0; i < kRagdollPartCount; ++i) {
        skel->AddJoint(kPartNames[i], ragdoll_part_parent(static_cast<RagdollPart>(i)));
    }

    // 2. Build RagdollSettings with anatomical Hinge (knees/elbows/ankles) + Asymmetric SwingTwist (hips/spine/shoulders)
    JPH::Ref<JPH::RagdollSettings> rs = new JPH::RagdollSettings();
    rs->mSkeleton = skel;
    rs->mParts.resize(kRagdollPartCount);

    // Small +3cm spawn clearance prevents initial shoe-floor overlap from kicking ankles sideways on frame 0
    const JPH::RVec3 root_p = to_jph_r(desc.root_feet_pos + Vec3{0.0f, 0.03f, 0.0f});
    const JPH::Quat root_q = to_jph(desc.root_rotation);
    im.creation_root_q = root_q;
    const f32 total_mass = std::clamp(desc.total_mass_kg, 35.0f, 160.0f);

    const JPH::Vec3 w_left = root_q * JPH::Vec3::sAxisX();  // character Left (+X)
    const JPH::Vec3 w_up   = root_q * JPH::Vec3::sAxisY();  // character Up (+Y)
    const JPH::Vec3 w_fwd  = root_q * JPH::Vec3::sAxisZ();  // character Forward (+Z)

    for (usize i = 0; i < kRagdollPartCount; ++i) {
        const RagdollPart part = static_cast<RagdollPart>(i);
        Vec3 seg{0.0f, 0.1f, 0.0f};
        f32 radius = 0.05f;
        part_segment_and_radius(part, rest_pos, desc.height_m, seg, radius);

        const f32 seg_len = std::sqrt(seg.x * seg.x + seg.y * seg.y + seg.z * seg.z);
        f32 half_h = std::max(0.012f, (seg_len - 2.0f * radius) * 0.5f);
        JPH::Vec3 seg_dir = seg_len > 1e-4f ? to_jph(seg * (1.0f / seg_len)) : JPH::Vec3::sAxisY();
        Vec3 mid_off = seg * 0.5f;

        if (part == RagdollPart::LeftFoot || part == RagdollPart::RightFoot) {
            // Match exact shoe sole at Y=0: shift horizontal foot capsule down from ankle joint to sole!
            const f32 s_foot = std::clamp(desc.height_m / 1.78f, 0.5f, 2.0f);
            const f32 ankle_h = std::clamp(rest_pos[i].y, 0.06f * s_foot, 0.14f * s_foot);
            radius = std::clamp(ankle_h * 0.46f, 0.038f * s_foot, 0.052f * s_foot);
            half_h = 0.065f * s_foot; // ~22cm total shoe length (heel to toe)
            seg_dir = JPH::Vec3::sAxisZ();
            mid_off = {0.0f, -(ankle_h - radius), 0.060f * s_foot};
        }

        const JPH::Quat cap_rot = JPH::Quat::sFromTo(JPH::Vec3::sAxisY(), seg_dir);
        im.part_mid_offset[i] = mid_off;

        JPH::Ref<JPH::ShapeSettings> cap = new JPH::CapsuleShapeSettings(half_h, radius);
        JPH::Ref<JPH::ShapeSettings> shifted = new JPH::RotatedTranslatedShapeSettings(to_jph(mid_off), cap_rot, cap);
        auto shape_res = shifted->Create();
        if (shape_res.HasError()) return nullptr;

        JPH::RagdollSettings::Part& rp = rs->mParts[i];
        rp.SetShape(shape_res.Get());
        rp.mPosition = root_p + root_q * to_jph(rest_pos[i]);
        rp.mRotation = root_q;
        rp.mMotionType = JPH::EMotionType::Dynamic;
        rp.mObjectLayer = static_cast<JPH::ObjectLayer>(moving_layer);
        // Heavy, soft humanoid flesh: zero bounce, realistic clothing/floor slide (prevents tripod/bridge lock!),
        // LinearCast CCD prevents fast impacts & mouse drags from tunneling limbs through thin/hollow walls!
        rp.mAllowSleeping = true;
        rp.mRestitution = 0.0f;
        rp.mFriction = 0.45f;
        rp.mLinearDamping = 0.12f;
        rp.mAngularDamping = 0.85f;
        rp.mMotionQuality = JPH::EMotionQuality::LinearCast;
        rp.mMaxLinearVelocity = 16.0f;
        rp.mMaxAngularVelocity = 16.0f;
        rp.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        im.part_masses[i] = std::max(0.4f, total_mass * kMassFrac[i]);
        rp.mMassPropertiesOverride.mMass = im.part_masses[i];

        const int parent_i = ragdoll_part_parent(part);
        if (parent_i < 0) continue;
        im.rest_local_joint[i] = rest_pos[i] - rest_pos[static_cast<usize>(parent_i)];
        const f32 m_torque = max_motor_torque(part);

        if (is_hinge_part(part)) {
            // TRUE ANATOMICAL 1-DOF HINGE JOINTS (Knees, Elbows, Ankles) -> ZERO sideways leg twist or hyperextension!
            JPH::Ref<JPH::HingeConstraintSettings> h = new JPH::HingeConstraintSettings();
            h->mSpace = JPH::EConstraintSpace::WorldSpace;
            h->mPoint1 = h->mPoint2 = rp.mPosition;

            if (part == RagdollPart::LeftLowerLeg || part == RagdollPart::RightLowerLeg) {
                // In Jolt HingeConstraint, positive rotation of Body2 relative to Body1 follows right-hand rule around -HingeAxis1
                // OR +HingeAxis1: let's check! Jolt defines angle as rotation of Body2 relative to Body1 around mHingeAxis.
                // Rotating downward shin (-Y) around +w_left (+X) by +theta moves -Y -> -Z (heel backward toward butt!).
                h->mHingeAxis1 = h->mHingeAxis2 = w_left;
                h->mNormalAxis1 = h->mNormalAxis2 = -w_up;
                h->mLimitsMin = 0.0f;                   // 0 deg = straight knee (NEVER bends forward!)
                h->mLimitsMax = math::radians(132.0f);  // 132 deg = full heel-to-butt flexion
                h->mMaxFrictionTorque = 1.2f;
            } else if (part == RagdollPart::LeftFoot || part == RagdollPart::RightFoot) {
                // Ankle hinge: pitches toes up (-20 deg) / down (+35 deg) with ZERO sideways ankle twist!
                h->mHingeAxis1 = h->mHingeAxis2 = w_left;
                h->mNormalAxis1 = h->mNormalAxis2 = w_fwd;
                h->mLimitsMin = math::radians(-20.0f);
                h->mLimitsMax = math::radians(35.0f);
                h->mMaxFrictionTorque = 0.8f;
            } else {
                // Elbows (LeftLowerArm / RightLowerArm): bend forearm strictly forward (+w_fwd) 0..135 deg!
                const JPH::Vec3 arm_w = root_q * seg_dir;
                JPH::Vec3 h_ax = arm_w.Cross(w_fwd);
                if (h_ax.LengthSq() < 1e-4f) h_ax = w_up;
                h_ax = h_ax.Normalized();
                JPH::Vec3 n_ax = arm_w - h_ax * arm_w.Dot(h_ax);
                n_ax = n_ax.LengthSq() > 1e-4f ? n_ax.Normalized() : w_fwd;
                h->mHingeAxis1 = h->mHingeAxis2 = h_ax;
                h->mNormalAxis1 = h->mNormalAxis2 = n_ax;
                h->mLimitsMin = 0.0f;
                h->mLimitsMax = math::radians(135.0f);
                h->mMaxFrictionTorque = 0.6f;
            }
            h->mMotorSettings = JPH::MotorSettings(5.5f, 1.05f, 0.0f, m_torque);
            rp.mToParent = h;
        } else {
            // ASYMMETRIC SWING-TWIST JOINTS (Hips, Spine, Chest, Neck/Head, Shoulders, Wrists)
            JPH::Ref<JPH::SwingTwistConstraintSettings> c = new JPH::SwingTwistConstraintSettings();
            c->mSpace = JPH::EConstraintSpace::WorldSpace;
            c->mPosition1 = c->mPosition2 = rp.mPosition;

            const JPH::Vec3 child_twist = root_q * seg_dir;
            JPH::Vec3 parent_twist = child_twist;
            JPH::Vec3 plane_ax = w_left;

            if (part == RagdollPart::LeftUpperLeg || part == RagdollPart::RightUpperLeg) {
                // HUMAN HIP: pre-tilt parent cone center 48 deg FORWARD (+w_fwd) around -w_left!
                // With NormalHalfCone = 50 deg -> allows only -2 deg backward extension to +98 deg forward flexion!
                // Geometrically eliminates backbend bridges: heavy pelvis drops straight onto the floor!
                const JPH::Quat hip_bias = JPH::Quat::sRotation(-w_left, math::radians(48.0f));
                parent_twist = (hip_bias * child_twist).Normalized();
                plane_ax = w_left;
                c->mNormalHalfConeAngle = math::radians(50.0f); // fore/aft flexion [-2..+98 deg]
                c->mPlaneHalfConeAngle  = math::radians(22.0f); // lateral abduction/adduction
                c->mTwistMinAngle = math::radians(-12.0f);      // tight thigh twist prevents leg roll!
                c->mTwistMaxAngle = math::radians(12.0f);
                c->mMaxFrictionTorque = 1.6f;
            } else if (part == RagdollPart::Spine || part == RagdollPart::Chest) {
                // HUMAN SPINE: pre-tilt cone 14 deg forward -> allows natural forward C-curl (32 deg/joint)
                // and blocks backward hyperextension at 4 deg (ZERO gymnastics bridge!)
                const JPH::Quat sp_bias = JPH::Quat::sRotation(w_left, math::radians(14.0f));
                parent_twist = (sp_bias * child_twist).Normalized();
                plane_ax = w_left;
                c->mNormalHalfConeAngle = math::radians(18.0f);
                c->mPlaneHalfConeAngle  = math::radians(14.0f);
                c->mTwistMinAngle = math::radians(-12.0f);
                c->mTwistMaxAngle = math::radians(12.0f);
                c->mMaxFrictionTorque = 1.8f;
            } else if (part == RagdollPart::Head) {
                const JPH::Quat hd_bias = JPH::Quat::sRotation(w_left, math::radians(10.0f));
                parent_twist = (hd_bias * child_twist).Normalized();
                plane_ax = w_left;
                c->mNormalHalfConeAngle = math::radians(28.0f);
                c->mPlaneHalfConeAngle  = math::radians(24.0f);
                c->mTwistMinAngle = math::radians(-32.0f);
                c->mTwistMaxAngle = math::radians(32.0f);
                c->mMaxFrictionTorque = 0.8f;
            } else if (part == RagdollPart::LeftUpperArm || part == RagdollPart::RightUpperArm) {
                // Shoulder cone biased slightly forward so arms fall naturally across/beside torso
                plane_ax = std::abs(child_twist.Dot(w_up)) < 0.9f ? child_twist.Cross(w_up).Normalized() : w_fwd;
                c->mNormalHalfConeAngle = math::radians(65.0f);
                c->mPlaneHalfConeAngle  = math::radians(60.0f);
                c->mTwistMinAngle = math::radians(-35.0f);
                c->mTwistMaxAngle = math::radians(35.0f);
                c->mMaxFrictionTorque = 0.9f;
            } else {
                // Hands / Wrists
                plane_ax = std::abs(child_twist.Dot(w_up)) < 0.9f ? child_twist.Cross(w_up).Normalized() : w_fwd;
                c->mNormalHalfConeAngle = math::radians(28.0f);
                c->mPlaneHalfConeAngle  = math::radians(18.0f);
                c->mTwistMinAngle = math::radians(-15.0f);
                c->mTwistMaxAngle = math::radians(15.0f);
                c->mMaxFrictionTorque = 0.4f;
            }

            // Ensure orthonormal plane axes for both parent and child frames
            JPH::Vec3 p_plane = plane_ax - parent_twist * plane_ax.Dot(parent_twist);
            JPH::Vec3 c_plane = plane_ax - child_twist  * plane_ax.Dot(child_twist);
            p_plane = p_plane.LengthSq() > 1e-5f ? p_plane.Normalized() : parent_twist.GetNormalizedPerpendicular();
            c_plane = c_plane.LengthSq() > 1e-5f ? c_plane.Normalized() : child_twist.GetNormalizedPerpendicular();

            c->mTwistAxis1 = parent_twist;
            c->mPlaneAxis1 = p_plane;
            c->mTwistAxis2 = child_twist;
            c->mPlaneAxis2 = c_plane;

            c->mSwingMotorSettings = JPH::MotorSettings(5.5f, 1.05f, 0.0f, m_torque);
            c->mTwistMotorSettings = JPH::MotorSettings(5.5f, 1.05f, 0.0f, m_torque * 0.6f);
            rp.mToParent = c;
        }
    }

    // 3. Disable parent-child + adjacent non-parent pinching pairs; KEEP LeftLeg <-> RightLeg collisions ENABLED!
    rs->DisableParentChildCollisions();
    if (rs->mParts[0].mCollisionGroup.GetGroupFilter() != nullptr) {
        auto* gft = const_cast<JPH::GroupFilterTable*>(
            static_cast<const JPH::GroupFilterTable*>(rs->mParts[0].mCollisionGroup.GetGroupFilter()));
        if (gft) {
            gft->DisableCollision(0, 2);  // Hips <-> Chest
            gft->DisableCollision(1, 10); // Spine <-> LeftUpperLeg
            gft->DisableCollision(1, 13); // Spine <-> RightUpperLeg
            gft->DisableCollision(1, 4);  // Spine <-> LeftUpperArm
            gft->DisableCollision(1, 7);  // Spine <-> RightUpperArm
            gft->DisableCollision(0, 11); // Hips <-> LeftLowerLeg
            gft->DisableCollision(0, 14); // Hips <-> RightLowerLeg
            gft->DisableCollision(2, 5);  // Chest <-> LeftLowerArm
            gft->DisableCollision(2, 8);  // Chest <-> RightLowerArm
        }
    }
    rs->Stabilize();
    rs->CalculateBodyIndexToConstraintIndex();
    rs->CalculateConstraintIndexToBodyIdxPair();

    static std::atomic<u32> s_group_counter{100u};
    const JPH::CollisionGroup::GroupID gid = s_group_counter.fetch_add(1u);
    JPH::Ragdoll* raw = rs->CreateRagdoll(gid, 0, phys);
    if (!raw) return nullptr;

    im.settings = rs;
    im.ragdoll = raw;
    im.ragdoll->AddToPhysicsSystem(JPH::EActivation::Activate);
    out->set_muscle_strength(desc.muscle_strength);
    return out;
}

void ActiveRagdoll::set_pose(const std::array<RagdollPartPose, kRagdollPartCount>& world_poses,
                             const Vec3& linear_vel) {
    if (!valid()) return;
    JPH::BodyInterface& bi = impl_->system->GetBodyInterface();
    const auto& ids = impl_->ragdoll->GetBodyIDs();
    const JPH::Vec3 jv = to_jph(linear_vel);

    // Build constraint-exact positions & hinge-aligned rotations in parent-before-child order
    // so frame 0 has ZERO joint separation and ZERO Baumgarte off-axis ankle/knee whip!
    std::array<JPH::RVec3, kRagdollPartCount> exact_p{};
    std::array<JPH::Quat, kRagdollPartCount> exact_q{};

    exact_q[0] = to_jph(world_poses[0].rotation);
    exact_p[0] = to_jph_r(world_poses[0].position + Vec3{0.0f, 0.04f, 0.0f});

    for (usize i = 1; i < kRagdollPartCount && i < ids.size(); ++i) {
        const RagdollPart part = static_cast<RagdollPart>(i);
        const usize pi = static_cast<usize>(ragdoll_part_parent(part));
        const JPH::Quat pq = exact_q[pi];
        JPH::Quat cq = to_jph(world_poses[i].rotation);

        if (is_hinge_part(part)) {
            // Project relative rotation strictly onto the 1-DOF hinge axis & clamp within ROM!
            const JPH::Quat rel = (pq.Conjugated() * cq).Normalized();
            JPH::Vec3 local_ax = JPH::Vec3::sAxisX(); // knees & ankles hinge around local +X (Left)
            f32 lo = 0.0f, hi = math::radians(130.0f);
            if (part == RagdollPart::LeftFoot || part == RagdollPart::RightFoot) {
                lo = math::radians(-15.0f);
                hi = math::radians(25.0f);
            } else if (part == RagdollPart::LeftLowerArm || part == RagdollPart::RightLowerArm) {
                local_ax = JPH::Vec3::sAxisY();
                lo = 0.0f;
                hi = math::radians(130.0f);
            }
            const JPH::Vec3 qv(rel.GetX(), rel.GetY(), rel.GetZ());
            const f32 sin_half = qv.Dot(local_ax);
            f32 ang = 2.0f * std::atan2(sin_half, rel.GetW());
            if (ang > math::kPi) ang -= 2.0f * math::kPi;
            if (ang < -math::kPi) ang += 2.0f * math::kPi;
            ang = std::clamp(ang, lo, hi);
            cq = (pq * JPH::Quat::sRotation(local_ax, ang)).Normalized();
        }

        exact_q[i] = cq;
        // rest_local_joint[i] is in character rest space; creation_root_q maps rest -> creation world,
        // so in body pi's local frame the joint vector is rest_local_joint[i] rotated by creation_root_q!
        const JPH::Vec3 joint_body_local = impl_->creation_root_q * to_jph(impl_->rest_local_joint[i]);
        const JPH::Quat delta_pi = pq * impl_->creation_root_q.Conjugated();
        exact_p[i] = exact_p[pi] + delta_pi * joint_body_local;
    }

    // Ensure lowest part clears ground at spawn (skip lift if already airborne from a jump!)
    f32 min_y = 1e9f;
    for (usize i = 0; i < kRagdollPartCount && i < ids.size(); ++i) {
        min_y = std::min(min_y, static_cast<f32>(exact_p[i].GetY()));
    }
    const bool airborne = (min_y > 0.12f) || (std::abs(linear_vel.y) > 0.6f);
    const f32 lift = (!airborne && min_y < 0.06f) ? (0.06f - min_y) : 0.0f;

    // Realistic momentum & weight transfer when running or jumping:
    // - Running: upper torso/head carries slightly more forward momentum than ground-dragging feet -> natural forward tumble
    // - Jumping/airborne: preserves full 3D ballistic arc + subtle launch pitch angular momentum
    const f32 horiz_spd = std::sqrt(linear_vel.x * linear_vel.x + linear_vel.z * linear_vel.z);
    JPH::Vec3 base_ang_vel = JPH::Vec3::sZero();
    if (horiz_spd > 1.2f) {
        const JPH::Vec3 h_vel(linear_vel.x, 0.0f, linear_vel.z);
        const f32 spin_scale = airborne ? 0.22f : 0.42f;
        base_ang_vel = JPH::Vec3::sAxisY().Cross(h_vel) * spin_scale;
        const f32 ang_len = base_ang_vel.Length();
        if (ang_len > 4.5f) base_ang_vel *= (4.5f / ang_len);
    }

    for (usize i = 0; i < kRagdollPartCount && i < ids.size(); ++i) {
        bi.SetPositionAndRotation(ids[i], exact_p[i] + JPH::RVec3(0.0f, lift, 0.0f), exact_q[i],
                                  JPH::EActivation::Activate);
        JPH::Vec3 part_v = jv;
        if (!airborne && horiz_spd > 1.2f) {
            const RagdollPart p = static_cast<RagdollPart>(i);
            f32 h_mul = 1.0f;
            if (p == RagdollPart::Chest || p == RagdollPart::Head ||
                p == RagdollPart::LeftUpperArm || p == RagdollPart::RightUpperArm) {
                h_mul = 1.12f; // heavy upper body carries forward momentum when tripping at speed
            } else if (p == RagdollPart::LeftLowerLeg || p == RagdollPart::RightLowerLeg ||
                       p == RagdollPart::LeftFoot || p == RagdollPart::RightFoot) {
                h_mul = 0.72f; // feet/shins lag slightly due to ground friction
            }
            part_v = JPH::Vec3(jv.GetX() * h_mul, jv.GetY(), jv.GetZ() * h_mul);
        }
        bi.SetLinearAndAngularVelocity(ids[i], part_v, base_ang_vel);
    }
}

void ActiveRagdoll::get_pose(std::array<RagdollPartPose, kRagdollPartCount>& out_world_poses) const {
    if (!valid()) return;
    const JPH::BodyInterface& bi = impl_->system->GetBodyInterface();
    const auto& ids = impl_->ragdoll->GetBodyIDs();
    for (usize i = 0; i < kRagdollPartCount && i < ids.size(); ++i) {
        JPH::RVec3 p;
        JPH::Quat q;
        bi.GetPositionAndRotation(ids[i], p, q);
        out_world_poses[i].position = from_jph_r(p);
        out_world_poses[i].rotation = from_jph(q);
    }
}

void ActiveRagdoll::set_muscle_strength(f32 strength) {
    muscle_strength_ = std::clamp(strength, 0.0f, 1.0f);
    if (!valid()) return;
    const size_t n_con = impl_->ragdoll->GetConstraintCount();
    const bool active = muscle_strength_ > 0.02f;
    const JPH::EMotorState mstate = active ? JPH::EMotorState::Position : JPH::EMotorState::Off;
    for (size_t i = 0; i < n_con; ++i) {
        JPH::TwoBodyConstraint* base = impl_->ragdoll->GetConstraint(static_cast<int>(i));
        if (!base) continue;
        const RagdollPart part = static_cast<RagdollPart>(i + 1);
        const f32 torque = max_motor_torque(part) * muscle_strength_;
        if (base->GetSubType() == JPH::EConstraintSubType::Hinge) {
            auto* hc = static_cast<JPH::HingeConstraint*>(base);
            hc->GetMotorSettings().SetTorqueLimit(torque);
            hc->SetMotorState(mstate);
        } else if (base->GetSubType() == JPH::EConstraintSubType::SwingTwist) {
            auto* st = static_cast<JPH::SwingTwistConstraint*>(base);
            st->GetSwingMotorSettings().SetTorqueLimit(torque);
            st->GetTwistMotorSettings().SetTorqueLimit(torque * 0.6f);
            st->SetSwingMotorState(mstate);
            st->SetTwistMotorState(mstate);
        }
    }
}

void ActiveRagdoll::drive_to_pose(const std::array<RagdollPartPose, kRagdollPartCount>& target_world_poses) {
    if (!valid() || muscle_strength_ <= 0.02f) return;
    const size_t n_con = impl_->ragdoll->GetConstraintCount();
    for (size_t i = 0; i < n_con; ++i) {
        JPH::TwoBodyConstraint* base = impl_->ragdoll->GetConstraint(static_cast<int>(i));
        if (!base) continue;
        const RagdollPart part = static_cast<RagdollPart>(i + 1);
        const int pi = ragdoll_part_parent(part);
        if (pi < 0) continue;

        const JPH::Quat pq = to_jph(target_world_poses[static_cast<usize>(pi)].rotation);
        const JPH::Quat cq = to_jph(target_world_poses[static_cast<usize>(part)].rotation);
        const JPH::Quat rel = (pq.Conjugated() * cq).Normalized();

        if (base->GetSubType() == JPH::EConstraintSubType::Hinge) {
            auto* hc = static_cast<JPH::HingeConstraint*>(base);
            JPH::Vec3 h_axis = JPH::Vec3::sAxisX();
            if (part == RagdollPart::LeftLowerArm || part == RagdollPart::RightLowerArm) {
                h_axis = JPH::Vec3::sAxisY();
            }
            const JPH::Vec3 qv(rel.GetX(), rel.GetY(), rel.GetZ());
            const f32 sin_half = qv.Dot(h_axis);
            f32 target_ang = 2.0f * std::atan2(sin_half, rel.GetW());
            if (target_ang > math::kPi) target_ang -= 2.0f * math::kPi;
            if (target_ang < -math::kPi) target_ang += 2.0f * math::kPi;
            hc->SetTargetAngle(target_ang);
        } else if (base->GetSubType() == JPH::EConstraintSubType::SwingTwist) {
            auto* st = static_cast<JPH::SwingTwistConstraint*>(base);
            st->SetTargetOrientationBS(rel);
        }
    }
}

void ActiveRagdoll::apply_euphoria_balance(f32 dt, f32 ground_y) {
    if (!valid() || muscle_strength_ <= 0.12f || dt <= 1e-5f) return;
    JPH::BodyInterface& bi = impl_->system->GetBodyInterface();
    const auto& ids = impl_->ragdoll->GetBodyIDs();
    if (ids.size() < kRagdollPartCount) return;

    const RagdollBalanceState bs = compute_balance();
    if (!bs.all_finite) return;

    const f32 s = muscle_strength_;
    const JPH::BodyID hips_id  = ids[static_cast<usize>(RagdollPart::Hips)];
    const JPH::BodyID chest_id = ids[static_cast<usize>(RagdollPart::Chest)];
    const JPH::BodyID lfoot_id = ids[static_cast<usize>(RagdollPart::LeftFoot)];
    const JPH::BodyID rfoot_id = ids[static_cast<usize>(RagdollPart::RightFoot)];

    // 1) Vestibular upright PD torque on Chest + Hips when still mostly upright (resists gentle shoves naturally)
    if (bs.upright_dot > 0.35f && bs.com.y > ground_y + 0.45f) {
        auto apply_upright_pd = [&](JPH::BodyID bid, f32 kp, f32 kd, f32 max_t) {
            const JPH::Quat q = bi.GetRotation(bid);
            const JPH::Vec3 cur_up = q * JPH::Vec3::sAxisY();
            JPH::Vec3 err_axis = cur_up.Cross(JPH::Vec3::sAxisY());
            const JPH::Vec3 ang_v = bi.GetAngularVelocity(bid);
            JPH::Vec3 torque = err_axis * (kp * s) - JPH::Vec3(ang_v.GetX(), ang_v.GetY() * 0.35f, ang_v.GetZ()) * (kd * s);
            const f32 tlen = torque.Length();
            if (tlen > max_t && tlen > 1e-4f) torque *= (max_t / tlen);
            bi.AddTorque(bid, torque);
        };
        apply_upright_pd(chest_id, 240.0f, 34.0f, 180.0f * s);
        apply_upright_pd(hips_id,  280.0f, 40.0f, 220.0f * s);

        // 2) Capture-Point Stepping Reflex: when COM drifts off support base, drive swing foot toward Capture Point!
        const Vec3 lf = from_jph_r(bi.GetCenterOfMassPosition(lfoot_id));
        const Vec3 rf = from_jph_r(bi.GetCenterOfMassPosition(rfoot_id));
        const Vec3 foot_mid = (lf + rf) * 0.5f;
        const Vec3 cp_err{bs.capture_point.x - foot_mid.x, 0.0f, bs.capture_point.z - foot_mid.z};
        const f32 cp_dist = std::sqrt(cp_err.x * cp_err.x + cp_err.z * cp_err.z);
        if (cp_dist > 0.14f && cp_dist < 1.2f) {
            // Pick whichever foot is slightly higher (less loaded) to step toward the capture point
            const JPH::BodyID swing_foot = (lf.y >= rf.y) ? lfoot_id : rfoot_id;
            const Vec3 sf_pos = (lf.y >= rf.y) ? lf : rf;
            Vec3 step_dir{bs.capture_point.x - sf_pos.x, 0.0f, bs.capture_point.z - sf_pos.z};
            const f32 sd_len = std::sqrt(step_dir.x * step_dir.x + step_dir.z * step_dir.z);
            if (sd_len > 0.05f) {
                step_dir = step_dir * (1.0f / sd_len);
                const f32 lift_f = (sf_pos.y < ground_y + 0.18f) ? 42.0f * s : 8.0f * s;
                const f32 push_f = std::min(cp_dist * 120.0f, 95.0f) * s;
                bi.AddForce(swing_foot, JPH::Vec3(step_dir.x * push_f, lift_f, step_dir.z * push_f));
            }
        }
    } else if (bs.com_vel.y < -0.55f && bs.com.y > ground_y + 0.25f) {
        // 3) Protective Fall-Brace Reflex: instinctively reach hands out in fall direction to cushion impact
        const JPH::BodyID lhand_id = ids[static_cast<usize>(RagdollPart::LeftHand)];
        const JPH::BodyID rhand_id = ids[static_cast<usize>(RagdollPart::RightHand)];
        const f32 brace = std::clamp(-bs.com_vel.y * 14.0f * s, 0.0f, 45.0f);
        const JPH::Vec3 brace_f(bs.com_vel.x * 6.0f * s, -brace * 0.55f, bs.com_vel.z * 6.0f * s);
        bi.AddForce(lhand_id, brace_f);
        bi.AddForce(rhand_id, brace_f);
    }
}

void ActiveRagdoll::apply_impulse(RagdollPart part, const Vec3& impulse_ns, const Vec3& world_point) {
    if (!valid()) return;
    const usize idx = static_cast<usize>(part);
    const auto& ids = impl_->ragdoll->GetBodyIDs();
    if (idx >= ids.size()) return;
    impl_->system->GetBodyInterface().AddImpulse(ids[idx], to_jph(impulse_ns), to_jph_r(world_point));
}

void ActiveRagdoll::apply_impulse_center(RagdollPart part, const Vec3& impulse_ns) {
    if (!valid()) return;
    const usize idx = static_cast<usize>(part);
    const auto& ids = impl_->ragdoll->GetBodyIDs();
    if (idx >= ids.size()) return;
    impl_->system->GetBodyInterface().AddImpulse(ids[idx], to_jph(impulse_ns));
}

RagdollGrabHit ActiveRagdoll::grab_ray(const Vec3& ray_origin, const Vec3& ray_dir, f32 max_dist) {
    RagdollGrabHit out{};
    if (!valid()) return out;
    const f32 len = std::sqrt(ray_dir.x * ray_dir.x + ray_dir.y * ray_dir.y + ray_dir.z * ray_dir.z);
    if (len < 1e-5f) return out;
    const Vec3 d = ray_dir * (1.0f / len);

    const auto& ids = impl_->ragdoll->GetBodyIDs();
    int part_idx = -1;
    JPH::RVec3 wp = JPH::RVec3::sZero();
    f32 hit_dist = 0.0f;

    const JPH::RRayCast ray{to_jph_r(ray_origin), to_jph(d * max_dist)};
    JPH::RayCastResult hit{};
    RagdollOnlyBodyFilter bf(ids);
    if (impl_->system->GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, bf)) {
        for (usize i = 0; i < ids.size(); ++i) {
            if (ids[i] == hit.mBodyID) {
                part_idx = static_cast<int>(i);
                break;
            }
        }
        wp = ray.GetPointOnRay(hit.mFraction);
        hit_dist = hit.mFraction * max_dist;
    } else {
        const JPH::BodyInterface& bi = impl_->system->GetBodyInterface();
        f32 best_perp = 0.22f;
        for (usize i = 0; i < ids.size(); ++i) {
            const Vec3 cp = from_jph_r(bi.GetCenterOfMassPosition(ids[i]));
            const Vec3 to_c = cp - ray_origin;
            const f32 t = math::dot(to_c, d);
            if (t < 0.0f || t > max_dist) continue;
            const Vec3 proj = ray_origin + d * t;
            const Vec3 diff = cp - proj;
            const f32 perp = std::sqrt(diff.x * diff.x + diff.y * diff.y + diff.z * diff.z);
            if (perp < best_perp) {
                best_perp = perp;
                part_idx = static_cast<int>(i);
                wp = to_jph_r(cp);
                hit_dist = t;
            }
        }
    }
    if (part_idx < 0) return out;

    JPH::RVec3 bp;
    JPH::Quat bq;
    impl_->system->GetBodyInterface().GetPositionAndRotation(ids[static_cast<usize>(part_idx)], bp, bq);
    const JPH::Vec3 local = bq.Conjugated() * JPH::Vec3(wp - bp);

    grabbed_part_ = part_idx;
    grab_local_anchor_ = from_jph(local);
    out.hit = true;
    out.part = static_cast<RagdollPart>(part_idx);
    out.world_point = from_jph_r(wp);
    out.distance = hit_dist;
    return out;
}

Vec3 ActiveRagdoll::grabbed_world_point() const {
    if (!valid() || grabbed_part_ < 0) return {0.0f, 0.0f, 0.0f};
    const auto& ids = impl_->ragdoll->GetBodyIDs();
    if (static_cast<usize>(grabbed_part_) >= ids.size()) return {0.0f, 0.0f, 0.0f};
    JPH::RVec3 bp;
    JPH::Quat bq;
    impl_->system->GetBodyInterface().GetPositionAndRotation(ids[static_cast<usize>(grabbed_part_)], bp, bq);
    return from_jph_r(bp + bq * to_jph(grab_local_anchor_));
}

void ActiveRagdoll::update_grab(const Vec3& world_target, f32 stiffness, f32 damping, f32 max_force) {
    if (!valid() || grabbed_part_ < 0) return;
    const auto& ids = impl_->ragdoll->GetBodyIDs();
    const usize idx = static_cast<usize>(grabbed_part_);
    if (idx >= ids.size()) return;

    JPH::BodyInterface& bi = impl_->system->GetBodyInterface();
    JPH::RVec3 bp;
    JPH::Quat bq;
    bi.GetPositionAndRotation(ids[idx], bp, bq);
    const JPH::RVec3 anchor_w = bp + bq * to_jph(grab_local_anchor_);
    const JPH::Vec3 vel_pt = bi.GetPointVelocity(ids[idx], anchor_w);

    // Wall-safe grab target: raycast from the grabbed limb toward world_target against world geometry
    // (ignoring ragdoll self-bodies) so dragging into a wall slides smoothly along the surface instead of
    // slamming limbs through the wall and trapping the ragdoll inside!
    JPH::RVec3 safe_target = to_jph_r(world_target);
    const JPH::Vec3 pull_vec = JPH::Vec3(safe_target - anchor_w);
    const f32 pull_len = pull_vec.Length();
    if (pull_len > 0.02f) {
        const JPH::RRayCast ray{anchor_w, pull_vec};
        JPH::RayCastResult hit{};
        IgnoreRagdollBodyFilter world_only(ids);
        if (impl_->system->GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, world_only) && hit.mFraction < 1.0f) {
            const JPH::RVec3 hit_p = ray.GetPointOnRay(hit.mFraction);
            JPH::Vec3 surf_n = -pull_vec.Normalized();
            {
                JPH::BodyLockRead lock(impl_->system->GetBodyLockInterface(), hit.mBodyID);
                if (lock.Succeeded()) {
                    const JPH::Vec3 wn = lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, hit_p);
                    if (wn.LengthSq() > 1e-4f) surf_n = wn.Normalized();
                }
            }
            if (surf_n.Dot(pull_vec) > 0.0f) surf_n = -surf_n; // always push back toward the limb's side of the wall
            safe_target = hit_p + JPH::RVec3(surf_n * 0.16f);
        }
    }

    const f32 m = std::max(impl_->part_masses[idx], 1.0f);
    const f32 k = std::clamp(stiffness, 200.0f, 1600.0f);
    // Smooth mass-scaled damping capped at 140 N*s/m: zero oscillation on light limbs, brisk lift on heavy torso
    const f32 d = std::min(std::max(damping, 0.9f * std::sqrt(k * m)), 140.0f);

    // Mass-proportional force cap: effortlessly lifts heavy torso/hips while preventing 3200N from
    // rocketing a 0.4kg hand/forearm straight through thin walls or tearing joint constraints!
    const f32 safe_max_force = std::min(max_force, std::max(420.0f, m * 95.0f));
    JPH::Vec3 force = JPH::Vec3(safe_target - anchor_w) * k - vel_pt * d;
    const f32 flen = force.Length();
    if (flen > safe_max_force && flen > 1e-4f) {
        force *= (safe_max_force / flen);
    }
    bi.ActivateBody(ids[idx]);
    bi.AddForce(ids[idx], force, anchor_w);
}

void ActiveRagdoll::release_grab() {
    grabbed_part_ = -1;
}

RagdollBalanceState ActiveRagdoll::compute_balance() const {
    RagdollBalanceState out{};
    if (!valid()) return out;
    const JPH::BodyInterface& bi = impl_->system->GetBodyInterface();
    const auto& ids = impl_->ragdoll->GetBodyIDs();

    Vec3 sum_p{0.0f, 0.0f, 0.0f};
    Vec3 sum_v{0.0f, 0.0f, 0.0f};
    f32 sum_m = 0.0f;
    f32 max_spd = 0.0f;
    f32 min_y = std::numeric_limits<f32>::max();
    bool finite = true;

    for (usize i = 0; i < kRagdollPartCount && i < ids.size(); ++i) {
        const Vec3 p = from_jph_r(bi.GetCenterOfMassPosition(ids[i]));
        const Vec3 v = from_jph(bi.GetLinearVelocity(ids[i]));
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
            !std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) {
            finite = false;
            continue;
        }
        const f32 m = impl_->part_masses[i];
        sum_p += p * m;
        sum_v += v * m;
        sum_m += m;
        const f32 spd = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        max_spd = std::max(max_spd, spd);
        min_y = std::min(min_y, p.y);
    }

    if (sum_m > 1e-4f) {
        out.com = sum_p * (1.0f / sum_m);
        out.com_vel = sum_v * (1.0f / sum_m);
    }
    const f32 h = std::max(out.com.y, 0.20f);
    const f32 inv_omega = std::sqrt(h / 9.81f);
    out.capture_point = {out.com.x + out.com_vel.x * inv_omega, 0.0f, out.com.z + out.com_vel.z * inv_omega};

    if (ids.size() > static_cast<usize>(RagdollPart::Chest)) {
        const JPH::Quat cq = bi.GetRotation(ids[static_cast<usize>(RagdollPart::Chest)]);
        const JPH::Vec3 up = cq * JPH::Vec3::sAxisY();
        out.upright_dot = up.GetY();
    }
    out.max_part_speed = max_spd;
    out.min_part_y = min_y == std::numeric_limits<f32>::max() ? 0.0f : min_y;
    out.all_finite = finite;
    return out;
}

f32 ActiveRagdoll::max_joint_separation_m() const {
    if (!valid()) return 0.0f;
    const JPH::BodyInterface& bi = impl_->system->GetBodyInterface();
    const auto& ids = impl_->ragdoll->GetBodyIDs();
    f32 max_err = 0.0f;
    for (usize i = 1; i < kRagdollPartCount && i < ids.size(); ++i) {
        const int pi = ragdoll_part_parent(static_cast<RagdollPart>(i));
        if (pi < 0) continue;
        JPH::RVec3 pp, cp;
        JPH::Quat pq, cq;
        bi.GetPositionAndRotation(ids[static_cast<usize>(pi)], pp, pq);
        bi.GetPositionAndRotation(ids[i], cp, cq);
        const JPH::RVec3 expected_c = pp + pq * to_jph(impl_->rest_local_joint[i]);
        const f32 err = JPH::Vec3(cp - expected_c).Length();
        max_err = std::max(max_err, err);
    }
    return max_err;
}

} // namespace nova::physics
