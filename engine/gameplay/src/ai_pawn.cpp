#include "nova/gameplay/ai_pawn.hpp"

#include "nova/gameplay/pawn_system.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace nova::gameplay {

namespace {

constexpr f32 kTwoPi = 6.2831853f;
constexpr f32 kEye = 1.60f;   // eye height above the feet

f32 wrap_pi(f32 a) { return std::remainder(a, kTwoPi); }
f32 yaw_of(const Vec3& d) { return std::atan2(d.z, d.x); } // controller: forward = (cos yaw, 0, sin yaw)
Vec3 flat(const Vec3& v) { return {v.x, 0.0f, v.z}; }
f32 flat_len(const Vec3& v) { return std::sqrt(v.x * v.x + v.z * v.z); }

// World position of the drawn pistol's muzzle (same transform the game uses to draw the pawn and its weapon).
bool muzzle_world(const PawnSystem& pawn, Vec3& out) {
    const PawnSocket* s = pawn.animator.find_socket("WeaponR");
    if (!s || s->resolved_node < 0) return false;
    const f32 rot = std::atan2(std::cos(pawn.state.body_yaw), std::sin(pawn.state.body_yaw));
    const Mat4 xf = math::translate(pawn.state.feet_pos) * math::rotate({0.0f, 1.0f, 0.0f}, rot);
    out = math::transform_point(xf * s->world_transform, pawn.weapon_muzzle_local);
    return true;
}

} // namespace

f32 AiPawnBrain::rnd() {
    rng_ ^= rng_ << 13u;
    rng_ ^= rng_ >> 17u;
    rng_ ^= rng_ << 5u;
    return static_cast<f32>(rng_ >> 8u) * (1.0f / 16777216.0f);
}

void AiPawnBrain::reset(const Vec3& home, f32 home_yaw, u32 seed) {
    home_ = home;
    home_yaw_ = home_yaw;
    rng_ = seed != 0u ? seed : 0x9E3779B9u;
    state_ = AiState::Patrol;
    health_ = config.health;
    dead_t_ = 0.0f;
    goal_ = home;
    wait_t_ = rnd(0.5f, 2.0f);
    look_around_yaw_ = home_yaw;
    since_seen_ = 1e9f;
    seen_for_ = 0.0f;
    alert_ = 0.0f;
    search_t_ = 0.0f;
    ammo_ = config.magazine;
    burst_left_ = 0;
    shot_cd_ = 0.0f;
    reload_t_ = 0.0f;
    strafe_dir_ = rnd() < 0.5f ? -1.0f : 1.0f;
    strafe_t_ = rnd(1.0f, 2.5f);
    stuck_t_ = 0.0f;
    detour_t_ = 0.0f;
    detour_side_ = 1.0f;
    whisker_cd_ = 0.0f;
    whisker_offset_ = 0.0f;
    nav_path_.clear();
    nav_wp_ = 0;
    nav_goal_ = home;
    nav_repath_cd_ = 0.0f;
    patrol_idx_ = 0;
    patrol_dir_ = 1;
    flee_goal_ = home;
    flee_repick_ = 0.0f;
    nearest_patrol_point(home);
}

bool AiPawnBrain::wants_flee() const noexcept {
    return config.flee_enabled && health_ <= config.health * std::clamp(config.flee_health, 0.0f, 1.0f);
}

void AiPawnBrain::nearest_patrol_point(const Vec3& from) {
    f32 best = 1e30f;
    for (usize i = 0; i < config.patrol_points.size(); ++i) {
        const f32 d = flat_len(flat(config.patrol_points[i] - from));
        if (d < best) {
            best = d;
            patrol_idx_ = i;
        }
    }
}

void AiPawnBrain::advance_patrol() {
    const usize n = config.patrol_points.size();
    if (n <= 1u) return;
    if (config.patrol_loop) {
        patrol_idx_ = (patrol_idx_ + 1u) % n;
        return;
    }
    if (patrol_dir_ > 0 && patrol_idx_ + 1u >= n) patrol_dir_ = -1;
    else if (patrol_dir_ < 0 && patrol_idx_ == 0u) patrol_dir_ = 1;
    patrol_idx_ = patrol_dir_ > 0 ? patrol_idx_ + 1u : patrol_idx_ - 1u;
}

