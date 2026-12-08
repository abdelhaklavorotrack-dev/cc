#pragma once

#include "nova/math/math.hpp"

#include <algorithm>
#include <span>
#include <vector>

namespace nova::physics {

enum class ClothPinMode : u8 {
    FourCorners = 0,
    TopEdge,
    TopCorners,
    LeftEdgeFlag,
    FreeDrop,
};

struct ClothConfig {
    u32 columns = 24;
    u32 rows = 16;
    f32 spacing = 0.12f;
    math::Vec3 origin{-1.38f, 2.0f, 0.0f};
    math::Vec3 gravity{0.0f, -9.81f, 0.0f};
    math::Vec3 wind{0.0f, 0.0f, 0.0f};
    // Per-node mass as tuned at the reference spacing (3.2 m sheet / 43 cells = 7.44 cm).
    // The solver rescales it by node area, so changing grid resolution keeps the same wind response.
    f32 mass = 1.0f;
    f32 stiffness = 0.92f;
    f32 bending = 0.35f;
    // Velocity loss per 1/60 s. Applied as pow(1 - damping, dt * 60) so it is frame-rate independent.
    f32 damping = 0.015f;
    f32 wind_strength = 0.35f;
    f32 wind_turbulence = 0.65f;
    f32 air_drag = 0.55f;
    f32 pin_slack = 0.02f;        // negative = pre-tensioned taut (-0.10..0), positive = loose drape (0..0.25)
    f32 ground_y = -100000.0f;
    u32 solver_iterations = 12;   // total work budget per 1/60 s; split across substeps (small-steps XPBD)
    bool horizontal = false;
    bool pin_top_corners = true;
    ClothPinMode pin_mode = ClothPinMode::TopCorners;

    // ---- v2/v3 C4D-grade solver features ----
    bool self_collision = true;   // particle-particle self collision via spatial hash
    f32 thickness = 0.0f;         // self-collision thickness in metres; 0 = auto (0.55 * spacing)
    bool tethers = true;          // long-range attachments to pins: no rubbery over-stretch
    f32 tether_slack = 0.04f;     // allowed extra length over the rest distance to the nearest pin
    bool strain_limiting = true;  // per-edge inextensibility clamp: eliminates jelly stretch even with 0 pins
    f32 max_edge_strain = 0.03f;  // max allowed structural stretch (0.005 = razor taut canvas .. 0.25 = elastic)
    f32 stretch_damping = 0.24f;  // Rayleigh internal edge damping (0..1): kills jelly bounce without air drag
    f32 friction = 0.45f;         // tangential velocity loss on contact (ground, colliders), 0..1
    f32 collision_margin = 0.015f;
};

struct ClothSphereCollider {
    math::Vec3 center;
    f32 radius = 0.5f;
};

// Axis-aligned by default (min/max bounds). Set oriented = true (or use make_oriented) for a rotated box:
// then center / half_extents / axis_* are used and min/max are ignored.
struct ClothBoxCollider {
    math::Vec3 min_bounds;
    math::Vec3 max_bounds;
    bool oriented = false;
    math::Vec3 center{};
    math::Vec3 half_extents{};
    math::Vec3 axis_x{1.0f, 0.0f, 0.0f};
    math::Vec3 axis_y{0.0f, 1.0f, 0.0f};
    math::Vec3 axis_z{0.0f, 0.0f, 1.0f};

