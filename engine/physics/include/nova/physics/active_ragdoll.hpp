#pragma once

// NOVA Active Ragdoll & Physical Animation System (backed by Jolt Physics 5.2 JPH::Ragdoll).
//
// Features:
//  - 16-part anatomical humanoid skeleton with Winter anthropometric mass distribution (~75 kg)
//  - Soft humanoid "flesh" contact properties (zero bounce restitution, realistic friction, CCD)
//  - Anatomical Range-of-Motion (ROM) Swing-Twist constraints with Jolt Stabilize() & parent-child filtering
//  - Built-in PD Angular Motors (muscle_strength 0 = limp ragdoll, 0.35 = Euphoria active tumble, 1.0 = physical anim)
//  - Balance telemetry: mass-weighted COM, COM velocity, Capture Point, uprightness & settle detection
//  - Interactive PD Spring Grabber (raycast pick, lift & drag over obstacles, release to slump)

#include "nova/physics/collision_shapes.hpp"

#include <array>
#include <memory>

namespace nova::physics {

enum class RagdollPart : u8 {
    Hips = 0,
    Spine = 1,
    Chest = 2,
    Head = 3,
    LeftUpperArm = 4,
    LeftLowerArm = 5,
    LeftHand = 6,
    RightUpperArm = 7,
    RightLowerArm = 8,
    RightHand = 9,
    LeftUpperLeg = 10,
    LeftLowerLeg = 11,
    LeftFoot = 12,
    RightUpperLeg = 13,
    RightLowerLeg = 14,
    RightFoot = 15,
    Count = 16
};

inline constexpr usize kRagdollPartCount = static_cast<usize>(RagdollPart::Count);

[[nodiscard]] constexpr int ragdoll_part_parent(RagdollPart p) noexcept {
    switch (p) {
        case RagdollPart::Hips:          return -1;
        case RagdollPart::Spine:         return 0;
        case RagdollPart::Chest:         return 1;
        case RagdollPart::Head:          return 2;
        case RagdollPart::LeftUpperArm:  return 2;
        case RagdollPart::LeftLowerArm:  return 4;
        case RagdollPart::LeftHand:      return 5;
        case RagdollPart::RightUpperArm: return 2;
        case RagdollPart::RightLowerArm: return 7;
        case RagdollPart::RightHand:     return 8;
        case RagdollPart::LeftUpperLeg:  return 0;
        case RagdollPart::LeftLowerLeg:  return 10;
        case RagdollPart::LeftFoot:      return 11;
        case RagdollPart::RightUpperLeg: return 0;
        case RagdollPart::RightLowerLeg: return 13;
        case RagdollPart::RightFoot:     return 14;
        default:                         return -1;
    }
}

struct RagdollPartPose {
    Vec3 position{0.0f, 0.0f, 0.0f};
    Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
};

struct RagdollCreateDesc {
    Vec3 root_feet_pos{0.0f, 0.0f, 0.0f};
    Quat root_rotation{0.0f, 0.0f, 0.0f, 1.0f};
    f32 total_mass_kg = 75.0f;
    f32 height_m = 1.78f;
    f32 muscle_strength = 0.0f;   // 0 = limp ragdoll, 0.35 = Euphoria, 1.0 = full physical animation
    bool has_custom_rest = false; // if true, uses rest_part_pos/rot (in world or character space with root at feet)
    std::array<Vec3, kRagdollPartCount> rest_part_pos{};
    std::array<Quat, kRagdollPartCount> rest_part_rot{};
};

struct RagdollBalanceState {
    Vec3 com{0.0f, 0.0f, 0.0f};
    Vec3 com_vel{0.0f, 0.0f, 0.0f};
    Vec3 capture_point{0.0f, 0.0f, 0.0f}; // COM_xz + COM_vel_xz * sqrt(COM_y / g)
    f32 upright_dot = 1.0f;               // dot(chest_up, world_up)
    f32 max_part_speed = 0.0f;
    f32 min_part_y = 0.0f;
    bool all_finite = true;
};

struct RagdollGrabHit {
    bool hit = false;
    RagdollPart part = RagdollPart::Chest;
    Vec3 world_point{0.0f, 0.0f, 0.0f};
    f32 distance = 0.0f;
};

class ActiveRagdoll {
public:
    ActiveRagdoll();
    ~ActiveRagdoll();
    ActiveRagdoll(const ActiveRagdoll&) = delete;
    ActiveRagdoll& operator=(const ActiveRagdoll&) = delete;

    [[nodiscard]] bool valid() const noexcept;

    // Teleport / initialize all 16 parts to a live animated pose + inherit player velocity (zero pop!)
    void set_pose(const std::array<RagdollPartPose, kRagdollPartCount>& world_poses,
                  const Vec3& linear_vel = {0.0f, 0.0f, 0.0f});

    // Read live simulated world transforms for all 16 parts (drives CharacterAnimator skinning!)
    void get_pose(std::array<RagdollPartPose, kRagdollPartCount>& out_world_poses) const;

    // Set PD motor muscle strength: 0.0 = limp ragdoll, 0.35 = active tumble, 1.0 = full physical animation
    void set_muscle_strength(f32 strength);
    [[nodiscard]] f32 muscle_strength() const noexcept { return muscle_strength_; }

    // Drive PD angular motors toward an animated target pose (call before physics step when muscle_strength > 0)
    void drive_to_pose(const std::array<RagdollPartPose, kRagdollPartCount>& target_world_poses);

    // Euphoria-style vestibular upright torque + capture-point foot-stepping & fall-brace reflexes
    void apply_euphoria_balance(f32 dt, f32 ground_y = 0.0f);

    // Apply a directional bullet / explosion impulse to a specific body part
    void apply_impulse(RagdollPart part, const Vec3& impulse_ns, const Vec3& world_point);
    void apply_impulse_center(RagdollPart part, const Vec3& impulse_ns);

    // Interactive Mouse Spring Grabber (pick a bone with a ray, lift/drag with damped PD spring, release)
    [[nodiscard]] RagdollGrabHit grab_ray(const Vec3& ray_origin, const Vec3& ray_dir, f32 max_dist = 15.0f);
    void update_grab(const Vec3& world_target, f32 stiffness = 1200.0f, f32 damping = 110.0f, f32 max_force = 2600.0f);
    void release_grab();
    [[nodiscard]] bool is_grabbed() const noexcept { return grabbed_part_ >= 0; }
    [[nodiscard]] RagdollPart grabbed_part() const noexcept {
        return grabbed_part_ >= 0 ? static_cast<RagdollPart>(grabbed_part_) : RagdollPart::Chest;
    }
    [[nodiscard]] Vec3 grabbed_world_point() const;

    // Compute mass-weighted COM, COM velocity, Capture Point & settle telemetry
    [[nodiscard]] RagdollBalanceState compute_balance() const;

    // Maximum joint-angle violation above ROM limits (radians, for automated CI/E2E verification)
    [[nodiscard]] f32 max_joint_separation_m() const;

    // Internal factory helper used by RigidBodyWorld::create_active_ragdoll
    struct Impl;
    static std::unique_ptr<ActiveRagdoll> create_internal(void* jolt_physics_system, u16 moving_layer,
                                                          const RagdollCreateDesc& desc);

private:
    std::unique_ptr<Impl> impl_;
    f32 muscle_strength_ = 0.0f;
    int grabbed_part_ = -1;
    Vec3 grab_local_anchor_{0.0f, 0.0f, 0.0f};
};

} // namespace nova::physics