void AiPawnBrain::respawn(PawnSystem& pawn, const Vec3& feet, f32 yaw) {
    reset(feet, yaw, rng_ * 747796405u + 1u); // feet = home for the next patrol
    pawn.set_armed(false);
    pawn.begin_play(feet, yaw);
    pawn.state.health = pawn.state.max_health;
}

bool AiPawnBrain::can_see(const PawnSystem& pawn, const AiTargetInfo& t, const AiWorldQuery& world) const {
    if (!t.alive) return false;
    const Vec3 eye = pawn.state.feet_pos + Vec3{0.0f, kEye, 0.0f};
    const Vec3 chest = t.feet + Vec3{0.0f, t.height * 0.73f, 0.0f};
    const Vec3 d = chest - eye;
    const f32 dist = math::length(d);
    if (dist > config.vision_range) return false;
    if (dist > config.close_sense_range) {
        const f32 rel = wrap_pi(yaw_of(d) - pawn.state.look_yaw);
        const f32 half = math::radians(config.vision_fov_deg * 0.5f);
        // Already fighting: a wider cone (it is actively scanning for you)
        if (std::abs(rel) > (state_ == AiState::Combat ? half * 1.35f : half)) return false;
    }
    if (!world.line_of_sight) return true;
    // Head or chest visible
    return world.line_of_sight(eye, chest) || world.line_of_sight(eye, t.feet + Vec3{0.0f, t.height * 0.93f, 0.0f});
}

void AiPawnBrain::face(PawnSystem& pawn, f32 yaw, f32 pitch, f32 dt) {
    const f32 max_step = math::radians(config.turn_rate_deg) * dt;
    const f32 dy = wrap_pi(yaw - pawn.state.look_yaw);
    pawn.state.look_yaw = wrap_pi(pawn.state.look_yaw + std::clamp(dy, -max_step, max_step));
    const f32 dp = pitch - pawn.state.look_pitch;
    pawn.state.look_pitch += std::clamp(dp, -max_step, max_step);
}

void AiPawnBrain::pick_patrol_point(const AiWorldQuery& world, const Vec3& eye_from) {
    if (config.patrol_style == AiPatrolStyle::Stand) {
        goal_ = home_;
        return;
    }
    if (config.patrol_style == AiPatrolStyle::Path && !config.patrol_points.empty()) {
        if (patrol_idx_ >= config.patrol_points.size()) patrol_idx_ = 0;
        goal_ = config.patrol_points[patrol_idx_];
        return;
    }
    for (int i = 0; i < 10; ++i) {
        const f32 a = rnd(0.0f, kTwoPi);
        const f32 r = config.patrol_radius * std::sqrt(rnd(0.15f, 1.0f));
        const Vec3 p = home_ + Vec3{std::cos(a) * r, 0.0f, std::sin(a) * r};
        if (!world.line_of_sight || world.line_of_sight(eye_from, p + Vec3{0.0f, 1.0f, 0.0f})) {
            goal_ = p;
            return;
        }
    }
    goal_ = home_;
}

