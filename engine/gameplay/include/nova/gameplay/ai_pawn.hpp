#pragma once
// NOVA Smart AI Pawn: a brain that drives a PawnSystem exactly like a player does (same character, same
// locomotion + pistol clip sets, same controller physics). The brain only produces PawnInputState + look
// direction; the game supplies line-of-sight queries and resolves the shots it requests.
//
//   Patrol      walks between random points around its home, scanning
//   Investigate goes to a heard gunshot / last known position, weapon drawn
//   Combat      target in sight: keeps a preferred range, strafes, fires short aimed bursts (accuracy improves
//               while it keeps tracking the target, worse while moving), reloads, re-acquires
//   Search      lost sight: moves to the last seen position, then looks around before returning to patrol
//   Dead        stops; the game plays the death and may call respawn()
//
// Movement avoids walls with whisker probes (line-of-sight rays at chest height) and gets unstuck with
// short side-steps; no navmesh needed for streets and open courtyards.

#include "nova/core/types.hpp"
#include "nova/gameplay/pawn_types.hpp"
#include "nova/math/math.hpp"

#include <functional>
#include <string_view>
#include <vector>

namespace nova::gameplay {

class PawnSystem;

enum class AiState : u8 { Patrol, Investigate, Combat, Search, Dead, Flee }; // Flee appended (Phase G)

// How a calm AI patrols (Phase G). Wander = random points around home (the original behaviour).
enum class AiPatrolStyle : u8 { Wander, Path, Stand };

[[nodiscard]] constexpr const char* to_string(AiState s) noexcept {
    switch (s) {
    case AiState::Patrol:      return "Patrol";
    case AiState::Investigate: return "Investigate";
    case AiState::Combat:      return "Combat";
    case AiState::Search:      return "Search";
    case AiState::Dead:        return "Dead";
    case AiState::Flee:        return "Flee";
    default:                   return "?";
    }
}

struct AiConfig {
    f32 health = 100.0f;
    f32 vision_range = 34.0f;        // m
    f32 vision_fov_deg = 125.0f;     // full cone
    f32 close_sense_range = 3.0f;    // always noticed inside this radius (360 deg)
    f32 hearing_radius = 30.0f;      // gunshots
    f32 reaction_time = 0.45f;       // seen -> first shot
    f32 preferred_range_min = 7.0f;
    f32 preferred_range_max = 15.0f;
    f32 fire_range = 28.0f;
    f32 shot_interval = 0.30f;       // inside a burst
    i32 burst_min = 2;
    i32 burst_max = 4;
    f32 burst_pause_min = 0.55f;
    f32 burst_pause_max = 1.30f;
    i32 magazine = 12;
    f32 reload_time = 1.9f;
    f32 spread_start_deg = 7.0f;     // first shot after acquiring
    f32 spread_best_deg = 1.8f;      // after `settle_time` of continuous tracking
    f32 settle_time = 2.2f;
    f32 moving_spread_deg = 1.6f;    // extra while the AI moves fast
    f32 damage = 9.0f;
    f32 turn_rate_deg = 260.0f;      // body / aim turn speed
    f32 patrol_radius = 12.0f;
    f32 search_time = 6.0f;
    f32 memory_time = 3.5f;          // keeps "seeing" a target this long after LOS breaks
    // Phase G: authored patrol + flee
    AiPatrolStyle patrol_style = AiPatrolStyle::Wander;
    std::vector<Vec3> patrol_points{}; // world positions (Path)
    bool patrol_loop = true;          // Path: false = back and forth
    f32 patrol_wait = -1.0f;          // pause at each point; < 0 = random 1.5..4 s
    bool flee_enabled = false;
    f32 flee_health = 0.25f;          // fraction of `health` at or below which it runs instead of fighting
    f32 flee_distance = 22.0f;        // stops running this far from the threat (then searches)
};

// Everything the brain needs to know about its enemy this tick.
struct AiTargetInfo {
    Vec3 feet{0.0f, 0.0f, 0.0f};
    Vec3 velocity{0.0f, 0.0f, 0.0f};
    f32 height = 1.78f;
    bool alive = true;
    bool fired_this_tick = false;    // gunshot noise
};

struct AiWorldQuery {
    // true when nothing blocks the straight segment a -> b (walls, buildings, terrain)
    std::function<bool(const Vec3& a, const Vec3& b)> line_of_sight;
    // Optional 3D NavMesh pathfinder: returns smooth waypoints around buildings, doorways, and stairs.
    std::function<std::vector<Vec3>(const Vec3& start, const Vec3& goal)> find_path;
};

// A bullet the AI fired: the game ray-casts it (world + player) and applies `damage` on a player hit.
struct AiShot {
    Vec3 origin{0.0f, 0.0f, 0.0f};
    Vec3 direction{0.0f, 0.0f, 1.0f};
    f32 damage = 9.0f;
    f32 range = 120.0f;
};

class AiPawnBrain {
public:
    AiConfig config{};

    void reset(const Vec3& home, f32 home_yaw, u32 seed);
    void respawn(PawnSystem& pawn, const Vec3& feet, f32 yaw);