    [[nodiscard]] static ClothBoxCollider make_oriented(const math::Vec3& c, const math::Vec3& he,
                                                        const math::Vec3& ax, const math::Vec3& ay,
                                                        const math::Vec3& az) noexcept {
        ClothBoxCollider b{};
        b.oriented = true;
        b.center = c;
        b.half_extents = he;
        b.axis_x = ax;
        b.axis_y = ay;
        b.axis_z = az;
        b.min_bounds = c - he;
        b.max_bounds = c + he;
        return b;
    }
};

// Finite cylinder with flat caps (pillars, barrels, logs): centre, unit axis, radius, half height along the axis.
struct ClothCylinderCollider {
    math::Vec3 center{};
    math::Vec3 axis{0.0f, 1.0f, 0.0f};
    f32 radius = 0.5f;
    f32 half_height = 0.5f;
};

struct ClothCapsuleCollider {
    math::Vec3 a;
    math::Vec3 b;
    f32 radius = 0.3f;
};

struct ClothStats {
    f32 max_stretch = 0.0f;   // worst structural strain (length / rest - 1)
    f32 mean_stretch = 0.0f;
    f32 max_speed = 0.0f;     // m/s
    u32 self_contacts = 0;    // self-collision corrections in the last step
    u32 collider_contacts = 0;
    u32 substeps = 0;
    u32 iterations = 0;       // per substep
};

// XPBD cloth (small steps): structural / shear / bend constraints, tethers, aerodynamic wind,
// self collision, friction-correct contact with ground, spheres, boxes (AABB or oriented) and capsules.
class ClothSimulation {
public:
    explicit ClothSimulation(const ClothConfig& config = {});

    void reset(const ClothConfig& config);
    void set_wind(const math::Vec3& wind, f32 strength) noexcept {
        config_.wind = wind;
        config_.wind_strength = std::max(0.0f, strength);
    }
    void set_wind_params(const math::Vec3& wind, f32 strength, f32 turbulence) noexcept {
        config_.wind = wind;
        config_.wind_strength = std::clamp(strength, 0.0f, 30.0f);
        config_.wind_turbulence = std::clamp(turbulence, 0.0f, 6.0f);
    }
    void set_physics_params(f32 mass, f32 stiffness, f32 bending, f32 damping,
                            const math::Vec3& gravity) noexcept {
        config_.mass = std::clamp(mass, 0.05f, 20.0f);
        config_.stiffness = std::clamp(stiffness, 0.05f, 1.0f);
        config_.bending = std::clamp(bending, 0.0f, 1.0f);
        config_.damping = std::clamp(damping, 0.0f, 0.35f);
        config_.gravity = gravity;
    }
    void set_ground_y(f32 ground_y) noexcept { config_.ground_y = ground_y; }
    // Cylinders used by the next step() calls (copied; cleared by passing an empty span).
    void set_cylinder_colliders(std::span<const ClothCylinderCollider> c) { cylinders_.assign(c.begin(), c.end()); }
    // The cloth's frame moved (e.g. the entity was dragged with the gizmo): keep every FREE node where it is in
    // world space by applying `delta` (old local -> new local). Pinned nodes follow the frame, so the cloth is
    // pulled physically - with collisions - instead of teleporting through whatever is in the way.
    void carry_free_nodes(const math::Mat4& delta) noexcept;
    void set_self_collision(bool enabled) noexcept { config_.self_collision = enabled; }
    void set_friction(f32 friction) noexcept { config_.friction = std::clamp(friction, 0.0f, 1.0f); }
    void set_tethers(bool enabled, f32 slack) noexcept {
        config_.tethers = enabled;
        config_.tether_slack = std::clamp(slack, 0.0f, 0.5f);
    }
    void set_strain_limiting(bool enabled, f32 max_edge_strain, f32 stretch_damping) noexcept {
        config_.strain_limiting = enabled;
        config_.max_edge_strain = std::clamp(max_edge_strain, 0.005f, 0.35f);
        config_.stretch_damping = std::clamp(stretch_damping, 0.0f, 1.0f);
    }
    void set_solver_iterations(u32 iterations) noexcept {
        config_.solver_iterations = std::clamp(iterations, 2u, 32u);
    }
    void set_pin_slack(f32 slack) noexcept;
    void apply_pin_mode(ClothPinMode mode);
    void apply_gust_impulse(const math::Vec3& impulse);