f32 AiPawnBrain::steer_to(const PawnSystem& pawn, const Vec3& goal, f32 face_yaw, bool run, const AiWorldQuery& world,
                          PawnInputState& in, f32 dt) {
    const Vec3 feet = pawn.state.feet_pos;
    const f32 goal_dist = flat_len(flat(goal - feet));
    if (goal_dist < 0.6f && std::abs(goal.y - feet.y) < 1.2f) {
        nav_path_.clear();
        nav_wp_ = 0;
        return goal_dist;
    }

    // 3D NavMesh pathfinding: routes cleanly around buildings, through doorways, and up/down stairs.
    Vec3 steer_target = goal;
    bool using_nav = false;
    if (world.find_path) {
        nav_repath_cd_ -= dt;
        const bool goal_moved = math::length(goal - nav_goal_) > 1.25f;
        if (nav_path_.empty() || nav_wp_ >= nav_path_.size() || nav_repath_cd_ <= 0.0f || goal_moved) {
            nav_path_ = world.find_path(feet, goal);
            nav_wp_ = 0;
            nav_goal_ = goal;
            nav_repath_cd_ = 0.35f;
        }
        // Advance past waypoints we have already reached (skip start anchor right under feet)
        while (nav_wp_ + 1u < nav_path_.size()) {
            const Vec3 wp = nav_path_[nav_wp_];
            if (flat_len(flat(wp - feet)) < 0.75f && std::abs(wp.y - feet.y) < 1.15f) {
                ++nav_wp_;
            } else {
                break;
            }
        }
        if (nav_wp_ < nav_path_.size()) {
            steer_target = nav_path_[nav_wp_];
            using_nav = true;
        }
    }

    const Vec3 to = flat(steer_target - feet);
    const f32 dist = flat_len(to);
    if (dist < 0.15f) return goal_dist;
    const f32 want_yaw = yaw_of(to);

    // Whiskers: throttled to ~15 Hz. When following a baked NavMesh path, use shorter local whiskers so we
    // never veer away from narrow doorways while still sidestepping dynamic props or closed doors.
    whisker_cd_ -= dt;
    f32 chosen = want_yaw + whisker_offset_;
    if (world.line_of_sight && whisker_cd_ <= 0.0f) {
        const Vec3 chest = feet + Vec3{0.0f, 1.0f, 0.0f};
        const f32 max_probe = using_nav ? 0.95f : (run ? 2.2f : 1.6f);
        const f32 probe = std::min(dist, max_probe);
        static constexpr f32 kOff[] = {0.0f, 0.52f, -0.52f, 1.05f, -1.05f, 1.57f, -1.57f, 2.3f, -2.3f};
        bool found = false;
        for (f32 off : kOff) {
            const f32 o = (detour_t_ > 0.0f ? detour_side_ : 1.0f) * off + (detour_t_ > 0.0f ? detour_side_ * 1.2f : 0.0f);
            const f32 y = want_yaw + o;
            const Vec3 dir{std::cos(y), 0.0f, std::sin(y)};
            if (world.line_of_sight(chest, chest + dir * probe) &&
                world.line_of_sight(chest + Vec3{0.0f, -0.55f, 0.0f}, chest + Vec3{0.0f, -0.55f, 0.0f} + dir * probe)) {
                chosen = y;
                found = true;
                break;
            }
        }
        if (!found) chosen = using_nav ? want_yaw : (want_yaw + kTwoPi * 0.5f);
        whisker_offset_ = wrap_pi(chosen - want_yaw);
        whisker_cd_ = 0.065f;
    }

    // Stuck detection: asked to move but barely moving -> force immediate NavMesh repath + local side-step
    if (pawn.state.horizontal_speed < 0.35f) {
        stuck_t_ += dt;
        if (stuck_t_ > 0.7f) {
            stuck_t_ = 0.0f;
            detour_t_ = 1.1f;
            detour_side_ = -detour_side_;
            whisker_cd_ = 0.0f;
            nav_repath_cd_ = 0.0f;
        }
    } else {
        stuck_t_ = std::max(0.0f, stuck_t_ - dt);
    }
    detour_t_ = std::max(0.0f, detour_t_ - dt);

    // World direction -> move axis relative to the facing (look) yaw
    const f32 rel = chosen - face_yaw;
    in.move_axis = {std::sin(rel), std::cos(rel)}; // x right, y forward (right = (-sin yaw, cos yaw))
    in.walk_held = !run;
    return goal_dist;
}

