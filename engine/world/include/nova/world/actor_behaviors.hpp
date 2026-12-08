#pragma once

// Play-mode behaviour of the built-in actor kinds (door, elevator, pickup, trigger zone, turret, vault cover)
// as pure functions over plain state. No renderer, audio or editor types: the host (Studio, a game) owns the
// entities, feeds in distances / player data, applies the returned transforms and performs side effects
// (sounds, shadows, Lua events, signals) from the returned flags. Every function is deterministic for the
// same inputs, so behaviour is unit-tested here instead of inside the editor.

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

namespace nova::world::behavior {

using math::Vec3;

// ---- Doors and elevators ---------------------------------------------------------------------------------
struct MotionParams {
    f32 open_amount = 95.0f;   // degrees (hinged door) or metres (sliding door / elevator height)
    f32 open_speed = 3.4f;
    f32 trigger_radius = 2.8f;
    bool auto_trigger = false; // door: open by proximity; elevator: toggle when stepped on
    bool locked = false;
    bool sliding = false;
};

struct MotionState {
    Vec3 rest_pos{0.0f, 0.0f, 0.0f};
    Vec3 rest_rot{0.0f, 0.0f, 0.0f}; // degrees
    bool is_open = false;
    f32 state_t = 0.0f;              // 0 = closed / bottom, 1 = open / top
    bool was_inside = false;         // elevator: player was on the platform last step
};

struct DoorStep {
    bool toggled = false; // auto-trigger changed is_open this step
    bool moved = false;   // position / yaw changed: sync group, invalidate shadows
    Vec3 position{0.0f, 0.0f, 0.0f};
    f32 yaw_deg = 0.0f;
};

// `player_dist`: distance from the door's centre to the player (used only for auto-trigger).
[[nodiscard]] DoorStep step_door(const MotionParams& p, MotionState& s, f32 player_dist, f32 dt,
                                 const Vec3& cur_position, f32 cur_yaw_deg);

[[nodiscard]] bool standing_on_platform(const Vec3& feet, const Vec3& platform_pos, f32 half_x, f32 half_z,
                                        f32 top_y);

struct ElevatorStep {
    bool toggled = false; // auto-trigger fired this step
    f32 y = 0.0f;         // new platform height
    f32 dy = 0.0f;        // carry a standing player by this much
};

[[nodiscard]] ElevatorStep step_elevator(const MotionParams& p, MotionState& s, bool on_platform, f32 dt);

// Manual use ([E] / signal): flips is_open unless locked (locked doors report false).
bool toggle_motion(const MotionParams& p, MotionState& s);

// ---- Pickups (medkit) ------------------------------------------------------------------------------------
inline constexpr f32 kPickupRespawnSec = 10.0f;
inline constexpr f32 kPickupMinHeal = 10.0f;

struct PickupState {
    f32 phase = 0.0f;
    f32 respawn_t = 0.0f;
};

// Hidden pickup: counts down; returns true when it should become visible again.
[[nodiscard]] bool pickup_wait_respawn(PickupState& s, f32 dt);

struct PickupPose {
    f32 y = 0.0f;
    f32 yaw_deg = 0.0f;
};
// Visible pickup: hover + spin around its rest transform.
[[nodiscard]] PickupPose pickup_hover(PickupState& s, f32 dt, const Vec3& rest_pos, f32 rest_yaw_deg);

// Returns the healing applied (0 = not collected). On collection the pickup must be hidden by the host;
// the respawn timer is armed here.
[[nodiscard]] f32 pickup_try_collect(PickupState& s, f32 heal_amount, f32 radius, f32 player_dist,
                                     f32& io_player_health, f32 player_max_health);

// ---- Trigger zones ---------------------------------------------------------------------------------------
struct TriggerState {
    bool was_inside = false;
    bool fired = false;
};

// True on the step the player enters (once only when one_shot).
[[nodiscard]] bool step_trigger_zone(TriggerState& s, f32 radius, bool one_shot, f32 player_dist);

// ---- Turrets / cameras -----------------------------------------------------------------------------------
inline constexpr f32 kTurretConeHalfDeg = 26.0f;
inline constexpr f32 kTurretAlarmCooldownSec = 1.45f;

struct TurretState {
    f32 phase = 0.0f;
    f32 alarm_cooldown = 0.0f;
    bool alert_active = false;
};

[[nodiscard]] f32 turret_sweep_yaw(TurretState& s, f32 dt, f32 scan_speed, f32 scan_arc_deg, f32 rest_yaw_deg);

struct TurretDetect {
    bool spotted = false;
    bool alarm = false; // spotted and off cooldown: ping, alert AI, fire the linked signal
};

// `forward` must be the turret's forward after applying turret_sweep_yaw. Disabled (hacked) turrets: call
// turret_disable instead.
[[nodiscard]] TurretDetect turret_detect(TurretState& s, f32 dt, const Vec3& turret_center, const Vec3& forward,
                                         const Vec3& player_eye, f32 scan_range);
void turret_disable(TurretState& s) noexcept;

// ---- Vaultable cover -------------------------------------------------------------------------------------
// Space pressed near the cover while moving towards it: boosts the player's velocity. Returns true if applied.
bool try_vault(bool space_pressed, f32 player_dist, const Vec3& to_cover, const Vec3& player_fwd, Vec3& io_velocity);

} // namespace nova::world::behavior
