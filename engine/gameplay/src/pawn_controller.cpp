#include "nova/gameplay/pawn_controller.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace nova::gameplay {

namespace {

Vec3 rotate_y(const Vec3& v, f32 yaw) noexcept {
    const f32 c = std::cos(yaw), s = std::sin(yaw);
    return {c * v.x + s * v.z, v.y, -s * v.x + c * v.z};
}

} // namespace

f32 PawnController::approach(f32 cur, f32 target, f32 rate, f32 dt) noexcept {
    const f32 alpha = 1.0f - std::exp(-std::max(rate, 0.0f) * dt);
    return cur + (target - cur) * alpha;
}

f32 PawnController::shortest_angle_diff(f32 from, f32 to) noexcept {
    f32 d = std::fmod(to - from + math::kPi, 2.0f * math::kPi);
    if (d < 0.0f) d += 2.0f * math::kPi;
    return d - math::kPi;
}

f32 PawnController::hash_noise(f32 t, f32 seed) noexcept {
    return std::sin(t * 21.3f + seed * 1.7f) * 0.55f +
           std::sin(t * 47.9f + seed * 3.1f) * 0.30f +
           std::cos(t * 89.1f + seed * 5.3f) * 0.15f;
}

void PawnController::spawn(const Vec3& feet_position, f32 yaw_rad, const PawnMovementConfig& move_cfg,
                           const PawnCameraConfig& cam_cfg, PawnRuntimeState& state) const {
    state = PawnRuntimeState{};
    state.feet_pos = feet_position;
    state.look_yaw = yaw_rad;
    state.body_yaw = yaw_rad;
    state.look_pitch = 0.0f;
    state.grounded = true;
    state.was_grounded = true;
    state.stance = LocomotionStance::Standing;
    state.stamina = move_cfg.stamina_max;
    state.health = state.max_health;
    state.ammo = state.max_ammo;
    state.tps_blend = is_third_person(cam_cfg.perspective) ? 1.0f : 0.0f;
    state.shoulder_side = (cam_cfg.perspective == CameraPerspective::ThirdPersonLeft) ? -1.0f : 1.0f;
    state.current_arm_length = cam_cfg.tps_distance;
    state.current_eye_height = cam_cfg.fps_eye_height;
    state.current_capsule_height = move_cfg.stand_height;
    state.current_fov_deg = is_third_person(cam_cfg.perspective) ? cam_cfg.tps_fov_deg : cam_cfg.fps_fov_deg;
    state.smoothed_pivot = feet_position + Vec3{0.0f, cam_cfg.tps_pivot_height, 0.0f};
    state.pivot_initialized = true;
}

bool PawnController::ray_vs_obb(const Vec3& origin, const Vec3& dir, f32 max_dist,
                                const WorldBoxCollider& box, f32& out_t, Vec3& out_normal) noexcept {
    const Vec3 lo = rotate_y(origin - box.center, -box.yaw_rad);
    const Vec3 ld = rotate_y(dir, -box.yaw_rad);
    const f32 he[3] = {box.half_extents.x, box.half_extents.y, box.half_extents.z};
    const f32 o[3] = {lo.x, lo.y, lo.z};
    const f32 d[3] = {ld.x, ld.y, ld.z};

    f32 tmin = 0.0f;
    f32 tmax = max_dist;
    int hit_axis = -1;
    f32 hit_sign = 1.0f;

    for (int a = 0; a < 3; ++a) {
        if (std::abs(d[a]) < 1e-7f) {
            if (o[a] < -he[a] || o[a] > he[a]) return false;
            continue;
        }
        const f32 inv_d = 1.0f / d[a];
        f32 t1 = (-he[a] - o[a]) * inv_d;
        f32 t2 = (he[a] - o[a]) * inv_d;
        f32 s = -1.0f;
        if (t1 > t2) {
            std::swap(t1, t2);
            s = 1.0f;
        }
        if (t1 > tmin) {
            tmin = t1;
            hit_axis = a;
            hit_sign = s;
        }
        tmax = std::min(tmax, t2);
        if (tmin > tmax) return false;
    }
    if (tmin < 0.0f || tmin > max_dist) return false;

    out_t = tmin;
    Vec3 local_n{0.0f, 0.0f, 0.0f};
    if (hit_axis == 0) local_n.x = hit_sign;
    else if (hit_axis == 1) local_n.y = hit_sign;
    else if (hit_axis == 2) local_n.z = hit_sign;
    else local_n = {0.0f, 1.0f, 0.0f};
    out_normal = math::normalize(rotate_y(local_n, box.yaw_rad));
    return true;
}