void AiPawnBrain::think(f32 dt, PawnSystem& pawn, const AiTargetInfo& target, const AiWorldQuery& world,
                        PawnInputState& in, std::vector<AiShot>& shots) {
    in = PawnInputState{};
    if (state_ == AiState::Dead) {
        dead_t_ += dt;
        std::snprintf(debug_, sizeof(debug_), "Dead %.1fs", static_cast<double>(dead_t_));
        return;
    }
    shot_cd_ = std::max(0.0f, shot_cd_ - dt);
    if (reload_t_ > 0.0f) {
        reload_t_ -= dt;
        if (reload_t_ <= 0.0f) ammo_ = config.magazine;
    }

    const Vec3 feet = pawn.state.feet_pos;
    const Vec3 eye = feet + Vec3{0.0f, kEye, 0.0f};
    const Vec3 tchest = target.feet + Vec3{0.0f, target.height * 0.73f, 0.0f};
    const f32 tdist = math::length(flat(target.feet - feet));

    // ---- perception
    const bool seen = can_see(pawn, target, world);
    if (seen) {
        since_seen_ = 0.0f;
        seen_for_ += dt;
        last_known_ = target.feet;
        last_known_vel_ = target.velocity;
        alert_ = 1.0f;
        state_ = wants_flee() ? AiState::Flee : AiState::Combat;
    } else {
        since_seen_ += dt;
        seen_for_ = std::max(0.0f, seen_for_ - dt * 2.0f);
        if (target.alive && target.fired_this_tick && tdist <= config.hearing_radius &&
            (state_ == AiState::Patrol || state_ == AiState::Search)) {
            state_ = AiState::Investigate;
            last_known_ = target.feet + Vec3{rnd(-3.0f, 3.0f), 0.0f, rnd(-3.0f, 3.0f)};
            alert_ = std::max(alert_, 0.6f);
        }
        if (state_ == AiState::Combat && since_seen_ > config.memory_time) {
            state_ = AiState::Search;
            search_t_ = config.search_time;
            goal_ = last_known_ + flat(last_known_vel_) * 1.2f;
            wait_t_ = 0.0f;
        }
        if (state_ == AiState::Flee && since_seen_ > config.memory_time &&
            (flat_len(flat(feet - last_known_)) >= config.flee_distance || since_seen_ > config.memory_time + 8.0f)) {
            state_ = AiState::Search; // far enough (or cornered for a while): hide and look around
            search_t_ = config.search_time;
            goal_ = feet;
            wait_t_ = 0.0f;
        }
        if (!target.alive && state_ == AiState::Combat) {
            state_ = AiState::Search;
            search_t_ = 2.5f;
            goal_ = feet;
        }
    }
    if (state_ == AiState::Patrol) alert_ = std::max(0.0f, alert_ - dt * 0.15f);

    // Weapon in hand whenever it is not calmly patrolling
    const bool want_armed = state_ != AiState::Patrol;
    if (pawn.is_armed() != want_armed && !pawn.animator.armed_switch_pending()) pawn.set_armed(want_armed);

    switch (state_) {
    case AiState::Patrol: {
        if (config.patrol_style == AiPatrolStyle::Stand) {
            // Holds its post: walks back to it, then looks around its authored facing
            const Vec3 to_home = flat(home_ - feet);
            if (flat_len(to_home) > 0.9f) {
                face(pawn, yaw_of(to_home), 0.0f, dt * 0.6f);
                (void)steer_to(pawn, home_, pawn.state.look_yaw, false, world, in, dt);
            } else {
                wait_t_ += dt;
                face(pawn, home_yaw_ + 0.7f * std::sin(wait_t_ * 0.35f), 0.0f, dt * 0.45f);
            }
            break;
        }
        if (wait_t_ > 0.0f) {
            wait_t_ -= dt;
            const f32 sweep = look_around_yaw_ + 0.9f * std::sin(wait_t_ * 1.3f);
            face(pawn, sweep, 0.0f, dt * 0.45f);
            if (wait_t_ <= 0.0f) pick_patrol_point(world, eye);
            break;
        }
        const Vec3 to = flat(goal_ - feet);
        const f32 move_yaw = flat_len(to) > 0.3f ? yaw_of(to) : pawn.state.look_yaw;
        face(pawn, move_yaw, 0.0f, dt * 0.6f);
        if (steer_to(pawn, goal_, pawn.state.look_yaw, false, world, in, dt) < 0.9f) {
            if (config.patrol_style == AiPatrolStyle::Path) advance_patrol();
            wait_t_ = patrol_pause();
            look_around_yaw_ = pawn.state.look_yaw;
            if (wait_t_ <= 0.0f) pick_patrol_point(world, eye); // no pause: straight on to the next point
        }
        break;
    }
    case AiState::Investigate: {
        const Vec3 to = flat(last_known_ - feet);
        face(pawn, flat_len(to) > 0.3f ? yaw_of(to) : pawn.state.look_yaw, 0.0f, dt);
        in.aim_held = true;
        if (steer_to(pawn, last_known_, pawn.state.look_yaw, true, world, in, dt) < 1.2f) {
            state_ = AiState::Search;
            search_t_ = config.search_time;
            goal_ = feet;
            wait_t_ = 0.0f;
        }
        break;
    }
    case AiState::Search: {
        in.aim_held = true;
        search_t_ -= dt;
        const Vec3 to = flat(goal_ - feet);
        if (flat_len(to) > 1.0f) {
            face(pawn, yaw_of(to), 0.0f, dt);
            steer_to(pawn, goal_, pawn.state.look_yaw, false, world, in, dt);
        } else {
            wait_t_ += dt;
            face(pawn, pawn.state.look_yaw + 1.6f * std::sin(wait_t_ * 0.9f) * dt * 4.0f, 0.0f, dt);
        }
        if (search_t_ <= 0.0f) {
            state_ = AiState::Patrol;
            nearest_patrol_point(feet); // a path resumes from its closest point
            pick_patrol_point(world, eye);
            wait_t_ = 0.0f;
        }
        break;
    }
    case AiState::Combat: {
        in.aim_held = true;
        in.fire_held = seen; // keeps the body squared to the target while shooting
        // Aim: at the chest now (or where it was last seen), lead nothing - accuracy comes from the spread model
        const Vec3 aim_at = seen ? tchest : last_known_ + Vec3{0.0f, target.height * 0.73f, 0.0f};
        const Vec3 ad = aim_at - eye;
        const f32 aim_yaw = yaw_of(ad);
        const f32 aim_pitch = std::atan2(ad.y, std::max(flat_len(ad), 0.1f));
        face(pawn, aim_yaw, aim_pitch, dt);

        // Range keeping + strafing (relative to the facing)
        strafe_t_ -= dt;
        if (strafe_t_ <= 0.0f) {
            strafe_dir_ = rnd() < 0.7f ? -strafe_dir_ : strafe_dir_;
            strafe_t_ = rnd(1.1f, 2.8f);
        }
        const f32 d = seen ? tdist : math::length(flat(last_known_ - feet));
        Vec3 move_goal = feet;
        bool run = false;
        if (!seen) {
            move_goal = last_known_; // chase to where it was lost
            run = d > 6.0f;
        } else if (d > config.preferred_range_max) {
            move_goal = target.feet;
            run = d > config.preferred_range_max + 8.0f;
        } else if (d < config.preferred_range_min) {
            const Vec3 away = flat(feet - target.feet) * (1.0f / std::max(d, 0.1f));
            move_goal = feet + away * 3.0f;
        } else {
            const f32 fy = pawn.state.look_yaw;
            const Vec3 right{-std::sin(fy), 0.0f, std::cos(fy)};
            move_goal = feet + right * (2.5f * strafe_dir_);
        }
        if (flat_len(move_goal - feet) > 0.6f) {
            const f32 left = steer_to(pawn, move_goal, pawn.state.look_yaw, run, world, in, dt);
            // A blocked strafe flips side
            if (stuck_t_ > 0.4f && left > 0.6f) strafe_dir_ = -strafe_dir_;
        }

        // Fire: reaction time, inside range, facing the target, gun ready
        const f32 face_err = std::abs(wrap_pi(aim_yaw - pawn.state.look_yaw));
        if (seen && seen_for_ >= config.reaction_time && d <= config.fire_range && reload_t_ <= 0.0f &&
            shot_cd_ <= 0.0f && face_err < math::radians(12.0f) && pawn.is_armed()) {
            if (burst_left_ <= 0) {
                burst_left_ = config.burst_min + static_cast<i32>(rnd() * static_cast<f32>(config.burst_max - config.burst_min + 1));
            }
            Vec3 origin;
            if (!muzzle_world(pawn, origin)) origin = eye;
            const f32 settle = std::clamp((seen_for_ - config.reaction_time) / std::max(config.settle_time, 0.1f), 0.0f, 1.0f);
            const f32 spread_deg = math::lerp(config.spread_start_deg, config.spread_best_deg, settle) +
                                   config.moving_spread_deg * std::clamp(pawn.state.horizontal_speed / 4.0f, 0.0f, 1.0f) +
                                   0.8f * std::clamp(flat_len(target.velocity) / 5.0f, 0.0f, 1.0f);
            const Vec3 base = math::normalize(tchest - origin);
            Vec3 t1 = math::cross(base, Vec3{0.0f, 1.0f, 0.0f});
            if (math::length(t1) < 1e-4f) t1 = {1.0f, 0.0f, 0.0f};
            t1 = math::normalize(t1);
            const Vec3 t2 = math::cross(t1, base);
            const f32 a = rnd(0.0f, kTwoPi);
            const f32 r = std::tan(math::radians(spread_deg)) * std::sqrt(rnd());
            AiShot shot;
            shot.origin = origin;
            shot.direction = math::normalize(base + t1 * (std::cos(a) * r) + t2 * (std::sin(a) * r));
            shot.damage = config.damage;
            shot.range = config.fire_range * 4.0f;
            shots.push_back(shot);
            pawn.animator.trigger_recoil_kick(0.9f);
            in.fire_pressed = true; // -> state.ev_fired (Blueprint "On Fire", footstep / audio systems)
            --ammo_;
            --burst_left_;
            shot_cd_ = burst_left_ > 0 ? config.shot_interval * rnd(0.85f, 1.2f)
                                       : rnd(config.burst_pause_min, config.burst_pause_max);
            if (ammo_ <= 0) {
                reload_t_ = config.reload_time;
                burst_left_ = 0;
            }
        }
        break;
    }
    case AiState::Flee: {
        // Runs from the threat and does not shoot; re-plans often so it keeps the threat behind it
        in.aim_held = false;
        flee_repick_ -= dt;
        const Vec3 away = flat(feet - last_known_);
        if (flee_repick_ <= 0.0f || flat_len(flat(flee_goal_ - feet)) < 1.5f) {
            const f32 base = flat_len(away) > 0.1f ? yaw_of(away) : rnd(0.0f, kTwoPi);
            static constexpr f32 kTry[] = {0.0f, 0.6f, -0.6f, 1.2f, -1.2f, 1.9f, -1.9f};
            const Vec3 chest = feet + Vec3{0.0f, 1.0f, 0.0f};
            flee_goal_ = feet + Vec3{std::cos(base), 0.0f, std::sin(base)} * 8.0f;
            for (f32 o : kTry) {
                const f32 y = base + o;
                const Vec3 p = feet + Vec3{std::cos(y), 0.0f, std::sin(y)} * 8.0f;
                if (!world.line_of_sight || world.line_of_sight(chest, p + Vec3{0.0f, 1.0f, 0.0f})) {
                    flee_goal_ = p;
                    break;
                }
            }
            flee_repick_ = 0.8f;
        }
        const Vec3 to = flat(flee_goal_ - feet);
        face(pawn, flat_len(to) > 0.3f ? yaw_of(to) : pawn.state.look_yaw, 0.0f, dt);
        (void)steer_to(pawn, flee_goal_, pawn.state.look_yaw, true, world, in, dt);
        in.sprint_held = true;
        break;
    }
    case AiState::Dead:
        break;
    }

    std::snprintf(debug_, sizeof(debug_), "%s hp %.0f ammo %d%s", to_string(state_), static_cast<double>(health_), ammo_,
                  reload_t_ > 0.0f ? " (reload)" : "");
}

bool AiPawnBrain::apply_damage(f32 amount, const Vec3& shooter_pos) {
    if (state_ == AiState::Dead) return false;
    health_ -= std::max(0.0f, amount);
    alert_ = 1.0f;
    if (health_ <= 0.0f) {
        health_ = 0.0f;
        state_ = AiState::Dead;
        dead_t_ = 0.0f;
        return true;
    }
    // Shot from somewhere it may not see: turn and fight towards the shooter
    last_known_ = shooter_pos;
    if (wants_flee()) {
        state_ = AiState::Flee; // hurt badly enough: runs from the shooter
        flee_repick_ = 0.0f;
        since_seen_ = 0.0f;
        return false;
    }
    if (state_ != AiState::Combat) {
        state_ = AiState::Combat;
        since_seen_ = 0.0f;
        seen_for_ = 0.0f;
    }
    return false;
}

} // namespace nova::gameplay
