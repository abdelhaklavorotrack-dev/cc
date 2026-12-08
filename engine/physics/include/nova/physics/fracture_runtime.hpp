#pragma once

// NOVA Fracture — runtime damage, structural support and cluster splitting.
//
// Solver-agnostic: this system never integrates motion. It owns the bond graph of every
// fracture instance, turns loads into bond damage using the asset's engineering material, and
// reports which rigid "clusters" (connected groups of pieces) must be created or removed.
// FractureBridge (fracture_bridge.hpp) maps those changes onto any rigid-body backend.
//
// Load model (all per bond, capacities from FractureMaterialSpec):
//   F_max = tensile_strength * area        [N]
//   E_max = fracture_energy  * area        [J]
//
//   Contact impulse J (N*s) over duration tau on a piece:
//       F = |J| / tau, shared between the piece's intact bonds in proportion to bond area.
//   Blast (centre c, radius R, peak overpressure p0):
//       p(d) = p0 * (1 - d/R)^2 at piece distance d; F_piece = p(d) * piece.exterior_area,
//       distributed like a contact force.
//   Projectile (kinetic energy E, radius r) at point x:
//       every intact bond within r of x receives energy E * w_i / sum(w), w_i = (1 - d_i/r)^2,
//       accumulated in bond.energy.
//   Static gravity load (structural support), load-path model:
//       pieces are ranked by hop distance from the anchors; every piece passes the weight it carries
//       (its own + what rests on it) to ALL its intact bonds towards shallower pieces, shared by bond
//       area, together with the centre of mass of that carried weight. Each support bond is checked for
//         axial   F = W |g.n|          vs tensile_strength * A (hanging) or 10 x that (bearing),
//         shear   F = W sqrt(1-(g.n)^2) vs tensile_strength * A,
//         bending M = W * horizontal lever (carried COM -> bond centroid) vs tensile_strength * A^1.5/6
//       (square-section modulus). Only the failing bonds closest to the anchors break per pass, so a
//       failing beam detaches as a whole instead of shattering in mid-air. Unlike the previous pure
//       axial check, a heavy cantilever on a small connection now fails (no more floating pieces).
//   Explosion (TNT-equivalent mass W at c), Kinney & Graham free-air fits on the scaled distance
//       Z = d / W^(1/3): side-on overpressure Ps(Z), positive impulse i_s(Z), normal reflection
//       coefficient Cr(Ps). Each exposed piece receives the impulse J = Cr i_s A_exposed (direction
//       c -> piece). A bond breaks when the kinetic energy of the RELATIVE velocity it must stop,
//       0.5 mu |dv_a - dv_b|^2 (mu = reduced mass, anchored side immovable), exceeds
//       fracture_energy * A, or when the reflected pressure exceeds the crushing strength
//       (10 x tensile) at contact range. The impulses are reported per resulting cluster
//       (cluster_impulses) so the debris actually flies with the blast momentum.
//   Ballistic impact (kinetic energy E): crater model. The crushed volume V = E / crushing strength
//       (10 x tensile) damages the hit piece's bonds by V / piece volume and breaks bonds inside the
//       crater; small arms chip concrete instead of demolishing walls. Brittle materials
//       (fracture_energy < 15 J/m^2: glass, ice) keep the energy-distribution model (shatter).
//
//   A bond breaks when, in one update:
//       F / F_max >= 1                                  (overload), or
//       energy >= E_max                                 (projectile / accumulated energy), or
//       damage >= 1, damage += (s - fatigue)/(1 - fatigue) for every load with
//       stress ratio s in (fatigue_threshold, 1)        (fatigue / repeated hits).
//   Static overload is re-evaluated up to Config::max_support_iterations times per update so a
//   failing beam can trigger progressive collapse within one frame, deterministically.
//
// Determinism: no unordered containers are iterated; ids are monotonic; identical call
// sequences give identical results.

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"
#include "nova/physics/fracture.hpp"

#include <memory>
#include <span>
#include <vector>

