#pragma once

// ============================================================================
// NOVA Gameplay Engine — Unified TPS & FPS Character Controller + Spring-Arm Camera
// Features:
//   - Crisp AAA Movement (Ground/Air Accel, Coyote Time, Jump Buffer, Double Jump)
//   - Crouch + Headroom Uncrouch Check + Tactical Sprint Slide + Stamina
//   - Step-Up over curbs/plinths + Smooth OBB Capsule Sliding Collision
//   - Silky FPS <-> TPS Live Morph (V key), Shoulder Swap (Q key), Peek Lean
//   - Spring-Arm Camera Collision Sweep (never clips into walls or floor!)
//   - Trauma Camera Shake, Sprint/Slide FOV Kick, Head Bob & Surface Footsteps
// ============================================================================

#include "nova/gameplay/pawn_types.hpp"

#include <vector>

namespace nova::gameplay {

class PawnController {
public:
    PawnController() = default;

    // Resets pawn to a spawn position & yaw with clean velocity, full vitals, and settled camera.
    void spawn(const Vec3& feet_position, f32 yaw_rad, const PawnMovementConfig& move_cfg,
               const PawnCameraConfig& cam_cfg, PawnRuntimeState& state) const;

    // Steps physics, stance, stamina, collisions, spring-arm camera, and audio cue generation.
    void tick(f32 dt, const PawnInputState& input, const PawnMovementConfig& move_cfg,
              PawnCameraConfig& cam_cfg, const PawnWorldQuery& world, PawnRuntimeState& state,
              std::vector<PawnAudioEvent>& out_audio) const;

    // Immediate helper actions (also invoked by PawnBlueprintGraph VM!)
    static void toggle_camera_perspective(PawnCameraConfig& cam_cfg, PawnRuntimeState& state,
                                          std::vector<PawnAudioEvent>& out_audio);
    static void set_camera_perspective(CameraPerspective p, PawnCameraConfig& cam_cfg, PawnRuntimeState& state);
    static void swap_shoulder(PawnCameraConfig& cam_cfg, PawnRuntimeState& state);
    static void add_impulse(const Vec3& impulse, PawnRuntimeState& state);
    static void add_camera_shake(f32 trauma_amount, PawnRuntimeState& state);

    // Analytic Ray-vs-OBB intersection used by TPS spring-arm wall sweep & gameplay line traces!
    [[nodiscard]] static bool ray_vs_obb(const Vec3& origin, const Vec3& dir, f32 max_dist,
                                         const WorldBoxCollider& box, f32& out_t, Vec3& out_normal) noexcept;

    // Capsule-vs-OBB horizontal + step-up resolution helper.
    static bool resolve_capsule_obb(Vec3& feet, f32 radius, f32 height, f32 step_up,
                                    const WorldBoxCollider& box, f32& out_stepped_y) noexcept;

private:
    static f32 approach(f32 cur, f32 target, f32 rate, f32 dt) noexcept;
    static f32 shortest_angle_diff(f32 from, f32 to) noexcept;
    static f32 hash_noise(f32 t, f32 seed) noexcept;

    void solve_camera(f32 dt, const PawnInputState& input, const PawnCameraConfig& cam_cfg,
                      const PawnWorldQuery& world, const std::vector<WorldBoxCollider>& colliders,
                      PawnRuntimeState& state) const;
};

} // namespace nova::gameplay