    void pin(u32 column, u32 row, bool pinned = true);
    void set_position(u32 column, u32 row, const math::Vec3& position);
    void step(f32 delta_seconds,
              std::span<const ClothSphereCollider> spheres = {},
              std::span<const ClothBoxCollider> boxes = {},
              std::span<const ClothCapsuleCollider> capsules = {});

    [[nodiscard]] const ClothConfig& config() const noexcept { return config_; }
    [[nodiscard]] const ClothStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const std::vector<math::Vec3>& positions() const noexcept { return positions_; }
    [[nodiscard]] const std::vector<math::Vec3>& normals() const noexcept { return normals_; }
    [[nodiscard]] const std::vector<math::Vec4>& tangents() const noexcept { return tangents_; }
    [[nodiscard]] const std::vector<f32>& fold_ao() const noexcept { return fold_ao_; }
    [[nodiscard]] const std::vector<u32>& indices() const noexcept { return indices_; }
    [[nodiscard]] const std::vector<u8>& pinned_nodes() const noexcept { return pinned_; }
    [[nodiscard]] u32 node_index(u32 column, u32 row) const noexcept;
    [[nodiscard]] f32 self_thickness() const noexcept;

private:
    struct Constraint {
        u32 a = 0;
        u32 b = 0;
        f32 rest_length = 0.0f;
        f32 lambda = 0.0f;
        bool is_bend = false;
    };
    struct BendConstraint {
        u32 i1 = 0;
        u32 i2 = 0;
        u32 i3 = 0;
        u32 i4 = 0;
        f32 rest_angle = 0.0f;
        f32 lambda = 0.0f;
    };
    static constexpr u32 kNoTether = 0xFFFFFFFFu;

    void build_bends();
    [[nodiscard]] static f32 dihedral_angle(const std::vector<math::Vec3>& x, const BendConstraint& b) noexcept;
    void solve_constraints(f32 dt, bool reverse);
    void solve_bending(f32 dt, bool reverse);
    void solve_strain_limits(bool reverse);
    void solve_tethers();
    void solve_collisions(std::span<const ClothSphereCollider> spheres,
                          std::span<const ClothBoxCollider> boxes,
                          std::span<const ClothCapsuleCollider> capsules);
    void solve_self_collision();
    void apply_stretch_damping();
    void apply_contact_friction();
    bool limit_spikes();
    void rebuild_tethers();
    void set_pin_internal(u32 index, bool pinned);
    void update_stats(f32 inv_dt);
    void update_normals();

    ClothConfig config_;
    ClothStats stats_;
    f32 sim_time_ = 0.0f;
    f32 calm_time_ = 0.0f;
    f32 inv_node_mass_ = 1.0f;
    std::vector<math::Vec3> positions_;
    std::vector<math::Vec3> previous_;
    std::vector<math::Vec3> rest_;
    std::vector<math::Vec3> anchor_;
    std::vector<math::Vec3> normals_;
    std::vector<math::Vec4> tangents_;
    std::vector<f32> fold_ao_;
    std::vector<math::Vec3> forces_;
    std::vector<math::Vec3> wind_node_;
    std::vector<math::Vec3> spike_tmp_;
    std::vector<ClothCylinderCollider> cylinders_;
    std::vector<math::Vec3> prev_vel_;
    std::vector<u8> pinned_;
    std::vector<u32> indices_;
    std::vector<Constraint> constraints_;
    std::vector<BendConstraint> bends_;
    // tethers
    std::vector<u32> tether_pin_;
    std::vector<f32> tether_len_;
    // contacts (per substep)
    std::vector<math::Vec3> contact_n_;
    std::vector<u8> contact_;
    // self-collision spatial hash & Jacobi accumulators (reused between steps, zero heap allocs)
    std::vector<u32> hash_start_;
    std::vector<u32> hash_items_;
    std::vector<u32> hash_cell_;
    std::vector<u32> hash_cursor_;
    std::vector<math::Vec3> self_corr_;
    std::vector<math::Vec3> self_vcorr_;
    std::vector<u32> self_count_;
};

} // namespace nova::physics