namespace nova::physics {

using FractureInstanceId = u32;
using FractureClusterId = u32;
inline constexpr FractureInstanceId kInvalidFractureInstance = 0u;
inline constexpr FractureClusterId kInvalidFractureCluster = 0u;

struct FractureInstanceDesc {
    std::shared_ptr<const FractureAsset> asset;
    math::Vec3 position{0.0f, 0.0f, 0.0f};
    math::Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
    bool anchor_to_ground = true;  // pieces whose lowest world point is within tolerance of ground_y
    f32 ground_y = 0.0f;
    f32 anchor_tolerance = 0.02f;  // m
};

struct FractureCluster {
    FractureClusterId id = kInvalidFractureCluster;
    FractureInstanceId instance = kInvalidFractureInstance;
    std::vector<u32> pieces;       // ascending piece indices
    MassProperties mass;           // unit density, ASSET local space
    f32 mass_kg = 0.0f;            // mass.volume * material density
    bool anchored = false;         // contains an anchor piece -> static body
    // World transform of the asset frame for this cluster (initially the instance transform;
    // the host updates it via set_cluster_transform after the solver moves the body).
    math::Vec3 position{0.0f, 0.0f, 0.0f};
    math::Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
};

// One cluster split. `removed` is the cluster that no longer exists (kInvalidFractureCluster
// for the initial clusters of a new instance); `created` are its replacements.
struct FractureClusterChange {
    FractureInstanceId instance = kInvalidFractureInstance;
    FractureClusterId removed = kInvalidFractureCluster;
    std::vector<FractureClusterId> created;
};

struct FractureBondBreak {
    FractureInstanceId instance = kInvalidFractureInstance;
    u32 bond = 0;
    math::Vec3 position{0.0f, 0.0f, 0.0f}; // world
    f32 area = 0.0f;                       // m^2 of new fracture surface (dust / audio scale)
    f32 energy = 0.0f;                     // J released = fracture_energy * area
    enum class Cause : u8 { Overload, Energy, Fatigue, Support } cause = Cause::Overload;
};

// Momentum a cluster received in the last update() (explosions / ballistic impacts), world space.
// The bridge applies it to the rigid body AFTER creating the split bodies.
struct FractureClusterImpulse {
    FractureClusterId cluster = kInvalidFractureCluster;
    math::Vec3 linear{0.0f, 0.0f, 0.0f};   // N*s
    math::Vec3 angular{0.0f, 0.0f, 0.0f};  // N*m*s about the cluster centre of mass
};

// Kinney & Graham (1985) free-air TNT blast fits, scaled distance Z = R / W^(1/3) in m/kg^(1/3).
[[nodiscard]] f64 blast_overpressure_pa(f64 scaled_distance) noexcept;              // side-on peak
[[nodiscard]] f64 blast_impulse_pa_s(f64 scaled_distance, f64 tnt_kg) noexcept;     // side-on positive phase
[[nodiscard]] f64 blast_reflection_coefficient(f64 side_on_overpressure_pa) noexcept; // normal incidence

struct FractureStats {
    u32 instances = 0;
    u32 clusters = 0;
    u32 intact_bonds = 0;
    u32 broken_bonds = 0;
    u32 bonds_broken_last_update = 0;
    f32 last_update_ms = 0.0f;
};

struct FractureSystemConfig {
    math::Vec3 gravity{0.0f, -9.81f, 0.0f};
    u32 max_support_iterations = 8;
    u32 max_bonds_broken_per_update = 4096; // safety valve; remaining loads carry over
    f32 min_contact_duration = 1.0f / 240.0f; // s, lower clamp for tau
};

class FractureSystem {
public:
    using Config = FractureSystemConfig;

    explicit FractureSystem(const Config& config = {});
    ~FractureSystem();
    FractureSystem(const FractureSystem&) = delete;
    FractureSystem& operator=(const FractureSystem&) = delete;

    void clear();

    // Creates the instance and its initial clusters (reported by the next update()).
    // Returns kInvalidFractureInstance if the asset is missing or fails validate().
    [[nodiscard]] FractureInstanceId add_instance(const FractureInstanceDesc& desc);
    void remove_instance(FractureInstanceId id);

    void set_piece_anchored(FractureInstanceId id, u32 piece, bool anchored);
    void set_cluster_transform(FractureClusterId cluster, const math::Vec3& position,
                               const math::Quat& rotation) noexcept;

    // ---- Loads (world space). Queued and resolved in update(). -------------------------------
    void apply_contact_impulse(FractureClusterId cluster, const math::Vec3& world_point,
                               const math::Vec3& world_impulse, f32 duration_s);
    void apply_blast(const math::Vec3& world_center, f32 radius, f32 peak_overpressure_pa);
    void apply_projectile(FractureClusterId cluster, const math::Vec3& world_point,
                          f32 kinetic_energy_j, f32 radius);
    // Physically scaled loads (prefer these over apply_blast / apply_projectile):
    // TNT-equivalent charge in kg (1 kg TNT = 4.184 MJ). Affects every instance.
    void apply_explosion(const math::Vec3& world_center, f32 tnt_kg);
    // Bullet / fragment: kinetic energy in J, flight direction (normalised internally).
    void apply_ballistic_impact(FractureClusterId cluster, const math::Vec3& world_point,
                                const math::Vec3& direction, f32 kinetic_energy_j);

    // Resolves queued loads + structural support, splits clusters, fills the event lists.
    void update();

    // ---- Results of the last update() --------------------------------------------------------
    [[nodiscard]] const std::vector<FractureClusterChange>& cluster_changes() const noexcept;
    [[nodiscard]] const std::vector<FractureBondBreak>& bond_breaks() const noexcept;
    [[nodiscard]] const std::vector<FractureClusterImpulse>& cluster_impulses() const noexcept;

    // ---- Queries -----------------------------------------------------------------------------
    [[nodiscard]] const FractureCluster* cluster(FractureClusterId id) const noexcept;
    [[nodiscard]] std::vector<FractureClusterId> clusters_of(FractureInstanceId id) const;
    [[nodiscard]] FractureClusterId cluster_of_piece(FractureInstanceId id, u32 piece) const noexcept;
    [[nodiscard]] const FractureAsset* asset_of(FractureInstanceId id) const noexcept;
    [[nodiscard]] bool bond_intact(FractureInstanceId id, u32 bond) const noexcept;
    [[nodiscard]] f32 bond_damage(FractureInstanceId id, u32 bond) const noexcept; // [0, 1]
    [[nodiscard]] const FractureStats& stats() const noexcept;
    [[nodiscard]] const Config& config() const noexcept;

    // World-space centre of mass of a cluster (asset COM through the cluster transform).
    [[nodiscard]] math::Vec3 cluster_world_com(FractureClusterId id) const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Velocity a child body inherits from its parent rigid body at the moment of a split:
// v_child = v_parent + w_parent x (com_child - com_parent).
[[nodiscard]] math::Vec3 inherited_velocity(const math::Vec3& parent_linear, const math::Vec3& parent_angular,
                                            const math::Vec3& parent_com, const math::Vec3& child_com) noexcept;

} // namespace nova::physics