bool PawnController::resolve_capsule_obb(Vec3& feet, f32 radius, f32 height, f32 step_up,
                                         const WorldBoxCollider& box, f32& out_stepped_y) noexcept {
    const f32 box_top = box.center.y + box.half_extents.y;
    const f32 box_bot = box.center.y - box.half_extents.y;
    if (feet.y >= box_top - 0.02f || feet.y + height <= box_bot + 0.02f) {
        return false;
    }
    const Vec3 local = rotate_y(feet - box.center, -box.yaw_rad);
    const Vec3 closest{std::clamp(local.x, -box.half_extents.x, box.half_extents.x), 0.0f,
                       std::clamp(local.z, -box.half_extents.z, box.half_extents.z)};
    Vec3 delta{local.x - closest.x, 0.0f, local.z - closest.z};
    const f32 dist = math::length(delta);
    if (dist >= radius) return false;

    // Smooth step-up onto low ledges, stairs, or plinths!
    const f32 rise = box_top - feet.y;
    if (rise > 0.0f && rise <= step_up) {
        out_stepped_y = std::max(out_stepped_y, box_top);
        return true;
    }

    if (dist < 1e-4f) {
        const f32 px = box.half_extents.x - std::abs(local.x);
        const f32 pz = box.half_extents.z - std::abs(local.z);
        delta = (px < pz) ? Vec3{local.x < 0.0f ? -1.0f : 1.0f, 0.0f, 0.0f}
                          : Vec3{0.0f, 0.0f, local.z < 0.0f ? -1.0f : 1.0f};
        feet += rotate_y(delta * ((px < pz ? px : pz) + radius), box.yaw_rad);
    } else {
        feet += rotate_y(delta * ((radius - dist) / dist), box.yaw_rad);
    }
    return true;
}

void PawnController::toggle_camera_perspective(PawnCameraConfig& cam_cfg, PawnRuntimeState& state,
                                               std::vector<PawnAudioEvent>& out_audio) {
    if (cam_cfg.perspective == CameraPerspective::FirstPerson) {
        cam_cfg.perspective = is_third_person(cam_cfg.preferred_tps)
                                  ? cam_cfg.preferred_tps
                                  : CameraPerspective::ThirdPersonRight;
    } else {
        cam_cfg.preferred_tps = cam_cfg.perspective;
        cam_cfg.perspective = CameraPerspective::FirstPerson;
    }
    state.ev_camera_toggled = true;
    PawnAudioEvent ev;
    ev.cue = PawnAudioCue::CameraSwitch;
    ev.position = state.camera.position;
    ev.volume = 0.55f;
    ev.pitch = is_third_person(cam_cfg.perspective) ? 1.08f : 0.92f;
    out_audio.push_back(std::move(ev));
}

void PawnController::set_camera_perspective(CameraPerspective p, PawnCameraConfig& cam_cfg,
                                            PawnRuntimeState& state) {
    if (cam_cfg.perspective != p) {
        if (is_third_person(p)) cam_cfg.preferred_tps = p;
        cam_cfg.perspective = p;
        state.ev_camera_toggled = true;
    }
}

void PawnController::swap_shoulder(PawnCameraConfig& cam_cfg, PawnRuntimeState& /*state*/) {
    if (cam_cfg.perspective == CameraPerspective::ThirdPersonRight) {
        cam_cfg.perspective = CameraPerspective::ThirdPersonLeft;
        cam_cfg.preferred_tps = CameraPerspective::ThirdPersonLeft;
    } else if (cam_cfg.perspective == CameraPerspective::ThirdPersonLeft) {
        cam_cfg.perspective = CameraPerspective::ThirdPersonRight;
        cam_cfg.preferred_tps = CameraPerspective::ThirdPersonRight;
    } else {
        cam_cfg.preferred_tps = (cam_cfg.preferred_tps == CameraPerspective::ThirdPersonLeft)
                                    ? CameraPerspective::ThirdPersonRight
                                    : CameraPerspective::ThirdPersonLeft;
    }
}

void PawnController::add_impulse(const Vec3& impulse, PawnRuntimeState& state) {
    state.velocity += impulse;
    if (impulse.y > 0.5f) {
        state.grounded = false;
    }
}

void PawnController::add_camera_shake(f32 trauma_amount, PawnRuntimeState& state) {
    state.shake_trauma = std::clamp(state.shake_trauma + std::max(0.0f, trauma_amount), 0.0f, 1.0f);
}

