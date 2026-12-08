#pragma once

// ============================================================================
// NOVA Gameplay Engine — Unified TPS / FPS Character Pawn Data Types
// Covers:
//   - Perspective modes (FPS, TPS Over-Right, TPS Over-Left, Orbit, TopDown)
//   - Locomotion stances (Standing, Crouching, Sliding, Airborne, Prone, Vaulting)
//   - 24 Standard Animation Slots + External .glb Retargeting Metadata
//   - Spring-Arm Camera, Trauma Shake, FOV Kick, Shoulder Swap, Head Bob
//   - Surface-Aware Footstep & Action Audio Cue Events
//   - Live Bone Attachment Sockets & World Collision Queries
// ============================================================================

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace nova::gameplay {

using math::Mat4;
using math::Quat;
using math::Vec2;
using math::Vec3;
using math::Vec4;

// ---- Camera Perspective Modes ----
enum class CameraPerspective : u8 {
    FirstPerson = 0,
    ThirdPersonRight = 1,
    ThirdPersonLeft = 2,
    ThirdPersonCenter = 3,
    OrbitFree = 4,
    TopDown = 5,
    Count
};

[[nodiscard]] constexpr const char* to_string(CameraPerspective p) noexcept {
    switch (p) {
    case CameraPerspective::FirstPerson:       return "FPS (1st Person)";
    case CameraPerspective::ThirdPersonRight:  return "TPS Over-Right";
    case CameraPerspective::ThirdPersonLeft:   return "TPS Over-Left";
    case CameraPerspective::ThirdPersonCenter: return "TPS Centered";
    case CameraPerspective::OrbitFree:         return "Free Orbit";
    case CameraPerspective::TopDown:           return "Top-Down";
    default:                                   return "FPS";
    }
}

[[nodiscard]] constexpr bool is_third_person(CameraPerspective p) noexcept {
    return p != CameraPerspective::FirstPerson;
}

// ---- Character Stance & Movement State ----
enum class LocomotionStance : u8 {
    Standing = 0,
    Crouching = 1,
    Sliding = 2,
    Airborne = 3,
    Prone = 4,
    Vaulting = 5,
    Count
};

[[nodiscard]] constexpr const char* to_string(LocomotionStance s) noexcept {
    switch (s) {
    case LocomotionStance::Standing:  return "Standing";
    case LocomotionStance::Crouching: return "Crouching";
    case LocomotionStance::Sliding:   return "Sliding";
    case LocomotionStance::Airborne:  return "Airborne";
    case LocomotionStance::Prone:     return "Prone";
    case LocomotionStance::Vaulting:  return "Vaulting";
    default:                          return "Standing";
    }
}

// ---- TPS Character Rotation Policy ----
enum class RotationPolicy : u8 {
    OrientToMovement = 0, // Adventure TPS: character faces movement direction when exploring, camera when aiming
    StrafeToCamera   = 1, // Tactical TPS/FPS: character always faces camera yaw with 8-way strafe
    Count
};

[[nodiscard]] constexpr const char* to_string(RotationPolicy r) noexcept {
    switch (r) {
    case RotationPolicy::OrientToMovement: return "Orient to Movement";
    case RotationPolicy::StrafeToCamera:   return "Strafe Lock (Combat)";
    default:                               return "Orient to Movement";
    }
}

// ---- 24 Standard Character Animation Slots ----
enum class AnimSlot : u8 {
    Idle = 0,
    Walk = 1,
    WalkBack = 2,
    StrafeLeft = 3,
    StrafeRight = 4,
    Run = 5,
    Sprint = 6,
    JumpStart = 7,
    JumpLoop = 8,
    Fall = 9,
    Land = 10,
    CrouchIdle = 11,
    CrouchWalk = 12,
    Slide = 13,
    AimIdle = 14,
    AimWalk = 15,
    Shoot = 16,
    Reload = 17,
    Melee = 18,
    Interact = 19,
    Custom0 = 20,
    Custom1 = 21,
    Custom2 = 22,
    Custom3 = 23,
    // TPS locomotion pack (appended: slot ids are saved in .nova.pawn.json)
    RunLeft = 24,
    RunRight = 25,
    TurnLeft90 = 26,     // turn-in-place clips rotate the body themselves (root yaw baked in the clip)
    TurnRight90 = 27,
    TurnLeft180 = 28,
    TurnRight180 = 29,
    RunBack = 30,        // backwards run (armed packs); falls back to Walk Back
    Count
};

inline constexpr usize kAnimSlotCount = static_cast<usize>(AnimSlot::Count);

[[nodiscard]] constexpr const char* to_string(AnimSlot slot) noexcept {
    switch (slot) {
    case AnimSlot::Idle:        return "Idle";
    case AnimSlot::Walk:        return "Walk";
    case AnimSlot::WalkBack:    return "Walk Back";
    case AnimSlot::StrafeLeft:  return "Strafe Left";
    case AnimSlot::StrafeRight: return "Strafe Right";
    case AnimSlot::Run:         return "Run";
    case AnimSlot::Sprint:      return "Sprint";
    case AnimSlot::JumpStart:   return "Jump Start";
    case AnimSlot::JumpLoop:    return "Jump Loop";
    case AnimSlot::Fall:        return "Fall";
    case AnimSlot::Land:        return "Land";
    case AnimSlot::CrouchIdle:  return "Crouch Idle";
    case AnimSlot::CrouchWalk:  return "Crouch Walk";
    case AnimSlot::Slide:       return "Slide";
    case AnimSlot::AimIdle:     return "Aim Idle";
    case AnimSlot::AimWalk:     return "Aim Walk";
    case AnimSlot::Shoot:       return "Shoot";
    case AnimSlot::Reload:      return "Reload";
    case AnimSlot::Melee:       return "Melee";
    case AnimSlot::Interact:    return "Interact";
    case AnimSlot::Custom0:     return "Custom 0";
    case AnimSlot::Custom1:     return "Custom 1";
    case AnimSlot::Custom2:     return "Custom 2";
    case AnimSlot::Custom3:     return "Custom 3";
    case AnimSlot::RunLeft:     return "Run Left";
    case AnimSlot::RunRight:    return "Run Right";
    case AnimSlot::TurnLeft90:  return "Turn Left 90";
    case AnimSlot::TurnRight90: return "Turn Right 90";
    case AnimSlot::TurnLeft180: return "Turn Left 180";
    case AnimSlot::TurnRight180:return "Turn Right 180";
    case AnimSlot::RunBack:     return "Run Back";
    default:                    return "Idle";
    }
}

// Slot by name, ignoring case, spaces, '_' and '-': "Melee", "custom_1", "Jump Start", "reload" ...
// Used by actor rules (PlayClip <slot>). False when no slot has that name.
[[nodiscard]] constexpr bool anim_slot_from_name(std::string_view name, AnimSlot& out) noexcept {
    const auto norm_eq = [](std::string_view a, std::string_view b) {
        usize i = 0, j = 0;
        const auto skip = [](std::string_view s, usize& k) {
            while (k < s.size() && (s[k] == ' ' || s[k] == '_' || s[k] == '-')) ++k;
        };
        const auto low = [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; };
        for (;;) {
            skip(a, i);
            skip(b, j);
            if (i == a.size() || j == b.size()) return i == a.size() && j == b.size();
            if (low(a[i]) != low(b[j])) return false;
            ++i;
            ++j;
        }
    };
    if (name.empty()) return false;
    for (usize s = 0; s < kAnimSlotCount; ++s) {
        if (norm_eq(name, to_string(static_cast<AnimSlot>(s)))) {
            out = static_cast<AnimSlot>(s);
            return true;
        }
    }
    return false;
}

[[nodiscard]] constexpr bool anim_slot_loops_by_default(AnimSlot slot) noexcept {
    switch (slot) {
    case AnimSlot::JumpStart:
    case AnimSlot::Land:
    case AnimSlot::Shoot:
    case AnimSlot::Reload:
    case AnimSlot::Melee:
    case AnimSlot::Interact:
    case AnimSlot::TurnLeft90:
    case AnimSlot::TurnRight90:
    case AnimSlot::TurnLeft180:
    case AnimSlot::TurnRight180:
        return false;
    default:
        return true;
    }
}

// ---- Surface Types for Surface-Aware Footstep Audio ----
enum class SurfaceMaterialType : u8 {
    Concrete = 0,
    Dirt = 1,
    Grass = 2,
    Wood = 3,
    Metal = 4,
    Water = 5,
    Sand = 6,
    Glass = 7,
    Count
};

[[nodiscard]] constexpr const char* to_string(SurfaceMaterialType s) noexcept {
    switch (s) {
    case SurfaceMaterialType::Concrete: return "Concrete";
    case SurfaceMaterialType::Dirt:     return "Dirt";
    case SurfaceMaterialType::Grass:    return "Grass";
    case SurfaceMaterialType::Wood:     return "Wood";
    case SurfaceMaterialType::Metal:    return "Metal";
    case SurfaceMaterialType::Water:    return "Water";
    case SurfaceMaterialType::Sand:     return "Sand";
    case SurfaceMaterialType::Glass:    return "Glass";
    default:                            return "Concrete";
    }
}

// ---- Audio Cue Types ----
enum class PawnAudioCue : u8 {
    FootstepLeft = 0,
    FootstepRight = 1,
    Jump = 2,
    LandSoft = 3,
    LandHard = 4,
    CrouchDown = 5,
    StandUp = 6,
    Slide = 7,
    Fire = 8,
    Reload = 9,
    Melee = 10,
    Interact = 11,
    CameraSwitch = 12,
    Hurt = 13,
    Custom0 = 14,
    Custom1 = 15,
    Count
};

inline constexpr usize kPawnAudioCueCount = static_cast<usize>(PawnAudioCue::Count);

[[nodiscard]] constexpr const char* to_string(PawnAudioCue c) noexcept {
    switch (c) {
    case PawnAudioCue::FootstepLeft:  return "Footstep (L)";
    case PawnAudioCue::FootstepRight: return "Footstep (R)";
    case PawnAudioCue::Jump:          return "Jump";
    case PawnAudioCue::LandSoft:      return "Land (Soft)";
    case PawnAudioCue::LandHard:      return "Land (Hard)";
    case PawnAudioCue::CrouchDown:    return "Crouch Down";
    case PawnAudioCue::StandUp:       return "Stand Up";
    case PawnAudioCue::Slide:         return "Tactical Slide";
    case PawnAudioCue::Fire:          return "Weapon Fire";
    case PawnAudioCue::Reload:        return "Weapon Reload";
    case PawnAudioCue::Melee:         return "Melee Swing";
    case PawnAudioCue::Interact:      return "Interact";
    case PawnAudioCue::CameraSwitch:  return "Camera Toggle";
    case PawnAudioCue::Hurt:          return "Hurt / Impact";
    case PawnAudioCue::Custom0:       return "Custom SFX 0";
    case PawnAudioCue::Custom1:       return "Custom SFX 1";
    default:                          return "Footstep";
    }
}

// ---- Live Audio Event Emitted by PawnController / Blueprint / AnimNotifies ----
struct PawnAudioEvent {
    PawnAudioCue cue = PawnAudioCue::FootstepLeft;
    SurfaceMaterialType surface = SurfaceMaterialType::Concrete;
    Vec3 position{0.0f, 0.0f, 0.0f};
    f32 volume = 1.0f;
    f32 pitch = 1.0f;
    std::string custom_wav_path; // optional override path relative to assets/
};

// ---- Gameplay Log / Action Events Emitted to Host App ----
struct PawnActionEvent {
    enum class Kind : u8 {
        DebugLog = 0,
        SpawnMuzzleFlash = 1,
        FireProjectile = 2,
        ToggleFlashlight = 3,
        InteractRay = 4,
        Respawn = 5,
        UiShowPanel = 6,   // message = HUD panel name
        UiHidePanel = 7,   // message = HUD panel name
        UiNotify = 8,      // message = "Title | Subtitle | channel", scalar = duration_s
        UiSetImage = 9,    // message = "slot_id=path/to/icon.png"
        UiWorldMarker = 10,// origin = world pos, message = "template | Title", scalar = progress01, direction.x = clamp
        TriggerExplosion = 11, // origin = world pos, scalar = tnt_kg, direction.x = radius, direction.y = preset (-1..7)
        SendSignal = 12,       // message = signal name, scalar = value, origin = player feet (host broadcasts to actors)
    };
    Kind kind = Kind::DebugLog;
    Vec3 origin{0.0f, 0.0f, 0.0f};
    Vec3 direction{0.0f, 0.0f, -1.0f};
    f32 scalar = 0.0f;
    std::string message;
};

// ---- Per-Frame Player Input State ----
struct PawnInputState {
    Vec2 move_axis{0.0f, 0.0f};     // x = right (-1..+1), y = forward (-1..+1)
    Vec2 look_delta{0.0f, 0.0f};    // raw mouse / stick delta in pixels or normalized units
    f32 zoom_delta = 0.0f;          // scroll wheel for TPS arm zoom
    bool jump_pressed = false;
    bool jump_held = false;
    bool walk_held = false;         // Alt key: slow normal walk (walk_speed + Walk clip)
    bool sprint_held = false;
    bool crouch_pressed = false;
    bool crouch_held = false;
    bool aim_held = false;
    bool fire_pressed = false;
    bool fire_held = false;
    bool reload_pressed = false;
    bool melee_pressed = false;
    bool interact_pressed = false;
    bool camera_toggle_pressed = false; // V key: FPS <-> TPS
    bool shoulder_swap_pressed = false; // Q key: Right <-> Left shoulder
    bool holster_pressed = false;       // 1 key: draw / holster the weapon (armed locomotion set)
    bool lean_left_held = false;
    bool lean_right_held = false;
    bool custom_action[4] = {false, false, false, false};
};

// ---- Movement & Physics Tuning ----
struct PawnMovementConfig {
    f32 walk_speed = 3.6f;
    f32 run_speed = 5.4f;
    f32 sprint_speed = 7.4f;
    f32 crouch_speed = 2.1f;
    // Per-direction speeds matching the strafe / backwards clips (0 = 92% / 86% of the forward speed). Set from
    // the clips' capture speeds by PawnSystem, so every direction moves exactly as fast as its clip steps.
    f32 walk_strafe_speed = 0.0f;
    f32 run_strafe_speed = 0.0f;
    f32 walk_back_speed = 0.0f;
    f32 run_back_speed = 0.0f;
    f32 aim_speed_multiplier = 0.58f;
    f32 slide_speed = 9.2f;
    f32 slide_duration = 0.68f;
    f32 slide_cooldown = 0.90f;

    f32 ground_accel = 16.0f;
    f32 ground_decel = 18.0f;
    f32 air_accel = 4.2f;
    f32 air_control = 0.35f;

    f32 gravity = 14.2f;
    f32 gravity_scale = 1.0f;
    f32 jump_height = 1.15f;        // v0 = sqrt(2 * g * jump_height)
    f32 coyote_time = 0.13f;        // seconds after stepping off ledge where jump still triggers
    f32 jump_buffer_time = 0.13f;   // seconds before landing where Space is buffered
    i32 max_air_jumps = 0;          // 0 = classic single jump, 1 = double jump!

    f32 capsule_radius = 0.34f;
    f32 stand_height = 1.78f;
    f32 crouch_height = 1.12f;
    f32 step_up_height = 0.40f;
    f32 max_slope_deg = 48.0f;
    f32 world_bound_radius = 240.0f;

    RotationPolicy tps_rotation = RotationPolicy::OrientToMovement;
    f32 turn_rate_deg = 540.0f;     // degrees/sec smooth yaw interpolation in TPS
    // TPS turn-in-place: standing still, the feet stay planted while the camera orbits; once the camera is
    // more than `turn_in_place_threshold_deg` away, a Turn 90 / 180 clip turns the body (needs Turn clips bound).
    bool tps_turn_in_place = false;
    f32 turn_in_place_threshold_deg = 70.0f;

    // Stamina
    bool enable_stamina = true;
    f32 stamina_max = 100.0f;
    f32 sprint_stamina_drain = 18.0f;
    f32 slide_stamina_cost = 22.0f;
    f32 jump_stamina_cost = 10.0f;
    f32 stamina_regen_rate = 24.0f;
    f32 stamina_regen_delay = 0.85f;
};

// ---- TPS / FPS Spring-Arm Camera Tuning ----
struct PawnCameraConfig {
    CameraPerspective perspective = CameraPerspective::FirstPerson;
    CameraPerspective preferred_tps = CameraPerspective::ThirdPersonRight;
    bool allow_perspective_toggle = true;
    f32 perspective_blend_speed = 9.0f; // smooth FPS <-> TPS morph speed

    // FPS parameters
    f32 fps_eye_height = 1.62f;
    f32 fps_crouch_eye_height = 0.98f;
    f32 fps_slide_eye_height = 0.72f;
    f32 fps_fov_deg = 70.0f;
    f32 ads_fov_deg = 50.0f;
    f32 sprint_fov_kick_deg = 7.5f;
    f32 slide_fov_kick_deg = 11.0f;
    f32 head_bob_amplitude = 0.022f;
    f32 head_bob_frequency = 1.0f;
    f32 strafe_roll_deg = 1.8f;
    f32 lean_angle_deg = 12.0f;
    f32 lean_offset_m = 0.32f;

    // TPS Spring-Arm parameters
    f32 tps_distance = 3.4f;
    f32 tps_min_distance = 1.5f;
    f32 tps_max_distance = 7.5f;
    f32 tps_ads_distance = 1.95f;
    f32 tps_pivot_height = 1.52f;
    f32 tps_crouch_pivot_height = 1.02f;
    f32 tps_shoulder_x = 0.56f;     // +X = over right shoulder, -X = over left
    f32 tps_shoulder_y = 0.14f;
    f32 tps_fov_deg = 66.0f;
    f32 tps_lag_speed = 14.0f;      // position damping speed (higher = snappier)
    f32 tps_shoulder_swap_speed = 10.0f;
    f32 tps_collision_radius = 0.24f;
    f32 tps_collision_recovery_speed = 8.0f;

    // Look & Shake
    f32 mouse_sensitivity = 0.0022f;
    f32 ads_sensitivity_mult = 0.55f;
    f32 pitch_min_deg = -82.0f;
    f32 pitch_max_deg = 82.0f;
    bool invert_y = false;
    f32 shake_decay = 3.2f;
    f32 shake_max_pos = 0.065f;
    f32 shake_max_rot_deg = 2.6f;

    // Visibility toggles
    bool show_body_in_tps = true;
    bool show_viewmodel_in_fps = true;
    bool hide_head_bone_in_fps = true;
};

// ---- Audio & Foley Configuration ----
struct PawnAudioConfig {
    bool enabled = true;
    f32 master_volume = 0.85f;
    f32 walk_step_distance = 1.65f;
    f32 sprint_step_distance = 2.25f;
    f32 crouch_step_distance = 1.25f;
    f32 pitch_jitter = 0.08f;
    f32 hard_land_speed = 7.2f;
    std::array<std::string, kPawnAudioCueCount> wav_paths{};
    std::array<f32, kPawnAudioCueCount> cue_volumes{};

    PawnAudioConfig() {
        cue_volumes.fill(1.0f);
    }
};

// ---- Bone Attachment Socket ----
struct PawnSocket {
    std::string name;               // e.g. "RightHand", "Head", "BackWeapon", "LeftFoot"
    std::string bone_name;          // raw or normalized humanoid bone name
    i32 resolved_node = -1;         // runtime index into ModelData::nodes
    Vec3 local_offset{0.0f, 0.0f, 0.0f};
    Vec3 local_rotation_deg{0.0f, 0.0f, 0.0f};
    Vec3 local_scale{1.0f, 1.0f, 1.0f};
    Mat4 world_transform = Mat4::identity();
};

// ---- World Collision & Raycast Callbacks (Engine-Agnostic!) ----
struct WorldBoxCollider {
    Vec3 center{0.0f, 0.0f, 0.0f};
    Vec3 half_extents{0.5f, 0.5f, 0.5f};
    f32 yaw_rad = 0.0f;
    SurfaceMaterialType surface = SurfaceMaterialType::Concrete;
};

struct RaycastHit {
    bool hit = false;
    f32 distance = 0.0f;
    Vec3 point{0.0f, 0.0f, 0.0f};
    Vec3 normal{0.0f, 1.0f, 0.0f};
    SurfaceMaterialType surface = SurfaceMaterialType::Concrete;
    i32 entity_index = -1;
};

// Result of a swept capsule move through the physics world.
struct PawnMoveResult {
    Vec3 feet{0.0f, 0.0f, 0.0f};
    Vec3 velocity{0.0f, 0.0f, 0.0f};   // velocity actually achieved (into-wall / into-floor removed)
    Vec3 ground_normal{0.0f, 1.0f, 0.0f};
    bool grounded = false;             // on walkable ground (steep slopes are not ground)
};

struct PawnWorldQuery {
    std::function<f32(f32 x, f32 z)> ground_height;
    std::function<SurfaceMaterialType(f32 x, f32 z)> ground_surface;
    std::function<void(std::vector<WorldBoxCollider>& out)> gather_colliders;
    std::function<RaycastHit(const Vec3& origin, const Vec3& dir, f32 max_dist)> raycast;
    // Exact-shape capsule resolve against the physics world (boxes, hulls, triangle meshes). Called after the box
    // colliders: (feet in/out, radius, height, step_up, stepped_y in/out).
    std::function<void(Vec3& feet, f32 radius, f32 height, f32 step_up, f32& stepped_y)> resolve_capsule;
    // Swept character move through the physics world (JPH::CharacterVirtual): no tunnelling, stairs,
    // slopes, sticking to the floor going downhill, pushing dynamic bodies. When set it replaces the
    // integrate + resolve_capsule path. (feet, velocity, dt, capsule height) -> result.
    std::function<PawnMoveResult(const Vec3& feet, const Vec3& velocity, f32 dt, f32 height)> move_capsule;
};

// ---- Computed Camera Output per Frame ----
struct PawnCameraOutput {
    Vec3 position{0.0f, 1.62f, 0.0f};
    Vec3 target{0.0f, 1.62f, -1.0f};
    Vec3 forward{0.0f, 0.0f, -1.0f};
    Vec3 right{1.0f, 0.0f, 0.0f};
    Vec3 up{0.0f, 1.0f, 0.0f};
    f32 fov_y_deg = 70.0f;
    f32 roll_rad = 0.0f;
    f32 z_near = 0.025f;
    f32 tps_blend = 0.0f;          // 0 = pure FPS, 1 = pure TPS
    f32 actual_arm_length = 0.0f;  // after wall collision pullback
    bool render_character_body = false;
    bool render_fps_viewmodel = true;
};

// ---- Complete Live Runtime State of a Pawn ----
struct PawnRuntimeState {
    // Spatial & Physics
    Vec3 feet_pos{0.0f, 0.0f, 0.0f};
    Vec3 velocity{0.0f, 0.0f, 0.0f};
    f32 horizontal_speed = 0.0f;
    f32 normalized_speed = 0.0f;    // 0 = idle, 0.5 = walk, 1.0 = sprint
    f32 look_yaw = -math::kPi * 0.5f;
    f32 look_pitch = 0.0f;
    f32 body_yaw = -math::kPi * 0.5f;
    // Turn-in-place handshake: controller says when it is allowed, animator says if it has the clips / is turning
    bool turn_in_place_allowed = false;
    f32 turn_in_place_threshold_deg = 70.0f;
    bool anim_has_turn_clips = false;
    bool anim_turning = false;

    // Stance & Flags
    LocomotionStance stance = LocomotionStance::Standing;
    bool grounded = true;
    bool was_grounded = true;
    bool is_moving = false;
    bool is_sprinting = false;
    bool is_crouching = false;
    bool is_sliding = false;
    bool is_aiming = false;
    bool is_firing = false;
    bool flashlight_on = false;
    SurfaceMaterialType current_surface = SurfaceMaterialType::Concrete;

    // Timers & Counters
    f32 coyote_timer = 0.0f;
    f32 jump_buffer_timer = 0.0f;
    f32 slide_timer = 0.0f;
    f32 slide_cooldown_timer = 0.0f;
    i32 air_jumps_used = 0;
    f32 airborne_time = 0.0f;
    f32 last_land_speed = 0.0f;

    // Camera Smooth State
    f32 tps_blend = 0.0f;           // 0 = FPS, 1 = TPS
    f32 shoulder_side = 1.0f;       // +1 = right shoulder, -1 = left shoulder
    f32 current_arm_length = 3.4f;
    f32 current_eye_height = 1.62f;
    f32 current_capsule_height = 1.78f;
    f32 current_fov_deg = 70.0f;
    f32 current_roll_rad = 0.0f;
    f32 current_lean = 0.0f;        // -1..+1
    f32 ads_alpha = 0.0f;           // 0..1
    f32 head_bob_phase = 0.0f;
    f32 head_bob_weight = 0.0f;
    f32 footstep_accum = 0.0f;
    bool next_foot_right = false;
    Vec3 smoothed_pivot{0.0f, 1.52f, 0.0f};
    bool pivot_initialized = false;

    // Trauma Shake
    f32 shake_trauma = 0.0f;
    f32 shake_clock = 0.0f;

    // Vitals & Gameplay Stats
    f32 health = 100.0f;
    f32 max_health = 100.0f;
    f32 stamina = 100.0f;
    f32 stamina_regen_delay_timer = 0.0f;
    i32 ammo = 30;
    i32 max_ammo = 30;
    f32 move_speed_scale = 1.0f;    // live multiplier editable by Blueprint Graph!
    f32 anim_play_rate = 1.0f;
    f32 aim_offset_weight = 1.0f;

    // Current Animation Telemetry
    AnimSlot active_anim_slot = AnimSlot::Idle;
    AnimSlot active_upper_slot = AnimSlot::Idle;
    f32 upper_layer_weight = 0.0f;
    std::string active_state_name = "Idle";
    f32 active_clip_time = 0.0f;
    f32 active_clip_duration = 0.0f;

    // Frame-triggered edge events (consumed by Blueprint VM each tick)
    bool ev_jumped = false;
    bool ev_landed = false;
    bool ev_sprint_started = false;
    bool ev_sprint_stopped = false;
    bool ev_crouch_toggled = false;
    bool ev_camera_toggled = false;
    bool ev_footstep = false;
    bool ev_fired = false;
    bool ev_reloaded = false;
    bool ev_interacted = false;
    bool ev_holster_toggled = false; // 1: draw / holster the weapon

    // Armed locomotion set active (weapon in hand); mirrored from CharacterAnimator::is_armed()
    bool is_armed = false;

    PawnCameraOutput camera{};
};

} // namespace nova::gameplay