    // One tick: perception -> state machine -> steering. Writes the pawn's look yaw / pitch, fills `out_input`
    // for PawnSystem::tick() and appends any shots fired. Call before pawn.tick().
    void think(f32 dt, PawnSystem& pawn, const AiTargetInfo& target, const AiWorldQuery& world,
               PawnInputState& out_input, std::vector<AiShot>& out_shots);

    // Bullet hit from `from_dir` (direction the bullet travelled). Head shots: pass a multiplied amount.
    // Returns true if this hit killed it. Any hit alerts the AI towards the shooter.
    bool apply_damage(f32 amount, const Vec3& shooter_pos);

    // Wireless alarm / turret alert: sends calm or searching AI straight to investigate a threat position.
    void alert_to(const Vec3& threat_pos) noexcept {
        if (state_ == AiState::Dead) return;
        last_known_ = threat_pos;
        alert_ = 1.0f;
        since_seen_ = 0.0f;
        if (state_ != AiState::Combat && state_ != AiState::Flee) state_ = AiState::Investigate;
    }

    [[nodiscard]] AiState state() const noexcept { return state_; }
    [[nodiscard]] f32 health() const noexcept { return health_; }
    [[nodiscard]] bool alive() const noexcept { return state_ != AiState::Dead; }
    [[nodiscard]] f32 time_dead() const noexcept { return dead_t_; }
    [[nodiscard]] i32 ammo() const noexcept { return ammo_; }
    [[nodiscard]] bool reloading() const noexcept { return reload_t_ > 0.0f; }
    [[nodiscard]] f32 alertness() const noexcept { return alert_; } // 0 calm .. 1 combat (HUD markers)
    [[nodiscard]] const Vec3& last_known_target() const noexcept { return last_known_; }
    [[nodiscard]] const Vec3& home() const noexcept { return home_; }
    [[nodiscard]] f32 home_yaw() const noexcept { return home_yaw_; }
    [[nodiscard]] std::string_view debug_line() const noexcept { return debug_; }
    [[nodiscard]] const std::vector<Vec3>& current_path() const noexcept { return nav_path_; }
    [[nodiscard]] usize patrol_index() const noexcept { return patrol_idx_; }

private:
    f32 rnd();                       // [0, 1)
    f32 rnd(f32 a, f32 b) { return a + (b - a) * rnd(); }
    void pick_patrol_point(const AiWorldQuery& world, const Vec3& eye_from);
    [[nodiscard]] bool wants_flee() const noexcept;
    void nearest_patrol_point(const Vec3& from);
    void advance_patrol();
    [[nodiscard]] f32 patrol_pause() { return config.patrol_wait >= 0.0f ? config.patrol_wait : rnd(1.5f, 4.0f); }
    // Moves towards `goal` (world XZ) while facing `face_yaw`; returns distance left.
    f32 steer_to(const PawnSystem& pawn, const Vec3& goal, f32 face_yaw, bool run, const AiWorldQuery& world,
                 PawnInputState& in, f32 dt);
    void face(PawnSystem& pawn, f32 yaw, f32 pitch, f32 dt);
    [[nodiscard]] bool can_see(const PawnSystem& pawn, const AiTargetInfo& t, const AiWorldQuery& world) const;

    AiState state_ = AiState::Patrol;
    Vec3 home_{0.0f, 0.0f, 0.0f};
    f32 home_yaw_ = 0.0f;
    u32 rng_ = 0x9E3779B9u;
    f32 health_ = 100.0f;
    f32 dead_t_ = 0.0f;

    Vec3 goal_{0.0f, 0.0f, 0.0f};
    f32 wait_t_ = 0.0f;              // patrol pause / look-around
    f32 look_around_yaw_ = 0.0f;
    Vec3 last_known_{0.0f, 0.0f, 0.0f};
    Vec3 last_known_vel_{0.0f, 0.0f, 0.0f};
    f32 since_seen_ = 1e9f;
    f32 seen_for_ = 0.0f;            // continuous sight time (reaction + accuracy settle)
    f32 alert_ = 0.0f;
    f32 search_t_ = 0.0f;

    i32 ammo_ = 12;
    i32 burst_left_ = 0;
    f32 shot_cd_ = 0.0f;
    f32 reload_t_ = 0.0f;
    f32 strafe_dir_ = 1.0f;
    f32 strafe_t_ = 0.0f;
    f32 stuck_t_ = 0.0f;
    f32 detour_t_ = 0.0f;
    f32 detour_side_ = 1.0f;
    f32 whisker_cd_ = 0.0f;
    f32 whisker_offset_ = 0.0f;
    std::vector<Vec3> nav_path_;
    usize nav_wp_ = 0;
    Vec3 nav_goal_{0.0f, 0.0f, 0.0f};
    f32 nav_repath_cd_ = 0.0f;
    usize patrol_idx_ = 0;
    i32 patrol_dir_ = 1;
    Vec3 flee_goal_{0.0f, 0.0f, 0.0f};
    f32 flee_repick_ = 0.0f;
    char debug_[96] = {};
};

} // namespace nova::gameplay