void PawnController::tick(f32 dt, const PawnInputState& input, const PawnMovementConfig& move_cfg,
                          PawnCameraConfig& cam_cfg, const PawnWorldQuery& world, PawnRuntimeState& state,
                          std::vector<PawnAudioEvent>& out_audio) const {
    const f32 safe_dt = std::clamp(dt, 0.0001f, 0.1f);

    // Clear per-frame edge events
    state.ev_jumped = false;
    state.ev_landed = false;
    state.ev_sprint_started = false;
    state.ev_sprint_stopped = false;
    state.ev_crouch_toggled = false;
    state.ev_camera_toggled = false;
    state.ev_footstep = false;
    state.ev_fired = input.fire_pressed;
    state.is_firing = false;
    state.ev_reloaded = input.reload_pressed;
    state.ev_interacted = input.interact_pressed;
    state.ev_holster_toggled = input.holster_pressed;
    state.was_grounded = state.grounded;

    // 1. Camera Perspective Toggle (V) & Shoulder Swap (Q) & TPS Scroll Zoom
    if (cam_cfg.allow_perspective_toggle && input.camera_toggle_pressed) {
        toggle_camera_perspective(cam_cfg, state, out_audio);
    }
    if (input.shoulder_swap_pressed && is_third_person(cam_cfg.perspective)) {
        swap_shoulder(cam_cfg, state);
    }
    if (std::abs(input.zoom_delta) > 1e-4f && is_third_person(cam_cfg.perspective)) {
        cam_cfg.tps_distance =
            std::clamp(cam_cfg.tps_distance - input.zoom_delta * 0.45f, cam_cfg.tps_min_distance, cam_cfg.tps_max_distance);
    }

    // 2. Look Input (Mouse / Stick) + ADS Interpolation
    state.is_aiming = input.aim_held && !state.is_sliding;
    state.ads_alpha = approach(state.ads_alpha, state.is_aiming ? 1.0f : 0.0f, 14.0f, safe_dt);
    const f32 eff_sens = cam_cfg.mouse_sensitivity * math::lerp(1.0f, cam_cfg.ads_sensitivity_mult, state.ads_alpha);
    state.look_yaw += input.look_delta.x * eff_sens;
    const f32 dy_sign = cam_cfg.invert_y ? 1.0f : -1.0f;
    state.look_pitch = std::clamp(state.look_pitch + input.look_delta.y * eff_sens * dy_sign,
                                  math::radians(cam_cfg.pitch_min_deg), math::radians(cam_cfg.pitch_max_deg));

    // 3. Stance: Crouch & Tactical Sprint Slide
    state.slide_cooldown_timer = std::max(0.0f, state.slide_cooldown_timer - safe_dt);
    const bool prev_sprint = state.is_sprinting;

    if (state.is_sliding) {
        state.slide_timer -= safe_dt;
        if (state.slide_timer <= 0.0f || input.jump_pressed || !state.grounded) {
            state.is_sliding = false;
            state.is_crouching = input.crouch_held;
            state.slide_cooldown_timer = move_cfg.slide_cooldown;
        }
    } else if (input.crouch_pressed) {
        const bool can_slide = state.grounded && state.is_sprinting && state.horizontal_speed > move_cfg.run_speed * 0.85f &&
                               state.slide_cooldown_timer <= 0.0f &&
                               (!move_cfg.enable_stamina || state.stamina >= move_cfg.slide_stamina_cost);
        if (can_slide) {
            state.is_sliding = true;
            state.is_crouching = true;
            state.slide_timer = move_cfg.slide_duration;
            if (move_cfg.enable_stamina) {
                state.stamina = std::max(0.0f, state.stamina - move_cfg.slide_stamina_cost);
                state.stamina_regen_delay_timer = move_cfg.stamina_regen_delay;
            }
            const Vec3 slide_dir = state.horizontal_speed > 0.2f
                                       ? math::normalize(Vec3{state.velocity.x, 0.0f, state.velocity.z})
                                       : Vec3{std::cos(state.look_yaw), 0.0f, std::sin(state.look_yaw)};
            state.velocity.x = slide_dir.x * move_cfg.slide_speed * state.move_speed_scale;
            state.velocity.z = slide_dir.z * move_cfg.slide_speed * state.move_speed_scale;

            PawnAudioEvent ev;
            ev.cue = PawnAudioCue::Slide;
            ev.surface = state.current_surface;
            ev.position = state.feet_pos;
            ev.volume = 0.85f;
            out_audio.push_back(std::move(ev));
        } else {
            state.is_crouching = !state.is_crouching;
            state.ev_crouch_toggled = true;
            PawnAudioEvent ev;
            ev.cue = state.is_crouching ? PawnAudioCue::CrouchDown : PawnAudioCue::StandUp;
            ev.position = state.feet_pos;
            ev.volume = 0.45f;
            out_audio.push_back(std::move(ev));
        }
    }

    // 4. Wish Move Vector + Sprint & Stamina
    const Vec3 flat_fwd{std::cos(state.look_yaw), 0.0f, std::sin(state.look_yaw)};
    const Vec3 flat_right{-flat_fwd.z, 0.0f, flat_fwd.x};
    Vec3 wish_dir = flat_fwd * input.move_axis.y + flat_right * input.move_axis.x;
    const f32 wish_mag = math::length(wish_dir);
    if (wish_mag > 1.0f) {
        wish_dir = wish_dir * (1.0f / wish_mag);
    }

    const bool wants_sprint = input.sprint_held && !input.walk_held && wish_mag > 0.2f && input.move_axis.y > -0.1f && !state.is_aiming &&
                              !state.is_sliding;
    const bool has_stamina = !move_cfg.enable_stamina || state.stamina > (prev_sprint ? 1.0f : 12.0f);
    state.is_sprinting = wants_sprint && has_stamina;
    if (state.is_sprinting && state.is_crouching) {
        state.is_crouching = false; // auto-stand when sprinting!
    }
    if (state.is_sprinting && !prev_sprint) state.ev_sprint_started = true;
    if (!state.is_sprinting && prev_sprint) state.ev_sprint_stopped = true;

    if (move_cfg.enable_stamina) {
        if (state.is_sprinting && state.grounded) {
            state.stamina = std::max(0.0f, state.stamina - move_cfg.sprint_stamina_drain * safe_dt);
            state.stamina_regen_delay_timer = move_cfg.stamina_regen_delay;
        } else {
            state.stamina_regen_delay_timer = std::max(0.0f, state.stamina_regen_delay_timer - safe_dt);
            if (state.stamina_regen_delay_timer <= 0.0f) {
                state.stamina = std::min(move_cfg.stamina_max, state.stamina + move_cfg.stamina_regen_rate * safe_dt);
            }
        }
    }

    // Target horizontal velocity
    f32 target_speed = move_cfg.walk_speed;
    if (state.is_crouching) {
        target_speed = move_cfg.crouch_speed;
    } else if (state.is_sprinting) {
        target_speed = move_cfg.sprint_speed;
    } else if (wish_mag > 0.85f && !state.is_aiming && !input.walk_held) {
        target_speed = move_cfg.run_speed;
    }
    if (state.is_aiming) {
        target_speed *= move_cfg.aim_speed_multiplier;
    }
    // Directional speed: strafing / backpedalling uses the speed of the clip that plays for that direction
    // (blended by direction), so the feet never slide. Only when the body faces the camera - a body that turns
    // to face where it runs always plays the forward clip.
    const bool running_gait = !state.is_crouching && !state.is_sprinting && wish_mag > 0.85f && !state.is_aiming &&
                              !input.walk_held;
    const bool body_faces_cam = !is_third_person(cam_cfg.perspective) ||
                                move_cfg.tps_rotation == RotationPolicy::StrafeToCamera || state.is_aiming ||
                                input.fire_held;
    if (wish_mag > 0.05f && body_faces_cam && !state.is_sprinting && !state.is_sliding && !state.is_crouching) {
        const f32 ix = input.move_axis.x / wish_mag;
        const f32 iz = input.move_axis.y / wish_mag;
        const f32 fwd = running_gait ? move_cfg.run_speed : move_cfg.walk_speed;
        f32 side = running_gait ? move_cfg.run_strafe_speed : move_cfg.walk_strafe_speed;
        f32 back = running_gait ? move_cfg.run_back_speed : move_cfg.walk_back_speed;
        if (side <= 0.1f) side = fwd * 0.92f;
        if (back <= 0.1f) back = fwd * 0.86f;
        const f32 along = iz >= 0.0f ? fwd : back;
        const f32 dir_speed = along * iz * iz + side * ix * ix; // ix^2 + iz^2 = 1
        if (fwd > 0.1f) target_speed *= dir_speed / fwd;
    }
    target_speed *= std::clamp(state.move_speed_scale, 0.1f, 4.0f);

    if (state.is_sliding) {
        // Gentle slide friction & subtle steering
        const f32 slide_fric = 2.6f;
        state.velocity.x = approach(state.velocity.x, wish_dir.x * move_cfg.crouch_speed, slide_fric, safe_dt);
        state.velocity.z = approach(state.velocity.z, wish_dir.z * move_cfg.crouch_speed, slide_fric, safe_dt);
    } else {
        const Vec3 wish_vel = wish_dir * target_speed;
        const f32 rate = state.grounded ? (wish_mag > 0.05f ? move_cfg.ground_accel : move_cfg.ground_decel)
                                        : (move_cfg.air_accel * move_cfg.air_control + 0.5f);
        state.velocity.x = approach(state.velocity.x, wish_vel.x, rate, safe_dt);
        state.velocity.z = approach(state.velocity.z, wish_vel.z, rate, safe_dt);
    }

    // 5. Coyote Time + Jump Buffering + Double Jump
    if (state.grounded) {
        state.coyote_timer = move_cfg.coyote_time;
        state.air_jumps_used = 0;
        state.airborne_time = 0.0f;
    } else {
        state.coyote_timer = std::max(0.0f, state.coyote_timer - safe_dt);
        state.airborne_time += safe_dt;
    }

    if (input.jump_pressed) {
        state.jump_buffer_timer = move_cfg.jump_buffer_time;
    } else {
        state.jump_buffer_timer = std::max(0.0f, state.jump_buffer_timer - safe_dt);
    }

    const bool can_ground_jump = state.coyote_timer > 0.0f;
    const bool can_air_jump = !can_ground_jump && state.air_jumps_used < move_cfg.max_air_jumps;
    if (state.jump_buffer_timer > 0.0f && (can_ground_jump || can_air_jump)) {
        const f32 eff_g = std::max(1.0f, move_cfg.gravity * move_cfg.gravity_scale);
        state.velocity.y = std::sqrt(2.0f * eff_g * std::max(0.1f, move_cfg.jump_height));
        state.grounded = false;
        state.is_sliding = false;
        state.coyote_timer = 0.0f;
        state.jump_buffer_timer = 0.0f;
        if (!can_ground_jump) {
            ++state.air_jumps_used;
        }
        if (move_cfg.enable_stamina) {
            state.stamina = std::max(0.0f, state.stamina - move_cfg.jump_stamina_cost);
            state.stamina_regen_delay_timer = move_cfg.stamina_regen_delay * 0.6f;
        }
        state.ev_jumped = true;

        PawnAudioEvent ev;
        ev.cue = PawnAudioCue::Jump;
        ev.surface = state.current_surface;
        ev.position = state.feet_pos;
        ev.volume = 0.78f;
        out_audio.push_back(std::move(ev));
    }

    // 6. Gravity, Integration & World Colliders
    const f32 eff_gravity = move_cfg.gravity * std::clamp(move_cfg.gravity_scale, 0.1f, 4.0f);
    state.velocity.y -= eff_gravity * safe_dt;

    const f32 target_cap_h = (state.is_crouching || state.is_sliding) ? move_cfg.crouch_height : move_cfg.stand_height;
    state.current_capsule_height = approach(state.current_capsule_height, target_cap_h, 12.0f, safe_dt);

    // Swept move through the physics world when available; otherwise integrate and resolve overlaps below.
    f32 swept_ground_y = -1e9f;
    const bool swept = static_cast<bool>(world.move_capsule);
    if (swept) {
        const PawnMoveResult mv = world.move_capsule(state.feet_pos, state.velocity, safe_dt,
                                                     state.current_capsule_height);
        const f32 pre_move_vy = state.velocity.y;
        state.feet_pos = mv.feet;
        state.velocity = mv.velocity;
        if (mv.grounded && state.velocity.y <= 0.5f) {
            swept_ground_y = mv.feet.y;
            // Keep the falling speed for this frame: the landing code below derives impact sounds and
            // camera shake from it, then zeroes it.
            if (pre_move_vy < 0.0f) state.velocity.y = pre_move_vy;
        }
    } else {
        state.feet_pos += state.velocity * safe_dt;
    }

    std::vector<WorldBoxCollider> colliders;
    if (world.gather_colliders) {
        world.gather_colliders(colliders);
    }

    f32 stepped_y = swept_ground_y;
    for (const WorldBoxCollider& box : colliders) {
        resolve_capsule_obb(state.feet_pos, move_cfg.capsule_radius, state.current_capsule_height,
                            move_cfg.step_up_height, box, stepped_y);
    }
    if (!swept && world.resolve_capsule) {
        const Vec3 before = state.feet_pos;
        world.resolve_capsule(state.feet_pos, move_cfg.capsule_radius, state.current_capsule_height,
                              move_cfg.step_up_height, stepped_y);
        // Remove the velocity component that drove us into the surface (no sticking / jitter against walls).
        const Vec3 corr{state.feet_pos.x - before.x, 0.0f, state.feet_pos.z - before.z};
        const f32 cl = std::sqrt(corr.x * corr.x + corr.z * corr.z);
        if (cl > 1e-5f) {
            const Vec3 n{corr.x / cl, 0.0f, corr.z / cl};
            const f32 vn = state.velocity.x * n.x + state.velocity.z * n.z;
            if (vn < 0.0f) { state.velocity.x -= n.x * vn; state.velocity.z -= n.z * vn; }
        }
        if (state.feet_pos.y < before.y && state.velocity.y > 0.0f) state.velocity.y = 0.0f; // head hit a ceiling
    }

    // World radial clamp
    const f32 rad = std::sqrt(state.feet_pos.x * state.feet_pos.x + state.feet_pos.z * state.feet_pos.z);
    if (move_cfg.world_bound_radius > 1.0f && rad > move_cfg.world_bound_radius) {
        const f32 s = move_cfg.world_bound_radius / rad;
        state.feet_pos.x *= s;
        state.feet_pos.z *= s;
    }

    // Ground & Step-Up Snap + Landing Detection
    f32 ground_y = world.ground_height ? world.ground_height(state.feet_pos.x, state.feet_pos.z) : 0.0f;
    if (stepped_y > ground_y && state.velocity.y <= 0.5f) {
        ground_y = stepped_y;
    }

    if (state.feet_pos.y <= ground_y + 0.005f) {
        const f32 impact_speed = std::max(0.0f, -state.velocity.y);
        state.feet_pos.y = ground_y;
        state.velocity.y = 0.0f;
        if (!state.was_grounded && impact_speed > 1.4f) {
            state.ev_landed = true;
            state.last_land_speed = impact_speed;
            const bool hard = impact_speed >= 7.0f;
            if (hard) {
                add_camera_shake(std::clamp((impact_speed - 6.0f) * 0.08f, 0.15f, 0.55f), state);
            }
            PawnAudioEvent ev;
            ev.cue = hard ? PawnAudioCue::LandHard : PawnAudioCue::LandSoft;
            ev.surface = state.current_surface;
            ev.position = state.feet_pos;
            ev.volume = std::clamp(impact_speed / 8.0f, 0.35f, 1.0f);
            out_audio.push_back(std::move(ev));
        }
        state.grounded = true;
    } else if (state.feet_pos.y > ground_y + 0.06f) {
        state.grounded = false;
    }

    if (world.ground_surface) {
        state.current_surface = world.ground_surface(state.feet_pos.x, state.feet_pos.z);
    }

    // Update stance enum
    if (!state.grounded) state.stance = LocomotionStance::Airborne;
    else if (state.is_sliding) state.stance = LocomotionStance::Sliding;
    else if (state.is_crouching) state.stance = LocomotionStance::Crouching;
    else state.stance = LocomotionStance::Standing;

    // 7. Speed, TPS Character Body Rotation, and Distance-Based Footstep Fallback
    state.horizontal_speed = std::sqrt(state.velocity.x * state.velocity.x + state.velocity.z * state.velocity.z);
    state.normalized_speed = std::clamp(state.horizontal_speed / std::max(move_cfg.sprint_speed, 0.5f), 0.0f, 1.0f);
    state.is_moving = state.horizontal_speed > 0.18f;

    const bool lock_body_to_cam = !is_third_person(cam_cfg.perspective) ||
                                  move_cfg.tps_rotation == RotationPolicy::StrafeToCamera ||
                                  state.is_aiming || input.fire_held;
    // Standing still in TPS with turn-in-place: the body stays put; the animator turns it with Turn clips.
    state.turn_in_place_threshold_deg = move_cfg.turn_in_place_threshold_deg;
    state.turn_in_place_allowed = move_cfg.tps_turn_in_place && state.anim_has_turn_clips &&
                                  is_third_person(cam_cfg.perspective) && state.grounded && !state.is_crouching &&
                                  !state.is_sliding && !state.is_aiming && !input.fire_held &&
                                  state.horizontal_speed < 0.25f && wish_mag < 0.2f;
    if (lock_body_to_cam && !state.turn_in_place_allowed && !state.anim_turning) {
        const f32 diff = shortest_angle_diff(state.body_yaw, state.look_yaw);
        const f32 step = math::radians(move_cfg.turn_rate_deg * 1.8f) * safe_dt;
        state.body_yaw += std::clamp(diff, -step, step);
    } else if (state.horizontal_speed > 0.25f) {
        const f32 move_yaw = std::atan2(state.velocity.z, state.velocity.x);
        const f32 diff = shortest_angle_diff(state.body_yaw, move_yaw);
        const f32 step = math::radians(move_cfg.turn_rate_deg) * safe_dt;
        state.body_yaw += std::clamp(diff, -step, step);
    }

    // Stride-based footsteps + head bob phase
    state.head_bob_weight = approach(state.head_bob_weight,
                                     (state.grounded && !state.is_sliding) ? std::min(state.horizontal_speed / 3.6f, 1.65f) : 0.0f,
                                     10.0f, safe_dt);
    if (state.grounded && !state.is_sliding && state.horizontal_speed > 0.45f) {
        const f32 stride_len = state.is_crouching ? 1.25f : (state.is_sprinting ? 2.20f : 1.65f);
        state.head_bob_phase += safe_dt * (3.8f + state.horizontal_speed * 1.35f) * cam_cfg.head_bob_frequency;
        state.footstep_accum += state.horizontal_speed * safe_dt;
        if (state.footstep_accum >= stride_len) {
            state.footstep_accum -= stride_len;
            state.next_foot_right = !state.next_foot_right;
            state.ev_footstep = true;
            PawnAudioEvent ev;
            ev.cue = state.next_foot_right ? PawnAudioCue::FootstepRight : PawnAudioCue::FootstepLeft;
            ev.surface = state.current_surface;
            ev.position = state.feet_pos;
            ev.volume = state.is_crouching ? 0.38f : (state.is_sprinting ? 0.96f : 0.68f);
            ev.pitch = 1.0f;
            out_audio.push_back(std::move(ev));
        }
    } else {
        state.footstep_accum = std::min(state.footstep_accum, 0.35f);
    }

    // 8. Solve Unified FPS/TPS Spring-Arm Camera!
    solve_camera(safe_dt, input, cam_cfg, world, colliders, state);
}

