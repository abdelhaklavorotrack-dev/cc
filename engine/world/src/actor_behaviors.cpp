#include "nova/world/actor_behaviors.hpp"

#include <algorithm>
#include <cmath>

namespace nova::world::behavior {

DoorStep step_door(const MotionParams& p, MotionState& s, f32 player_dist, f32 dt, const Vec3& cur_position,
                   f32 cur_yaw_deg) {
    DoorStep r{};
    r.position = cur_position;
    r.yaw_deg = cur_yaw_deg;
    if (p.auto_trigger && !p.locked) {
        const bool want_open = player_dist <= std::max(1.2f, p.trigger_radius);
        if (want_open != s.is_open) {
            s.is_open = want_open;
            r.toggled = true;
        }
    }
    const f32 target_t = s.is_open ? 1.0f : 0.0f;
    const f32 prev_t = s.state_t;
    s.state_t += (target_t - s.state_t) * (1.0f - std::exp(-std::max(0.5f, p.open_speed) * dt));
    if (std::abs(s.state_t - prev_t) > 1e-4f) {
        r.moved = true;
        if (p.sliding) {
            const f32 yr = math::radians(s.rest_rot.y);
            const Vec3 slide_dir{std::cos(yr), 0.0f, -std::sin(yr)};
            r.position = s.rest_pos + slide_dir * (p.open_amount * s.state_t);
        } else {
            r.yaw_deg = s.rest_rot.y + p.open_amount * s.state_t;
        }
    }
    return r;
}

bool standing_on_platform(const Vec3& feet, const Vec3& platform_pos, f32 half_x, f32 half_z, f32 top_y) {
    return std::abs(feet.x - platform_pos.x) <= half_x + 0.15f && std::abs(feet.z - platform_pos.z) <= half_z + 0.15f &&
           std::abs(feet.y - top_y) <= 0.45f;
}

ElevatorStep step_elevator(const MotionParams& p, MotionState& s, bool on_platform, f32 dt) {
    ElevatorStep r{};
    if (p.auto_trigger && on_platform && !s.was_inside) {
        s.is_open = !s.is_open;
        r.toggled = true;
    }
    s.was_inside = on_platform;
    const f32 target_t = s.is_open ? 1.0f : 0.0f;
    const f32 prev_y = s.rest_pos.y + p.open_amount * s.state_t;
    const f32 step_v = std::clamp(p.open_speed * dt / std::max(0.5f, p.open_amount), 0.0f, 1.0f);
    if (s.state_t < target_t) s.state_t = std::min(target_t, s.state_t + step_v);
    else if (s.state_t > target_t) s.state_t = std::max(target_t, s.state_t - step_v);
    r.y = s.rest_pos.y + p.open_amount * s.state_t;
    r.dy = r.y - prev_y;
    return r;
}

bool toggle_motion(const MotionParams& p, MotionState& s) {
    if (p.locked) return false;
    s.is_open = !s.is_open;
    return true;
}

bool pickup_wait_respawn(PickupState& s, f32 dt) {
    s.respawn_t -= dt;
    return s.respawn_t <= 0.0f;
}

PickupPose pickup_hover(PickupState& s, f32 dt, const Vec3& rest_pos, f32 rest_yaw_deg) {
    s.phase += dt * 2.4f;
    return PickupPose{rest_pos.y + std::sin(s.phase) * 0.09f, rest_yaw_deg + s.phase * 42.0f};
}

f32 pickup_try_collect(PickupState& s, f32 heal_amount, f32 radius, f32 player_dist, f32& io_player_health,
                       f32 player_max_health) {
    if (player_dist > std::max(1.1f, radius)) return 0.0f;
    if (io_player_health <= 0.0f || io_player_health >= player_max_health - 0.5f) return 0.0f;
    const f32 heal = std::max(kPickupMinHeal, heal_amount);
    io_player_health = std::min(player_max_health, io_player_health + heal);
    s.respawn_t = kPickupRespawnSec;
    return heal;
}

bool step_trigger_zone(TriggerState& s, f32 radius, bool one_shot, f32 player_dist) {
    const bool inside = player_dist <= std::max(1.0f, radius);
    const bool fire = inside && !s.was_inside && (!one_shot || !s.fired);
    if (fire) s.fired = true;
    s.was_inside = inside;
    return fire;
}

f32 turret_sweep_yaw(TurretState& s, f32 dt, f32 scan_speed, f32 scan_arc_deg, f32 rest_yaw_deg) {
    s.phase += dt * scan_speed;
    return rest_yaw_deg + std::sin(s.phase) * (scan_arc_deg * 0.5f);
}

TurretDetect turret_detect(TurretState& s, f32 dt, const Vec3& turret_center, const Vec3& forward,
                           const Vec3& player_eye, f32 scan_range) {
    TurretDetect r{};
    const Vec3 to_p = player_eye - turret_center;
    const f32 dp = math::length(to_p);
    if (dp > 0.4f && dp <= scan_range) {
        const Vec3 dir_p = to_p * (1.0f / dp);
        if (math::dot(forward, dir_p) >= std::cos(math::radians(kTurretConeHalfDeg))) r.spotted = true;
    }
    s.alert_active = r.spotted;
    s.alarm_cooldown = std::max(0.0f, s.alarm_cooldown - dt);
    if (r.spotted && s.alarm_cooldown <= 0.0f) {
        s.alarm_cooldown = kTurretAlarmCooldownSec;
        r.alarm = true;
    }
    return r;
}

void turret_disable(TurretState& s) noexcept { s.alert_active = false; }

bool try_vault(bool space_pressed, f32 player_dist, const Vec3& to_cover, const Vec3& player_fwd, Vec3& io_velocity) {
    if (!space_pressed || player_dist > 1.55f) return false;
    if (math::dot(Vec3{to_cover.x, 0.0f, to_cover.z}, Vec3{player_fwd.x, 0.0f, player_fwd.z}) <= 0.25f) return false;
    io_velocity.y = std::max(io_velocity.y, 6.2f);
    io_velocity.x += player_fwd.x * 2.2f;
    io_velocity.z += player_fwd.z * 2.2f;
    return true;
}

} // namespace nova::world::behavior