void PawnController::solve_camera(f32 dt, const PawnInputState& input, const PawnCameraConfig& cam_cfg,
                                  const PawnWorldQuery& world, const std::vector<WorldBoxCollider>& colliders,
                                  PawnRuntimeState& state) const {
    const bool want_tps = is_third_person(cam_cfg.perspective);
    state.tps_blend = approach(state.tps_blend, want_tps ? 1.0f : 0.0f, cam_cfg.perspective_blend_speed, dt);

    // Smooth Left/Right/Center Shoulder offset
    f32 target_shoulder = 0.0f;
    if (cam_cfg.perspective == CameraPerspective::ThirdPersonRight) target_shoulder = 1.0f;
    else if (cam_cfg.perspective == CameraPerspective::ThirdPersonLeft) target_shoulder = -1.0f;
    state.shoulder_side = approach(state.shoulder_side, target_shoulder, cam_cfg.tps_shoulder_swap_speed, dt);

    // Smooth FPS & TPS Eye/Pivot Heights across Standing / Crouching / Sliding
    const f32 target_eye = state.is_sliding
                               ? cam_cfg.fps_slide_eye_height
                               : (state.is_crouching ? cam_cfg.fps_crouch_eye_height : cam_cfg.fps_eye_height);
    state.current_eye_height = approach(state.current_eye_height, target_eye, 12.0f, dt);

    // Lean (Q/E in FPS) & Strafe Roll Banking
    const f32 target_lean = (!want_tps && (input.lean_right_held != input.lean_left_held))
                                ? (input.lean_right_held ? 1.0f : -1.0f)
                                : 0.0f;
    state.current_lean = approach(state.current_lean, target_lean, 11.0f, dt);

    const f32 target_roll_deg = -input.move_axis.x * cam_cfg.strafe_roll_deg * (state.grounded ? 1.0f : 0.35f) +
                                state.current_lean * cam_cfg.lean_angle_deg +
                                (state.is_sliding ? -4.5f : 0.0f);
    state.current_roll_rad = approach(state.current_roll_rad, math::radians(target_roll_deg), 10.0f, dt);

    // Dynamic FOV (Base + Sprint Kick + Slide Kick + ADS Zoom)
    const f32 base_fov = math::lerp(cam_cfg.fps_fov_deg, cam_cfg.tps_fov_deg, state.tps_blend);
    const f32 speed_kick = state.is_sliding
                               ? cam_cfg.slide_fov_kick_deg
                               : (state.is_sprinting ? cam_cfg.sprint_fov_kick_deg : 0.0f);
    const f32 target_fov = math::lerp(base_fov + speed_kick, cam_cfg.ads_fov_deg, state.ads_alpha);
    state.current_fov_deg = approach(state.current_fov_deg, target_fov, 11.0f, dt);

    // Trauma Camera Shake disabled (zero camera vibration/jitter)
    state.shake_clock += dt;
    state.shake_trauma = 0.0f;
    const f32 shake = 0.0f;
    const f32 shake_yaw = 0.0f;
    const f32 shake_pitch = 0.0f;
    const f32 shake_roll = 0.0f;

    const f32 eff_yaw = state.look_yaw + shake_yaw;
    const f32 eff_pitch = std::clamp(state.look_pitch + shake_pitch, -1.52f, 1.52f);

    const Vec3 look_fwd{std::cos(eff_pitch) * std::cos(eff_yaw), std::sin(eff_pitch),
                        std::cos(eff_pitch) * std::sin(eff_yaw)};
    const Vec3 look_right = math::normalize(math::cross(look_fwd, {0.0f, 1.0f, 0.0f}));
    const Vec3 look_up = math::cross(look_right, look_fwd);

    // FPS Camera Position (eye + head bob + peek lean)
    const f32 bob_y = std::sin(state.head_bob_phase * 2.0f) * cam_cfg.head_bob_amplitude * state.head_bob_weight *
                      (1.0f - 0.72f * state.ads_alpha);
    const f32 bob_x = std::cos(state.head_bob_phase) * cam_cfg.head_bob_amplitude * 0.55f * state.head_bob_weight *
                      (1.0f - 0.72f * state.ads_alpha);
    const Vec3 fps_pos = state.feet_pos + Vec3{0.0f, state.current_eye_height + bob_y, 0.0f} +
                         look_right * (bob_x + state.current_lean * cam_cfg.lean_offset_m);

    // TPS Spring-Arm Camera Position with Smooth Damping & Wall Collision Sweep!
    const f32 pivot_h = state.is_crouching ? cam_cfg.tps_crouch_pivot_height : cam_cfg.tps_pivot_height;
    const Vec3 desired_pivot = state.feet_pos + Vec3{0.0f, pivot_h, 0.0f};
    if (!state.pivot_initialized) {
        state.smoothed_pivot = desired_pivot;
        state.pivot_initialized = true;
    } else {
        const f32 lag = 1.0f - std::exp(-cam_cfg.tps_lag_speed * dt);
        state.smoothed_pivot = math::lerp(state.smoothed_pivot, desired_pivot, lag);
    }

    const f32 desired_arm = (cam_cfg.perspective == CameraPerspective::TopDown)
                                ? std::max(cam_cfg.tps_distance * 2.2f, 7.0f)
                                : math::lerp(cam_cfg.tps_distance, cam_cfg.tps_ads_distance, state.ads_alpha);
    const Vec3 shoulder_vec = look_right * (cam_cfg.tps_shoulder_x * state.shoulder_side) +
                              Vec3{0.0f, cam_cfg.tps_shoulder_y, 0.0f};
    Vec3 arm_origin = state.smoothed_pivot + shoulder_vec;
    Vec3 arm_dir = (cam_cfg.perspective == CameraPerspective::TopDown)
                       ? math::normalize(Vec3{-std::cos(eff_yaw) * 0.35f, 0.92f, -std::sin(eff_yaw) * 0.35f})
                       : (-look_fwd);

    // Wall & Ceiling Collision Sweep along Spring Arm
    f32 safe_arm = desired_arm;
    if (state.tps_blend > 0.01f) {
        // First check shoulder offset ray from spine pivot to shoulder origin
        const f32 sh_len = math::length(shoulder_vec);
        if (sh_len > 0.02f) {
            const Vec3 sh_dir = shoulder_vec * (1.0f / sh_len);
            f32 best_sh = sh_len;
            for (const WorldBoxCollider& box : colliders) {
                f32 ht = 0.0f;
                Vec3 hn;
                if (ray_vs_obb(state.smoothed_pivot, sh_dir, sh_len + cam_cfg.tps_collision_radius, box, ht, hn)) {
                    best_sh = std::min(best_sh, std::max(0.0f, ht - cam_cfg.tps_collision_radius));
                }
            }
            arm_origin = state.smoothed_pivot + sh_dir * best_sh;
        }

        // Sweep spring arm backwards from shoulder origin
        for (const WorldBoxCollider& box : colliders) {
            f32 ht = 0.0f;
            Vec3 hn;
            if (ray_vs_obb(arm_origin, arm_dir, desired_arm + cam_cfg.tps_collision_radius, box, ht, hn)) {
                safe_arm = std::min(safe_arm, std::max(0.45f, ht - cam_cfg.tps_collision_radius));
            }
        }
        if (world.raycast) {
            const RaycastHit rh = world.raycast(arm_origin, arm_dir, desired_arm + cam_cfg.tps_collision_radius);
            if (rh.hit) {
                safe_arm = std::min(safe_arm, std::max(0.45f, rh.distance - cam_cfg.tps_collision_radius));
            }
        }
    }

    // Instant pull-in when hitting a wall, smooth damped recovery when space clears!
    if (safe_arm < state.current_arm_length) {
        state.current_arm_length = safe_arm;
    } else {
        state.current_arm_length = approach(state.current_arm_length, safe_arm, cam_cfg.tps_collision_recovery_speed, dt);
    }

    Vec3 tps_pos = arm_origin + arm_dir * state.current_arm_length;
    if (world.ground_height) {
        const f32 cam_ground = world.ground_height(tps_pos.x, tps_pos.z);
        tps_pos.y = std::max(tps_pos.y, cam_ground + 0.30f);
    }

    // Blend seamlessly between FPS and TPS!
    const Vec3 shake_offset = look_right * (hash_noise(state.shake_clock, 4.0f) * cam_cfg.shake_max_pos * shake) +
                              look_up * (hash_noise(state.shake_clock, 5.0f) * cam_cfg.shake_max_pos * shake);
    const Vec3 final_pos = math::lerp(fps_pos, tps_pos, state.tps_blend) + shake_offset;

    const Vec3 fps_target = fps_pos + look_fwd * 4.0f;
    const Vec3 tps_target = (cam_cfg.perspective == CameraPerspective::TopDown)
                                ? state.smoothed_pivot
                                : (arm_origin + look_fwd * 18.0f);
    const Vec3 final_target = math::lerp(fps_target, tps_target, state.tps_blend);

    const Vec3 final_fwd = math::normalize(final_target - final_pos);
    const Vec3 final_right_base = math::normalize(math::cross(final_fwd, {0.0f, 1.0f, 0.0f}));
    const Vec3 final_up_base = math::cross(final_right_base, final_fwd);
    const f32 total_roll = state.current_roll_rad + shake_roll;
    const f32 cr = std::cos(total_roll), sr = std::sin(total_roll);
    const Vec3 final_up = final_up_base * cr + final_right_base * sr;
    const Vec3 final_right = math::normalize(math::cross(final_fwd, final_up));

    state.camera.position = final_pos;
    state.camera.target = final_target;
    state.camera.forward = final_fwd;
    state.camera.right = final_right;
    state.camera.up = final_up;
    state.camera.fov_y_deg = state.current_fov_deg;
    state.camera.roll_rad = total_roll;
    state.camera.z_near = 0.025f;
    state.camera.tps_blend = state.tps_blend;
    state.camera.actual_arm_length = state.current_arm_length;
    state.camera.render_character_body = (state.tps_blend > 0.12f) && cam_cfg.show_body_in_tps;
    state.camera.render_fps_viewmodel = (state.tps_blend < 0.45f) && cam_cfg.show_viewmodel_in_fps;
}

} // namespace nova::gameplay
